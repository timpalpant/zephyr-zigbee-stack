/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/net_buf.h>
#include <zephyr/ztest.h>
#include <zzb/zzb.h>

#include "common/buf.h"
#include "common/node.h"
#include "fakes.h"
#include "mac/frame.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

/* A router child, and a sleepy and a mains powered end device child */
#define CAP_ROUTER (ZZB_NWK_CAP_ROUTER | ZZB_NWK_CAP_MAINS | ZZB_NWK_CAP_RX_ON_IDLE)
#define CAP_SLEEPY ZZB_NWK_CAP_ALLOC_ADDR
#define CAP_MAINS  (ZZB_NWK_CAP_MAINS | ZZB_NWK_CAP_RX_ON_IDLE)

#define NEW_EUI64 0x0102030405060708ULL
#define HANDLE    7

/* Node 0 is the router and the child of node 1 */
static struct zzb_node *router;
static struct zzb_node *parent;

static struct zzb_nwk_beacon beacon;

static void beacon_copy(struct zzb_node *node, const uint8_t *payload, size_t len)
{
	zassert_equal(zzb_nwk_beacon_parse(payload, len, &beacon), ZZB_NWK_BEACON_LEN);
}

static void start(void)
{
	zassert_ok(zzb_nlme_start_router_req(router));
}

/* Associates ext_addr, which takes its response, and returns its entry */
static struct zzb_nwk_neighbor *associate(uint64_t ext_addr, uint8_t capability)
{
	struct zzb_nwk_neighbor *nb;

	zzb_mlme_assoc_ind(router, ext_addr, capability);
	zzb_mlme_comm_status_ind(router, ext_addr, ZZB_MAC_STATUS_SUCCESS);
	nb = zzb_nwk_neighbor_find_ext(router, ext_addr);
	zassert_not_null(nb);
	return nb;
}

static void check_assoc_rsp(uint64_t ext_addr, uint16_t short_addr, enum zzb_mac_status status)
{
	zassert_equal(zzb_mlme_assoc_rsp_fake.arg1_val, ext_addr);
	zassert_equal(zzb_mlme_assoc_rsp_fake.arg2_val, short_addr);
	zassert_equal(zzb_mlme_assoc_rsp_fake.arg3_val, status);
}

static void send_data(uint16_t dst)
{
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	zassert_not_null(buf);
	net_buf_reserve(buf, ZZB_NLDE_HEADROOM);
	net_buf_add_u8(buf, 0x42);
	zzb_frame_meta(buf)->handle = HANDLE;
	zassert_ok(zzb_nlde_data_req(router, buf, dst, 0, true));
}

ZTEST(zzb_nwk_router, test_start_sets_the_beacon)
{
	zzb_nwk_neighbor_parent(router)->beacon.depth = 2;
	router->nwk.nib.update_id = 5;
	start();

	zassert_equal(zzb_mlme_start_req_fake.call_count, 1);
	zassert_equal(beacon.stack_profile, 2);
	zassert_equal(beacon.protocol_version, ZZB_NWK_PROTOCOL_VERSION);
	zassert_equal(beacon.ext_pan_id, EXT_PAN_ID);
	zassert_equal(beacon.depth, 3);
	zassert_equal(beacon.tx_offset, 0xffffff);
	zassert_equal(beacon.update_id, 5);
	zassert_true(beacon.router_capacity);
	zassert_true(beacon.ed_capacity);
	zassert_equal(zzb_mlme_set_assoc_permit_fake.call_count, 0);
}

ZTEST(zzb_nwk_router, test_start_needs_a_router_with_the_network_key)
{
	router->nwk.key_pending = true;
	zassert_equal(zzb_nlme_start_router_req(router), -ENOTCONN);
	router->nwk.key_pending = false;

	router->nwk.op = ZZB_NWK_OP_REJOIN;
	zassert_equal(zzb_nlme_start_router_req(router), -EBUSY);
	router->nwk.op = ZZB_NWK_OP_NONE;

	router->router = false;
	zassert_equal(zzb_nlme_start_router_req(router), -ENOTSUP);
	router->router = true;

	zzb_nlme_reset_req(router);
	zassert_equal(zzb_nlme_start_router_req(router), -ENOTCONN);
	zassert_equal(zzb_mlme_start_req_fake.call_count, 0);
}

ZTEST(zzb_nwk_router, test_node_configuration)
{
	const struct zzb_node_config cfg = {
		.eui64 = NEW_EUI64,
		.router = true,
		.sleepy = true,
	};
	struct zzb_node *node;

	zassert_equal(zzb_node_init(&cfg, &node), -ENOTSUP);
}

ZTEST(zzb_nwk_router, test_permit_joining_ends)
{
	zassert_equal(zzb_nlme_permit_joining_req(router, 10), -ENOTCONN, "not started");
	start();

	zassert_ok(zzb_nlme_permit_joining_req(router, 10));
	zassert_equal(zzb_mlme_set_assoc_permit_fake.call_count, 1);
	zassert_true(zzb_mlme_set_assoc_permit_fake.arg1_val);
	k_sleep(K_MSEC(9900));
	zassert_equal(zzb_mlme_set_assoc_permit_fake.call_count, 1);
	k_sleep(K_MSEC(200));
	zassert_equal(zzb_mlme_set_assoc_permit_fake.call_count, 2);
	zassert_false(zzb_mlme_set_assoc_permit_fake.arg1_val);
}

ZTEST(zzb_nwk_router, test_permit_joining_without_a_limit)
{
	start();
	zassert_ok(zzb_nlme_permit_joining_req(router, 1));
	zassert_ok(zzb_nlme_permit_joining_req(router, 0xff));
	k_sleep(K_SECONDS(300));
	zassert_true(zzb_mlme_set_assoc_permit_fake.arg1_val);

	zassert_ok(zzb_nlme_permit_joining_req(router, 0));
	zassert_false(zzb_mlme_set_assoc_permit_fake.arg1_val);
}

ZTEST(zzb_nwk_router, test_association)
{
	struct zzb_nwk_neighbor *nb;

	start();
	zzb_mlme_assoc_ind(router, NEW_EUI64, CAP_SLEEPY);
	nb = zzb_nwk_neighbor_find_ext(router, NEW_EUI64);
	zassert_not_null(nb);
	zassert_equal(nb->relationship, ZZB_NWK_REL_UNAUTH_CHILD);
	zassert_equal(nb->device_type, ZZB_NWK_DEVICE_END_DEVICE);
	zassert_false(nb->rx_on_when_idle);
	zassert_not_equal(nb->short_addr, 0);
	zassert_true(nb->short_addr < 0xfff8);
	check_assoc_rsp(NEW_EUI64, nb->short_addr, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_mac_add_child_fake.call_count, 1);
	zassert_equal(zzb_mac_add_child_fake.arg1_val, nb->short_addr);
	zassert_equal(zzb_nlme_join_ind_fake.call_count, 0, "the device has no response yet");

	zzb_mlme_comm_status_ind(router, NEW_EUI64, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_nlme_join_ind_fake.call_count, 1);
	zassert_equal(zzb_nlme_join_ind_fake.arg1_val, nb->short_addr);
	zassert_equal(zzb_nlme_join_ind_fake.arg2_val, NEW_EUI64);
	zassert_equal(zzb_nlme_join_ind_fake.arg3_val, CAP_SLEEPY);
	zassert_equal(zzb_nlme_join_ind_fake.arg4_val, ZZB_NWK_JOIN_ASSOC);
	zassert_false(zzb_nlme_join_ind_fake.arg5_val);
}

ZTEST(zzb_nwk_router, test_association_of_a_router)
{
	struct zzb_nwk_neighbor *nb;

	start();
	nb = associate(NEW_EUI64, CAP_ROUTER);
	zassert_equal(nb->device_type, ZZB_NWK_DEVICE_ROUTER);
	zassert_true(nb->rx_on_when_idle);
	zassert_equal(zzb_mac_add_child_fake.call_count, 0);
}

/* The device did not fetch the response, or the MAC could not queue it */
ZTEST(zzb_nwk_router, test_failed_association_leaves_no_child)
{
	uint16_t addr;

	start();
	zzb_mlme_assoc_ind(router, NEW_EUI64, CAP_SLEEPY);
	addr = zzb_mlme_assoc_rsp_fake.arg2_val;
	zzb_mlme_comm_status_ind(router, NEW_EUI64, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, NEW_EUI64));
	zassert_equal(zzb_mac_remove_child_fake.arg1_val, addr);

	zzb_mlme_assoc_rsp_fake.return_val = -ENOBUFS;
	zzb_mlme_assoc_ind(router, NEW_EUI64, CAP_SLEEPY);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, NEW_EUI64));
	zassert_equal(zzb_nlme_join_ind_fake.call_count, 0);
}

ZTEST(zzb_nwk_router, test_known_child_keeps_its_address)
{
	struct zzb_nwk_neighbor *nb;
	uint16_t addr;

	start();
	nb = associate(NEW_EUI64, CAP_SLEEPY);
	addr = nb->short_addr;
	nb->relationship = ZZB_NWK_REL_CHILD;
	nb->in_fc[0] = 100;

	zassert_equal_ptr(associate(NEW_EUI64, CAP_MAINS), nb);
	zassert_equal(nb->short_addr, addr);
	zassert_equal(nb->relationship, ZZB_NWK_REL_UNAUTH_CHILD);
	zassert_equal(nb->in_fc[0], 0);
	check_assoc_rsp(NEW_EUI64, addr, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_mac_remove_child_fake.arg1_val, addr, "it is not sleepy any more");
}

/* An association request has no security, so it must not replace the parent */
ZTEST(zzb_nwk_router, test_association_with_a_refused_address)
{
	const uint64_t refused[] = {parent->eui64, router->eui64, 0};

	start();
	ARRAY_FOR_EACH(refused, i) {
		zzb_mlme_assoc_ind(router, refused[i], CAP_ROUTER);
		check_assoc_rsp(refused[i], 0xffff, ZZB_MAC_STATUS_PAN_ACCESS_DENIED);
		zzb_mlme_comm_status_ind(router, refused[i], ZZB_MAC_STATUS_SUCCESS);
	}

	zassert_equal(zzb_nwk_neighbor_parent(router)->ext_addr, parent->eui64);
	zassert_equal(zzb_nlme_join_ind_fake.call_count, 0);
}

ZTEST(zzb_nwk_router, test_full_child_table)
{
	start();
	for (int i = 0; i < CONFIG_ZZB_CHILD_COUNT; i++) {
		zassert_true(beacon.ed_capacity);
		zassert_true(beacon.router_capacity);
		associate(NEW_EUI64 + i, CAP_SLEEPY);
	}

	zassert_false(beacon.ed_capacity);
	zassert_false(beacon.router_capacity);
	zzb_mlme_assoc_ind(router, NEW_EUI64 - 1, CAP_SLEEPY);
	check_assoc_rsp(NEW_EUI64 - 1, 0xffff, ZZB_MAC_STATUS_PAN_AT_CAPACITY);

	associate(NEW_EUI64, CAP_SLEEPY);
	zassert_equal(zzb_mlme_assoc_rsp_fake.arg3_val, ZZB_MAC_STATUS_SUCCESS, "a known child");

	zzb_mlme_comm_status_ind(router, NEW_EUI64, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
	zassert_true(beacon.ed_capacity);
}

ZTEST(zzb_nwk_router, test_addresses_in_use)
{
	struct zzb_nwk_neighbor *nb;

	start();
	nb = associate(NEW_EUI64, CAP_SLEEPY);
	zassert_ok(zzb_nlme_set_addr_map(router, NEW_EUI64 + 1, 0x4321));

	zassert_true(zzb_nwk_addr_in_use(router, CHILD_SHORT), "its own");
	zassert_true(zzb_nwk_addr_in_use(router, PARENT_SHORT));
	zassert_true(zzb_nwk_addr_in_use(router, nb->short_addr));
	zassert_true(zzb_nwk_addr_in_use(router, 0x4321));
	zassert_false(zzb_nwk_addr_in_use(router, nb->short_addr ^ 0x5555));
}

ZTEST(zzb_nwk_router, test_frames_to_a_sleepy_child_wait)
{
	struct zzb_nwk_neighbor *sleepy;
	struct zzb_nwk_neighbor *mains;

	start();
	sleepy = associate(NEW_EUI64, CAP_SLEEPY);
	mains = associate(NEW_EUI64 + 1, CAP_MAINS);
	send_data(sleepy->short_addr);
	send_data(mains->short_addr);
	send_data(PARENT_SHORT);

	zassert_equal(sent[0].meta.dst.short_addr, sleepy->short_addr);
	zassert_equal(sent[0].meta.flags, ZZB_FRAME_ACK_REQ | ZZB_FRAME_INDIRECT);
	zassert_equal(sent[1].meta.dst.short_addr, mains->short_addr);
	zassert_equal(sent[1].meta.flags, ZZB_FRAME_ACK_REQ);
	zassert_equal(sent[2].meta.flags, ZZB_FRAME_ACK_REQ);
}

/* R22 4.3.1.2 step 8, with a frame that has the end device initiator bit */
ZTEST(zzb_nwk_router, test_secured_frame_authenticates_a_child)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_ED_INITIATOR,
		.dst = CHILD_SHORT,
		.src = PARENT_SHORT,
		.radius = 1,
	};
	const uint8_t payload[] = {0x42};
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_parent(router);

	/* Node 1 takes the part of the child */
	nb->relationship = ZZB_NWK_REL_UNAUTH_CHILD;
	receive_frame(router, parent, &hdr, payload, sizeof(payload));

	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	zassert_equal(nb->relationship, ZZB_NWK_REL_CHILD);
}

ZTEST(zzb_nwk_router, test_child_leaves)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = 0xfffd,
		.src = PARENT_SHORT,
		.radius = 1,
		.src_ext = parent->eui64,
	};
	const struct zzb_nwk_cmd cmd = {.id = ZZB_NWK_CMD_LEAVE};

	zzb_nwk_neighbor_parent(router)->relationship = ZZB_NWK_REL_CHILD;
	receive_cmd(router, parent, &hdr, &cmd);

	zassert_equal(zzb_nlme_leave_ind_fake.call_count, 1);
	zassert_equal(zzb_nlme_leave_ind_fake.arg1_val, parent->eui64);
	zassert_equal(zzb_mac_remove_child_fake.arg1_val, PARENT_SHORT);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, parent->eui64));
}

/* The network of a router does not depend on its parent */
ZTEST(zzb_nwk_router, test_no_end_device_duties)
{
	router->nwk.key_pending = true;
	zzb_nlme_set_nwk_key(router, test_key, 0);
	run_stack();
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0, "End Device Timeout Request");

	for (int i = 0; i < CONFIG_ZZB_NWK_PARENT_FAILURES; i++) {
		zzb_mcps_data_conf(router, HANDLE, ZZB_MAC_STATUS_NO_ACK);
	}

	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);
}

ZTEST(zzb_nwk_router, test_reset_stops_the_router)
{
	start();
	zassert_ok(zzb_nlme_permit_joining_req(router, 10));
	associate(NEW_EUI64, CAP_SLEEPY);

	zassert_ok(zzb_nlme_reset_req(router));
	zassert_equal(zzb_mac_stop_parent_fake.call_count, 1);
	zassert_equal(zzb_nlme_permit_joining_req(router, 10), -ENOTCONN);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, NEW_EUI64));
	k_sleep(K_SECONDS(11));
	zassert_equal(zzb_mlme_set_assoc_permit_fake.call_count, 1, "the timer is still running");
}

ZTEST(zzb_nwk_router, test_channel_change_updates_the_beacon)
{
	start();
	zassert_ok(zzb_nlme_set_channel(router, 20, 9));
	zassert_equal(beacon.update_id, 9);
}

ZTEST(zzb_nwk_router, test_router_keeps_its_children_when_it_changes_parent)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_parent(router);

	start();
	associate(NEW_EUI64, CAP_SLEEPY);
	nb->beacon.update_id = 6;
	zzb_nwk_become_child(router, nb);

	zassert_not_null(zzb_nwk_neighbor_find_ext(router, NEW_EUI64));
	zassert_equal(beacon.update_id, 6);
}

/* The parent of a router has capacity for routers */
ZTEST(zzb_nwk_router, test_join_as_a_router)
{
	struct zzb_nwk_beacon coord = {
		.stack_profile = 2,
		.protocol_version = ZZB_NWK_PROTOCOL_VERSION,
		.ed_capacity = true,
		.ext_pan_id = EXT_PAN_ID,
	};

	zassert_ok(zzb_nlme_reset_req(router));
	zassert_ok(zzb_nlme_network_discovery_req(router, BIT(15), 3));
	notify_beacon(router, &coord, PAN_ID, PARENT_SHORT, 15, ZZB_MAC_SF_ASSOC_PERMIT, 200);
	zzb_mlme_scan_conf(router, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_nlme_join_req(router, EXT_PAN_ID, ZZB_NWK_JOIN_ASSOC, 0, 0, CAP_ROUTER,
					false),
		      -ENETUNREACH);
	zassert_equal(zzb_nlme_join_req(router, EXT_PAN_ID, ZZB_NWK_JOIN_ASSOC, 0, 0, CAP_MAINS,
					false),
		      -ENOTSUP, "the role is fixed");

	coord.ed_capacity = false;
	coord.router_capacity = true;
	zassert_ok(zzb_nlme_network_discovery_req(router, BIT(15), 3));
	notify_beacon(router, &coord, PAN_ID, PARENT_SHORT, 15, ZZB_MAC_SF_ASSOC_PERMIT, 200);
	zzb_mlme_scan_conf(router, ZZB_MAC_STATUS_SUCCESS);
	zassert_ok(zzb_nlme_join_req(router, EXT_PAN_ID, ZZB_NWK_JOIN_ASSOC, 0, 0, CAP_ROUTER,
				     false));
	zassert_equal(zzb_mlme_assoc_req_fake.arg3_val, CAP_ROUTER);
	zzb_mlme_assoc_conf(router, CHILD_SHORT, ZZB_MAC_STATUS_SUCCESS);
}

static void *setup(void)
{
	router = test_node(0);
	parent = test_node(1);
	return NULL;
}

static void before(void *fixture)
{
	reset_fakes();
	zzb_mlme_set_beacon_payload_fake.custom_fake = beacon_copy;
	pair_nodes(router, parent);
	router->router = true;
}

static void after(void *fixture)
{
	zzb_nlme_reset_req(router);
	zzb_nwk_addr_map_delete(router);
	router->router = false;
	check_no_buffer_leak();
}

ZTEST_SUITE(zzb_nwk_router, NULL, setup, before, after, NULL);
