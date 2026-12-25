/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>

#include "common/buf.h"
#include "common/node.h"
#include "mac/coord/coord.h"
#include "mac/frame.h"
#include "mac/mac.h"

int zzb_mlme_assoc_rsp(struct zzb_node *node, uint64_t ext_addr, uint16_t short_addr,
		       enum zzb_mac_status status)
{
	/* R22 Table D-3 */
	struct zzb_mac_hdr hdr = {
		.type = ZZB_MAC_FRAME_CMD,
		.flags = ZZB_FRAME_ACK_REQ,
		.dst = {.mode = ZZB_MAC_ADDR_EXT, .pan_id = node->mac.pan_id, .ext_addr = ext_addr},
		.src = {.mode = ZZB_MAC_ADDR_EXT,
			.pan_id = node->mac.pan_id,
			.ext_addr = node->eui64},
	};
	const struct zzb_mac_cmd cmd = {
		.id = ZZB_MAC_CMD_ASSOC_RSP,
		.assoc_rsp = {.short_addr = short_addr, .status = status},
	};
	struct net_buf *old = zzb_mac_indirect_find(node, &hdr.dst);
	struct zzb_frame_meta *meta;
	struct net_buf *buf;

	/* Only association responses have an extended destination */
	if (old != NULL) {
		zzb_mac_indirect_drop(node, old);
	}

	if (zzb_mac_indirect_full(node)) {
		return -ENOBUFS;
	}

	buf = zzb_buf_alloc(K_NO_WAIT);
	if (buf == NULL) {
		return -ENOBUFS;
	}

	hdr.seq = node->mac.dsn++;
	meta = zzb_frame_meta(buf);
	meta->dst = hdr.dst;
	meta->flags = ZZB_FRAME_ACK_REQ | ZZB_FRAME_INDIRECT | ZZB_FRAME_NO_CONF;
	net_buf_add(buf, zzb_mac_hdr_write(&hdr, buf->data));
	net_buf_add(buf, zzb_mac_cmd_write(&cmd, net_buf_tail(buf)));
	zzb_mac_indirect_put(node, buf);
	return 0;
}
