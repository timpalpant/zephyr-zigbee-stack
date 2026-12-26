/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/kernel.h>

#include "common/node.h"
#include "common/timer.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

/* Longer than macTransactionPersistenceTime, 7.68 s */
#define LEAVE_WAIT_MS 10000

static struct zzb_nwk_neighbor *find_expired(struct zzb_nwk *nwk)
{
	ARRAY_FOR_EACH_PTR(nwk->neighbors, nb) {
		if (nb->in_use && zzb_nwk_is_child(nb) && nb->expires <= k_uptime_get()) {
			return nb;
		}
	}

	return NULL;
}

/* The timer can end early, since a sign of life does not move it */
static void rearm(struct zzb_node *node)
{
	int64_t next = INT64_MAX;

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (nb->in_use && zzb_nwk_is_child(nb)) {
			next = MIN(next, nb->expires);
		}
	}

	if (next != INT64_MAX) {
		zzb_timer_arm(&node->nwk.aging, K_MSEC(MAX(next - k_uptime_get(), 0)));
	}
}

static void aging_handler(struct k_work *work)
{
	struct zzb_node *node =
		CONTAINER_OF(k_work_delayable_from_work(work), struct zzb_node, nwk.aging);
	struct zzb_nwk_neighbor *nb;

	while ((nb = find_expired(&node->nwk)) != NULL) {
		uint16_t short_addr = nb->short_addr;
		uint64_t ext_addr = nb->ext_addr;
		bool leaving = nb->leaving;

		zzb_nwk_child_remove(node, nb);
		if (leaving) {
			zzb_nlme_child_leave_ind(node, short_addr, ext_addr, false);
		}
	}

	rearm(node);
}

void zzb_nwk_aging_init(struct zzb_node *node)
{
	k_work_init_delayable(&node->nwk.aging, aging_handler);
}

void zzb_nwk_child_wait(struct zzb_node *node, struct zzb_nwk_neighbor *child, uint32_t ms)
{
	child->expires = k_uptime_get() + ms;
	rearm(node);
}

void zzb_nwk_child_alive(struct zzb_node *node, struct zzb_nwk_neighbor *child)
{
	if (child->relationship != ZZB_NWK_REL_CHILD || child->leaving) {
		return;
	}

	child->alive = true;
	/* The end device timeout does not apply to a router */
	child->expires = child->device_type == ZZB_NWK_DEVICE_ROUTER
				 ? INT64_MAX
				 : k_uptime_get() + ZZB_NWK_ED_TIMEOUT_S(child->timeout) *
							    (int64_t)MSEC_PER_SEC;
	rearm(node);
}

void zzb_nwk_ed_timeout_req_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			       const struct zzb_nwk_cmd *cmd, uint16_t mac_src)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, mac_src);
	bool valid = cmd->ed_timeout_req.timeout <= ZZB_NWK_ED_TIMEOUT_MAX &&
		     cmd->ed_timeout_req.config == 0;
	struct zzb_nwk_hdr rsp_hdr = {
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE | ZZB_NWK_DST_IEEE,
		.dst = mac_src,
		.radius = 1,
		.dst_ext = hdr->src_ext,
	};
	const struct zzb_nwk_cmd rsp = {
		.id = ZZB_NWK_CMD_ED_TIMEOUT_RSP,
		.ed_timeout_rsp = {
			.status = valid ? ZZB_NWK_ED_TIMEOUT_SUCCESS
					: ZZB_NWK_ED_TIMEOUT_INCORRECT_VALUE,
			.parent_info = ZZB_NWK_PARENT_POLL_KEEPALIVE |
				       ZZB_NWK_PARENT_ED_TIMEOUT_KEEPALIVE,
		},
	};

	if (nb == NULL || nb->relationship != ZZB_NWK_REL_CHILD ||
	    nb->device_type != ZZB_NWK_DEVICE_END_DEVICE || !(hdr->flags & ZZB_NWK_SRC_IEEE) ||
	    hdr->src_ext != nb->ext_addr) {
		return;
	}

	if (valid) {
		if (nb->timeout != cmd->ed_timeout_req.timeout) {
			nb->timeout = cmd->ed_timeout_req.timeout;
			zzb_nwk_router_save(node);
		}

		zzb_nwk_child_alive(node, nb);
	}

	zzb_nwk_send_cmd(node, &rsp_hdr, &rsp, mac_src, true);
}

int zzb_nlme_remove_child_req(struct zzb_node *node, uint64_t ext_addr, bool rejoin)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_ext(node, ext_addr);
	int err;

	if (!node->nwk.started) {
		return -ENOTCONN;
	}

	if (nb == NULL || !zzb_nwk_is_child(nb)) {
		return -ENOENT;
	}

	/* It cannot decrypt the command (R22 3.6.1.10.2) */
	if (nb->relationship == ZZB_NWK_REL_UNAUTH_CHILD) {
		zzb_nwk_child_remove(node, nb);
		return 0;
	}

	err = zzb_nwk_send_leave_req(node, nb->short_addr, rejoin);
	if (err) {
		return err;
	}

	nb->leaving = true;
	zzb_nwk_child_wait(node, nb, LEAVE_WAIT_MS);
	return 0;
}
