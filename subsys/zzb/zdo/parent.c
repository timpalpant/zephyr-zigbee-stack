/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>

#include "aps/aps.h"
#include "bdb/bdb.h"
#include "common/node.h"
#include "common/queue.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"
#include "zdo/zdo.h"

/* apsParentAnnounceBaseTimer and apsParentAnnounceJitterMax */
#define ANNCE_BASE_MS   10000
#define ANNCE_JITTER_MS 10000

/* The ChildInfo structure is an IEEE address (R22 Table 2-56) */
#define CHILD_INFO_LEN 8

/* Children in an ASDU after the TSN, the status of a response and the number of children */
#define ANNCE_CHILDREN ((ZZB_APS_MAX_ASDU - 2) / CHILD_INFO_LEN)
#define RSP_CHILDREN   ((ZZB_APS_MAX_ASDU - 3) / CHILD_INFO_LEN)

/* R22 4.6.3.6.2 */
void zzb_apsme_remove_device_ind(struct zzb_node *node, uint64_t ext_addr)
{
	if (ext_addr == node->eui64) {
		zzb_bdb_leave(node, false);
		return;
	}

	zzb_nlme_remove_child_req(node, ext_addr, false);
}

/* R22 4.6.3.2.1: a router does not answer for a child without the network key */
static bool is_child(const struct zzb_nwk_neighbor *nb)
{
	return nb->in_use && nb->relationship == ZZB_NWK_REL_CHILD;
}

static bool is_end_device(const struct zzb_nwk_neighbor *nb)
{
	return is_child(nb) && nb->device_type == ZZB_NWK_DEVICE_END_DEVICE;
}

struct zzb_nwk_neighbor *zzb_zdo_child_short(struct zzb_node *node, uint16_t short_addr)
{
	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (is_child(nb) && nb->short_addr == short_addr) {
			return nb;
		}
	}

	return NULL;
}

struct zzb_nwk_neighbor *zzb_zdo_child_ext(struct zzb_node *node, uint64_t ext_addr)
{
	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (is_child(nb) && nb->ext_addr == ext_addr) {
			return nb;
		}
	}

	return NULL;
}

uint8_t zzb_zdo_put_children(struct zzb_node *node, uint8_t start, uint8_t *p, uint8_t max)
{
	uint8_t index = 0;
	uint8_t count = 0;

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (is_child(nb) && index++ >= start && count < max) {
			sys_put_le16(nb->short_addr, p + 2 * count++);
		}
	}

	return count;
}

static void start_timer(struct zzb_node *node)
{
	k_work_reschedule_for_queue(&zzb_workq, &node->zdo.parent_timer,
				    K_MSEC(ANNCE_BASE_MS + sys_rand32_get() % ANNCE_JITTER_MS));
}

/*
 * The children from entry parent_next that fit in a frame; the others follow after another wait,
 * except those heard until then
 */
static void timer_handler(struct k_work *work)
{
	struct zzb_node *node =
		CONTAINER_OF(k_work_delayable_from_work(work), struct zzb_node, zdo.parent_timer);
	uint8_t payload[1 + ANNCE_CHILDREN * CHILD_INFO_LEN] = {0};
	bool first = node->zdo.parent_next == 0;
	size_t i;

	for (i = node->zdo.parent_next;
	     i < ARRAY_SIZE(node->nwk.neighbors) && payload[0] < ANNCE_CHILDREN; i++) {
		const struct zzb_nwk_neighbor *nb = &node->nwk.neighbors[i];

		if (is_end_device(nb) && (first || !nb->alive)) {
			sys_put_le64(nb->ext_addr, payload + 1 + payload[0]++ * CHILD_INFO_LEN);
		}
	}

	if (payload[0] == 0) {
		return;
	}

	zzb_zdo_send(node, 0xfffc, ZZB_ZDP_PARENT_ANNCE, node->zdo.tsn++, payload,
		     1 + payload[0] * CHILD_INFO_LEN, ZZB_ZDO_HANDLE);
	if (i < ARRAY_SIZE(node->nwk.neighbors)) {
		node->zdo.parent_next = i;
		start_timer(node);
	}
}

void zzb_zdo_parent_init(struct zzb_node *node)
{
	k_work_init_delayable(&node->zdo.parent_timer, timer_handler);
}

void zzb_zdo_parent_annce_start(struct zzb_node *node)
{
	node->zdo.parent_next = 0;
	start_timer(node);
}

static void respond(struct zzb_node *node, const struct zzb_zdo_req *req, uint8_t *rsp)
{
	if (rsp[1] != 0) {
		zzb_zdo_respond(node, req, rsp, 2 + rsp[1] * CHILD_INFO_LEN);
		rsp[1] = 0;
	}
}

/* R22 2.4.3.1.12: the end devices of the frame that are children of the node */
void zzb_zdo_serve_parent_annce(struct zzb_node *node, const struct zzb_zdo_req *req)
{
	uint8_t rsp[2 + RSP_CHILDREN * CHILD_INFO_LEN] = {ZZB_ZDP_SUCCESS};

	if (req->len < 1 || req->len < 1 + req->payload[0] * CHILD_INFO_LEN) {
		return;
	}

	if (req->broadcast && k_work_delayable_is_pending(&node->zdo.parent_timer)) {
		start_timer(node);
	}

	for (int i = 0; i < req->payload[0]; i++) {
		uint64_t ext_addr = sys_get_le64(req->payload + 1 + i * CHILD_INFO_LEN);
		const struct zzb_nwk_neighbor *nb = zzb_zdo_child_ext(node, ext_addr);

		if (nb == NULL || !is_end_device(nb) || !nb->alive) {
			continue;
		}

		sys_put_le64(ext_addr, rsp + 2 + rsp[1]++ * CHILD_INFO_LEN);
		if (rsp[1] == RSP_CHILDREN) {
			respond(node, req, rsp);
		}
	}

	respond(node, req, rsp);
}

/* R22 2.4.4.2.22: the end devices of the frame are children of another router */
void zzb_zdo_parent_annce_rsp(struct zzb_node *node, const struct zzb_zdo_req *rsp)
{
	const uint8_t *p = rsp->payload;

	if (rsp->len < 2 || p[0] != ZZB_ZDP_SUCCESS || rsp->len < 2 + p[1] * CHILD_INFO_LEN) {
		return;
	}

	for (int i = 0; i < p[1]; i++) {
		struct zzb_nwk_neighbor *nb =
			zzb_zdo_child_ext(node, sys_get_le64(p + 2 + i * CHILD_INFO_LEN));

		if (nb != NULL && is_end_device(nb)) {
			zzb_nwk_child_remove(node, nb);
		}
	}
}
