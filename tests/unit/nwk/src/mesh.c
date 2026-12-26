/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/ztest.h>

#include "common/node.h"
#include "fakes.h"
#include "mesh.h"
#include "nwk/router/router.h"

#define RSSI -60

void play_neighbor(struct zzb_node *sender, uint64_t ext_addr, uint16_t short_addr)
{
	sender->eui64 = ext_addr;
	sender->nwk.nib.short_addr = short_addr;
}

static void set_link(struct zzb_nwk_neighbor *nb)
{
	zzb_nwk_link_rssi(nb, RSSI);
	zzb_nwk_link_assume(nb);
}

void start_router(struct zzb_node *router, struct zzb_node *sender)
{
	pair_nodes(router, sender);
	router->router = true;
	set_link(zzb_nwk_neighbor_parent(router));
	zassert_ok(zzb_nlme_start_router_req(router));
	k_work_cancel_delayable(&router->nwk.link_timer);
}

struct zzb_nwk_neighbor *add_router(struct zzb_node *router, uint64_t ext_addr,
				    uint16_t short_addr)
{
	struct zzb_nwk_neighbor *nb =
		zzb_nwk_neighbor_add(router, ext_addr, short_addr, ZZB_NWK_REL_SIBLING);

	zassert_not_null(nb);
	nb->device_type = ZZB_NWK_DEVICE_ROUTER;
	nb->rx_on_when_idle = true;
	set_link(nb);
	return nb;
}

struct zzb_nwk_neighbor *add_child(struct zzb_node *router, uint64_t ext_addr, uint8_t capability)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_child_add(router, ext_addr, 0, capability);

	zassert_not_null(nb);
	nb->relationship = ZZB_NWK_REL_CHILD;
	zzb_nwk_child_alive(router, nb);
	return nb;
}

size_t parse_sent_data(int i, struct zzb_node *receiver, struct zzb_nwk_hdr *hdr, uint8_t *payload)
{
	struct net_buf *buf;
	size_t len;
	int hdr_len;

	zassert_true(i < zzb_mcps_data_req_fake.call_count);
	buf = zzb_buf_alloc(K_NO_WAIT);
	zassert_not_null(buf);
	net_buf_add_mem(buf, sent[i].data, sent[i].len);
	hdr_len = zzb_nwk_hdr_parse(buf->data, buf->len, hdr);
	zassert_true(hdr_len > 0);
	zassert_ok(zzb_nwk_unsecure(receiver, buf, hdr_len));
	len = buf->len - hdr_len;
	memcpy(payload, buf->data + hdr_len, len);
	net_buf_unref(buf);
	return len;
}
