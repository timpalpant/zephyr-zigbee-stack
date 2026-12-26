/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/kernel.h>

#include "common/node.h"
#include "nwk/nwk.h"

int zzb_nwk_btt_add(struct zzb_node *node, uint16_t src, uint8_t seq)
{
	struct zzb_nwk_btr *oldest = &node->nwk.btt[0];
	int64_t now = k_uptime_get();

	ARRAY_FOR_EACH_PTR(node->nwk.btt, btr) {
		if (btr->expires > now && btr->src == src && btr->seq == seq) {
			return -EALREADY;
		}

		if (btr->expires < oldest->expires) {
			oldest = btr;
		}
	}

	/* An end device relays nothing, so an old copy cannot come back through it */
	if (oldest->expires > now && node->router) {
		return -ENOMEM;
	}

	*oldest = (struct zzb_nwk_btr){
		.src = src,
		.seq = seq,
		.expires = now + ZZB_NWK_BROADCAST_DELIVERY_MS,
	};
	return 0;
}

void zzb_nwk_btt_remove(struct zzb_node *node, uint16_t src, uint8_t seq)
{
	ARRAY_FOR_EACH_PTR(node->nwk.btt, btr) {
		if (btr->src == src && btr->seq == seq) {
			btr->expires = 0;
		}
	}
}
