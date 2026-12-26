/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>

#include "common/buf.h"
#include "common/node.h"
#include "mac/coord/coord.h"
#include "mac/frame.h"
#include "mac/mac.h"

/* Beacon order 15, superframe order 15 and final CAP slot 15: no periodic beacons */
#define SF_NO_BEACONS 0x0fff

void zzb_mlme_set_beacon_payload(struct zzb_node *node, const uint8_t *payload, size_t len)
{
	struct zzb_mac_parent *parent = &node->mac.parent;

	__ASSERT_NO_MSG(len <= sizeof(parent->beacon_payload));
	memcpy(parent->beacon_payload, payload, len);
	parent->beacon_payload_len = len;
}

void zzb_mac_beacon_send(struct zzb_node *node)
{
	struct zzb_mac_parent *parent = &node->mac.parent;
	const struct zzb_mac_hdr hdr = {
		.type = ZZB_MAC_FRAME_BEACON,
		.seq = parent->bsn,
		.src = zzb_mac_src_addr(node),
	};
	uint16_t superframe =
		SF_NO_BEACONS | (parent->assoc_permit ? ZZB_MAC_SF_ASSOC_PERMIT : 0);
	struct net_buf *buf;

	/* The queued beacon answers this request too */
	if (parent->beacon != NULL) {
		return;
	}

	buf = zzb_buf_alloc(K_NO_WAIT);
	if (buf == NULL) {
		return;
	}

	parent->bsn++;
	parent->beacon = buf;
	zzb_frame_meta(buf)->flags = ZZB_FRAME_NO_CONF;
	net_buf_add(buf, zzb_mac_hdr_write(&hdr, buf->data));
	net_buf_add(buf, zzb_mac_beacon_write(superframe, net_buf_tail(buf)));
	net_buf_add_mem(buf, parent->beacon_payload, parent->beacon_payload_len);
	zzb_mac_enqueue(node, buf);
}
