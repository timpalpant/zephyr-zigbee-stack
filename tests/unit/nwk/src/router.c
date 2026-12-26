/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/net_buf.h>
#include <zephyr/settings/settings.h>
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

#define NEW_EUI64    0x0102030405060708ULL
#define DEVICE_SHORT 0x3456
#define HANDLE       7

/* Node 0 is the router and the child of node 1 */
static struct zzb_node *router;
static struct zzb_node *parent;

static struct zzb_nwk_beacon beacon;

static void beacon_copy(struct zzb_node *node, const uint8_t *payload, size_t len)
{
	zassert_equal(zzb_nwk_beacon_parse(payload, len, &beacon), ZZB_NWK_BEACON_LEN);
}

static void reset_calls(void)
{
	reset_fakes();
	zzb_mlme_set_beacon_payload_fake.custom_fake = beacon_copy;
}

/* The link status frames have a suite of their own */
static void start(void)
{
	zassert_ok(zzb_nlme_start_router_req(router));
	k_work_cancel_delayable(&router->nwk.link_timer);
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
	router->nwk.nib.depth = 3;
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

	zassert_true(zzb_nwk_addr_in_use(router, CHILD_SHORT, 0), "its own");
	zassert_true(zzb_nwk_addr_in_use(router, PARENT_SHORT, 0));
	zassert_true(zzb_nwk_addr_in_use(router, nb->short_addr, 0));
	zassert_false(zzb_nwk_addr_in_use(router, nb->short_addr, NEW_EUI64));
	zassert_true(zzb_nwk_addr_in_use(router, 0x4321, 0));
	zassert_false(zzb_nwk_addr_in_use(router, 0x4321, NEW_EUI64 + 1));
	zassert_false(zzb_nwk_addr_in_use(router, nb->short_addr ^ 0x5555, 0));
}

ZTEST(zzb_nwk_router, test_frames_to_a_sleepy_child_wait)
{
	struct zzb_nwk_neighbor *sleepy;
	struct zzb_nwk_neighbor *mains;

	zzb_nwk_link_rssi(zzb_nwk_neighbor_parent(router), receive_rssi);
	zzb_nwk_link_assume(zzb_nwk_neighbor_parent(router));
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

/* Node 1 takes the part of a device that the router does not know */
static void make_stranger(void)
{
	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_parent(router));
	zzb_nlme_set_short_addr(parent, DEVICE_SHORT);
	zzb_nwk_save(router);
	start();
}

/* Node 1 sends the request; src and src_ext are the addresses in the NWK header */
static void receive_rejoin_req_from(uint16_t src, uint64_t src_ext, uint8_t capability, bool secure)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SRC_IEEE | (secure ? ZZB_NWK_SECURITY : 0),
		.dst = CHILD_SHORT,
		.src = src,
		.radius = 1,
		.src_ext = src_ext,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_REJOIN_REQ,
		.capability = capability,
	};

	receive_cmd(router, parent, &hdr, &cmd);
}

static void receive_rejoin_req(uint8_t capability, bool secure)
{
	receive_rejoin_req_from(parent->nwk.nib.short_addr, parent->eui64, capability, secure);
}

static void check_rejoin_rsp(int i, uint16_t short_addr, enum zzb_mac_status status, bool secure)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zassert_equal(zzb_mcps_data_req_fake.call_count, i + 1);
	zassert_equal(sent[i].meta.dst.short_addr, DEVICE_SHORT);
	parse_sent_cmd(i, parent, &hdr, &cmd);
	zassert_equal(hdr.flags,
		      ZZB_NWK_SRC_IEEE | ZZB_NWK_DST_IEEE | (secure ? ZZB_NWK_SECURITY : 0));
	zassert_equal(hdr.dst, DEVICE_SHORT);
	zassert_equal(hdr.dst_ext, parent->eui64);
	zassert_equal(hdr.src_ext, router->eui64);
	zassert_equal(hdr.radius, 1);
	zassert_equal(cmd.id, ZZB_NWK_CMD_REJOIN_RSP);
	zassert_equal(cmd.rejoin_rsp.short_addr, short_addr);
	zassert_equal(cmd.rejoin_rsp.status, status);
}

static void check_join_ind(uint16_t short_addr, bool secure)
{
	zassert_equal(zzb_nlme_join_ind_fake.call_count, 1);
	zassert_equal(zzb_nlme_join_ind_fake.arg1_val, short_addr);
	zassert_equal(zzb_nlme_join_ind_fake.arg2_val, parent->eui64);
	zassert_equal(zzb_nlme_join_ind_fake.arg4_val, ZZB_NWK_JOIN_REJOIN);
	zassert_equal(zzb_nlme_join_ind_fake.arg5_val, secure);
}

/* A device that changes its parent keeps its address */
ZTEST(zzb_nwk_router, test_secure_rejoin_of_a_new_child)
{
	struct zzb_nwk_neighbor *nb;

	make_stranger();
	receive_rejoin_req(CAP_SLEEPY, true);

	check_rejoin_rsp(0, DEVICE_SHORT, ZZB_MAC_STATUS_SUCCESS, true);
	zassert_equal(sent[0].meta.flags, ZZB_FRAME_ACK_REQ | ZZB_FRAME_INDIRECT);
	check_join_ind(DEVICE_SHORT, true);
	nb = zzb_nwk_neighbor_find_ext(router, parent->eui64);
	zassert_not_null(nb);
	zassert_equal(nb->relationship, ZZB_NWK_REL_CHILD);
	zassert_equal(nb->short_addr, DEVICE_SHORT);
	zassert_true(nb->in_fc[0] > 0, "the request can be replayed");
	zassert_equal(zzb_mac_add_child_fake.arg1_val, DEVICE_SHORT);
}

/* The trust center decides about the device, and the key it had stays protected from replays */
ZTEST(zzb_nwk_router, test_trust_center_rejoin)
{
	struct zzb_nwk_neighbor *nb;
	uint32_t in_fc;

	make_stranger();
	receive_rejoin_req(CAP_MAINS, true);
	in_fc = zzb_nwk_neighbor_find_ext(router, parent->eui64)->in_fc[0];
	RESET_FAKE(zzb_nlme_join_ind);
	receive_rejoin_req(CAP_MAINS, false);

	check_rejoin_rsp(1, DEVICE_SHORT, ZZB_MAC_STATUS_SUCCESS, false);
	zassert_equal(sent[1].meta.flags, ZZB_FRAME_ACK_REQ);
	check_join_ind(DEVICE_SHORT, false);
	nb = zzb_nwk_neighbor_find_ext(router, parent->eui64);
	zassert_equal(nb->relationship, ZZB_NWK_REL_UNAUTH_CHILD);
	zassert_equal(nb->in_fc[0], in_fc);
}

/* The other device with the address is not sleepy */
ZTEST(zzb_nwk_router, test_rejoin_with_an_address_in_use)
{
	struct zzb_nwk_neighbor *nb;

	make_stranger();
	nb = zzb_nwk_neighbor_add(router, NEW_EUI64, DEVICE_SHORT, ZZB_NWK_REL_CHILD);
	zassert_not_null(nb);
	nb->rx_on_when_idle = true;
	receive_rejoin_req(CAP_SLEEPY, true);

	nb = zzb_nwk_neighbor_find_ext(router, parent->eui64);
	zassert_not_null(nb);
	zassert_not_equal(nb->short_addr, DEVICE_SHORT);
	check_rejoin_rsp(0, nb->short_addr, ZZB_MAC_STATUS_SUCCESS, true);
	zassert_equal(sent[0].meta.flags, ZZB_FRAME_ACK_REQ | ZZB_FRAME_INDIRECT);
}

ZTEST(zzb_nwk_router, test_rejoin_without_capacity)
{
	make_stranger();
	for (int i = 0; i < CONFIG_ZZB_CHILD_COUNT; i++) {
		associate(NEW_EUI64 + i, CAP_MAINS);
	}

	RESET_FAKE(zzb_nlme_join_ind);
	receive_rejoin_req(CAP_MAINS, true);
	check_rejoin_rsp(0, 0xffff, ZZB_MAC_STATUS_PAN_AT_CAPACITY, true);
	zassert_equal(zzb_nlme_join_ind_fake.call_count, 0);
}

/* An unsecured request must not replace the parent */
ZTEST(zzb_nwk_router, test_rejoin_of_the_parent_is_refused)
{
	zzb_nwk_neighbor_parent(router)->short_addr = DEVICE_SHORT;
	zzb_nlme_set_short_addr(parent, DEVICE_SHORT);
	start();
	receive_rejoin_req(CAP_ROUTER, false);

	check_rejoin_rsp(0, 0xffff, ZZB_MAC_STATUS_PAN_ACCESS_DENIED, false);
	zassert_not_null(zzb_nwk_neighbor_parent(router));
	zassert_equal(zzb_nlme_join_ind_fake.call_count, 0);
}

ZTEST(zzb_nwk_router, test_rejoin_request_with_false_addresses_is_dropped)
{
	make_stranger();
	receive_rejoin_req_from(DEVICE_SHORT + 1, parent->eui64, CAP_MAINS, true);
	receive_rejoin_req_from(DEVICE_SHORT, NEW_EUI64, CAP_MAINS, true);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);

	/* The sender of the secured frame before does not count for an unsecured request */
	receive_rejoin_req_from(DEVICE_SHORT, NEW_EUI64, CAP_MAINS, false);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	zassert_not_null(zzb_nwk_neighbor_find_ext(router, NEW_EUI64));
}

ZTEST(zzb_nwk_router, test_rejoin_needs_a_started_router)
{
	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_parent(router));
	receive_rejoin_req(CAP_MAINS, true);
	receive_rejoin_req(CAP_MAINS, false);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

static void check_told_to_rejoin(int i)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zassert_equal(zzb_mcps_data_req_fake.call_count, i + 1);
	zassert_equal(sent[i].meta.dst.short_addr, DEVICE_SHORT);
	zassert_equal(sent[i].meta.flags, ZZB_FRAME_ACK_REQ);
	parse_sent_cmd(i, parent, &hdr, &cmd);
	zassert_equal(hdr.dst, DEVICE_SHORT);
	zassert_equal(hdr.radius, 1);
	zassert_true(hdr.flags & ZZB_NWK_SECURITY);
	zassert_equal(cmd.id, ZZB_NWK_CMD_LEAVE);
	zassert_equal(cmd.leave_options, ZZB_NWK_LEAVE_REQUEST | ZZB_NWK_LEAVE_REJOIN);
}

/* A child that the router has forgotten, by its data requests and by its frames */
ZTEST(zzb_nwk_router, test_unknown_child_is_told_to_rejoin)
{
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_ED_INITIATOR,
		.dst = CHILD_SHORT,
		.src = DEVICE_SHORT,
		.radius = 1,
	};
	const uint8_t payload[] = {0x42};

	make_stranger();
	zzb_mlme_poll_ind(router, DEVICE_SHORT, true);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0, "a frame waits for it");
	zzb_mlme_poll_ind(router, DEVICE_SHORT, false);
	check_told_to_rejoin(0);

	receive_frame(router, parent, &hdr, payload, sizeof(payload));
	check_told_to_rejoin(1);

	/* The child of another router */
	hdr.src = DEVICE_SHORT + 1;
	receive_frame(router, parent, &hdr, payload, sizeof(payload));
	/* A router that is not a neighbor yet */
	hdr.src = DEVICE_SHORT;
	hdr.flags = ZZB_NWK_SECURITY;
	receive_frame(router, parent, &hdr, payload, sizeof(payload));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 0);
}

ZTEST(zzb_nwk_router, test_poll_of_a_child_needs_no_answer)
{
	start();
	zzb_mlme_poll_ind(router, associate(NEW_EUI64, CAP_SLEEPY)->short_addr, false);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

/* Makes node 1 a child of the router with a secure rejoin */
static struct zzb_nwk_neighbor *make_child(uint8_t capability)
{
	make_stranger();
	receive_rejoin_req(capability, true);
	reset_calls();
	return zzb_nwk_neighbor_find_ext(router, parent->eui64);
}

static void receive_ed_timeout_req(uint8_t timeout, uint8_t config)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE | ZZB_NWK_DST_IEEE,
		.dst = CHILD_SHORT,
		.src = DEVICE_SHORT,
		.radius = 1,
		.dst_ext = router->eui64,
		.src_ext = parent->eui64,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ED_TIMEOUT_REQ,
		.ed_timeout_req = {.timeout = timeout, .config = config},
	};

	receive_cmd(router, parent, &hdr, &cmd);
}

static void check_ed_timeout_rsp(int i, uint8_t status)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zassert_equal(zzb_mcps_data_req_fake.call_count, i + 1);
	parse_sent_cmd(i, parent, &hdr, &cmd);
	zassert_equal(hdr.flags, ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE | ZZB_NWK_DST_IEEE);
	zassert_equal(hdr.dst, DEVICE_SHORT);
	zassert_equal(hdr.dst_ext, parent->eui64);
	zassert_equal(hdr.radius, 1);
	zassert_equal(cmd.id, ZZB_NWK_CMD_ED_TIMEOUT_RSP);
	zassert_equal(cmd.ed_timeout_rsp.status, status);
	zassert_equal(cmd.ed_timeout_rsp.parent_info,
		      ZZB_NWK_PARENT_POLL_KEEPALIVE | ZZB_NWK_PARENT_ED_TIMEOUT_KEEPALIVE);
}

static bool is_known(uint64_t ext_addr)
{
	return zzb_nwk_neighbor_find_ext(router, ext_addr) != NULL;
}

/* 10 s for timeout 0; each data request and each request starts it again */
ZTEST(zzb_nwk_router, test_child_ages_after_its_timeout)
{
	make_child(CAP_SLEEPY);
	receive_ed_timeout_req(0, 0);
	check_ed_timeout_rsp(0, ZZB_NWK_ED_TIMEOUT_SUCCESS);
	zassert_equal(sent[0].meta.flags, ZZB_FRAME_ACK_REQ | ZZB_FRAME_INDIRECT);

	k_sleep(K_SECONDS(9));
	zzb_mlme_poll_ind(router, DEVICE_SHORT, true);
	k_sleep(K_SECONDS(9));
	receive_ed_timeout_req(0, 0);
	k_sleep(K_SECONDS(9));
	zassert_true(is_known(parent->eui64));
	k_sleep(K_SECONDS(2));
	zassert_false(is_known(parent->eui64));
	zassert_equal(zzb_mac_remove_child_fake.arg1_val, DEVICE_SHORT);
	zassert_equal(zzb_nlme_child_leave_ind_fake.call_count, 0, "it can be on another parent");
}

/* nwkEndDeviceTimeoutDefault, 256 minutes, for a child that sends no request */
ZTEST(zzb_nwk_router, test_default_timeout)
{
	make_child(CAP_MAINS);
	k_sleep(K_MINUTES(255));
	zassert_true(is_known(parent->eui64));
	k_sleep(K_MINUTES(2));
	zassert_false(is_known(parent->eui64));
}

ZTEST(zzb_nwk_router, test_invalid_timeout_request)
{
	struct zzb_nwk_neighbor *nb = make_child(CAP_MAINS);

	receive_ed_timeout_req(15, 0);
	check_ed_timeout_rsp(0, ZZB_NWK_ED_TIMEOUT_INCORRECT_VALUE);
	receive_ed_timeout_req(0, 1);
	check_ed_timeout_rsp(1, ZZB_NWK_ED_TIMEOUT_INCORRECT_VALUE);
	zassert_equal(nb->timeout, ZZB_NWK_ED_TIMEOUT_DEFAULT);

	nb->device_type = ZZB_NWK_DEVICE_ROUTER;
	receive_ed_timeout_req(0, 0);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2, "a router has no timeout");
}

ZTEST(zzb_nwk_router, test_router_child_does_not_age)
{
	make_child(CAP_ROUTER);
	k_sleep(K_MINUTES(300));
	zassert_true(is_known(parent->eui64));
}

/* A device that does not get the network key; its data requests do not keep its entry */
ZTEST(zzb_nwk_router, test_unauthenticated_child_is_removed)
{
	uint16_t addr;

	start();
	addr = associate(NEW_EUI64, CAP_SLEEPY)->short_addr;
	associate(NEW_EUI64 + 1, CAP_ROUTER);
	k_sleep(K_SECONDS(55));
	zzb_mlme_poll_ind(router, addr, false);
	zassert_true(is_known(NEW_EUI64));
	k_sleep(K_SECONDS(10));
	zassert_false(is_known(NEW_EUI64));
	zassert_false(is_known(NEW_EUI64 + 1));
}

static void check_child_leave_ind(uint16_t short_addr, bool rejoin)
{
	zassert_equal(zzb_nlme_child_leave_ind_fake.call_count, 1);
	zassert_equal(zzb_nlme_child_leave_ind_fake.arg1_val, short_addr);
	zassert_equal(zzb_nlme_child_leave_ind_fake.arg2_val, parent->eui64);
	zassert_equal(zzb_nlme_child_leave_ind_fake.arg3_val, rejoin);
	zassert_equal(zzb_nlme_leave_ind_fake.call_count, 0);
}

/* A child that leaves reports it; one that does not is removed after 10 s */
ZTEST(zzb_nwk_router, test_remove_child)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zassert_equal(zzb_nlme_remove_child_req(router, parent->eui64, false), -ENOTCONN);
	make_child(CAP_SLEEPY);
	zassert_equal(zzb_nlme_remove_child_req(router, NEW_EUI64, false), -ENOENT);

	zassert_ok(zzb_nlme_remove_child_req(router, parent->eui64, false));
	zassert_equal(sent[0].meta.flags, ZZB_FRAME_ACK_REQ | ZZB_FRAME_INDIRECT);
	parse_sent_cmd(0, parent, &hdr, &cmd);
	zassert_equal(hdr.dst, DEVICE_SHORT);
	zassert_equal(cmd.id, ZZB_NWK_CMD_LEAVE);
	zassert_equal(cmd.leave_options, ZZB_NWK_LEAVE_REQUEST);

	k_sleep(K_SECONDS(8));
	zzb_mlme_poll_ind(router, DEVICE_SHORT, true);
	zassert_true(is_known(parent->eui64));
	zassert_equal(zzb_nlme_child_leave_ind_fake.call_count, 0);
	k_sleep(K_SECONDS(3));
	zassert_false(is_known(parent->eui64));
	check_child_leave_ind(DEVICE_SHORT, false);
}

/* R22 3.6.1.10.2: a child without the network key gets no leave command */
ZTEST(zzb_nwk_router, test_remove_unauthenticated_child)
{
	start();
	associate(NEW_EUI64, CAP_SLEEPY);
	zassert_ok(zzb_nlme_remove_child_req(router, NEW_EUI64, false));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
	zassert_false(is_known(NEW_EUI64));
	zassert_equal(zzb_nlme_child_leave_ind_fake.call_count, 0);
}

static int reboot(void)
{
	int err = nwk_reboot();

	zzb_mlme_set_beacon_payload_fake.custom_fake = beacon_copy;
	return err;
}

/* Children with the network key are known after a restart, with their whole timeout to go */
ZTEST(zzb_nwk_router, test_children_survive_a_restart)
{
	struct zzb_nwk_neighbor *nb;

	router->nwk.nib.depth = 4;
	make_child(CAP_SLEEPY);
	associate(NEW_EUI64, CAP_SLEEPY);
	receive_ed_timeout_req(0, 0);
	k_sleep(K_SECONDS(8));

	zassert_ok(reboot());
	nb = zzb_nwk_neighbor_find_ext(router, parent->eui64);
	zassert_not_null(nb);
	zassert_equal(nb->relationship, ZZB_NWK_REL_CHILD);
	zassert_equal(nb->short_addr, DEVICE_SHORT);
	zassert_equal(nb->capability, CAP_SLEEPY);
	zassert_equal(nb->device_type, ZZB_NWK_DEVICE_END_DEVICE);
	zassert_equal(zzb_mac_add_child_fake.call_count, 1);
	zassert_equal(zzb_mac_add_child_fake.arg1_val, DEVICE_SHORT);
	zassert_false(is_known(NEW_EUI64), "it has no network key");
	zassert_false(nb->alive);
	zzb_mlme_poll_ind(router, DEVICE_SHORT, true);
	zassert_true(nb->alive);

	start();
	zassert_equal(beacon.depth, 4);
	k_sleep(K_SECONDS(8));
	zassert_true(is_known(parent->eui64));
	k_sleep(K_SECONDS(3));
	zassert_false(is_known(parent->eui64));

	zassert_ok(reboot());
	zassert_false(is_known(parent->eui64), "the record still has it");
}

ZTEST(zzb_nwk_router, test_authenticated_child_is_saved)
{
	make_stranger();
	receive_rejoin_req(CAP_MAINS, false);
	zassert_ok(reboot());
	zassert_false(is_known(parent->eui64));

	start();
	receive_rejoin_req(CAP_MAINS, false);
	receive_ed_timeout_req(ZZB_NWK_ED_TIMEOUT_DEFAULT, 0);
	zassert_ok(reboot());
	zassert_true(is_known(parent->eui64));
}

ZTEST(zzb_nwk_router, test_router_records)
{
	uint8_t rec[16];

	make_child(CAP_MAINS);
	zassert_equal(load_record("nwk/router", rec, sizeof(rec)), 14);
	router->router = false;
	zassert_ok(reboot());
	zassert_false(is_known(parent->eui64), "an end device has no children");

	router->router = true;
	zassert_ok(settings_save_one("zzb/0/nwk/router", rec, 13));
	zassert_equal(reboot(), -EINVAL);

	zassert_ok(zzb_nlme_reset_req(router));
	zassert_equal(load_record("nwk/router", rec, sizeof(rec)), 0);
}

/* All neighbors hear a router that leaves */
ZTEST(zzb_nwk_router, test_router_leaves_by_broadcast)
{
	start();
	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_parent(router));
	zassert_ok(zzb_nlme_leave_req(router, false));
	zassert_equal(sent[0].meta.dst.short_addr, 0xffff);
	zassert_equal(sent[0].meta.flags, 0);

	mcps_data_conf(router, sent[0].meta.handle, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_nlme_leave_conf_fake.call_count, 1);
	zassert_equal(zzb_mac_stop_parent_fake.call_count, 1);
}

/* A router stays on the network without its parent */
ZTEST(zzb_nwk_router, test_parent_leaves)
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

	receive_cmd(router, parent, &hdr, &cmd);
	zassert_is_null(zzb_nwk_neighbor_parent(router));
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);

	zassert_ok(reboot());
	zassert_equal(router->nwk.nib.short_addr, CHILD_SHORT);
	zassert_equal(router->nwk.nib.ext_pan_id, EXT_PAN_ID);
	zassert_is_null(zzb_nwk_neighbor_parent(router));
	start();
}

static void receive_leave(uint16_t dst, uint8_t options)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = dst,
		.src = PARENT_SHORT,
		.radius = 1,
		.src_ext = parent->eui64,
	};
	const struct zzb_nwk_cmd cmd = {.id = ZZB_NWK_CMD_LEAVE, .leave_options = options};

	receive_cmd(router, parent, &hdr, &cmd);
}

ZTEST(zzb_nwk_router, test_child_leaves)
{
	zzb_nwk_neighbor_parent(router)->relationship = ZZB_NWK_REL_CHILD;
	receive_leave(0xfffd, ZZB_NWK_LEAVE_REJOIN);

	check_child_leave_ind(PARENT_SHORT, true);
	zassert_equal(zzb_mac_remove_child_fake.arg1_val, PARENT_SHORT);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, parent->eui64));
}

/* R22 3.6.1.10.3.1 step 2: a router leaves on the request of any neighbor */
ZTEST(zzb_nwk_router, test_leave_request_from_a_neighbor)
{
	zzb_nwk_neighbor_parent(router)->relationship = ZZB_NWK_REL_SIBLING;
	receive_leave(0xfffd, ZZB_NWK_LEAVE_REQUEST);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0, "a broadcast request");

	receive_leave(CHILD_SHORT, ZZB_NWK_LEAVE_REQUEST);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	mcps_data_conf(router, sent[0].meta.handle, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_nlme_leave_ind_fake.call_count, 1);
	zassert_equal(zzb_nlme_leave_ind_fake.arg1_val, 0);
}

/* The network of a router does not depend on its parent */
ZTEST(zzb_nwk_router, test_no_end_device_duties)
{
	router->nwk.key_pending = true;
	zzb_nlme_set_nwk_key(router, test_key, 0);
	run_stack();
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0, "End Device Timeout Request");

	for (int i = 0; i < CONFIG_ZZB_NWK_PARENT_FAILURES; i++) {
		mcps_data_conf(router, HANDLE, ZZB_MAC_STATUS_NO_ACK);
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
	nb->beacon.depth = 2;
	zzb_nwk_become_child(router, nb);

	zassert_not_null(zzb_nwk_neighbor_find_ext(router, NEW_EUI64));
	zassert_equal(beacon.update_id, 6);
	zassert_equal(beacon.depth, 3);

	nb->beacon.depth = ZZB_NWK_MAX_DEPTH;
	zzb_nwk_become_child(router, nb);
	zassert_equal(beacon.depth, ZZB_NWK_MAX_DEPTH);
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
	reset_calls();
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
