/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include "common/node.h"
#include "fakes.h"
#include "mesh.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

#define ROUTER_A_EUI64 0x0102030405060701ULL
#define ROUTER_A       0x4001
#define CHILD_EUI64    0x0102030405060703ULL
#define OTHER_EUI64    0x0102030405060770ULL
#define FAR            0x7000
#define RX_ON_IDLE     0xfffd

/* nwkcMaxBroadcastJitter */
#define JITTER_MS 64

/* Node 0 is the router and the child of the coordinator 0x0000. Node 1 plays its neighbors. */
static struct zzb_node *router;
static struct zzb_node *sender;

static const uint8_t payload[] = {0x40, 0x01};

static void receive_from_a(const struct zzb_nwk_hdr *hdr)
{
	play_neighbor(sender, ROUTER_A_EUI64, ROUTER_A);
	receive_frame(router, sender, hdr, payload, sizeof(payload));
}

static void receive_report(uint16_t addr, uint8_t seq, uint8_t radius)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = RX_ON_IDLE,
		.src = ROUTER_A,
		.src_ext = ROUTER_A_EUI64,
		.radius = radius,
		.seq = seq,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_NWK_STATUS,
		.nwk_status = {.code = ZZB_NWK_CODE_ADDR_CONFLICT, .has_addr = true, .addr = addr},
	};

	play_neighbor(sender, ROUTER_A_EUI64, ROUTER_A);
	receive_cmd(router, sender, &hdr, &cmd);
}

static void receive_conflict(uint16_t addr)
{
	receive_report(addr, 0, 1);
}

/* Sent frame i tells all devices of a conflict on addr */
static void check_report(int i, uint16_t addr)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zassert_true(i < zzb_mcps_data_req_fake.call_count);
	parse_sent_cmd(i, sender, &hdr, &cmd);
	zassert_equal(sent[i].meta.dst.short_addr, 0xffff);
	zassert_equal(hdr.dst, RX_ON_IDLE);
	zassert_equal(hdr.src, router->nwk.nib.short_addr);
	zassert_equal(hdr.src_ext, NODE_EUI64);
	zassert_equal(cmd.id, ZZB_NWK_CMD_NWK_STATUS);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_ADDR_CONFLICT);
	zassert_equal(cmd.nwk_status.addr, addr);
}

static void check_new_address(void)
{
	uint16_t addr = router->nwk.nib.short_addr;

	uint8_t rec[ZZB_BUF_SIZE];

	zassert_not_equal(addr, CHILD_SHORT);
	zassert_true(load_record("nwk/net", rec, sizeof(rec)) > 0);
	zassert_equal(sys_get_le16(rec + NET_SHORT_ADDR), addr);
	zassert_equal(zzb_mlme_set_short_addr_fake.arg1_val, addr);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 1);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.arg1_val, ZZB_NWK_CODE_ADDR_UPDATE);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.arg2_val, addr);
}

/* R22 3.6.1.9.3: a router takes a new address by itself */
ZTEST(zzb_nwk_addr_conflict, test_frame_for_another_device)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_DST_IEEE,
		.dst = CHILD_SHORT,
		.src = FAR,
		.radius = 5,
		.dst_ext = OTHER_EUI64,
	};

	receive_from_a(&hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 0);
	check_new_address();
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_report(0, CHILD_SHORT);
}

ZTEST(zzb_nwk_addr_conflict, test_conflict_command)
{
	receive_conflict(FAR);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);
	receive_conflict(CHILD_SHORT);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0, "a repetition of the frame");
	router->nwk.btt[0].expires = 0;
	receive_conflict(CHILD_SHORT);
	check_new_address();
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0, "the network knows the conflict");
}

/* R22 3.6.1.9.2: not in the first 9 s, when an earlier broadcast of the node can still arrive */
ZTEST(zzb_nwk_addr_conflict, test_broadcast_from_the_own_address)
{
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY,
		.dst = RX_ON_IDLE,
		.src = CHILD_SHORT,
		.radius = 5,
		.seq = 1,
	};

	receive_from_a(&hdr);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);
	k_msleep(ZZB_NWK_BROADCAST_DELIVERY_MS);
	hdr.seq = 2;
	receive_from_a(&hdr);
	check_new_address();
	k_msleep(JITTER_MS);
	check_report(0, CHILD_SHORT);
}

/* The parent gives its end device child a new address with a rejoin response */
ZTEST(zzb_nwk_addr_conflict, test_conflict_on_a_child)
{
	struct zzb_nwk_neighbor *child = add_child(router, CHILD_EUI64, 0);
	uint16_t old = child->short_addr;
	uint8_t rec[ZZB_BUF_SIZE];
	int len = load_record("nwk/router", rec, sizeof(rec));
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	receive_conflict(old);
	zassert_true(load_record("nwk/router", rec, sizeof(rec)) > len, "the child is saved");
	zassert_not_equal(child->short_addr, old);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	parse_sent_cmd(0, sender, &hdr, &cmd);
	zassert_equal(sent[0].meta.dst.short_addr, old);
	zassert_true(sent[0].meta.flags & ZZB_FRAME_INDIRECT);
	zassert_equal(hdr.dst, old);
	zassert_equal(hdr.dst_ext, CHILD_EUI64);
	zassert_true(hdr.flags & ZZB_NWK_SECURITY);
	zassert_equal(cmd.id, ZZB_NWK_CMD_REJOIN_RSP);
	zassert_equal(cmd.rejoin_rsp.short_addr, child->short_addr);
	zassert_equal(cmd.rejoin_rsp.status, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_mac_remove_child_fake.arg1_val, old);
	zassert_equal(zzb_mac_add_child_fake.arg1_val, child->short_addr);
	zassert_equal(router->nwk.nib.short_addr, CHILD_SHORT);
}

ZTEST(zzb_nwk_addr_conflict, test_conflict_on_a_child_with_its_receiver_on)
{
	struct zzb_nwk_neighbor *child = add_child(router, CHILD_EUI64, ZZB_NWK_CAP_RX_ON_IDLE);
	uint16_t old = child->short_addr;

	receive_conflict(old);
	zassert_not_equal(child->short_addr, old);
	zassert_equal(sent[0].meta.flags, ZZB_FRAME_ACK_REQ);
	zassert_equal(zzb_mac_add_child_fake.call_count, 0);
}

static void annce(uint16_t short_addr, uint64_t ext_addr)
{
	zzb_nwk_verify_addr(router, short_addr, ext_addr);
}

/* Two users of the address of a neighbor; the report of another router ends the own one */
ZTEST(zzb_nwk_addr_conflict, test_conflict_elsewhere)
{
	annce(ROUTER_A, ROUTER_A_EUI64);
	annce(CHILD_SHORT, NODE_EUI64);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);

	annce(ROUTER_A, OTHER_EUI64);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_report(0, ROUTER_A);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);

	k_msleep(2000);
	reset_fakes();
	annce(ROUTER_A, OTHER_EUI64);
	receive_conflict(ROUTER_A);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

/* One report per address, and only the same address cancels it */
ZTEST(zzb_nwk_addr_conflict, test_reports_of_two_conflicts)
{
	annce(ROUTER_A, OTHER_EUI64);
	annce(ROUTER_A, OTHER_EUI64);
	annce(PARENT_SHORT, OTHER_EUI64);
	receive_conflict(FAR);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
}

/* The router relays the reports of others */
ZTEST(zzb_nwk_addr_conflict, test_relayed_report_is_not_cancelled)
{
	receive_report(FAR, 1, 5);
	receive_report(FAR, 2, 5);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
}

ZTEST(zzb_nwk_addr_conflict, test_neighbor_without_ieee_address)
{
	zzb_nwk_neighbor_find_short(router, ROUTER_A)->ext_addr = 0;
	annce(ROUTER_A, OTHER_EUI64);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

ZTEST(zzb_nwk_addr_conflict, test_own_source_address_with_another_ieee_address)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = PARENT_SHORT,
		.src = CHILD_SHORT,
		.radius = 1,
		.src_ext = OTHER_EUI64,
	};

	receive_from_a(&hdr);
	check_new_address();
}

/* R22 3.6.1.9: a broadcast that shows a conflict is discarded */
ZTEST(zzb_nwk_addr_conflict, test_broadcast_with_a_conflict)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = RX_ON_IDLE,
		.src = PARENT_SHORT,
		.radius = 5,
		.src_ext = OTHER_EUI64,
	};

	receive_from_a(&hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 0);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_report(0, PARENT_SHORT);
}

/* A device that rejoins can use an address of another one until it has the response */
ZTEST(zzb_nwk_addr_conflict, test_rejoin_from_the_address_of_a_neighbor)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = CHILD_SHORT,
		.src = ROUTER_A,
		.radius = 1,
		.src_ext = CHILD_EUI64,
	};
	const struct zzb_nwk_cmd cmd = {.id = ZZB_NWK_CMD_REJOIN_REQ};

	play_neighbor(sender, CHILD_EUI64, ROUTER_A);
	receive_cmd(router, sender, &hdr, &cmd);
	zassert_not_null(zzb_nwk_neighbor_find_ext(router, CHILD_EUI64));
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1, "the response only");
}

ZTEST(zzb_nwk_addr_conflict, test_source_address_of_a_neighbor)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = CHILD_SHORT,
		.src = PARENT_SHORT,
		.radius = 5,
		.src_ext = OTHER_EUI64,
	};

	receive_from_a(&hdr);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_report(0, PARENT_SHORT);
}

/* Device_annce of a child from a new address, and of a neighbor that has changed its address */
ZTEST(zzb_nwk_addr_conflict, test_known_device_with_a_new_address)
{
	uint16_t old = add_child(router, CHILD_EUI64, 0)->short_addr;

	annce(old, CHILD_EUI64);
	zassert_not_null(zzb_nwk_neighbor_find_ext(router, CHILD_EUI64));
	annce(FAR, CHILD_EUI64);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, CHILD_EUI64));

	annce(FAR, ROUTER_A_EUI64);
	zassert_equal(zzb_nwk_neighbor_find_ext(router, ROUTER_A_EUI64)->short_addr, FAR);
}

static void *setup(void)
{
	router = test_node(0);
	sender = test_node(1);
	return NULL;
}

static void before(void *fixture)
{
	reset_fakes();
	start_router(router, sender);
	add_router(router, ROUTER_A_EUI64, ROUTER_A);
	zzb_mlme_set_short_addr_fake.call_count = 0;
}

static void after(void *fixture)
{
	play_neighbor(sender, SENDER_EUI64, PARENT_SHORT);
	zzb_nlme_reset_req(router);
	router->router = false;
	check_no_buffer_leak();
}

ZTEST_SUITE(zzb_nwk_addr_conflict, NULL, setup, before, after, NULL);
