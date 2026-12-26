/* SPDX-License-Identifier: Apache-2.0 */

#include "common/node.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

bool zzb_nwk_addr_in_use(struct zzb_node *node, uint16_t addr, uint64_t ext_addr)
{
	const struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, addr);
	uint64_t mapped = zzb_nwk_addr_map_ext(node, addr);

	return addr == node->nwk.nib.short_addr || (nb != NULL && nb->ext_addr != ext_addr) ||
	       (mapped != 0 && mapped != ext_addr);
}

uint16_t zzb_nwk_alloc_addr(struct zzb_node *node)
{
	uint16_t addr;

	do {
		addr = zzb_nwk_random_addr();
	} while (zzb_nwk_addr_in_use(node, addr, 0));

	return addr;
}
