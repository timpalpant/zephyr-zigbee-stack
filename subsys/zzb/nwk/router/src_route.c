/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/byteorder.h>

#include "common/buf.h"
#include "common/node.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"
#include "sec/ccm.h"

/* The command identifier and the relay count, before the relay list */
#define RECORD_HDR_LEN 2

void zzb_nwk_mtorr_route(struct zzb_node *node, uint16_t concentrator, uint16_t next_hop,
			 bool no_cache)
{
	const struct zzb_nwk_route *old = zzb_nwk_route_find(node, concentrator);
	bool changed = old == NULL || !old->many_to_one || old->next_hop != next_hop;
	bool required = changed || no_cache || old->record_required;
	struct zzb_nwk_route *route = zzb_nwk_route_set(node, concentrator, next_hop);

	route->many_to_one = true;
	route->no_cache = no_cache;
	route->record_required = required;
}

void zzb_nwk_src_route_seen(struct zzb_node *node, uint16_t concentrator)
{
	struct zzb_nwk_route *route = zzb_nwk_route_find(node, concentrator);

	if (route != NULL && !route->no_cache) {
		route->record_required = false;
	}
}

void zzb_nwk_record_route(struct zzb_node *node, const struct zzb_nwk_hdr *data, uint16_t next_hop)
{
	const struct zzb_nwk_route *route = zzb_nwk_route_find(node, data->dst);
	uint16_t own = node->nwk.nib.short_addr;
	bool for_child = data->src != own && zzb_nwk_is_ed_child(node, data->src);
	uint8_t relays[sizeof(uint16_t)];
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_RECORD,
		.route_record = {.count = for_child ? 1 : 0, .relays = relays},
	};
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = data->dst,
		.radius = ZZB_NWK_DEFAULT_RADIUS,
		.dst_ext = zzb_nwk_ext_addr(node, data->dst),
	};
	struct net_buf *buf;

	if (data->type != ZZB_NWK_FRAME_DATA || route == NULL || !route->many_to_one ||
	    (!for_child && (data->src != own || !route->record_required))) {
		return;
	}

	if (hdr.dst_ext != 0) {
		hdr.flags |= ZZB_NWK_DST_IEEE;
	}

	sys_put_le16(own, relays);
	buf = zzb_nwk_cmd_buf(&hdr, &cmd);
	if (buf == NULL) {
		return;
	}

	zzb_nwk_complete_hdr(node, &hdr);
	node->nwk.nib.seq++;
	hdr.src = data->src;
	hdr.src_ext = zzb_nwk_ext_addr(node, data->src);
	if (zzb_nwk_transmit(node, buf, &hdr, next_hop, true) != 0) {
		net_buf_unref(buf);
	}
}

int zzb_nwk_record_append(struct zzb_node *node, struct net_buf *buf, uint8_t count)
{
	if (count == UINT8_MAX || net_buf_tailroom(buf) < sizeof(uint16_t) + ZZB_SEC_MIC_LEN) {
		return -EMSGSIZE;
	}

	/* The command can have bytes behind the list, which are not for this version */
	net_buf_remove_mem(buf, buf->len - (RECORD_HDR_LEN + count * sizeof(uint16_t)));
	net_buf_add_le16(buf, node->nwk.nib.short_addr);
	buf->data[1] = count + 1;
	return 0;
}

int zzb_nwk_src_route_relay(struct zzb_node *node, struct net_buf *buf, struct zzb_nwk_hdr *hdr)
{
	uint16_t next_hop = hdr->dst;

	zzb_nwk_src_route_seen(node, hdr->src);
	if (hdr->relay_index != 0) {
		if (hdr->relay_index >= hdr->relay_count ||
		    hdr->relays[hdr->relay_index] != node->nwk.nib.short_addr) {
			return -EINVAL;
		}

		if (!zzb_nwk_is_ed_child(node, hdr->dst)) {
			next_hop = hdr->relays[--hdr->relay_index];
		}
	}

	return zzb_nwk_transmit(node, buf, hdr, next_hop, true);
}
