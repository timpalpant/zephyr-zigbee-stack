/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/random/random.h>

#include "common/buf.h"
#include "common/node.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

#define ALL_ROUTERS 0xfffc

/* nwkcRouteDiscoveryTime */
#define DISCOVERY_MS 10000

/* A frame that has no route after so long starts another discovery */
#define DISCOVERY_AGAIN_MS 3000

/* nwkcInitialRREQRetries, nwkcRREQRetries and nwkcRREQRetryInterval */
#define INITIAL_RETRIES   3
#define RELAY_RETRIES     2
#define RETRY_INTERVAL_MS 254

/* nwkcMinRREQJitter and nwkcMaxRREQJitter, each times 2 (R22 3.6.3.5.2) */
#define JITTER_MIN_MS 4
#define JITTER_MAX_MS 256

/* Many-to-one sub-field of a concentrator without a route cache (R22 Table 3-50) */
#define MANY_TO_ONE_NO_CACHE 2

/* No path yet */
#define COST_NONE UINT8_MAX

static struct zzb_nwk_discovery *find(struct zzb_node *node, uint16_t orig, uint8_t id)
{
	ARRAY_FOR_EACH_PTR(node->nwk.discoveries, entry) {
		if (entry->expires > k_uptime_get() && entry->orig == orig && entry->id == id) {
			return entry;
		}
	}

	return NULL;
}

/* Takes the entry that expires first; the requests of a discovery are over long before that */
static struct zzb_nwk_discovery *add(struct zzb_node *node, uint16_t orig, uint8_t id, uint16_t dst)
{
	struct zzb_nwk_discovery *oldest = &node->nwk.discoveries[0];

	ARRAY_FOR_EACH_PTR(node->nwk.discoveries, entry) {
		if (entry->expires < oldest->expires) {
			oldest = entry;
		}
	}

	*oldest = (struct zzb_nwk_discovery){
		.orig = orig,
		.id = id,
		.dst = dst,
		.forward_cost = COST_NONE,
		.residual_cost = COST_NONE,
		.expires = k_uptime_get() + DISCOVERY_MS,
	};
	return oldest;
}

static bool is_running(struct zzb_node *node, uint16_t dst)
{
	int64_t recent = k_uptime_get() + DISCOVERY_MS - DISCOVERY_AGAIN_MS;

	ARRAY_FOR_EACH_PTR(node->nwk.discoveries, entry) {
		if (entry->orig == node->nwk.nib.short_addr && entry->dst == dst &&
		    entry->residual_cost == COST_NONE && entry->expires > recent) {
			return true;
		}
	}

	return false;
}

static void broadcast(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
		      const struct zzb_nwk_cmd *cmd, uint32_t delay_ms, uint8_t retries)
{
	uint8_t payload[ZZB_BUF_SIZE];
	struct net_buf *frame = zzb_nwk_store(hdr, payload, zzb_nwk_cmd_write(cmd, payload));
	struct zzb_nwk_rebroadcast *entry;

	if (frame == NULL) {
		return;
	}

	/* A request with a higher cost that still waits is out of date */
	zzb_nwk_rebroadcast_cancel(node, hdr->src, hdr->seq);
	entry = zzb_nwk_rebroadcast_add(node, frame, delay_ms);
	if (entry != NULL) {
		entry->src = hdr->src;
		entry->seq = hdr->seq;
		entry->left = 1 + retries;
		entry->interval_ms = RETRY_INTERVAL_MS;
	}
}

void zzb_nwk_discover(struct zzb_node *node, uint16_t dst)
{
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = ALL_ROUTERS,
		.radius = ZZB_NWK_DEFAULT_RADIUS,
	};
	struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_REQ,
		.route_req = {.dst = dst, .dst_ext = zzb_nwk_ext_addr(node, dst)},
	};

	if (is_running(node, dst)) {
		return;
	}

	if (cmd.route_req.dst_ext != 0) {
		cmd.route_req.options = ZZB_NWK_ROUTE_REQ_DST_IEEE;
	}

	cmd.route_req.id = ++node->nwk.rreq_id;
	zzb_nwk_complete_hdr(node, &hdr);
	node->nwk.nib.seq++;
	add(node, hdr.src, cmd.route_req.id, dst)->forward_cost = 0;
	broadcast(node, &hdr, &cmd, 0, INITIAL_RETRIES);
}

/* The cost of the path that arrives over the neighbor addr, or COST_NONE without a link */
static uint8_t path_cost(struct zzb_node *node, uint16_t addr, uint8_t cost)
{
	const struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, addr);
	uint8_t link = nb != NULL ? zzb_nwk_link_cost(nb) : 0;

	return link == 0 ? COST_NONE : MIN(cost + link, COST_NONE);
}

/* Sends a reply with the cost of the path from the node to resp to the previous hop of discovery */
static void send_reply(struct zzb_node *node, const struct zzb_nwk_discovery *discovery,
		       uint8_t cost)
{
	struct zzb_nwk_hdr hdr = {
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE | ZZB_NWK_DST_IEEE,
		.dst = discovery->sender,
		.radius = 1,
		.dst_ext = zzb_nwk_ext_addr(node, discovery->sender),
	};
	struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_REPLY,
		.route_reply = {
			.id = discovery->id,
			.orig = discovery->orig,
			.resp = discovery->dst,
			.path_cost = path_cost(node, discovery->sender, cost),
			.orig_ext = zzb_nwk_ext_addr(node, discovery->orig),
			.resp_ext = zzb_nwk_ext_addr(node, discovery->dst),
		},
	};

	if (cmd.route_reply.orig_ext != 0) {
		cmd.route_reply.options |= ZZB_NWK_ROUTE_REPLY_ORIG_IEEE;
	}

	if (cmd.route_reply.resp_ext != 0) {
		cmd.route_reply.options |= ZZB_NWK_ROUTE_REPLY_RESP_IEEE;
	}

	zzb_nwk_send_cmd(node, &hdr, &cmd, discovery->sender, true);
}

void zzb_nwk_rreq_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
		     const struct zzb_nwk_cmd *cmd, uint16_t mac_src)
{
	uint8_t cost = path_cost(node, mac_src, cmd->route_req.path_cost);
	uint8_t many_to_one = FIELD_GET(ZZB_NWK_ROUTE_REQ_MANY_TO_ONE, cmd->route_req.options);
	uint16_t dst = cmd->route_req.dst;
	struct zzb_nwk_discovery *discovery;
	struct zzb_nwk_cmd relayed_cmd = *cmd;
	struct zzb_nwk_hdr relayed = *hdr;

	if (cost == COST_NONE || zzb_nwk_is_broadcast(dst) != (many_to_one != 0) ||
	    (cmd->route_req.options & ZZB_NWK_ROUTE_REQ_MULTICAST)) {
		return;
	}

	discovery = find(node, hdr->src, cmd->route_req.id);
	if (discovery == NULL) {
		discovery = add(node, hdr->src, cmd->route_req.id, dst);
	}

	if (cost >= discovery->forward_cost) {
		return;
	}

	discovery->forward_cost = cost;
	discovery->sender = mac_src;
	if (many_to_one != 0) {
		zzb_nwk_mtorr_route(node, hdr->src, mac_src, many_to_one == MANY_TO_ONE_NO_CACHE);
	}

	if (dst == node->nwk.nib.short_addr || zzb_nwk_is_ed_child(node, dst)) {
		zzb_nwk_route_set(node, hdr->src, mac_src);
		send_reply(node, discovery, 0);
		return;
	}

	if (hdr->radius <= 1) {
		return;
	}

	relayed.radius--;
	relayed_cmd.route_req.path_cost = cost;
	broadcast(node, &relayed, &relayed_cmd,
		  JITTER_MIN_MS + sys_rand32_get() % (JITTER_MAX_MS - JITTER_MIN_MS + 1),
		  RELAY_RETRIES);
}

void zzb_nwk_rrep_rx(struct zzb_node *node, const struct zzb_nwk_cmd *cmd, uint16_t mac_src)
{
	uint16_t resp = cmd->route_reply.resp;
	uint8_t cost = cmd->route_reply.path_cost;
	struct zzb_nwk_discovery *discovery =
		find(node, cmd->route_reply.orig, cmd->route_reply.id);

	if (discovery == NULL || discovery->dst != resp || cost >= discovery->residual_cost ||
	    (cmd->route_reply.options & ZZB_NWK_ROUTE_REPLY_MULTICAST)) {
		return;
	}

	discovery->residual_cost = cost;
	zzb_nwk_route_set(node, resp, mac_src);
	if (discovery->orig == node->nwk.nib.short_addr) {
		zzb_nwk_route_found(node, resp);
		return;
	}

	zzb_nwk_route_set(node, discovery->orig, discovery->sender);
	send_reply(node, discovery, cost);
}
