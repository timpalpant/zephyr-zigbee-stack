/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>

#include "common/buf.h"
#include "common/node.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

bool zzb_nwk_router_cmd(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr,
			const struct zzb_nwk_cmd *cmd)
{
	const struct zzb_frame_meta *meta = zzb_frame_meta(buf);

	switch (cmd->id) {
	case ZZB_NWK_CMD_LINK_STATUS:
		zzb_nwk_link_status_rx(node, hdr, cmd, meta);
		return true;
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

	if (err || hdr->src == node->nwk.nib.short_addr) {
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

	/* Neighbors do not relay the link status */
	if (zzb_nwk_is_cmd(buf, hdr, hdr_len, ZZB_NWK_CMD_LINK_STATUS)) {
		return true;
	}

	if (zzb_nwk_is_group(hdr)) {
		return rx_broadcast(node, buf, hdr, hdr_len, mac_src);
	}

	remove_moved_child(node, hdr, mac_src);
	return true;
}
