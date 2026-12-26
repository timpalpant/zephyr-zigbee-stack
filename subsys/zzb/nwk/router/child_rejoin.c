/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include "common/node.h"
#include "mac/mac.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

/* Network address in a rejoin response that refuses the device */
#define NO_ADDR 0xffff

static int send_response(struct zzb_node *node, const struct zzb_nwk_hdr *req, uint16_t short_addr,
			 enum zzb_mac_status status)
{
	/* The device has the address of its request until it takes the response */
	struct zzb_nwk_hdr hdr = {
		.flags = ZZB_NWK_SRC_IEEE | ZZB_NWK_DST_IEEE | (req->flags & ZZB_NWK_SECURITY),
		.dst = req->src,
		.radius = 1,
		.dst_ext = req->src_ext,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_REJOIN_RSP,
		.rejoin_rsp = {.short_addr = short_addr, .status = status},
	};

	return zzb_nwk_send_cmd(node, &hdr, &cmd, req->src, true);
}

void zzb_nwk_send_new_addr(struct zzb_node *node, const struct zzb_nwk_neighbor *child,
			   uint16_t old)
{
	const struct zzb_nwk_hdr hdr = {
		.flags = ZZB_NWK_SECURITY,
		.src = old,
		.src_ext = child->ext_addr,
	};

	send_response(node, &hdr, child->short_addr, ZZB_MAC_STATUS_SUCCESS);
}

/* The lowest frame counters to accept from ext_addr, 0 for a device that is new */
static void get_in_fc(struct zzb_node *node, uint64_t ext_addr, uint32_t in_fc[2])
{
	const struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_ext(node, ext_addr);

	if (nb == NULL) {
		nb = &node->nwk.stranger;
	}

	if (nb->in_use) {
		memcpy(in_fc, nb->in_fc, sizeof(nb->in_fc));
	}
}

/* R22 3.6.1.4.2, the procedure of the parent */
void zzb_nwk_rejoin_req_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			   const struct zzb_nwk_cmd *cmd, uint16_t mac_src)
{
	const struct zzb_nwk_neighbor *stranger = &node->nwk.stranger;
	bool secure = hdr->flags & ZZB_NWK_SECURITY;
	uint32_t in_fc[2] = {0};
	struct zzb_nwk_neighbor *nb;

	if (!node->nwk.started || !(hdr->flags & ZZB_NWK_SRC_IEEE) || mac_src != hdr->src ||
	    (stranger->in_use && stranger->ext_addr != hdr->src_ext)) {
		return;
	}

	if (zzb_nwk_child_refused(node, hdr->src_ext)) {
		send_response(node, hdr, NO_ADDR, ZZB_MAC_STATUS_PAN_ACCESS_DENIED);
		return;
	}

	get_in_fc(node, hdr->src_ext, in_fc);
	nb = zzb_nwk_child_add(node, hdr->src_ext, hdr->src, cmd->capability);
	if (nb == NULL) {
		send_response(node, hdr, NO_ADDR, ZZB_MAC_STATUS_PAN_AT_CAPACITY);
		return;
	}

	memcpy(nb->in_fc, in_fc, sizeof(nb->in_fc));
	if (secure) {
		nb->relationship = ZZB_NWK_REL_CHILD;
		zzb_nwk_child_alive(node, nb);
		zzb_nwk_router_save(node);
	}

	if (send_response(node, hdr, nb->short_addr, ZZB_MAC_STATUS_SUCCESS) != 0) {
		zzb_nwk_child_remove(node, nb);
		return;
	}

	zzb_nlme_join_ind(node, nb->short_addr, nb->ext_addr, nb->capability,
			  ZZB_NWK_JOIN_REJOIN, secure);
}

int zzb_nwk_send_leave_req(struct zzb_node *node, uint16_t short_addr, bool rejoin)
{
	struct zzb_nwk_hdr hdr = {
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = short_addr,
		.radius = 1,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_LEAVE,
		.leave_options = ZZB_NWK_LEAVE_REQUEST | (rejoin ? ZZB_NWK_LEAVE_REJOIN : 0),
	};

	return zzb_nwk_send_cmd(node, &hdr, &cmd, short_addr, true);
}

void zzb_nwk_send_rejoin(struct zzb_node *node, uint16_t short_addr)
{
	if (node->nwk.started && node->nwk.op == ZZB_NWK_OP_NONE) {
		zzb_nwk_send_leave_req(node, short_addr, true);
	}
}

void zzb_mlme_poll_ind(struct zzb_node *node, uint16_t short_addr, bool waiting)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, short_addr);

	if (nb != NULL) {
		zzb_nwk_child_alive(node, nb);
		return;
	}

	/* The frame that waits can be the response to a rejoin that changes the address */
	if (!waiting) {
		zzb_nwk_send_rejoin(node, short_addr);
	}
}
