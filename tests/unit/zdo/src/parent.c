/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include "common/node.h"
#include "fakes.h"

#define CHILD_EUI64    0x00124b0000000010ULL
#define CHILD_EUI64_LE 0x10, 0x00, 0x00, 0x00, 0x00, 0x4b, 0x12, 0x00
#define NODE_EUI64_LE  0x04, 0x03, 0x02, 0x01, 0x00, 0x4b, 0x12, 0x00
#define NODE_ADDR_LE   0x78, 0x56

/* apsParentAnnounceBaseTimer plus apsParentAnnounceJitterMax */
#define ANNCE_MAX_S 20

static struct zzb_node *router;

static void *setup(void)
{
	router = test_node();
	return NULL;
}

static void before(void *fixture)
{
	reset_fakes();
	memset(router->nwk.neighbors, 0, sizeof(router->nwk.neighbors));
	router->router = true;
}

static void after(void *fixture)
{
	/* A pending announcement ends without children */
	memset(router->nwk.neighbors, 0, sizeof(router->nwk.neighbors));
	k_sleep(K_SECONDS(ANNCE_MAX_S));
	router->router = false;
	check_no_buffer_leak();
}

/* Child i has the IEEE address CHILD_EUI64 + i and the network address 0x1110 + i */
static struct zzb_nwk_neighbor *add_child(int i)
{
	struct zzb_nwk_neighbor *nb = &router->nwk.neighbors[i];

	*nb = (struct zzb_nwk_neighbor){
		.in_use = true,
		.ext_addr = CHILD_EUI64 + i,
		.short_addr = 0x1110 + i,
		.device_type = ZZB_NWK_DEVICE_END_DEVICE,
		.relationship = ZZB_NWK_REL_CHILD,
	};
	return nb;
}

/* R22 4.6.3.6.2 */
ZTEST(zzb_zdo_parent, test_remove_device)
{
	zzb_apsme_remove_device_ind(router, CHILD_EUI64);
	zassert_equal(zzb_nlme_remove_child_req_fake.call_count, 1);
	zassert_equal(zzb_nlme_remove_child_req_fake.arg1_val, CHILD_EUI64);
	zassert_false(zzb_nlme_remove_child_req_fake.arg2_val);
	zassert_equal(zzb_bdb_leave_fake.call_count, 0);

	zzb_apsme_remove_device_ind(router, NODE_EUI64);
	zassert_equal(zzb_nlme_remove_child_req_fake.call_count, 1);
	zassert_equal(zzb_bdb_leave_fake.call_count, 1);
	zassert_false(zzb_bdb_leave_fake.arg1_val);
}

/* R22 2.4.3.3.7: 0xff counts as 0xfe */
ZTEST(zzb_zdo_parent, test_mgmt_permit_joining)
{
	uint8_t req[] = {0x20, 60, 0x00};

	receive(ZZB_ZDP_MGMT_PERMIT_JOINING_REQ, NODE_ADDR, req, sizeof(req));
	zassert_equal(zzb_nlme_permit_joining_req_fake.arg1_val, 60);
	check_response(0, 0x8036, (uint8_t[]){0x20, 0x00}, 2);

	req[1] = 0xff;
	receive(ZZB_ZDP_MGMT_PERMIT_JOINING_REQ, 0xfffc, req, sizeof(req));
	zassert_equal(zzb_nlme_permit_joining_req_fake.call_count, 2);
	zassert_equal(zzb_nlme_permit_joining_req_fake.arg1_val, 0xfe);
	zassert_equal(zzb_apsde_data_req_fake.call_count, 1);

	zzb_nlme_permit_joining_req_fake.return_val = -ENOTCONN;
	receive(ZZB_ZDP_MGMT_PERMIT_JOINING_REQ, NODE_ADDR, req, sizeof(req));
	check_response(1, 0x8036, (uint8_t[]){0x20, 0xc2}, 2);
}

ZTEST(zzb_zdo_parent, test_node_desc)
{
	static const uint8_t req[] = {0x21, NODE_ADDR_LE};
	static const uint8_t child_req[] = {0x22, 0x10, 0x11};

	receive(ZZB_ZDP_NODE_DESC_REQ, NODE_ADDR, req, sizeof(req));
	zassert_equal(sent[0].data[4], 0x01, "logical type router");

	/* R22 2.4.4.2.3: no descriptor of a child, and no such child */
	receive(ZZB_ZDP_NODE_DESC_REQ, NODE_ADDR, child_req, sizeof(child_req));
	check_response(1, 0x8002, (uint8_t[]){0x22, 0x81, 0x10, 0x11}, 4);
	add_child(0);
	receive(ZZB_ZDP_NODE_DESC_REQ, NODE_ADDR, child_req, sizeof(child_req));
	check_response(2, 0x8002, (uint8_t[]){0x22, 0x89, 0x10, 0x11}, 4);
	receive(ZZB_ZDP_ACTIVE_EP_REQ, NODE_ADDR, child_req, sizeof(child_req));
	check_response(3, 0x8005, (uint8_t[]){0x22, 0x89, 0x10, 0x11, 0x00}, 5);
}

/* R22 2.4.3.1.1, 2.4.3.1.2: a router answers for its children that have the network key */
ZTEST(zzb_zdo_parent, test_addresses_of_a_child)
{
	static const uint8_t nwk_req[] = {0x23, CHILD_EUI64_LE, 0x00, 0x00};
	static const uint8_t ieee_req[] = {0x24, 0x10, 0x11, 0x00, 0x00};
	static const uint8_t nwk_rsp[] = {0x23, 0x00, CHILD_EUI64_LE, 0x10, 0x11};
	static const uint8_t ieee_rsp[] = {0x24, 0x00, CHILD_EUI64_LE, 0x10, 0x11};

	add_child(0);
	receive(ZZB_ZDP_NWK_ADDR_REQ, 0xfffd, nwk_req, sizeof(nwk_req));
	check_response(0, 0x8000, nwk_rsp, sizeof(nwk_rsp));
	receive(ZZB_ZDP_IEEE_ADDR_REQ, NODE_ADDR, ieee_req, sizeof(ieee_req));
	check_response(1, 0x8001, ieee_rsp, sizeof(ieee_rsp));

	router->nwk.neighbors[0].relationship = ZZB_NWK_REL_UNAUTH_CHILD;
	receive(ZZB_ZDP_NWK_ADDR_REQ, 0xfffd, nwk_req, sizeof(nwk_req));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 2);
}

/* R22 Table 2-92: the network addresses of the children from the start index */
ZTEST(zzb_zdo_parent, test_extended_address_response)
{
	uint8_t req[] = {0x25, NODE_EUI64_LE, 0x01, 0x00};
	static const uint8_t none[] = {0x25, 0x00, NODE_EUI64_LE, NODE_ADDR_LE, 0x00};
	static const uint8_t all[] = {0x25, 0x00, NODE_EUI64_LE, NODE_ADDR_LE, 0x02,
				      0x00, 0x10, 0x11,		 0x12,	      0x11};
	static const uint8_t second[] = {0x25, 0x00, NODE_EUI64_LE, NODE_ADDR_LE, 0x01,
					 0x01, 0x12, 0x11};

	receive(ZZB_ZDP_NWK_ADDR_REQ, NODE_ADDR, req, sizeof(req));
	check_response(0, 0x8000, none, sizeof(none));

	add_child(0);
	add_child(1)->relationship = ZZB_NWK_REL_SIBLING;
	add_child(2);
	receive(ZZB_ZDP_NWK_ADDR_REQ, NODE_ADDR, req, sizeof(req));
	check_response(1, 0x8000, all, sizeof(all));

	req[10] = 1;
	receive(ZZB_ZDP_NWK_ADDR_REQ, NODE_ADDR, req, sizeof(req));
	check_response(2, 0x8000, second, sizeof(second));
}

/* R22 Table 2-130 */
ZTEST(zzb_zdo_parent, test_mgmt_lqi_of_children)
{
	static const uint8_t req[] = {0x26, 0x00};

	router->nwk.nib.depth = 3;
	add_child(0);
	add_child(1)->rx_on_when_idle = true;
	add_child(2)->relationship = ZZB_NWK_REL_UNAUTH_CHILD;
	receive(ZZB_ZDP_MGMT_LQI_REQ, NODE_ADDR, req, sizeof(req));

	zassert_equal(sent[0].len, 5 + 2 * 22);
	zassert_equal(sent[0].data[2], 2);
	/* End device, receiver off, child; depth */
	zassert_equal(sent[0].data[5 + 18], 0x12);
	zassert_equal(sent[0].data[5 + 20], 4);
	zassert_equal(sent[0].data[5 + 22 + 18], 0x16);
}

/* A neighbor whose link status is too old is not part of the topology any more */
ZTEST(zzb_zdo_parent, test_mgmt_lqi_of_a_stale_neighbor)
{
	static const uint8_t req[] = {0x26, 0x00};
	struct zzb_nwk_neighbor *nb = add_child(0);

	nb->relationship = ZZB_NWK_REL_SIBLING;
	nb->device_type = ZZB_NWK_DEVICE_ROUTER;
	receive(ZZB_ZDP_MGMT_LQI_REQ, NODE_ADDR, req, sizeof(req));
	zassert_equal(sent[0].data[2], 0);
	zzb_nwk_link_up_fake.return_val = true;
	receive(ZZB_ZDP_MGMT_LQI_REQ, NODE_ADDR, req, sizeof(req));
	zassert_equal(sent[1].data[2], 1);
}

/* R22 Table 2-132 */
ZTEST(zzb_zdo_parent, test_mgmt_rtg)
{
	static const uint8_t rsp[] = {0x27, 0x00, 0x02, 0x00, 0x02,
				      /* Destination, flags, next hop */
				      0x34, 0x12, 0x00, 0x01, 0x40,
				      0x00, 0x00, 0x38, 0x02, 0x40};
	uint8_t req[] = {0x27, 0x00};

	router->nwk.routes[0] = (struct zzb_nwk_route){
		.in_use = true, .dst = 0x1234, .next_hop = 0x4001};
	router->nwk.routes[2] = (struct zzb_nwk_route){.in_use = true,
						       .dst = 0x0000,
						       .next_hop = 0x4002,
						       .many_to_one = true,
						       .no_cache = true,
						       .record_required = true};
	receive(ZZB_ZDP_MGMT_RTG_REQ, NODE_ADDR, req, sizeof(req));
	check_response(0, ZZB_ZDP_MGMT_RTG_REQ | ZZB_ZDP_RSP, rsp, sizeof(rsp));

	req[1] = 1;
	receive(ZZB_ZDP_MGMT_RTG_REQ, NODE_ADDR, req, sizeof(req));
	zassert_equal(sent[1].len, 5 + 5);
	zassert_equal(sent[1].data[4], 1);
	receive(ZZB_ZDP_MGMT_RTG_REQ, 0xfffd, req, sizeof(req));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 2);
	memset(router->nwk.routes, 0, sizeof(router->nwk.routes));

	/* An end device has no routes */
	router->router = false;
	receive(ZZB_ZDP_MGMT_RTG_REQ, NODE_ADDR, req, sizeof(req));
	check_response(2, ZZB_ZDP_MGMT_RTG_REQ | ZZB_ZDP_RSP,
		       (uint8_t[]){0x27, ZZB_ZDP_NOT_SUPPORTED}, 2);
}

/* A response holds the records that fit, and StartIndex asks for the others */
ZTEST(zzb_zdo_parent, test_mgmt_rtg_of_a_full_table)
{
	uint8_t req[] = {0x27, 0x00};
	int i = 0;

	ARRAY_FOR_EACH_PTR(router->nwk.routes, route) {
		*route = (struct zzb_nwk_route){.in_use = true, .dst = 0x1000 + i++};
	}

	while (req[1] < ARRAY_SIZE(router->nwk.routes)) {
		int n = zzb_apsde_data_req_fake.call_count;

		receive(ZZB_ZDP_MGMT_RTG_REQ, NODE_ADDR, req, sizeof(req));
		zassert_equal(zzb_apsde_data_req_fake.call_count, n + 1);
		zassert_true(sent[n].len <= ZZB_APS_MAX_ASDU);
		zassert_equal(sent[n].len, 5 + 5 * sent[n].data[4]);
		zassert_equal(sent[n].data[2], ARRAY_SIZE(router->nwk.routes));
		zassert_equal(sent[n].data[3], req[1]);
		zassert_true(sent[n].data[4] > 0);
		zassert_equal(sys_get_le16(sent[n].data + 5), 0x1000 + req[1]);
		req[1] += sent[n].data[4];
	}

	memset(router->nwk.routes, 0, sizeof(router->nwk.routes));
}

/* Checks that frame i is a Parent_annce of count children from child first */
static void check_parent_annce(int i, int first, int count)
{
	zassert_equal(sent[i].req.dst_addr, 0xfffc);
	zassert_equal(sent[i].req.cluster, ZZB_ZDP_PARENT_ANNCE);
	zassert_equal(sent[i].len, 2 + 8 * count);
	zassert_equal(sent[i].data[1], count);
	zassert_equal(sys_get_le64(sent[i].data + 2), CHILD_EUI64 + first);
}

/* R22 2.4.3.1.12: 10 to 20 s after the restart */
ZTEST(zzb_zdo_parent, test_parent_annce)
{
	zzb_zdo_parent_annce_start(router);
	k_sleep(K_SECONDS(ANNCE_MAX_S));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 0, "no children");

	add_child(0)->device_type = ZZB_NWK_DEVICE_ROUTER;
	add_child(1);
	zzb_zdo_parent_annce_start(router);
	k_sleep(K_MSEC(9900));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 0);
	k_sleep(K_SECONDS(11));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 1);
	check_parent_annce(0, 1, 1);
}

/* 10 children fit; a child heard before the second frame is left out of it */
ZTEST(zzb_zdo_parent, test_parent_annce_of_many_children)
{
	for (int i = 0; i < 13; i++) {
		add_child(i);
	}

	router->nwk.neighbors[0].alive = true;
	zzb_zdo_parent_annce_start(router);
	WAIT_FOR(zzb_apsde_data_req_fake.call_count == 1, ANNCE_MAX_S * USEC_PER_SEC,
		 k_sleep(K_MSEC(100)));
	check_parent_annce(0, 0, 10);

	router->nwk.neighbors[10].alive = true;
	k_sleep(K_MSEC(9800));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 1);
	k_sleep(K_SECONDS(11));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 2);
	check_parent_annce(1, 11, 2);
}

/* A router that hears the announcement of another one waits again */
ZTEST(zzb_zdo_parent, test_parent_annce_restarts_the_wait)
{
	static const uint8_t annce[] = {0x27, 0x00};

	add_child(0);
	zzb_zdo_parent_annce_start(router);
	for (int i = 0; i < 3; i++) {
		k_sleep(K_SECONDS(9));
		receive(ZZB_ZDP_PARENT_ANNCE, 0xfffc, annce, sizeof(annce));
	}

	/* A unicast is no announcement of a router that has just started */
	k_sleep(K_SECONDS(9));
	receive(ZZB_ZDP_PARENT_ANNCE, NODE_ADDR, annce, sizeof(annce));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 0);
	k_sleep(K_SECONDS(ANNCE_MAX_S - 9));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 1);
	receive(ZZB_ZDP_PARENT_ANNCE, 0xfffc, annce, sizeof(annce));
	k_sleep(K_SECONDS(ANNCE_MAX_S));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 1);
}

/* The response names the end devices that the router has heard since its start */
ZTEST(zzb_zdo_parent, test_parent_annce_from_another_router)
{
	static const uint8_t annce[] = {0x28, 0x04, CHILD_EUI64_LE,
					0x11, 0x00, 0x00, 0x00, 0x00, 0x4b, 0x12, 0x00,
					0x12, 0x00, 0x00, 0x00, 0x00, 0x4b, 0x12, 0x00,
					0x99, 0x00, 0x00, 0x00, 0x00, 0x4b, 0x12, 0x00};
	static const uint8_t rsp[] = {0x28, 0x00, 0x01, 0x11, 0x00, 0x00,
				      0x00, 0x00, 0x4b, 0x12, 0x00};

	add_child(0);
	add_child(1)->alive = true;
	add_child(2)->device_type = ZZB_NWK_DEVICE_ROUTER;
	router->nwk.neighbors[2].alive = true;
	receive(ZZB_ZDP_PARENT_ANNCE, 0xfffc, annce, sizeof(annce));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 1);
	check_response(0, 0x801f, rsp, sizeof(rsp));

	/* The count does not fit the frame */
	receive(ZZB_ZDP_PARENT_ANNCE, 0xfffc, annce, sizeof(annce) - 1);
	router->router = false;
	receive(ZZB_ZDP_PARENT_ANNCE, 0xfffc, annce, sizeof(annce));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 1);
}

/* 9 children fit in a response */
ZTEST(zzb_zdo_parent, test_parent_annce_rsp_of_many_children)
{
	uint8_t annce[2 + 10 * 8] = {0x29, 10};

	for (int i = 0; i < 10; i++) {
		add_child(i)->alive = true;
		sys_put_le64(CHILD_EUI64 + i, annce + 2 + 8 * i);
	}

	receive(ZZB_ZDP_PARENT_ANNCE, 0xfffc, annce, sizeof(annce));
	zassert_equal(zzb_apsde_data_req_fake.call_count, 2);
	zassert_equal(sent[0].len, 3 + 9 * 8);
	zassert_equal(sent[0].data[2], 9);
	zassert_equal(sent[1].len, 3 + 8);
	zassert_equal(sent[1].data[2], 1);
	zassert_equal(sys_get_le64(sent[1].data + 3), CHILD_EUI64 + 9);
}

/* R22 2.4.4.2.22: the other router has the child */
ZTEST(zzb_zdo_parent, test_parent_annce_rsp)
{
	uint8_t rsp[] = {0x2a, 0x00, 0x02, CHILD_EUI64_LE,
			 0x11, 0x00, 0x00, 0x00, 0x00, 0x4b, 0x12, 0x00};

	add_child(0);
	add_child(1)->device_type = ZZB_NWK_DEVICE_ROUTER;
	receive(ZZB_ZDP_PARENT_ANNCE | ZZB_ZDP_RSP, NODE_ADDR, rsp, sizeof(rsp) - 1);
	rsp[1] = ZZB_ZDP_NOT_SUPPORTED;
	receive(ZZB_ZDP_PARENT_ANNCE | ZZB_ZDP_RSP, NODE_ADDR, rsp, sizeof(rsp));
	zassert_equal(zzb_nwk_child_remove_fake.call_count, 0);

	rsp[1] = ZZB_ZDP_SUCCESS;
	receive(ZZB_ZDP_PARENT_ANNCE | ZZB_ZDP_RSP, NODE_ADDR, rsp, sizeof(rsp));
	zassert_equal(zzb_nwk_child_remove_fake.call_count, 1);
	zassert_equal_ptr(zzb_nwk_child_remove_fake.arg1_val, &router->nwk.neighbors[0]);
}

ZTEST_SUITE(zzb_zdo_parent, NULL, setup, before, after, NULL);
