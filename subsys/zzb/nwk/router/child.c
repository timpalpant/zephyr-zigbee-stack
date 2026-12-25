/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/sys/util.h>

#include "common/node.h"
#include "mac/mac.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

/* Short address in an association response that refuses the device */
#define NO_ADDR 0xffff

bool zzb_nwk_child_capacity(struct zzb_node *node)
{
	bool free_entry = false;
	int children = 0;

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		free_entry |= !nb->in_use;
		children += nb->in_use && zzb_nwk_is_child(nb);
	}

	return free_entry && children < CONFIG_ZZB_CHILD_COUNT;
}

void zzb_nwk_child_remove(struct zzb_node *node, struct zzb_nwk_neighbor *child)
{
	zzb_mac_remove_child(node, child->short_addr);
	zzb_nwk_neighbor_remove(child);
	zzb_nwk_beacon_update(node);
}

/* An association request has no security, so it must not change the entry of the parent */
static bool refused(struct zzb_node *node, uint64_t ext_addr)
{
	const struct zzb_nwk_neighbor *parent = zzb_nwk_neighbor_parent(node);

	return ext_addr == 0 || ext_addr == node->eui64 ||
	       (parent != NULL && parent->ext_addr == ext_addr);
}

/* The entry of a device that joins, with its address if it is known; NULL without capacity */
static struct zzb_nwk_neighbor *join_child(struct zzb_node *node, uint64_t ext_addr,
					   uint8_t capability)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_ext(node, ext_addr);
	uint16_t short_addr = nb ? nb->short_addr : zzb_nwk_alloc_addr(node);

	if ((nb == NULL || !zzb_nwk_is_child(nb)) && !zzb_nwk_child_capacity(node)) {
		return NULL;
	}

	if (nb != NULL) {
		zzb_nwk_child_remove(node, nb);
	}

	nb = zzb_nwk_neighbor_add(node, ext_addr, short_addr, ZZB_NWK_REL_UNAUTH_CHILD);
	nb->capability = capability;
	nb->rx_on_when_idle = capability & ZZB_NWK_CAP_RX_ON_IDLE;
	nb->device_type = (capability & ZZB_NWK_CAP_ROUTER) ? ZZB_NWK_DEVICE_ROUTER
							    : ZZB_NWK_DEVICE_END_DEVICE;
	if (!nb->rx_on_when_idle) {
		zzb_mac_add_child(node, short_addr);
	}

	zzb_nwk_beacon_update(node);
	return nb;
}

/* R22 3.6.1.4.1, the procedure of the parent */
void zzb_mlme_assoc_ind(struct zzb_node *node, uint64_t ext_addr, uint8_t capability)
{
	struct zzb_nwk_neighbor *nb;

	if (refused(node, ext_addr)) {
		zzb_mlme_assoc_rsp(node, ext_addr, NO_ADDR, ZZB_MAC_STATUS_PAN_ACCESS_DENIED);
		return;
	}

	nb = join_child(node, ext_addr, capability);
	if (nb == NULL) {
		zzb_mlme_assoc_rsp(node, ext_addr, NO_ADDR, ZZB_MAC_STATUS_PAN_AT_CAPACITY);
		return;
	}

	if (zzb_mlme_assoc_rsp(node, ext_addr, nb->short_addr, ZZB_MAC_STATUS_SUCCESS) != 0) {
		zzb_nwk_child_remove(node, nb);
	}
}

void zzb_mlme_comm_status_ind(struct zzb_node *node, uint64_t ext_addr, enum zzb_mac_status status)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_ext(node, ext_addr);

	/* A refused device has no entry, or the entry of the parent */
	if (nb == NULL || nb->relationship != ZZB_NWK_REL_UNAUTH_CHILD) {
		return;
	}

	if (status != ZZB_MAC_STATUS_SUCCESS) {
		zzb_nwk_child_remove(node, nb);
		return;
	}

	zzb_nlme_join_ind(node, nb->short_addr, ext_addr, nb->capability, ZZB_NWK_JOIN_ASSOC,
			  false);
}
