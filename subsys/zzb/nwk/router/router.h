/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_
#define ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/settings/settings.h>

#include "nwk/frame.h"

struct zzb_node;
struct zzb_nwk_neighbor;

/* Settings record of the parent side */
#define ZZB_NWK_ROUTER_KEY "nwk/router"

/* The parent side of NWK. Built with CONFIG_ZZB_ROUTER_CAPABLE. */

void zzb_nwk_router_init(struct zzb_node *node);

/* Ends permit joining and the parent side of the MAC, for a node that leaves its network */
void zzb_nwk_router_stop(struct zzb_node *node);

/*
 * Saves the record nwk/router: the depth of the node and its children that have the network key.
 * Errors are ignored; the next save writes the whole record again.
 */
void zzb_nwk_router_save(struct zzb_node *node);

/*
 * Loads the record nwk/router. A record for more children than CONFIG_ZZB_CHILD_COUNT is ignored;
 * its children are told to rejoin. Returns -EINVAL for an unknown version or length.
 */
int zzb_nwk_router_load(struct zzb_node *node, size_t len, settings_read_cb read_cb, void *cb_arg);

/* Passes the beacon payload to the MAC, after a change of the network or of the capacity */
void zzb_nwk_beacon_update(struct zzb_node *node);

/* Whether the child table and the neighbor table have room for another child */
bool zzb_nwk_child_capacity(struct zzb_node *node);

void zzb_nwk_child_remove(struct zzb_node *node, struct zzb_nwk_neighbor *child);

/*
 * The entry of a device that joins, as an unauthenticated child. It gets the address wanted unless
 * that is in use or not a device address. Returns NULL without capacity.
 */
struct zzb_nwk_neighbor *zzb_nwk_child_add(struct zzb_node *node, uint64_t ext_addr,
					   uint16_t wanted, uint8_t capability);

/* Sets the capability of a child and what follows from it; the MAC learns of a sleepy child */
void zzb_nwk_child_set_capability(struct zzb_node *node, struct zzb_nwk_neighbor *child,
				  uint8_t capability);

/* Whether a join of ext_addr is refused: the parent, the node itself or no address */
bool zzb_nwk_child_refused(struct zzb_node *node, uint64_t ext_addr);

/* Handles a received rejoin request from the MAC source mac_src */
void zzb_nwk_rejoin_req_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			   const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

/* Sends a leave command with request to a neighbor */
int zzb_nwk_send_leave_req(struct zzb_node *node, uint16_t short_addr, bool rejoin);

/* Tells a device that is not a child to leave and rejoin */
void zzb_nwk_send_rejoin(struct zzb_node *node, uint16_t short_addr);

void zzb_nwk_aging_init(struct zzb_node *node);

/* Gives a new child, or one that leaves, ms to become a child or to leave */
void zzb_nwk_child_wait(struct zzb_node *node, struct zzb_nwk_neighbor *child, uint32_t ms);

/* Starts the timeout of a child again, after a sign of life */
void zzb_nwk_child_alive(struct zzb_node *node, struct zzb_nwk_neighbor *child);

/* Handles a received End Device Timeout Request from the MAC source mac_src */
void zzb_nwk_ed_timeout_req_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			       const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

/*
 * Whether addr belongs to the node, a neighbor or an entry of nwkAddressMap other than ext_addr
 */
bool zzb_nwk_addr_in_use(struct zzb_node *node, uint16_t addr, uint64_t ext_addr);

/* A random address that is not in use (stochastic addressing) */
uint16_t zzb_nwk_alloc_addr(struct zzb_node *node);

#endif /* ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_ */
