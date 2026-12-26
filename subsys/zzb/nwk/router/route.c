/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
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

#define NO_ADDR 0xffff

/* A neighbor with a higher link cost is reached over a route */
#define DIRECT_COST_MAX 3

/* Time for the replies to a route request */
#define PENDING_MS 3000

struct zzb_nwk_route *zzb_nwk_route_find(struct zzb_node *node, uint16_t dst)
{
	ARRAY_FOR_EACH_PTR(node->nwk.routes, route) {
		if (route->in_use && route->dst == dst) {
			return route;
		}
	}

	return NULL;
}

/* The entry of dst, a free one or the one used last before all others */
static struct zzb_nwk_route *entry_for(struct zzb_node *node, uint16_t dst)
{
	struct zzb_nwk_route *entry = zzb_nwk_route_find(node, dst);

	if (entry != NULL) {
		return entry;
	}

	entry = &node->nwk.routes[0];
	ARRAY_FOR_EACH_PTR(node->nwk.routes, route) {
		if (!route->in_use) {
			return route;
		}

		if (route->used < entry->used) {
			entry = route;
		}
	}

	entry->in_use = false;
	return entry;
}

struct zzb_nwk_route *zzb_nwk_route_set(struct zzb_node *node, uint16_t dst, uint16_t next_hop)
{
	struct zzb_nwk_route *route = entry_for(node, dst);

	if (!route->in_use) {
		*route = (struct zzb_nwk_route){.in_use = true, .dst = dst, .next_hop = next_hop};
	}

	route->record_required |= route->many_to_one && route->next_hop != next_hop;
	route->next_hop = next_hop;
	route->used = k_uptime_get();
	return route;
}

static void remove_route(struct zzb_node *node, uint16_t dst)
{
	struct zzb_nwk_route *route = zzb_nwk_route_find(node, dst);

	if (route != NULL) {
		route->in_use = false;
	}
}

static uint16_t mac_src(const struct zzb_frame_meta *meta)
{
	return meta->src.mode == ZZB_MAC_ADDR_SHORT ? meta->src.short_addr : NO_ADDR;
}

static bool is_ed_child(const struct zzb_nwk_neighbor *nb)
{
	return nb != NULL && zzb_nwk_is_child(nb) && nb->device_type == ZZB_NWK_DEVICE_END_DEVICE;
}

bool zzb_nwk_is_ed_child(struct zzb_node *node, uint16_t addr)
{
	return is_ed_child(zzb_nwk_neighbor_find_short(node, addr));
}

/* The next hop of the route to dst, or NO_ADDR without a route over a link that works */
static uint16_t route_hop(struct zzb_node *node, uint16_t dst, uint16_t prev)
{
	struct zzb_nwk_route *route = zzb_nwk_route_find(node, dst);
	const struct zzb_nwk_neighbor *nb;

	if (route == NULL) {
		return NO_ADDR;
	}

	nb = zzb_nwk_neighbor_find_short(node, route->next_hop);
	/* A frame that comes from its next hop would circle */
	if (nb == NULL || !zzb_nwk_link_up(nb) || route->next_hop == prev) {
		route->in_use = false;
		return NO_ADDR;
	}

	route->used = k_uptime_get();
	return route->next_hop;
}

static uint16_t next_hop(struct zzb_node *node, uint16_t dst, uint16_t prev)
{
	const struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, dst);

	if (nb != NULL && (is_ed_child(nb) || nb->relationship == ZZB_NWK_REL_UNAUTH_CHILD ||
			   IN_RANGE(zzb_nwk_link_cost(nb), 1, DIRECT_COST_MAX))) {
		return dst;
	}

	return route_hop(node, dst, prev);
}

/* Returns -EHOSTUNREACH without a route */
static int forward(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr)
{
	uint16_t hop = next_hop(node, hdr->dst, mac_src(zzb_frame_meta(buf)));

	if (hop == NO_ADDR) {
		return -EHOSTUNREACH;
	}

	zzb_nwk_record_route(node, hdr, hop);
	return zzb_nwk_transmit(node, buf, hdr, hop, true);
}

/* Keeps the frame until the route discovery ends */
static int wait_for_route(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr)
{
	size_t hdr_len = zzb_nwk_hdr_len(hdr);

	ARRAY_FOR_EACH_PTR(node->nwk.pending, entry) {
		if (entry->frame != NULL) {
			continue;
		}

		if (net_buf_headroom(buf) < hdr_len) {
			return -EMSGSIZE;
		}

		zzb_nwk_hdr_write(hdr, net_buf_push(buf, hdr_len));
		*entry = (struct zzb_nwk_pending){
			.frame = buf,
			.dst = hdr->dst,
			.expires = k_uptime_get() + PENDING_MS,
		};
		zzb_timer_arm(&node->nwk.route_timer, K_MSEC(PENDING_MS));
		zzb_nwk_discover(node, hdr->dst);
		return 0;
	}

	return -ENOBUFS;
}

int zzb_nwk_unicast(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr)
{
	int err = forward(node, buf, hdr);

	/* Other routers discover routes for their own frames (R22 3.6.3.5.1) */
	if (err != -EHOSTUNREACH || !(hdr->flags & ZZB_NWK_DISCOVER_ROUTE) ||
	    (hdr->src != node->nwk.nib.short_addr && !zzb_nwk_is_ed_child(node, hdr->src))) {
		return err;
	}

	return wait_for_route(node, buf, hdr);
}

/* A random router neighbor other than except, or NO_ADDR */
static uint16_t random_router(struct zzb_node *node, uint16_t except)
{
	uint16_t addr = NO_ADDR;
	uint32_t count = 0;

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (zzb_nwk_link_cost(nb) != 0 && nb->short_addr != except &&
		    sys_rand32_get() % ++count == 0) {
			addr = nb->short_addr;
		}
	}

	return addr;
}

void zzb_nwk_send_status(struct zzb_node *node, const struct zzb_nwk_cmd *cmd, uint16_t dst,
			 uint16_t fallback)
{
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = dst,
		.radius = ZZB_NWK_DEFAULT_RADIUS,
		.dst_ext = zzb_nwk_ext_addr(node, dst),
	};
	struct net_buf *buf;
	int err;

	if (hdr.dst_ext != 0) {
		hdr.flags |= ZZB_NWK_DST_IEEE;
	}

	buf = zzb_nwk_cmd_buf(&hdr, cmd);
	if (buf == NULL) {
		return;
	}

	zzb_nwk_complete_hdr(node, &hdr);
	err = forward(node, buf, &hdr);
	if (err == -EHOSTUNREACH && fallback != NO_ADDR) {
		err = zzb_nwk_transmit(node, buf, &hdr, fallback, true);
	}

	if (err) {
		net_buf_unref(buf);
	}
}

/* Reports a failure of routing to addr */
static void send_status(struct zzb_node *node, uint8_t code, uint16_t dst, uint16_t addr,
			uint16_t fallback)
{
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_NWK_STATUS,
		.nwk_status = {.code = code, .has_addr = true, .addr = addr},
	};

	zzb_nwk_send_status(node, &cmd, dst, fallback);
}

/* Reports that the frame with the metadata meta has not reached the next hop or has none */
static void report_failure(struct zzb_node *node, const struct zzb_frame_meta *meta, uint8_t code)
{
	if (meta->handle == ZZB_NWK_RELAY_HANDLE && !zzb_nwk_is_broadcast(meta->nwk_dst)) {
		send_status(node, code, meta->nwk_src, meta->nwk_dst, mac_src(meta));
	}
}

void zzb_nwk_route_tx_status(struct zzb_node *node, const struct zzb_frame_meta *meta,
			     enum zzb_mac_status status)
{
	const struct zzb_nwk_neighbor *nb =
		zzb_nwk_neighbor_find_short(node, meta->dst.short_addr);
	const struct zzb_nwk_route *route;
	bool many_to_one;

	if (status == ZZB_MAC_STATUS_TRANSACTION_EXPIRED) {
		report_failure(node, meta, ZZB_NWK_CODE_INDIRECT_EXPIRY);
		return;
	}

	/* The next frame tries the link again unless it has failed (R22 3.6.3.7) */
	if (status != ZZB_MAC_STATUS_NO_ACK || (nb != NULL && zzb_nwk_link_up(nb))) {
		return;
	}

	if (meta->flags & ZZB_FRAME_SRC_RTE) {
		report_failure(node, meta, ZZB_NWK_CODE_SRC_ROUTE_FAILURE);
		return;
	}

	route = zzb_nwk_route_find(node, meta->nwk_dst);
	many_to_one = route != NULL && route->many_to_one;
	remove_route(node, meta->nwk_dst);
	if (!many_to_one) {
		report_failure(node, meta, ZZB_NWK_CODE_LINK_FAILURE);
		return;
	}

	/* All neighbors have a route to the concentrator (R22 3.6.3.7.1) */
	if (meta->handle <= ZZB_NWK_RELAY_HANDLE) {
		send_status(node, ZZB_NWK_CODE_MANY_TO_ONE_FAILURE, meta->nwk_dst, meta->nwk_src,
			    random_router(node, meta->dst.short_addr));
	}
}

/* An unsent frame ends: the upper layer or the source of a relayed frame learns of it */
static void fail_pending(struct zzb_node *node, struct zzb_nwk_pending *entry)
{
	struct net_buf *buf = entry->frame;
	const struct zzb_frame_meta *meta = zzb_frame_meta(buf);
	uint8_t handle = meta->handle;
	struct zzb_nwk_hdr hdr;

	entry->frame = NULL;
	zzb_nwk_hdr_parse(buf->data, buf->len, &hdr);
	if (handle < ZZB_NWK_CMD_HANDLE) {
		net_buf_unref(buf);
		zzb_nlde_data_conf(node, handle, ZZB_NWK_STATUS_ROUTE_ERROR);
		return;
	}

	send_status(node, ZZB_NWK_CODE_NO_ROUTE, hdr.src, hdr.dst, mac_src(meta));
	net_buf_unref(buf);
}

void zzb_nwk_route_found(struct zzb_node *node, uint16_t dst)
{
	ARRAY_FOR_EACH_PTR(node->nwk.pending, entry) {
		struct zzb_nwk_hdr hdr;

		if (entry->frame == NULL || entry->dst != dst) {
			continue;
		}

		net_buf_pull(entry->frame,
			     zzb_nwk_hdr_parse(entry->frame->data, entry->frame->len, &hdr));
		if (forward(node, entry->frame, &hdr) == 0) {
			entry->frame = NULL;
			continue;
		}

		/* The frame is lost as if the discovery had failed */
		zzb_nwk_hdr_write(&hdr, net_buf_push(entry->frame, zzb_nwk_hdr_len(&hdr)));
		fail_pending(node, entry);
	}
}

static void timer_handler(struct k_work *work)
{
	struct zzb_node *node = CONTAINER_OF(k_work_delayable_from_work(work), struct zzb_node,
					     nwk.route_timer);
	int64_t now = k_uptime_get();
	int64_t next = INT64_MAX;

	ARRAY_FOR_EACH_PTR(node->nwk.pending, entry) {
		if (entry->frame != NULL && entry->expires <= now) {
			fail_pending(node, entry);
		}

		if (entry->frame != NULL) {
			next = MIN(next, entry->expires);
		}
	}

	if (next != INT64_MAX) {
		zzb_timer_arm(&node->nwk.route_timer, K_MSEC(next - now));
	}
}

void zzb_nwk_route_init(struct zzb_node *node)
{
	k_work_init_delayable(&node->nwk.route_timer, timer_handler);
}

void zzb_nwk_route_stop(struct zzb_node *node)
{
	struct zzb_nwk *nwk = &node->nwk;

	k_work_cancel_delayable(&nwk->route_timer);
	ARRAY_FOR_EACH_PTR(nwk->routes, route) {
		route->in_use = false;
	}

	ARRAY_FOR_EACH_PTR(nwk->discoveries, discovery) {
		discovery->expires = 0;
	}

	ARRAY_FOR_EACH_PTR(nwk->pending, entry) {
		struct net_buf *buf = entry->frame;
		uint8_t handle;

		if (buf == NULL) {
			continue;
		}

		handle = zzb_frame_meta(buf)->handle;
		entry->frame = NULL;
		net_buf_unref(buf);
		if (handle < ZZB_NWK_CMD_HANDLE) {
			zzb_nlde_data_conf(node, handle, ZZB_NWK_STATUS_ROUTE_ERROR);
		}
	}
}

void zzb_nwk_route_status_rx(struct zzb_node *node, const struct zzb_nwk_cmd *cmd)
{
	uint8_t code = cmd->nwk_status.code;

	if (cmd->nwk_status.has_addr &&
	    (code == ZZB_NWK_CODE_TREE_LINK_FAILURE || code == ZZB_NWK_CODE_LINK_FAILURE)) {
		remove_route(node, cmd->nwk_status.addr);
	}
}

/* What a relay does with a command besides sending it; returns an error for a frame to drop */
static int relay_cmd(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr,
		     struct zzb_nwk_cmd *cmd)
{
	int len = zzb_nwk_cmd_parse(buf->data, buf->len, cmd);

	/* The loss of a command is not reported (R22 3.6.3.3) */
	zzb_frame_meta(buf)->handle = ZZB_NWK_CMD_HANDLE | ZZB_NWK_CMD_NWK_STATUS;
	/* The destination can know a command that is new to this node */
	if (len == -ENOTSUP) {
		return 0;
	}

	if (len < 0) {
		return len;
	}

	if (cmd->id == ZZB_NWK_CMD_ROUTE_RECORD) {
		return zzb_nwk_record_append(node, buf, cmd->route_record.count);
	}

	if (cmd->id == ZZB_NWK_CMD_NWK_STATUS && zzb_nwk_is_ed_child(node, hdr->dst)) {
		zzb_nwk_route_status_rx(node, cmd);
	}

	return 0;
}

static int relay(struct zzb_node *node, struct net_buf *buf, struct zzb_nwk_hdr *hdr)
{
	struct zzb_nwk_cmd cmd = {0};
	uint16_t hop;
	int err = 0;

	if (hdr->type == ZZB_NWK_FRAME_CMD) {
		err = relay_cmd(node, buf, hdr, &cmd);
	}

	if (err) {
		return err;
	}

	if (hdr->flags & ZZB_NWK_SRC_ROUTE) {
		return zzb_nwk_src_route_relay(node, buf, hdr);
	}

	err = zzb_nwk_unicast(node, buf, hdr);
	if (err != -EHOSTUNREACH || cmd.id != ZZB_NWK_CMD_NWK_STATUS ||
	    cmd.nwk_status.code != ZZB_NWK_CODE_MANY_TO_ONE_FAILURE) {
		return err;
	}

	hop = random_router(node, mac_src(zzb_frame_meta(buf)));
	return hop == NO_ADDR ? err : zzb_nwk_transmit(node, buf, hdr, hop, true);
}

void zzb_nwk_relay(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *received,
		   size_t hdr_len)
{
	struct zzb_frame_meta *meta = zzb_frame_meta(buf);
	struct zzb_nwk_hdr hdr = *received;
	int err;

	if (hdr.radius <= 1) {
		net_buf_unref(buf);
		return;
	}

	hdr.radius--;
	/* R22 3.3.1.1.9: only the end device itself sets the bit */
	hdr.flags &= ~ZZB_NWK_ED_INITIATOR;
	net_buf_pull(buf, hdr_len);
	meta->handle = ZZB_NWK_RELAY_HANDLE;
	meta->nwk_src = hdr.src;
	meta->nwk_dst = hdr.dst;
	err = relay(node, buf, &hdr);
	if (err == 0) {
		return;
	}

	if (err == -EHOSTUNREACH) {
		report_failure(node, meta, ZZB_NWK_CODE_LINK_FAILURE);
	}

	net_buf_unref(buf);
}
