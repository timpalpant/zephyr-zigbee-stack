/* SPDX-License-Identifier: Apache-2.0 */

#include <stdbool.h>

#include "common/node.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

void zzb_nwk_parent_link_failure(struct zzb_node *node)
{
	const struct zzb_nwk_neighbor *parent = zzb_nwk_neighbor_parent(node);

	node->nwk.parent_failures = 0;
	zzb_nlme_nwk_status_ind(node, ZZB_NWK_CODE_PARENT_LINK_FAILURE,
				parent ? parent->short_addr : 0xffff);
}

/*
 * On an end device every frame and poll goes to the parent. A router does not depend on its
 * parent, and its frames also go to children.
 */
void zzb_nwk_parent_tx_status(struct zzb_node *node, enum zzb_mac_status status)
{
	struct zzb_nwk *nwk = &node->nwk;

	if (node->router || nwk->op != ZZB_NWK_OP_NONE || zzb_nwk_neighbor_parent(node) == NULL) {
		return;
	}

	if (status == ZZB_MAC_STATUS_SUCCESS || status == ZZB_MAC_STATUS_NO_DATA) {
		nwk->parent_failures = 0;
		return;
	}

	/* A channel access failure means a busy channel */
	if (status == ZZB_MAC_STATUS_NO_ACK &&
	    ++nwk->parent_failures >= CONFIG_ZZB_NWK_PARENT_FAILURES) {
		zzb_nwk_parent_link_failure(node);
	}
}

/* R22 3.6.1.9.3, without jitter: the parent applies it when it relays the broadcast */
static void send_conflict(struct zzb_node *node, uint16_t addr)
{
	const struct zzb_nwk_neighbor *parent = zzb_nwk_neighbor_parent(node);
	struct zzb_nwk_hdr hdr = {
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = 0xfffd,
		.radius = ZZB_NWK_DEFAULT_RADIUS,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_NWK_STATUS,
		.nwk_status = {.code = ZZB_NWK_CODE_ADDR_CONFLICT, .has_addr = true, .addr = addr},
	};

	if (parent != NULL) {
		zzb_nwk_send_cmd(node, &hdr, &cmd, parent->short_addr, false);
	}
}

static bool has_routes(const struct zzb_node *node)
{
	return IS_ENABLED(CONFIG_ZZB_ROUTER_CAPABLE) && node->nwk.started;
}

/* Another device has the address of the node */
static void own_conflict(struct zzb_node *node)
{
	uint16_t addr = node->nwk.nib.short_addr;

	if (has_routes(node)) {
		zzb_nwk_conflict_detected(node, addr);
		return;
	}

	/* BDB rejoins to obtain a new address */
	send_conflict(node, addr);
	zzb_nlme_nwk_status_ind(node, ZZB_NWK_CODE_ADDR_CONFLICT, addr);
}

/* A neighbor has another address: an end device then has another parent */
static void update_neighbor(struct zzb_node *node, struct zzb_nwk_neighbor *nb, uint16_t short_addr)
{
	if (has_routes(node) && zzb_nwk_is_ed_child(node, nb->short_addr)) {
		zzb_nwk_child_remove(node, nb);
		return;
	}

	nb->short_addr = short_addr;
	zzb_nwk_save(node);
	if (has_routes(node)) {
		zzb_nwk_router_save(node);
	}
}

void zzb_nwk_verify_addr(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_ext(node, ext_addr);

	if (node->nwk.nib.ext_pan_id == 0 || node->nwk.op != ZZB_NWK_OP_NONE || ext_addr == 0 ||
	    ext_addr == node->eui64) {
		return;
	}

	if (has_routes(node) && !zzb_nwk_check_addr(node, short_addr, ext_addr)) {
		return;
	}

	if (short_addr == node->nwk.nib.short_addr) {
		own_conflict(node);
		return;
	}

	if (nb != NULL && nb->relationship != ZZB_NWK_REL_NONE && nb->short_addr != short_addr) {
		update_neighbor(node, nb, short_addr);
	}
}

bool zzb_nwk_addr_conflict(struct zzb_node *node, const struct zzb_nwk_hdr *hdr)
{
	const struct zzb_nwk *nwk = &node->nwk;

	if (nwk->nib.ext_pan_id == 0 || nwk->op != ZZB_NWK_OP_NONE ||
	    hdr->dst != nwk->nib.short_addr ||
	    !(hdr->flags & ZZB_NWK_DST_IEEE) || hdr->dst_ext == node->eui64) {
		return false;
	}

	own_conflict(node);
	return true;
}

void zzb_nwk_unknown_cmd(struct zzb_node *node, const struct zzb_nwk_hdr *hdr, uint8_t id,
			 uint16_t mac_src)
{
	const struct zzb_nwk_neighbor *parent = zzb_nwk_neighbor_parent(node);
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_NWK_STATUS,
		.nwk_status = {.code = ZZB_NWK_CODE_UNKNOWN_CMD, .cmd_id = id},
	};
	struct zzb_nwk_hdr rsp = {
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = hdr->src,
		.radius = ZZB_NWK_DEFAULT_RADIUS,
	};

	if (hdr->dst != node->nwk.nib.short_addr || !(hdr->flags & ZZB_NWK_SECURITY)) {
		return;
	}

	if (has_routes(node)) {
		zzb_nwk_send_status(node, &cmd, hdr->src, mac_src);
		return;
	}

	if (parent != NULL) {
		zzb_nwk_send_cmd(node, &rsp, &cmd, parent->short_addr, true);
	}
}

void zzb_nwk_status_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
		       const struct zzb_nwk_cmd *cmd)
{
	uint16_t addr = cmd->nwk_status.has_addr ? cmd->nwk_status.addr : hdr->src;
	uint8_t code = cmd->nwk_status.code;

	/* R22 Table 3-51: both concern the local device */
	if (code == ZZB_NWK_CODE_PARENT_LINK_FAILURE || code == ZZB_NWK_CODE_ADDR_UPDATE) {
		return;
	}

	zzb_nlme_nwk_status_ind(node, code, addr);
}
