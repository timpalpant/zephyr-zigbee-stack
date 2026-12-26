/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/kernel.h>

#include "common/node.h"
#include "common/queue.h"
#include "mac/mac.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

/* Tx Offset of a network without periodic beacons (R22 3.6.7) */
#define TX_OFFSET_NONE 0xffffff

/* PermitDuration without a time limit */
#define PERMIT_ALWAYS 0xff

static void permit_handler(struct k_work *work)
{
	struct zzb_node *node =
		CONTAINER_OF(k_work_delayable_from_work(work), struct zzb_node, nwk.permit_timer);

	zzb_mlme_set_assoc_permit(node, false);
}

void zzb_nwk_router_init(struct zzb_node *node)
{
	k_work_init_delayable(&node->nwk.permit_timer, permit_handler);
	zzb_nwk_aging_init(node);
	zzb_nwk_link_init(node);
	zzb_nwk_bcast_init(node);
	zzb_nwk_route_init(node);
}

void zzb_nwk_beacon_update(struct zzb_node *node)
{
	const struct zzb_nib *nib = &node->nwk.nib;
	bool capacity = zzb_nwk_child_capacity(node);
	const struct zzb_nwk_beacon beacon = {
		.stack_profile = ZZB_NWK_STACK_PROFILE_PRO,
		.protocol_version = ZZB_NWK_PROTOCOL_VERSION,
		.router_capacity = capacity,
		.ed_capacity = capacity,
		.depth = nib->depth,
		.ext_pan_id = nib->ext_pan_id,
		.tx_offset = TX_OFFSET_NONE,
		.update_id = nib->update_id,
	};
	uint8_t payload[ZZB_NWK_BEACON_LEN];

	zzb_mlme_set_beacon_payload(node, payload, zzb_nwk_beacon_write(&beacon, payload));
}

int zzb_nlme_start_router_req(struct zzb_node *node)
{
	struct zzb_nwk *nwk = &node->nwk;
	int err;

	if (!node->router) {
		return -ENOTSUP;
	}

	if (nwk->op != ZZB_NWK_OP_NONE) {
		return -EBUSY;
	}

	if (nwk->nib.ext_pan_id == 0 || nwk->key_pending) {
		return -ENOTCONN;
	}

	err = zzb_mlme_start_req(node);
	if (err) {
		return err;
	}

	nwk->started = true;
	nwk->started_at = k_uptime_get();
	zzb_nwk_router_save(node);
	zzb_nwk_beacon_update(node);
	zzb_nwk_link_start(node);
	return 0;
}

int zzb_nlme_permit_joining_req(struct zzb_node *node, uint8_t duration)
{
	if (!node->nwk.started) {
		return -ENOTCONN;
	}

	k_work_cancel_delayable(&node->nwk.permit_timer);
	zzb_mlme_set_assoc_permit(node, duration != 0);
	if (duration != 0 && duration != PERMIT_ALWAYS) {
		k_work_reschedule_for_queue(&zzb_workq, &node->nwk.permit_timer,
					    K_SECONDS(duration));
	}

	return 0;
}

void zzb_nwk_router_stop(struct zzb_node *node)
{
	node->nwk.started = false;
	k_work_cancel_delayable(&node->nwk.permit_timer);
	k_work_cancel_delayable(&node->nwk.aging);
	k_work_cancel_delayable(&node->nwk.link_timer);
	zzb_nwk_bcast_stop(node);
	zzb_nwk_route_stop(node);
	zzb_mac_stop_parent(node);
}
