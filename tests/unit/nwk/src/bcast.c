/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/ztest.h>

#include "common/node.h"
#include "fakes.h"
#include "mesh.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

#define ROUTER_A_EUI64 0x0102030405060701ULL
#define ROUTER_A       0x4001
#define ROUTER_B_EUI64 0x0102030405060702ULL
#define ROUTER_B       0x4002
#define SLEEPY_EUI64   0x0102030405060703ULL
#define ORIGIN         0x7000
#define ALL_DEVICES    0xffff
#define RX_ON_IDLE     0xfffd
#define GROUP          0x0002

#define NON_MEMBER ZZB_NWK_MCAST_NON_MEMBER
#define MEMBER     ZZB_NWK_MCAST_MEMBER

/* nwkcMaxBroadcastJitter and nwkPassiveAckTimeout */
#define JITTER_MS  64
#define TIMEOUT_MS 500

/* Node 0 is the router and the child of the coordinator 0x0000. Node 1 plays its neighbors. */
static struct zzb_node *router;
static struct zzb_node *sender;

static const uint8_t payload[] = {0x08, 0x01, 0x02, 0x03};

static struct zzb_nwk_hdr broadcast(uint16_t dst, uint8_t seq)
{
	return (struct zzb_nwk_hdr){
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY,
		.dst = dst,
		.src = ORIGIN,
		.radius = 5,
		.seq = seq,
	};
}

static void receive_from(uint64_t eui64, uint16_t short_addr, const struct zzb_nwk_hdr *hdr)
{
	play_neighbor(sender, eui64, short_addr);
	receive_frame(router, sender, hdr, payload, sizeof(payload));
}

/* Checks sent frame i as a relay of hdr to the MAC destination mac_dst */
static void check_relay(int i, const struct zzb_nwk_hdr *hdr, uint16_t mac_dst)
{
	uint8_t data[ZZB_BUF_SIZE];
	struct zzb_nwk_hdr relayed;
	size_t len = parse_sent_data(i, sender, &relayed, data);

	zassert_equal(relayed.type, ZZB_NWK_FRAME_DATA);
	zassert_equal(relayed.flags, hdr->flags & ~ZZB_NWK_ED_INITIATOR);
	zassert_equal(relayed.dst, hdr->dst);
	zassert_equal(relayed.src, hdr->src);
	zassert_equal(relayed.seq, hdr->seq);
	zassert_equal(relayed.radius, hdr->radius - 1);
	zassert_equal(len, sizeof(payload));
	zassert_mem_equal(data, payload, len);
	zassert_equal(sent[i].meta.dst.short_addr, mac_dst);
	zassert_equal(sent[i].meta.flags,
		      mac_dst == 0xffff ? 0 : ZZB_FRAME_ACK_REQ | ZZB_FRAME_INDIRECT);
	zassert_true(sent[i].meta.handle >= ZZB_NWK_CMD_HANDLE);
}

/* R22 3.6.5: delivered at once, relayed after the jitter until every router has relayed it */
ZTEST(zzb_nwk_bcast, test_relay)
{
	const struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, 1);

	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	zassert_equal(zzb_nlde_data_ind_fake.arg2_val, RX_ON_IDLE);
	zassert_equal(zzb_nlde_data_ind_fake.arg3_val, ORIGIN);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);

	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_relay(0, &hdr, 0xffff);

	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	receive_from(ROUTER_B_EUI64, ROUTER_B, &hdr);
	k_msleep(4 * TIMEOUT_MS);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
}

/* nwkMaxBroadcastRetries, with a new frame counter each time */
ZTEST(zzb_nwk_bcast, test_retries_without_passive_ack)
{
	const struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, 2);

	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	k_msleep(JITTER_MS + TIMEOUT_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	k_msleep(TIMEOUT_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);
	k_msleep(4 * TIMEOUT_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);
	for (int i = 0; i < 3; i++) {
		check_relay(i, &hdr, 0xffff);
	}
}

/* A neighbor whose link does not work in both directions is not waited for */
ZTEST(zzb_nwk_bcast, test_no_wait_for_a_link_that_is_down)
{
	const struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, 3);

	zzb_nwk_neighbor_find_short(router, ROUTER_B)->out_cost = 0;
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	k_msleep(JITTER_MS + 4 * TIMEOUT_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
}

ZTEST(zzb_nwk_bcast, test_radius_ends)
{
	struct zzb_nwk_hdr hdr = broadcast(ALL_DEVICES, 4);

	hdr.radius = 1;
	add_child(router, SLEEPY_EUI64, 0);
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

/* A sleepy child gets broadcasts to 0xffff as unicast, except its own */
ZTEST(zzb_nwk_bcast, test_sleepy_children)
{
	uint16_t child = add_child(router, SLEEPY_EUI64, 0)->short_addr;
	uint16_t other = add_child(router, SLEEPY_EUI64 + 1, 0)->short_addr;
	struct zzb_nwk_hdr hdr = broadcast(ALL_DEVICES, 5);

	add_child(router, SLEEPY_EUI64 + 2, ZZB_NWK_CAP_RX_ON_IDLE);
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	check_relay(0, &hdr, child);
	check_relay(1, &hdr, other);
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	receive_from(ROUTER_B_EUI64, ROUTER_B, &hdr);
	k_msleep(JITTER_MS + TIMEOUT_MS);

	reset_fakes();
	hdr.src = child;
	hdr.flags |= ZZB_NWK_ED_INITIATOR;
	receive_from(SLEEPY_EUI64, child, &hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_relay(0, &hdr, other);
	k_msleep(JITTER_MS);
	check_relay(1, &hdr, 0xffff);

	reset_fakes();
	hdr = broadcast(RX_ON_IDLE, 6);
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

static void send_broadcast(uint8_t handle)
{
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	zassert_not_null(buf);
	net_buf_reserve(buf, ZZB_NLDE_HEADROOM);
	net_buf_add_mem(buf, payload, sizeof(payload));
	zzb_frame_meta(buf)->handle = handle;
	zassert_ok(zzb_nlde_data_req(router, buf, RX_ON_IDLE, 0, true));
}

/* The neighbors that relay the frame acknowledge it; only the first transmission has a confirm */
ZTEST(zzb_nwk_bcast, test_own_broadcast)
{
	struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, router->nwk.nib.seq);

	hdr.src = CHILD_SHORT;
	hdr.radius = ZZB_NWK_DEFAULT_RADIUS + 1;
	send_broadcast(3);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	zassert_equal(sent[0].meta.handle, 3);
	zassert_equal(sent[0].meta.dst.short_addr, 0xffff);
	zassert_equal(sent[0].meta.flags, 0);

	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	k_msleep(TIMEOUT_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	check_relay(1, &hdr, 0xffff);
	receive_from(ROUTER_B_EUI64, ROUTER_B, &hdr);
	k_msleep(TIMEOUT_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 0);
}

/* A router drops a new broadcast without a free record; records end after 9 s */
ZTEST(zzb_nwk_bcast, test_full_table)
{
	struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, 0);

	hdr.radius = 1;
	for (int i = 0; i < CONFIG_ZZB_NWK_BTT_COUNT; i++) {
		hdr.seq = i;
		receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	}

	zassert_equal(zzb_nlde_data_ind_fake.call_count, CONFIG_ZZB_NWK_BTT_COUNT);
	hdr.seq++;
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, CONFIG_ZZB_NWK_BTT_COUNT);

	k_msleep(ZZB_NWK_BROADCAST_DELIVERY_MS);
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, CONFIG_ZZB_NWK_BTT_COUNT + 1);
}

/* A burst does not take the buffers of reception */
ZTEST(zzb_nwk_bcast, test_burst)
{
	struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, 0);

	/* The confirms free the buffers in a real MAC; here only the stored frames count */
	for (int i = 0; i < CONFIG_ZZB_NWK_BTT_COUNT; i++) {
		hdr.seq = i;
		receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	}

	zassert_equal(zzb_nlde_data_ind_fake.call_count, CONFIG_ZZB_NWK_BTT_COUNT);
	k_msleep(JITTER_MS);
	zassert_between_inclusive(zzb_mcps_data_req_fake.call_count, 8, 16);
	zzb_nlme_reset_req(router);
}

/* R22 3.6.2.3: a frame of an end device child from another router tells that the child has moved */
ZTEST(zzb_nwk_bcast, test_moved_child)
{
	uint16_t child = add_child(router, SLEEPY_EUI64, 0)->short_addr;
	struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, 7);

	hdr.src = child;
	receive_from(SLEEPY_EUI64, child, &hdr);
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	zassert_not_null(zzb_nwk_neighbor_find_short(router, child), "relayed for this router");

	hdr.seq++;
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	zassert_is_null(zzb_nwk_neighbor_find_short(router, child));
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 2);
}

/* A router child has several neighbors that relay its frames */
ZTEST(zzb_nwk_bcast, test_relayed_broadcast_of_a_router_child)
{
	uint16_t child = add_child(router, SLEEPY_EUI64,
				   ZZB_NWK_CAP_ROUTER | ZZB_NWK_CAP_RX_ON_IDLE)->short_addr;
	struct zzb_nwk_hdr hdr = broadcast(RX_ON_IDLE, 7);

	hdr.src = child;
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	zassert_not_null(zzb_nwk_neighbor_find_short(router, child));
}

static uint8_t mcast_ctrl(uint8_t mode, uint8_t radius, uint8_t max_radius)
{
	return FIELD_PREP(ZZB_NWK_MCAST_MODE, mode) | FIELD_PREP(ZZB_NWK_MCAST_RADIUS, radius) |
	       FIELD_PREP(ZZB_NWK_MCAST_MAX_RADIUS, max_radius);
}

static struct zzb_nwk_hdr multicast(uint8_t seq, uint8_t ctrl)
{
	struct zzb_nwk_hdr hdr = broadcast(GROUP, seq);

	hdr.flags |= ZZB_NWK_MULTICAST;
	hdr.mcast_ctrl = ctrl;
	return hdr;
}

/* Checks that the router relays hdr with the control field ctrl, or not at all if ctrl is 0 */
static void check_multicast(const struct zzb_nwk_hdr *hdr, uint8_t ctrl)
{
	uint8_t data[ZZB_BUF_SIZE];
	struct zzb_nwk_hdr relayed;

	zzb_nlde_data_ind_fake.call_count = 0;
	zzb_mcps_data_req_fake.call_count = 0;
	receive_from(ROUTER_A_EUI64, ROUTER_A, hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	k_msleep(JITTER_MS);
	if (ctrl == 0) {
		zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
		return;
	}

	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_relay(0, hdr, 0xffff);

	/* nwkMaxBroadcastRetries transmissions, without a passive acknowledgement */
	receive_from(SENDER_EUI64, PARENT_SHORT, hdr);
	receive_from(ROUTER_B_EUI64, ROUTER_B, hdr);
	k_msleep(4 * TIMEOUT_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	parse_sent_data(1, sender, &relayed, data);
	zassert_equal(relayed.mcast_ctrl, ctrl);
}

/* R22 3.6.6.3 and 3.6.6.4: a member relays in member mode and restores NonmemberRadius */
ZTEST(zzb_nwk_bcast, test_multicast_of_a_member)
{
	struct zzb_nwk_hdr hdr = multicast(7, mcast_ctrl(MEMBER, 0, 3));

	zzb_nlme_group_member_fake.return_val = true;
	check_multicast(&hdr, mcast_ctrl(MEMBER, 3, 3));
	zassert_equal(zzb_nlme_group_member_fake.arg1_val, GROUP);

	hdr = multicast(8, mcast_ctrl(NON_MEMBER, 1, 2));
	check_multicast(&hdr, mcast_ctrl(MEMBER, 2, 2));
}

/* NonmemberRadius counts the hops through other routers, and 7 has no limit */
ZTEST(zzb_nwk_bcast, test_multicast_of_another_group)
{
	struct zzb_nwk_hdr hdr = multicast(9, mcast_ctrl(MEMBER, 2, 3));

	check_multicast(&hdr, mcast_ctrl(MEMBER, 1, 3));
	hdr = multicast(10, mcast_ctrl(MEMBER, 7, 7));
	check_multicast(&hdr, mcast_ctrl(MEMBER, 7, 7));
	hdr = multicast(11, mcast_ctrl(MEMBER, 1, 3));
	check_multicast(&hdr, 0);

	/* A frame whose NonmemberRadius is 0 leaves no record */
	hdr = multicast(12, mcast_ctrl(MEMBER, 0, 3));
	check_multicast(&hdr, 0);
	hdr.mcast_ctrl = mcast_ctrl(MEMBER, 3, 3);
	check_multicast(&hdr, mcast_ctrl(MEMBER, 2, 3));

	/* The record of the frame before it is still there */
	hdr.seq = 11;
	receive_from(ROUTER_A_EUI64, ROUTER_A, &hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);

	/* The router has no route to a member */
	hdr = multicast(13, mcast_ctrl(NON_MEMBER, 3, 3));
	check_multicast(&hdr, 0);
}

/* R22 3.6.6: only data frames are multicast */
ZTEST(zzb_nwk_bcast, test_multicast_command)
{
	static const uint8_t leave[] = {ZZB_NWK_CMD_LEAVE, 0x00};
	struct zzb_nwk_hdr hdr = multicast(15, mcast_ctrl(MEMBER, 7, 7));

	hdr.type = ZZB_NWK_FRAME_CMD;
	play_neighbor(sender, ROUTER_A_EUI64, ROUTER_A);
	receive_frame(router, sender, &hdr, leave, sizeof(leave));
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

ZTEST(zzb_nwk_bcast, test_multicast_radius_ends)
{
	struct zzb_nwk_hdr hdr = multicast(14, mcast_ctrl(MEMBER, 7, 7));

	hdr.radius = 1;
	check_multicast(&hdr, 0);
}

ZTEST(zzb_nwk_bcast, test_other_broadcast_addresses)
{
	struct zzb_nwk_hdr hdr = broadcast(0xfffc, 8);

	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	hdr = broadcast(0xfffb, 9);
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	hdr = broadcast(0xfff9, 10);
	receive_from(SENDER_EUI64, PARENT_SHORT, &hdr);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	k_msleep(JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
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
	add_router(router, ROUTER_B_EUI64, ROUTER_B);
}

static void after(void *fixture)
{
	play_neighbor(sender, SENDER_EUI64, PARENT_SHORT);
	zzb_nlme_reset_req(router);
	router->router = false;
	check_no_buffer_leak();
}

ZTEST_SUITE(zzb_nwk_bcast, NULL, setup, before, after, NULL);
