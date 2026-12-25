/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_
#define ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_

#include <stdbool.h>
#include <stdint.h>

struct zzb_node;
struct zzb_nwk_neighbor;

/* The parent side of NWK. Built with CONFIG_ZZB_ROUTER_CAPABLE. */

void zzb_nwk_router_init(struct zzb_node *node);

/* Ends permit joining and the parent side of the MAC, for a node that leaves its network */
void zzb_nwk_router_stop(struct zzb_node *node);

/* Passes the beacon payload to the MAC, after a change of the network or of the capacity */
void zzb_nwk_beacon_update(struct zzb_node *node);

/* Whether the child table and the neighbor table have room for another child */
bool zzb_nwk_child_capacity(struct zzb_node *node);

void zzb_nwk_child_remove(struct zzb_node *node, struct zzb_nwk_neighbor *child);

/* Whether addr belongs to the node, a neighbor or an entry of nwkAddressMap */
bool zzb_nwk_addr_in_use(struct zzb_node *node, uint16_t addr);

/* A random address that is not in use (stochastic addressing, R22 3.6.1.7) */
uint16_t zzb_nwk_alloc_addr(struct zzb_node *node);

#endif /* ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_ */
