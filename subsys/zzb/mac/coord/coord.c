/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/net_buf.h>
#include <zephyr/random/random.h>

#include "common/buf.h"
#include "common/node.h"
#include "mac/coord/coord.h"
#include "mac/frame.h"
#include "mac/mac.h"

void zzb_mac_coord_init(struct zzb_node *node)
{
	node->mac.parent.bsn = sys_rand8_get();
	zzb_mac_indirect_init(node);
	ARRAY_FOR_EACH(node->mac.parent.children, i) {
		node->mac.parent.children[i] = 0xffff;
	}
}

int zzb_mlme_start_req(struct zzb_node *node)
{
	if (node->sleepy) {
		return -ENOTSUP;
	}

	if (node->mac.short_addr >= 0xfffe) {
		return -EINVAL;
	}

	node->mac.parent.started = true;
	zzb_mac_fpb_start(node);
	return 0;
}

void zzb_mac_stop_parent(struct zzb_node *node)
{
	node->mac.parent.started = false;
	node->mac.parent.assoc_permit = false;
	zzb_mac_fpb_stop(node);
	zzb_mac_indirect_flush(node);
}

void zzb_mlme_set_assoc_permit(struct zzb_node *node, bool permit)
{
	node->mac.parent.assoc_permit = permit;
}

void zzb_mac_coord_rx(struct zzb_node *node, struct net_buf *buf)
{
	const struct zzb_frame_meta meta = *zzb_frame_meta(buf);
	struct zzb_mac_cmd cmd;
	int len = zzb_mac_cmd_parse(buf->data, buf->len, &cmd);

	net_buf_unref(buf);
	if (len < 0 || !node->mac.parent.started) {
		return;
	}

	switch (cmd.id) {
	case ZZB_MAC_CMD_BEACON_REQ:
		zzb_mac_beacon_send(node);
		break;
	case ZZB_MAC_CMD_ASSOC_REQ:
		/* 802.15.4 5.1.3.1 */
		if (node->mac.parent.assoc_permit && meta.src.mode == ZZB_MAC_ADDR_EXT) {
			zzb_mlme_assoc_ind(node, meta.src.ext_addr, cmd.capability);
		}

		break;
	case ZZB_MAC_CMD_DATA_REQ:
		if (meta.src.mode == ZZB_MAC_ADDR_SHORT) {
			zzb_mlme_poll_ind(node, meta.src.short_addr,
					  zzb_mac_indirect_find(node, &meta.src) != NULL);
		}

		zzb_mac_indirect_send(node, &meta.src, meta.flags & ZZB_FRAME_ACK_FPB);
		break;
	default:
		break;
	}
}

void zzb_mac_coord_tx_done(struct zzb_node *node, struct net_buf *buf, enum zzb_mac_status status)
{
	if (zzb_frame_meta(buf)->flags & ZZB_FRAME_INDIRECT) {
		zzb_mac_indirect_done(node, buf, status);
		return;
	}

	if (buf == node->mac.parent.beacon) {
		node->mac.parent.beacon = NULL;
	}

	net_buf_unref(buf);
}
