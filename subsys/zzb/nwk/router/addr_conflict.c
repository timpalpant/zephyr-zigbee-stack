/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/net_buf.h>

#include "common/node.h"
#include "mac/mac.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

/* Command identifier, status code and address */
#define REPORT_LEN 4

/* The report of a conflict on addr that the node still broadcasts, or NULL */
static struct zzb_nwk_rebroadcast *find_report(struct zzb_node *node, uint16_t addr)
{
	ARRAY_FOR_EACH_PTR(node->nwk.rebroadcasts, entry) {
		struct zzb_nwk_hdr hdr;
		struct zzb_nwk_cmd cmd;
		int len;

		if (entry->frame == NULL || entry->src != node->nwk.nib.short_addr) {
			continue;
		}

		len = zzb_nwk_hdr_parse(entry->frame->data, entry->frame->len, &hdr);
		if (hdr.type == ZZB_NWK_FRAME_CMD &&
		    zzb_nwk_cmd_parse(entry->frame->data + len, entry->frame->len - len, &cmd) >= 0 &&
		    cmd.id == ZZB_NWK_CMD_NWK_STATUS &&
		    cmd.nwk_status.code == ZZB_NWK_CODE_ADDR_CONFLICT &&
		    cmd.nwk_status.addr == addr) {
			return entry;
		}
	}

	return NULL;
}

static void report(struct zzb_node *node, uint16_t addr)
{
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = 0xfffd,
		.radius = ZZB_NWK_DEFAULT_RADIUS,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_NWK_STATUS,
		.nwk_status = {.code = ZZB_NWK_CODE_ADDR_CONFLICT, .has_addr = true, .addr = addr},
	};
	uint8_t payload[REPORT_LEN];

	if (find_report(node, addr) != NULL) {
		return;
	}

	zzb_nwk_complete_hdr(node, &hdr);
	if (zzb_nwk_bcast_send_later(node, &hdr, payload, zzb_nwk_cmd_write(&cmd, payload)) == 0) {
		node->nwk.nib.seq++;
	}
}

static void change_own_addr(struct zzb_node *node)
{
	uint16_t addr = zzb_nwk_alloc_addr(node);

	zzb_nlme_set_short_addr(node, addr);
	zzb_nwk_save(node);
	zzb_nlme_nwk_status_ind(node, ZZB_NWK_CODE_ADDR_UPDATE, addr);
}

/* A child that does not get the response learns from the next leave command that it must rejoin */
static void change_child_addr(struct zzb_node *node, struct zzb_nwk_neighbor *child)
{
	uint16_t old = child->short_addr;

	zzb_mac_remove_child(node, old);
	child->short_addr = zzb_nwk_alloc_addr(node);
	if (!child->rx_on_when_idle) {
		zzb_mac_add_child(node, child->short_addr);
	}

	zzb_nwk_router_save(node);
	zzb_nwk_send_new_addr(node, child, old);
}

/* R22 3.6.1.9.3 */
static void resolve(struct zzb_node *node, uint16_t addr)
{
	if (addr == node->nwk.nib.short_addr) {
		change_own_addr(node);
		return;
	}

	if (zzb_nwk_is_ed_child(node, addr)) {
		change_child_addr(node, zzb_nwk_neighbor_find_short(node, addr));
	}
}

void zzb_nwk_conflict_detected(struct zzb_node *node, uint16_t addr)
{
	resolve(node, addr);
	report(node, addr);
}

void zzb_nwk_conflict_rx(struct zzb_node *node, uint16_t addr)
{
	struct zzb_nwk_rebroadcast *own = find_report(node, addr);

	if (own != NULL) {
		zzb_nwk_rebroadcast_cancel(node, own->src, own->seq);
	}

	resolve(node, addr);
}

bool zzb_nwk_check_addr(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr)
{
	const struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, short_addr);
	bool own = short_addr == node->nwk.nib.short_addr;

	if (own ? ext_addr == node->eui64
		: nb == NULL || nb->ext_addr == 0 || nb->ext_addr == ext_addr) {
		return true;
	}

	zzb_nwk_conflict_detected(node, short_addr);
	return false;
}
