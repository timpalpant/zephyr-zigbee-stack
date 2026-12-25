/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>

#include "common/buf.h"
#include "common/node.h"
#include "common/queue.h"
#include "mac/coord/coord.h"
#include "mac/frame.h"
#include "mac/mac.h"

/* macTransactionPersistenceTime: 0x01f4 * aBaseSuperframeDuration, 7.68 s */
#define PERSISTENCE_MS (0x01f4 * ZZB_MAC_BASE_SUPERFRAME_US / USEC_PER_MSEC)

/* Time until buf expires in ms, 0 or less when it has */
static int32_t time_left(struct net_buf *buf)
{
	return zzb_frame_meta(buf)->expires - k_uptime_get_32();
}

static void rearm(struct zzb_node *node)
{
	struct zzb_mac_parent *parent = &node->mac.parent;
	int32_t next = INT32_MAX;
	struct net_buf *buf;

	if (sys_slist_is_empty(&parent->indirect)) {
		k_work_cancel_delayable(&parent->expiry);
		return;
	}

	SYS_SLIST_FOR_EACH_CONTAINER(&parent->indirect, buf, node) {
		next = MIN(next, time_left(buf));
	}

	k_work_reschedule_for_queue(&zzb_workq, &parent->expiry, K_MSEC(MAX(next, 0)));
}

/* Reports the end of a frame that has left the queue */
static void finish(struct zzb_node *node, struct net_buf *buf, enum zzb_mac_status status)
{
	const struct zzb_frame_meta meta = *zzb_frame_meta(buf);

	net_buf_unref(buf);
	if (meta.flags & ZZB_FRAME_NO_CONF) {
		zzb_mlme_comm_status_ind(node, meta.dst.ext_addr, status);
		return;
	}

	zzb_mcps_data_conf(node, meta.handle, status);
}

static struct net_buf *find_expired(struct zzb_mac_parent *parent)
{
	struct net_buf *buf;

	SYS_SLIST_FOR_EACH_CONTAINER(&parent->indirect, buf, node) {
		if (time_left(buf) <= 0) {
			return buf;
		}
	}

	return NULL;
}

static void expiry_handler(struct k_work *work)
{
	struct zzb_node *node =
		CONTAINER_OF(k_work_delayable_from_work(work), struct zzb_node, mac.parent.expiry);
	struct zzb_mac_parent *parent = &node->mac.parent;
	struct net_buf *buf;

	/* finish() can change the queue, so each search starts at its head */
	while ((buf = find_expired(parent)) != NULL) {
		sys_slist_find_and_remove(&parent->indirect, &buf->node);
		zzb_mac_fpb_update(node, &zzb_frame_meta(buf)->dst);
		finish(node, buf, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
	}

	rearm(node);
}

void zzb_mac_indirect_flush(struct zzb_node *node)
{
	sys_snode_t *head;

	while ((head = sys_slist_get(&node->mac.parent.indirect)) != NULL) {
		finish(node, CONTAINER_OF(head, struct net_buf, node),
		       ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
	}

	rearm(node);
}

void zzb_mac_indirect_init(struct zzb_node *node)
{
	sys_slist_init(&node->mac.parent.indirect);
	k_work_init_delayable(&node->mac.parent.expiry, expiry_handler);
}

bool zzb_mac_indirect_full(struct zzb_node *node)
{
	return sys_slist_len(&node->mac.parent.indirect) >= CONFIG_ZZB_MAC_INDIRECT_COUNT;
}

void zzb_mac_indirect_put(struct zzb_node *node, struct net_buf *buf)
{
	struct zzb_frame_meta *meta = zzb_frame_meta(buf);

	meta->expires = k_uptime_get_32() + PERSISTENCE_MS;
	sys_slist_append(&node->mac.parent.indirect, &buf->node);
	zzb_mac_fpb_update(node, &meta->dst);
	rearm(node);
}

struct net_buf *zzb_mac_indirect_find(struct zzb_node *node, const struct zzb_mac_addr *dst)
{
	struct net_buf *buf;

	SYS_SLIST_FOR_EACH_CONTAINER(&node->mac.parent.indirect, buf, node) {
		if (zzb_mac_same_addr(&zzb_frame_meta(buf)->dst, dst)) {
			return buf;
		}
	}

	return NULL;
}

void zzb_mac_indirect_drop(struct zzb_node *node, struct net_buf *buf)
{
	sys_slist_find_and_remove(&node->mac.parent.indirect, &buf->node);
	net_buf_unref(buf);
	rearm(node);
}

/* Lets a child sleep that waits for a frame (802.15.4 5.1.6.3) */
static void send_empty(struct zzb_node *node, const struct zzb_mac_addr *dst)
{
	const struct zzb_mac_hdr hdr = {
		.type = ZZB_MAC_FRAME_DATA,
		.seq = node->mac.dsn,
		.dst = *dst,
		.src = zzb_mac_src_addr(node),
	};
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	if (buf == NULL) {
		return;
	}

	node->mac.dsn++;
	zzb_frame_meta(buf)->flags = ZZB_FRAME_NO_CONF;
	net_buf_add(buf, zzb_mac_hdr_write(&hdr, buf->data));
	zzb_mac_enqueue(node, buf);
}

void zzb_mac_indirect_send(struct zzb_node *node, const struct zzb_mac_addr *src, bool ack_fpb)
{
	struct net_buf *buf = zzb_mac_indirect_find(node, src);

	if (buf == NULL) {
		if (ack_fpb && src->mode != ZZB_MAC_ADDR_NONE) {
			send_empty(node, src);
		}

		return;
	}

	sys_slist_find_and_remove(&node->mac.parent.indirect, &buf->node);
	rearm(node);
	zzb_mac_hdr_set_pending(buf->data, zzb_mac_indirect_find(node, src) != NULL);
	zzb_mac_enqueue(node, buf);
}

void zzb_mac_indirect_done(struct zzb_node *node, struct net_buf *buf, enum zzb_mac_status status)
{
	const struct zzb_mac_addr dst = zzb_frame_meta(buf)->dst;

	if (status != ZZB_MAC_STATUS_SUCCESS && !node->mac.parent.started) {
		finish(node, buf, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
		return;
	}

	/* The frame waits for the next data request (802.15.4 5.1.6.4.3) */
	if (status != ZZB_MAC_STATUS_SUCCESS) {
		sys_slist_prepend(&node->mac.parent.indirect, &buf->node);
		rearm(node);
		return;
	}

	zzb_mac_fpb_update(node, &dst);
	finish(node, buf, status);
}
