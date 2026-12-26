/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_TESTS_UNIT_NWK_MESH_H_
#define ZZB_TESTS_UNIT_NWK_MESH_H_

#include <stddef.h>
#include <stdint.h>

#include "nwk/frame.h"
#include "nwk/nwk.h"

/* Helpers of the suites that test a started router. A second node plays its neighbors. */

/*
 * Pairs the nodes with pair_nodes() and starts router, whose parent is the coordinator, without
 * its periodic link status
 */
void start_router(struct zzb_node *router, struct zzb_node *sender);

/* Adds a router neighbor whose link has the cost 1 in both directions */
struct zzb_nwk_neighbor *add_router(struct zzb_node *router, uint64_t ext_addr,
				    uint16_t short_addr);

/* Adds a child that has the network key */
struct zzb_nwk_neighbor *add_child(struct zzb_node *router, uint64_t ext_addr, uint8_t capability);

/* The frames of sender come from the device ext_addr from now on */
void play_neighbor(struct zzb_node *sender, uint64_t ext_addr, uint16_t short_addr);

/* Unsecures a copy of sent frame i as receiver; copies its payload and returns the length */
size_t parse_sent_data(int i, struct zzb_node *receiver, struct zzb_nwk_hdr *hdr, uint8_t *payload);

#endif /* ZZB_TESTS_UNIT_NWK_MESH_H_ */
