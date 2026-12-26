/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include "common/node.h"
#include "fakes.h"
#include "mesh.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

#define NEIGHBOR_EUI64 0x0102030405060700ULL
#define ALL_ROUTERS    0xfffc
#define BOTH_FRAMES    (ZZB_NWK_LINK_STATUS_FIRST_FRAME | ZZB_NWK_LINK_STATUS_LAST_FRAME)

/* nwkLinkStatusPeriod */
#define PERIOD_S 15

#define ROUTERS_MAX (CONFIG_ZZB_NEIGHBOR_COUNT - CONFIG_ZZB_CHILD_COUNT)

struct entry {
	uint16_t addr;
	uint8_t in_cost;
	uint8_t out_cost;
};

/* Node 0 is the router and the child of the coordinator 0x0000. Node 1 plays its neighbors. */
static struct zzb_node *router;
static struct zzb_node *sender;

static void receive_link_status(uint8_t flags, const struct entry *entries, uint8_t count)
{
	uint8_t list[ZZB_BUF_SIZE];
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = ALL_ROUTERS,
		.src = sender->nwk.nib.short_addr,
		.radius = 1,
		.src_ext = sender->eui64,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_LINK_STATUS,
		.link_status = {.flags = flags, .count = count, .entries = list},
	};

	for (int i = 0; i < count; i++) {
		sys_put_le16(entries[i].addr, list + 3 * i);
		list[3 * i + 2] = entries[i].in_cost | entries[i].out_cost << 4;
	}

	receive_cmd(router, sender, &hdr, &cmd);
}

/* A link status that lists only the router, with cost */
static void hear(uint64_t eui64, uint16_t short_addr, uint8_t cost)
{
	const struct entry entry = {.addr = CHILD_SHORT, .in_cost = cost};

	play_neighbor(sender, eui64, short_addr);
	receive_link_status(BOTH_FRAMES, &entry, cost ? 1 : 0);
}

/* Parses sent frame i, which must be a link status, and returns its number of entries */
static uint8_t parse_link_status(int i, struct entry *entries, uint8_t *flags)
{
	const struct zzb_nwk_neighbor *nb;
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;
	const uint8_t *list;

	play_neighbor(sender, SENDER_EUI64, PARENT_SHORT);
	nb = zzb_nwk_neighbor_find_ext(sender, router->eui64);
	zassert_not_null(nb);
	parse_sent_cmd(i, sender, &hdr, &cmd);
	zassert_equal(cmd.id, ZZB_NWK_CMD_LINK_STATUS);
	zassert_equal(hdr.dst, ALL_ROUTERS);
	zassert_equal(hdr.radius, 1);
	zassert_equal(hdr.flags, ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE);
	zassert_equal(sent[i].meta.dst.short_addr, 0xffff);
	zassert_equal(sent[i].meta.flags, 0);
	*flags = cmd.link_status.flags;
	/* parse_sent_cmd() has freed the buffer, whose content is still there */
	list = cmd.link_status.entries;
	for (int j = 0; j < cmd.link_status.count; j++) {
		entries[j].addr = sys_get_le16(list + 3 * j);
		entries[j].in_cost = list[3 * j + 2] & 0x07;
		entries[j].out_cost = list[3 * j + 2] >> 4;
	}

	return cmd.link_status.count;
}

/* Starts the router and drops its first link status */
static void start(void)
{
	zassert_ok(zzb_nlme_start_router_req(router));
	k_sleep(K_SECONDS(1));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	reset_fakes();
}

/* R22 3.4.8.3.2: ascending addresses; end devices are not listed */
ZTEST(zzb_nwk_link_status, test_routers_are_listed)
{
	struct entry entries[4];
	uint8_t flags;

	start();
	receive_rssi = -85;
	hear(NEIGHBOR_EUI64, 0x5000, 3);
	receive_rssi = -60;
	hear(NEIGHBOR_EUI64 + 1, 0x4000, 1);
	zzb_mlme_assoc_ind(router, NEIGHBOR_EUI64 + 2, ZZB_NWK_CAP_RX_ON_IDLE);

	k_sleep(K_SECONDS(PERIOD_S));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	zassert_equal(parse_link_status(0, entries, &flags), 3);
	zassert_equal(flags, BOTH_FRAMES);
	zassert_equal(entries[0].addr, PARENT_SHORT);
	zassert_equal(entries[1].addr, 0x4000);
	zassert_equal(entries[1].in_cost, 1);
	zassert_equal(entries[1].out_cost, 1);
	zassert_equal(entries[2].addr, 0x5000);
	zassert_equal(entries[2].in_cost, 2);
	zassert_equal(entries[2].out_cost, 3);
}

ZTEST(zzb_nwk_link_status, test_period)
{
	start();
	k_sleep(K_SECONDS(4 * PERIOD_S));
	zassert_within(zzb_mcps_data_req_fake.call_count, 4, 1);

	reset_fakes();
	zassert_ok(zzb_nlme_reset_req(router));
	k_sleep(K_SECONDS(2 * PERIOD_S));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

/* The last address of a frame is the first one of the next frame */
ZTEST(zzb_nwk_link_status, test_two_frames)
{
	struct entry entries[26];
	uint16_t last;
	uint8_t flags;

	start();
	ARRAY_FOR_EACH(router->nwk.neighbors, i) {
		struct zzb_nwk_neighbor *nb = &router->nwk.neighbors[i];

		*nb = (struct zzb_nwk_neighbor){
			.in_use = true,
			.ext_addr = NEIGHBOR_EUI64 + i,
			.short_addr = 0x4000 + i,
			.device_type = ZZB_NWK_DEVICE_ROUTER,
			.relationship = ZZB_NWK_REL_SIBLING,
			.link_expires = INT64_MAX,
		};
	}

	k_sleep(K_SECONDS(PERIOD_S));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	zassert_equal(parse_link_status(0, entries, &flags), 26);
	zassert_equal(flags, ZZB_NWK_LINK_STATUS_FIRST_FRAME);
	last = entries[25].addr;
	zassert_equal(parse_link_status(1, entries, &flags), CONFIG_ZZB_NEIGHBOR_COUNT - 25);
	zassert_equal(flags, ZZB_NWK_LINK_STATUS_LAST_FRAME);
	zassert_equal(entries[0].addr, last);
	router->nwk.neighbors[0].in_use = false;
}

/* R22 3.6.3.4.2; the neighbor is told the cost of the link soon */
ZTEST(zzb_nwk_link_status, test_new_neighbor)
{
	const struct zzb_nwk_neighbor *nb;

	start();
	k_sleep(K_SECONDS(3));
	hear(NEIGHBOR_EUI64, 0x4000, 0);
	nb = zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64);
	zassert_not_null(nb);
	zassert_equal(nb->short_addr, 0x4000);
	zassert_equal(nb->device_type, ZZB_NWK_DEVICE_ROUTER);
	zassert_equal(nb->relationship, ZZB_NWK_REL_SIBLING);
	zassert_equal(zzb_nwk_link_cost(nb), 0);
	k_sleep(K_SECONDS(1));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);

	hear(NEIGHBOR_EUI64, 0x4000, 5);
	zassert_equal(zzb_nwk_link_cost(nb), 5, "the higher cost");
	receive_rssi = -120;
	for (int i = 0; i < 40; i++) {
		hear(NEIGHBOR_EUI64, 0x4000, 1);
	}

	zassert_equal(zzb_nwk_link_cost(nb), 7);
}

/* The entry of the router is searched only in the frame that covers its address */
ZTEST(zzb_nwk_link_status, test_covered_addresses)
{
	const struct entry before_own[] = {{0x0001}, {CHILD_SHORT - 1}};
	const struct entry after_own[] = {{CHILD_SHORT + 1}, {0x8000}};
	const struct entry around_own[] = {{0x0001}, {0x8000}};
	const struct zzb_nwk_neighbor *nb;

	start();
	hear(NEIGHBOR_EUI64, 0x4000, 2);
	nb = zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64);
	receive_link_status(ZZB_NWK_LINK_STATUS_FIRST_FRAME, before_own, 2);
	receive_link_status(ZZB_NWK_LINK_STATUS_LAST_FRAME, after_own, 2);
	zassert_equal(nb->out_cost, 2);

	receive_link_status(ZZB_NWK_LINK_STATUS_FIRST_FRAME, after_own, 2);
	zassert_equal(nb->out_cost, 0);
	hear(NEIGHBOR_EUI64, 0x4000, 2);
	receive_link_status(0, around_own, 2);
	zassert_equal(nb->out_cost, 0);
}

/* nwkRouterAgeLimit */
ZTEST(zzb_nwk_link_status, test_neighbor_expires)
{
	struct entry entries[2];
	const struct zzb_nwk_neighbor *nb;
	uint8_t flags;

	start();
	hear(NEIGHBOR_EUI64, 0x4000, 1);
	nb = zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64);
	k_sleep(K_SECONDS(3 * PERIOD_S));
	zassert_equal(zzb_nwk_link_cost(nb), 1);
	k_sleep(K_SECONDS(PERIOD_S));
	zassert_equal(zzb_nwk_link_cost(nb), 0);

	reset_fakes();
	k_sleep(K_SECONDS(PERIOD_S));
	zassert_equal(parse_link_status(0, entries, &flags), 0);
}

static int drop_frame(struct zzb_node *node, struct net_buf *buf)
{
	net_buf_unref(buf);
	return 0;
}

/* Without a link status of another router for 5 minutes the router reports a parent link failure */
ZTEST(zzb_nwk_link_status, test_isolated_router)
{
	start();
	zzb_mcps_data_req_fake.custom_fake = drop_frame;
	k_sleep(K_SECONDS(280));
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);
	hear(NEIGHBOR_EUI64, 0x4000, 1);
	k_sleep(K_SECONDS(290));
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);
	k_sleep(K_SECONDS(2 * PERIOD_S));
	zassert_true(zzb_nlme_nwk_status_ind_fake.call_count > 0);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.arg1_val, ZZB_NWK_CODE_PARENT_LINK_FAILURE);

	reset_fakes();
	zzb_mcps_data_req_fake.custom_fake = drop_frame;
	hear(NEIGHBOR_EUI64, 0x4000, 1);
	k_sleep(K_SECONDS(290));
	zassert_equal(zzb_nlme_nwk_status_ind_fake.call_count, 0);
}

/* A router child without link status stays a neighbor, and its place is free for another child */
ZTEST(zzb_nwk_link_status, test_router_child_expires)
{
	const struct zzb_nwk_neighbor *nb;

	start();
	play_neighbor(sender, NEIGHBOR_EUI64, 0x4000);
	zzb_mlme_assoc_ind(router, NEIGHBOR_EUI64, ZZB_NWK_CAP_ROUTER | ZZB_NWK_CAP_RX_ON_IDLE);
	nb = zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64);
	zassert_not_null(nb);
	hear(NEIGHBOR_EUI64, nb->short_addr, 1);
	zassert_equal(nb->relationship, ZZB_NWK_REL_CHILD, "it has used the network key");
	k_sleep(K_SECONDS(3 * PERIOD_S));
	zassert_equal(nb->relationship, ZZB_NWK_REL_CHILD);
	k_sleep(K_SECONDS(3 * PERIOD_S));
	zassert_equal(nb->relationship, ZZB_NWK_REL_SIBLING);
}

/* The table keeps CONFIG_ZZB_CHILD_COUNT entries for children */
ZTEST(zzb_nwk_link_status, test_full_table)
{
	start();
	receive_rssi = -88;
	for (int i = 0; i < ROUTERS_MAX - 1; i++) {
		hear(NEIGHBOR_EUI64 + i, 0x4000 + i, i == 2 ? 6 : 3);
		zassert_not_null(zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64 + i));
	}

	/* No better than the neighbors by 2 */
	receive_rssi = -93;
	hear(NEIGHBOR_EUI64 + 0x40, 0x5000, 1);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64 + 0x40));

	receive_rssi = -60;
	hear(NEIGHBOR_EUI64 + 0x40, 0x5000, 1);
	zassert_not_null(zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64 + 0x40));
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64 + 2));

	/* Then only neighbors whose link status is too old are replaced */
	k_sleep(K_SECONDS(5 * PERIOD_S));
	receive_rssi = -120;
	for (int i = 0; i < ROUTERS_MAX - 1; i++) {
		hear(NEIGHBOR_EUI64 + 0x80 + i, 0x6000 + i, 7);
		zassert_not_null(zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64 + 0x80 + i));
	}

	zassert_not_null(zzb_nwk_neighbor_parent(router));
	zassert_true(zzb_nwk_child_capacity(router));
}

ZTEST(zzb_nwk_link_status, test_ignored_link_status)
{
	const struct zzb_nwk_hdr relayed = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = ALL_ROUTERS,
		.src = 0x4001,
		.radius = 1,
		.src_ext = NEIGHBOR_EUI64,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_LINK_STATUS,
		.link_status = {.flags = BOTH_FRAMES},
	};

	hear(NEIGHBOR_EUI64, 0x4000, 1);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64), "not started");

	start();
	play_neighbor(sender, NEIGHBOR_EUI64, 0x4000);
	receive_cmd(router, sender, &relayed, &cmd);
	zassert_is_null(zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64), "not from its source");
}

/* Two transmissions in a row without an ACK end a link, one with an ACK restores it */
ZTEST(zzb_nwk_link_status, test_failed_link)
{
	struct zzb_frame_meta meta = {
		.handle = 1,
		.flags = ZZB_FRAME_ACK_REQ,
		.dst = {.mode = ZZB_MAC_ADDR_SHORT, .short_addr = 0x4000},
	};
	const struct zzb_nwk_neighbor *nb;

	start();
	hear(NEIGHBOR_EUI64, 0x4000, 1);
	nb = zzb_nwk_neighbor_find_ext(router, NEIGHBOR_EUI64);
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_NO_ACK);
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_CHANNEL_ACCESS_FAILURE);
	zassert_equal(zzb_nwk_link_cost(nb), 1);
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_NO_ACK);
	zassert_equal(zzb_nwk_link_cost(nb), 0);
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_SUCCESS);
	zassert_equal(zzb_nwk_link_cost(nb), 1);

	/* A neighbor that still hears the node gets another try */
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_NO_ACK);
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_NO_ACK);
	hear(NEIGHBOR_EUI64, 0x4000, 0);
	zassert_equal(nb->tx_failures, ZZB_NWK_LINK_FAILURES);
	hear(NEIGHBOR_EUI64, 0x4000, 1);
	zassert_equal(zzb_nwk_link_cost(nb), 1);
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
	pair_nodes(router, sender);
	zzb_nwk_link_assume(zzb_nwk_neighbor_parent(router));
	router->router = true;
}

static void after(void *fixture)
{
	play_neighbor(sender, SENDER_EUI64, PARENT_SHORT);
	zzb_nlme_reset_req(router);
	router->router = false;
	check_no_buffer_leak();
}

ZTEST_SUITE(zzb_nwk_link_status, NULL, setup, before, after, NULL);
