/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/sys/byteorder.h>

#include "common/node.h"
#include "mac/mac.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"
#include "storage/settings.h"

#define RECORD_VERSION 1
/* Version and depth */
#define HDR_LEN        2
/* IEEE address, network address, capability and timeout */
#define CHILD_LEN      12

/* Used only on the stack thread, which has no room for a large child table */
static uint8_t rec[HDR_LEN + CONFIG_ZZB_CHILD_COUNT * CHILD_LEN];

void zzb_nwk_router_save(struct zzb_node *node)
{
	uint8_t *p = rec + HDR_LEN;

	rec[0] = RECORD_VERSION;
	rec[1] = node->nwk.nib.depth;
	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (!nb->in_use || nb->relationship != ZZB_NWK_REL_CHILD) {
			continue;
		}

		sys_put_le64(nb->ext_addr, p);
		sys_put_le16(nb->short_addr, p + 8);
		p[10] = nb->capability;
		p[11] = nb->timeout;
		p += CHILD_LEN;
	}

	zzb_settings_save(node, ZZB_NWK_ROUTER_KEY, rec, p - rec);
}

static void load_child(struct zzb_node *node, const uint8_t *p)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_add(
		node, sys_get_le64(p), sys_get_le16(p + 8), ZZB_NWK_REL_CHILD);

	if (nb == NULL) {
		return;
	}

	zzb_nwk_child_set_capability(node, nb, p[10]);
	nb->timeout = MIN(p[11], ZZB_NWK_ED_TIMEOUT_MAX);
	zzb_nwk_child_alive(node, nb);
	nb->alive = false;
}

int zzb_nwk_router_load(struct zzb_node *node, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	int err;

	if (!node->router || len > sizeof(rec)) {
		return 0;
	}

	if (len < HDR_LEN || (len - HDR_LEN) % CHILD_LEN != 0) {
		return -EINVAL;
	}

	err = zzb_settings_read(len, read_cb, cb_arg, rec, len);
	if (err) {
		return err;
	}

	node->nwk.nib.depth = rec[1];
	for (size_t i = HDR_LEN; i < len; i += CHILD_LEN) {
		load_child(node, rec + i);
	}

	return 0;
}
