/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/kernel.h>

#include "common/buf.h"
#include "common/node.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

bool zzb_nwk_router_cmd(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr,
			const struct zzb_nwk_cmd *cmd)
{
	const struct zzb_frame_meta *meta = zzb_frame_meta(buf);
	uint16_t mac_src = meta->src.mode == ZZB_MAC_ADDR_SHORT ? meta->src.short_addr : 0xffff;

	switch (cmd->id) {
	case ZZB_NWK_CMD_LINK_STATUS:
		zzb_nwk_link_status_rx(node, hdr, cmd, meta);
		return true;
	case ZZB_NWK_CMD_ROUTE_REQ:
		zzb_nwk_rreq_rx(node, hdr, cmd, mac_src);
		return true;
	case ZZB_NWK_CMD_ROUTE_REPLY:
		zzb_nwk_rrep_rx(node, cmd, mac_src);
		return true;
	case ZZB_NWK_CMD_NWK_STATUS:
		if (node->nwk.started && cmd->nwk_status.code == ZZB_NWK_CODE_ADDR_CONFLICT) {
			zzb_nwk_conflict_rx(node, cmd->nwk_status.addr);
			return true;
		}

		zzb_nwk_route_status_rx(node, cmd);
		return false;
	default:
		return false;
	}
}

/* R22 3.6.2.3: another router is the parent of an end device whose frame it relays */
static void remove_moved_child(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			       uint16_t mac_src)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, hdr->src);

	if (nb != NULL && zzb_nwk_is_child(nb) && nb->device_type == ZZB_NWK_DEVICE_END_DEVICE &&
	    mac_src != hdr->src) {
		zzb_nwk_child_remove(node, nb);
	}
}

static bool rx_broadcast(struct zzb_node *node, const struct net_buf *buf,
			 const struct zzb_nwk_hdr *hdr, size_t hdr_len, uint16_t mac_src)
{
	int err = zzb_nwk_btt_add(node, hdr->src, hdr->seq);

	if (err == -EALREADY) {
		zzb_nwk_bcast_heard(node, hdr, mac_src);
		return false;
	}

	if (err) {
		return false;
	}

	if (hdr->src == node->nwk.nib.short_addr) {
		/* R22 3.6.1.9.2: an earlier broadcast of the node can still arrive after a restart */
		if (k_uptime_get() - node->nwk.started_at >= ZZB_NWK_BROADCAST_DELIVERY_MS) {
			zzb_nwk_conflict_detected(node, hdr->src);
		}

		return false;
	}

	remove_moved_child(node, hdr, mac_src);
	/* The node has no route to a multicast group, so it does not relay to one */
	if (hdr->radius > 1 && !(hdr->flags & ZZB_NWK_MULTICAST)) {
		zzb_nwk_bcast_relay(node, buf, hdr, hdr_len, mac_src);
	}

	return true;
}

bool zzb_nwk_router_rx(struct zzb_node *node, struct net_buf *buf,
		       const struct zzb_nwk_hdr *hdr, size_t hdr_len)
{
	const struct zzb_mac_addr *src = &zzb_frame_meta(buf)->src;
	uint16_t mac_src = src->mode == ZZB_MAC_ADDR_SHORT ? src->short_addr : 0xffff;

	/* The parent gives a device that rejoins an address without a conflict */
	if ((hdr->flags & ZZB_NWK_SRC_IEEE) &&
	    !zzb_nwk_is_cmd(buf, hdr, hdr_len, ZZB_NWK_CMD_REJOIN_REQ) &&
	    !zzb_nwk_check_addr(node, hdr->src, hdr->src_ext) && zzb_nwk_is_group(hdr)) {
		return false;
	}

	/* The link status has one hop, and the route request its own table */
	if (zzb_nwk_is_cmd(buf, hdr, hdr_len, ZZB_NWK_CMD_LINK_STATUS) ||
	    zzb_nwk_is_cmd(buf, hdr, hdr_len, ZZB_NWK_CMD_ROUTE_REQ)) {
		return hdr->src != node->nwk.nib.short_addr;
	}

	if (zzb_nwk_is_group(hdr)) {
		return rx_broadcast(node, buf, hdr, hdr_len, mac_src);
	}

	if (hdr->src == node->nwk.nib.short_addr) {
		return false;
	}

	remove_moved_child(node, hdr, mac_src);
	if (hdr->dst == node->nwk.nib.short_addr) {
		if (hdr->flags & ZZB_NWK_SRC_ROUTE) {
			zzb_nwk_src_route_seen(node, hdr->src);
		}

		return true;
	}

	zzb_nwk_relay(node, net_buf_ref(buf), hdr, hdr_len);
	return false;
}
