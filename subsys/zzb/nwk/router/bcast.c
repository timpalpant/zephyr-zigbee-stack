/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/random/random.h>

#include "common/buf.h"
#include "common/node.h"
#include "common/queue.h"
#include "common/timer.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

#define MAC_BROADCAST 0xffff
#define ALL_DEVICES   0xffff

/* nwkcMaxBroadcastJitter, nwkPassiveAckTimeout and nwkMaxBroadcastRetries */
#define JITTER_MS      64
#define PASSIVE_ACK_MS 500
#define RETRIES        2

struct net_buf *zzb_nwk_store(const struct zzb_nwk_hdr *hdr, const uint8_t *payload, size_t len)
{
	struct net_buf *frame = zzb_buf_alloc(K_NO_WAIT);

	if (frame == NULL) {
		return NULL;
	}

	net_buf_add(frame, zzb_nwk_hdr_write(hdr, frame->data));
	net_buf_add_mem(frame, payload, len);
	return frame;
}

int zzb_nwk_send_stored(struct zzb_node *node, const struct net_buf *frame, uint16_t mac_dst)
{
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);
	struct zzb_nwk_hdr hdr;
	int hdr_len;
	int err;

	if (buf == NULL) {
		return -ENOBUFS;
	}

	hdr_len = zzb_nwk_hdr_parse(frame->data, frame->len, &hdr);
	net_buf_reserve(buf, ZZB_MAC_DATA_HDR_LEN + hdr_len + ZZB_NWK_AUX_LEN);
	net_buf_add_mem(buf, frame->data + hdr_len, frame->len - hdr_len);
	zzb_frame_meta(buf)->handle = ZZB_NWK_RELAY_HANDLE;
	err = zzb_nwk_transmit(node, buf, &hdr, mac_dst, mac_dst != MAC_BROADCAST);
	if (err) {
		net_buf_unref(buf);
	}

	return err;
}

static void clear(struct zzb_nwk_rebroadcast *entry)
{
	net_buf_unref(entry->frame);
	entry->frame = NULL;
}

/* Whether every router with a link in both directions has relayed the frame */
static bool acknowledged(struct zzb_node *node, const struct zzb_nwk_rebroadcast *entry)
{
	ARRAY_FOR_EACH(node->nwk.neighbors, i) {
		if (zzb_nwk_link_cost(&node->nwk.neighbors[i]) != 0 &&
		    !(entry->relayed[i / 8] & BIT(i % 8))) {
			return false;
		}
	}

	return true;
}

static void rearm(struct zzb_node *node)
{
	int64_t next = INT64_MAX;

	ARRAY_FOR_EACH_PTR(node->nwk.rebroadcasts, entry) {
		if (entry->frame != NULL) {
			next = MIN(next, entry->due);
		}
	}

	if (next != INT64_MAX) {
		zzb_timer_arm(&node->nwk.bcast_timer, K_MSEC(MAX(next - k_uptime_get(), 0)));
	}
}

static void send_due(struct zzb_node *node, struct zzb_nwk_rebroadcast *entry)
{
	if (entry->passive_ack && entry->sent && acknowledged(node, entry)) {
		clear(entry);
		return;
	}

	zzb_nwk_send_stored(node, entry->frame, MAC_BROADCAST);
	entry->sent = true;
	entry->due += entry->interval_ms;
	if (--entry->left == 0) {
		clear(entry);
	}
}

static void timer_handler(struct k_work *work)
{
	struct zzb_node *node = CONTAINER_OF(k_work_delayable_from_work(work), struct zzb_node,
					     nwk.bcast_timer);

	ARRAY_FOR_EACH_PTR(node->nwk.rebroadcasts, entry) {
		if (entry->frame != NULL && entry->due <= k_uptime_get()) {
			send_due(node, entry);
		}
	}

	rearm(node);
}

void zzb_nwk_bcast_init(struct zzb_node *node)
{
	k_work_init_delayable(&node->nwk.bcast_timer, timer_handler);
}

void zzb_nwk_bcast_stop(struct zzb_node *node)
{
	k_work_cancel_delayable(&node->nwk.bcast_timer);
	ARRAY_FOR_EACH_PTR(node->nwk.rebroadcasts, entry) {
		if (entry->frame != NULL) {
			clear(entry);
		}
	}
}

struct zzb_nwk_rebroadcast *zzb_nwk_rebroadcast_add(struct zzb_node *node, struct net_buf *frame,
						    uint32_t delay_ms)
{
	ARRAY_FOR_EACH_PTR(node->nwk.rebroadcasts, entry) {
		if (entry->frame != NULL) {
			continue;
		}

		*entry = (struct zzb_nwk_rebroadcast){
			.frame = frame,
			.due = k_uptime_get() + delay_ms,
		};
		zzb_timer_arm(&node->nwk.bcast_timer, K_MSEC(delay_ms));
		return entry;
	}

	net_buf_unref(frame);
	return NULL;
}

void zzb_nwk_rebroadcast_cancel(struct zzb_node *node, uint16_t src, uint8_t seq)
{
	ARRAY_FOR_EACH_PTR(node->nwk.rebroadcasts, entry) {
		if (entry->frame != NULL && entry->src == src && entry->seq == seq) {
			clear(entry);
		}
	}
}

/* Takes frame. Without a free entry a relayed frame is lost here; other routers relay it too. */
static void add_with_passive_ack(struct zzb_node *node, struct net_buf *frame,
				 const struct zzb_nwk_hdr *hdr, uint32_t delay_ms, uint8_t left)
{
	struct zzb_nwk_rebroadcast *entry = zzb_nwk_rebroadcast_add(node, frame, delay_ms);

	if (entry == NULL) {
		return;
	}

	entry->src = hdr->src;
	entry->seq = hdr->seq;
	entry->left = left;
	entry->interval_ms = PASSIVE_ACK_MS;
	entry->passive_ack = true;
	/* The first transmission of an own broadcast is already over */
	entry->sent = left == RETRIES;
}

void zzb_nwk_bcast_heard(struct zzb_node *node, const struct zzb_nwk_hdr *hdr, uint16_t mac_src)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, mac_src);

	if (nb == NULL) {
		return;
	}

	ARRAY_FOR_EACH_PTR(node->nwk.rebroadcasts, entry) {
		if (entry->frame != NULL && entry->src == hdr->src && entry->seq == hdr->seq) {
			int i = nb - node->nwk.neighbors;

			entry->relayed[i / 8] |= BIT(i % 8);
		}
	}
}

/* R22 3.6.5: a sleepy child gets a frame to all devices as unicast */
static void send_to_sleepy_children(struct zzb_node *node, const struct net_buf *frame,
				    const struct zzb_nwk_hdr *hdr)
{
	if (hdr->dst != ALL_DEVICES) {
		return;
	}

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (nb->in_use && nb->relationship == ZZB_NWK_REL_CHILD && !nb->rx_on_when_idle &&
		    nb->short_addr != hdr->src) {
			zzb_nwk_send_stored(node, frame, nb->short_addr);
		}
	}
}

int zzb_nwk_bcast_send(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr)
{
	struct net_buf *frame;
	int err;

	if (zzb_nwk_btt_add(node, hdr->src, hdr->seq) != 0) {
		return -ENOBUFS;
	}

	frame = zzb_nwk_store(hdr, buf->data, buf->len);
	err = zzb_nwk_transmit(node, buf, hdr, MAC_BROADCAST, false);
	if (frame == NULL) {
		return err;
	}

	if (err) {
		net_buf_unref(frame);
		return err;
	}

	send_to_sleepy_children(node, frame, hdr);
	add_with_passive_ack(node, frame, hdr, PASSIVE_ACK_MS, RETRIES);
	return 0;
}

/* Broadcasts the frame for the first time after a random delay */
static int start(struct zzb_node *node, const struct zzb_nwk_hdr *hdr, const uint8_t *payload,
		 size_t len)
{
	struct net_buf *frame = zzb_nwk_store(hdr, payload, len);

	if (frame == NULL) {
		return -ENOBUFS;
	}

	send_to_sleepy_children(node, frame, hdr);
	add_with_passive_ack(node, frame, hdr, sys_rand32_get() % JITTER_MS, RETRIES + 1);
	return 0;
}

int zzb_nwk_bcast_send_later(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			     const uint8_t *payload, size_t len)
{
	if (zzb_nwk_btt_add(node, hdr->src, hdr->seq) != 0) {
		return -ENOBUFS;
	}

	return start(node, hdr, payload, len);
}

void zzb_nwk_bcast_relay(struct zzb_node *node, const struct net_buf *buf,
			 const struct zzb_nwk_hdr *received, size_t hdr_len, uint16_t mac_src)
{
	struct zzb_nwk_hdr hdr = *received;

	hdr.radius--;
	/* R22 3.3.1.1.9: only the end device itself sets the bit */
	hdr.flags &= ~ZZB_NWK_ED_INITIATOR;
	if (start(node, &hdr, buf->data + hdr_len, buf->len - hdr_len) == 0) {
		zzb_nwk_bcast_heard(node, &hdr, mac_src);
	}
}

/* The control field of a relayed multicast frame. Returns false for a frame that ends here. */
static bool next_mcast_ctrl(struct zzb_node *node, const struct zzb_nwk_hdr *hdr, uint8_t *ctrl)
{
	uint8_t max_radius = FIELD_GET(ZZB_NWK_MCAST_MAX_RADIUS, hdr->mcast_ctrl);
	uint8_t radius = FIELD_GET(ZZB_NWK_MCAST_RADIUS, hdr->mcast_ctrl);

	if (zzb_nlme_group_member(node, hdr->dst)) {
		radius = max_radius;
	} else if (FIELD_GET(ZZB_NWK_MCAST_MODE, hdr->mcast_ctrl) != ZZB_NWK_MCAST_MEMBER) {
		/* The next hop would come from a route to the group, which the node does not keep */
		return false;
	} else if (radius == 0) {
		zzb_nwk_btt_remove(node, hdr->src, hdr->seq);
		return false;
	} else if (radius < ZZB_NWK_MCAST_UNLIMITED && --radius == 0) {
		return false;
	}

	*ctrl = FIELD_PREP(ZZB_NWK_MCAST_MODE, ZZB_NWK_MCAST_MEMBER) |
		FIELD_PREP(ZZB_NWK_MCAST_RADIUS, radius) |
		FIELD_PREP(ZZB_NWK_MCAST_MAX_RADIUS, max_radius);
	return true;
}

void zzb_nwk_multicast_relay(struct zzb_node *node, const struct net_buf *buf,
			     const struct zzb_nwk_hdr *received, size_t hdr_len)
{
	struct zzb_nwk_hdr hdr = *received;
	struct zzb_nwk_rebroadcast *entry;
	struct net_buf *frame;

	if (hdr.radius <= 1 || !next_mcast_ctrl(node, received, &hdr.mcast_ctrl)) {
		return;
	}

	hdr.radius--;
	hdr.flags &= ~ZZB_NWK_ED_INITIATOR;
	frame = zzb_nwk_store(&hdr, buf->data + hdr_len, buf->len - hdr_len);
	if (frame == NULL) {
		return;
	}

	entry = zzb_nwk_rebroadcast_add(node, frame, sys_rand32_get() % JITTER_MS);
	if (entry != NULL) {
		entry->src = hdr.src;
		entry->seq = hdr.seq;
		entry->left = RETRIES;
		entry->interval_ms = PASSIVE_ACK_MS;
	}
}
