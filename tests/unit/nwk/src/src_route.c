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
#define ROUTER_B_EUI64 0x0102030405060702ULL
#define ROUTER_B       0x4002
#define CHILD_EUI64    0x0102030405060703ULL
#define CONC           0x7000
#define CONC_EUI64     0x0102030405060770ULL
#define OTHER          0x7001
#define ALL_ROUTERS    0xfffc

/* The many-to-one sub-field of a route request */
#define ROUTE_CACHE    1
#define NO_ROUTE_CACHE 2

/* The relayed route requests are over */
#define RREQ_DONE_MS 1000

/* Node 0 is the router, node 1 plays its neighbors. The concentrator CONC is not a neighbor. */
static struct zzb_node *router;
static struct zzb_node *sender;

static const uint8_t payload[] = {0x40, 0x01, 0x02, 0x03};

static void receive_mtorr(uint64_t eui64, uint16_t short_addr, uint8_t id, uint8_t path_cost,
			  uint8_t many_to_one)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = ALL_ROUTERS,
		.src = CONC,
		.src_ext = CONC_EUI64,
		.radius = 10,
		.seq = id,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_REQ,
		.route_req = {
			.options = FIELD_PREP(ZZB_NWK_ROUTE_REQ_MANY_TO_ONE, many_to_one),
			.id = id,
			.dst = ALL_ROUTERS,
			.path_cost = path_cost,
		},
	};

	play_neighbor(sender, eui64, short_addr);
	receive_cmd(router, sender, &hdr, &cmd);
}

static void send_data(uint16_t dst)
{
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	zassert_not_null(buf);
	net_buf_reserve(buf, ZZB_NLDE_HEADROOM);
	net_buf_add_mem(buf, payload, sizeof(payload));
	zassert_ok(zzb_nlde_data_req(router, buf, dst, 0, true));
}

static void receive_data(uint64_t eui64, uint16_t short_addr, const struct zzb_nwk_hdr *hdr)
{
	play_neighbor(sender, eui64, short_addr);
	receive_frame(router, sender, hdr, payload, sizeof(payload));
}

static void check_record(int i, uint16_t mac_dst, uint16_t src, uint8_t count, uint16_t last)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zassert_true(i < zzb_mcps_data_req_fake.call_count);
	parse_sent_cmd(i, sender, &hdr, &cmd);
	zassert_equal(cmd.id, ZZB_NWK_CMD_ROUTE_RECORD);
	zassert_equal(sent[i].meta.dst.short_addr, mac_dst);
	zassert_equal(sent[i].meta.flags, ZZB_FRAME_ACK_REQ);
	zassert_equal(hdr.src, src);
	zassert_equal(hdr.dst, CONC);
	zassert_true(hdr.flags & ZZB_NWK_SRC_IEEE);
	zassert_equal(cmd.route_record.count, count);
	if (count > 0) {
		zassert_equal(sys_get_le16(cmd.route_record.relays + 2 * (count - 1)), last);
	}
}

static void check_data(int i, uint16_t mac_dst, uint16_t src, uint16_t dst, struct zzb_nwk_hdr *hdr)
{
	uint8_t data[ZZB_BUF_SIZE];

	zassert_equal(parse_sent_data(i, sender, hdr, data), sizeof(payload));
	zassert_mem_equal(data, payload, sizeof(payload));
	zassert_equal(sent[i].meta.dst.short_addr, mac_dst);
	zassert_equal(hdr->src, src);
	zassert_equal(hdr->dst, dst);
}

static struct zzb_nwk_cmd check_status(int i, uint16_t dst)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zassert_true(i < zzb_mcps_data_req_fake.call_count);
	parse_sent_cmd(i, sender, &hdr, &cmd);
	zassert_equal(cmd.id, ZZB_NWK_CMD_NWK_STATUS);
	zassert_equal(hdr.dst, dst);
	return cmd;
}

/* A route to the concentrator over next_hop */
static void set_up_route(uint64_t eui64, uint16_t next_hop, uint8_t id, uint8_t many_to_one)
{
	receive_mtorr(eui64, next_hop, id, 1, many_to_one);
	k_msleep(RREQ_DONE_MS);
	reset_fakes();
}

static struct zzb_nwk_hdr source_routed(uint16_t dst, uint8_t count, uint8_t index)
{
	return (struct zzb_nwk_hdr){
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_ROUTE,
		.dst = dst,
		.src = CONC,
		.radius = 10,
		.relay_count = count,
		.relay_index = index,
		.relays = {ROUTER_B, CHILD_SHORT, ROUTER_A},
	};
}

/* R22 3.6.3.5.2: relayed, without a reply; the best path becomes the route */
ZTEST(zzb_nwk_src_route, test_many_to_one_request)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	receive_mtorr(ROUTER_A_EUI64, ROUTER_A, 1, 4, ROUTE_CACHE);
	k_msleep(RREQ_DONE_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);
	parse_sent_cmd(0, sender, &hdr, &cmd);
	zassert_equal(cmd.id, ZZB_NWK_CMD_ROUTE_REQ);
	zassert_equal(hdr.dst, ALL_ROUTERS);
	zassert_equal(hdr.src, CONC);
	zassert_equal(hdr.radius, 9);
	zassert_equal(cmd.route_req.path_cost, 5);
	zassert_equal(FIELD_GET(ZZB_NWK_ROUTE_REQ_MANY_TO_ONE, cmd.route_req.options), ROUTE_CACHE);

	receive_mtorr(ROUTER_B_EUI64, ROUTER_B, 1, 2, ROUTE_CACHE);
	k_msleep(RREQ_DONE_MS);
	reset_fakes();
	send_data(CONC);
	check_record(0, ROUTER_B, CHILD_SHORT, 0, 0);
	check_data(1, ROUTER_B, CHILD_SHORT, CONC, &hdr);
}

/* A source-routed frame shows that a concentrator with a route cache has the route */
ZTEST(zzb_nwk_src_route, test_record_ends_with_a_source_route)
{
	const struct zzb_nwk_hdr to_node = source_routed(CHILD_SHORT, 1, 0);
	struct zzb_nwk_hdr hdr;

	set_up_route(ROUTER_A_EUI64, ROUTER_A, 1, ROUTE_CACHE);
	send_data(CONC);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 4, "a record before each frame");
	reset_fakes();
	receive_data(ROUTER_A_EUI64, ROUTER_A, &to_node);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_data(0, ROUTER_A, CHILD_SHORT, CONC, &hdr);

	/* The same path needs no new record, another one does */
	set_up_route(ROUTER_A_EUI64, ROUTER_A, 2, ROUTE_CACHE);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	set_up_route(ROUTER_B_EUI64, ROUTER_B, 3, ROUTE_CACHE);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);

	set_up_route(ROUTER_B_EUI64, ROUTER_B, 4, NO_ROUTE_CACHE);
	receive_data(ROUTER_B_EUI64, ROUTER_B, &to_node);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2, "no cache");
}

/* The record stays required until the concentrator uses it, and with each change of the route */
ZTEST(zzb_nwk_src_route, test_record_is_required)
{
	set_up_route(ROUTER_A_EUI64, ROUTER_A, 1, ROUTE_CACHE);
	set_up_route(ROUTER_A_EUI64, ROUTER_A, 2, ROUTE_CACHE);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2, "the same path again");

	zzb_nwk_src_route_seen(router, CONC);
	set_up_route(ROUTER_A_EUI64, ROUTER_A, 3, NO_ROUTE_CACHE);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2, "a concentrator without cache");

	set_up_route(ROUTER_A_EUI64, ROUTER_A, 4, ROUTE_CACHE);
	zzb_nwk_src_route_seen(router, CONC);
	zzb_nwk_route_set(router, CONC, ROUTER_B);
	send_data(CONC);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2, "another next hop");
}

/* R22 3.4.5: the record of an end device child starts with its parent */
ZTEST(zzb_nwk_src_route, test_record_of_a_child)
{
	uint16_t child = add_child(router, CHILD_EUI64, 0)->short_addr;
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_ED_INITIATOR | ZZB_NWK_DISCOVER_ROUTE,
		.dst = CONC,
		.src = child,
		.radius = 10,
	};
	struct zzb_nwk_hdr relayed;

	set_up_route(ROUTER_A_EUI64, ROUTER_A, 1, ROUTE_CACHE);
	receive_data(CHILD_EUI64, child, &hdr);
	check_record(0, ROUTER_A, child, 1, CHILD_SHORT);
	check_data(1, ROUTER_A, child, CONC, &relayed);

	/* No record for a command */
	play_neighbor(sender, CHILD_EUI64, child);
	receive_cmd(router, sender,
		    &(struct zzb_nwk_hdr){.type = ZZB_NWK_FRAME_CMD,
					  .flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
					  .dst = CONC,
					  .src = child,
					  .src_ext = CHILD_EUI64,
					  .radius = 10},
		    &(struct zzb_nwk_cmd){.id = ZZB_NWK_CMD_NWK_STATUS});
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);
	reset_fakes();

	/* No record for the frames of other routers */
	receive_data(ROUTER_B_EUI64, ROUTER_B,
		     &(struct zzb_nwk_hdr){.type = ZZB_NWK_FRAME_DATA,
					   .flags = ZZB_NWK_SECURITY,
					   .dst = CONC,
					   .src = OTHER,
					   .radius = 10});
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_data(0, ROUTER_A, OTHER, CONC, &relayed);
}

ZTEST(zzb_nwk_src_route, test_record_is_relayed)
{
	uint8_t relays[2];
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = CONC,
		.src = OTHER,
		.src_ext = CHILD_EUI64,
		.radius = 10,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_RECORD,
		.route_record = {.count = 1, .relays = relays},
	};

	sys_put_le16(ROUTER_B, relays);
	set_up_route(ROUTER_A_EUI64, ROUTER_A, 1, ROUTE_CACHE);
	play_neighbor(sender, ROUTER_B_EUI64, ROUTER_B);
	receive_cmd(router, sender, &hdr, &cmd);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_record(0, ROUTER_A, OTHER, 2, CHILD_SHORT);

	/* Without a next hop it is lost silently */
	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_find_short(router, ROUTER_A));
	receive_cmd(router, sender, &hdr, &cmd);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
}

/* R22 3.6.3.3.2 */
ZTEST(zzb_nwk_src_route, test_source_route_is_relayed)
{
	uint16_t child = add_child(router, CHILD_EUI64, 0)->short_addr;
	struct zzb_nwk_hdr hdr = source_routed(OTHER, 3, 1);
	struct zzb_nwk_hdr relayed;

	receive_data(ROUTER_A_EUI64, ROUTER_A, &hdr);
	check_data(0, ROUTER_B, CONC, OTHER, &relayed);
	zassert_true(relayed.flags & ZZB_NWK_SRC_ROUTE);
	zassert_equal(relayed.relay_count, 3);
	zassert_equal(relayed.relay_index, 0);
	zassert_equal(relayed.relays[2], ROUTER_A);
	zassert_equal(relayed.radius, 9);

	hdr.relay_index = 2;
	receive_data(ROUTER_A_EUI64, ROUTER_A, &hdr);
	hdr.relay_index = 3;
	receive_data(ROUTER_A_EUI64, ROUTER_A, &hdr);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1, "not the relay of the index");

	hdr = source_routed(OTHER, 1, 0);
	receive_data(ROUTER_A_EUI64, ROUTER_A, &hdr);
	check_data(1, OTHER, CONC, OTHER, &relayed);

	hdr = source_routed(child, 3, 1);
	receive_data(ROUTER_A_EUI64, ROUTER_A, &hdr);
	check_data(2, child, CONC, child, &relayed);
	zassert_true(sent[2].meta.flags & ZZB_FRAME_INDIRECT);
}

static void fail_tx(int i)
{
	struct zzb_frame_meta meta = sent[i].meta;

	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_NO_ACK);
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_NO_ACK);
}

ZTEST(zzb_nwk_src_route, test_source_route_failure)
{
	const struct zzb_nwk_hdr hdr = source_routed(OTHER, 3, 1);
	struct zzb_nwk_cmd cmd;

	set_up_route(ROUTER_A_EUI64, ROUTER_A, 1, ROUTE_CACHE);
	receive_data(ROUTER_A_EUI64, ROUTER_A, &hdr);
	fail_tx(0);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	cmd = check_status(1, CONC);
	zassert_equal(sent[1].meta.dst.short_addr, ROUTER_A);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_SRC_ROUTE_FAILURE);
	zassert_equal(cmd.nwk_status.addr, OTHER);
}

/* R22 3.6.3.7.1: the concentrator learns of the failure over another neighbor */
ZTEST(zzb_nwk_src_route, test_many_to_one_failure)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY,
		.dst = CONC,
		.src = OTHER,
		.radius = 10,
	};
	struct zzb_nwk_cmd cmd;

	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_parent(router));
	set_up_route(ROUTER_A_EUI64, ROUTER_A, 1, ROUTE_CACHE);
	receive_data(ROUTER_B_EUI64, ROUTER_B, &hdr);
	fail_tx(0);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	cmd = check_status(1, CONC);
	zassert_equal(sent[1].meta.dst.short_addr, ROUTER_B);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_MANY_TO_ONE_FAILURE);
	zassert_equal(cmd.nwk_status.addr, OTHER);
}

/* A router without a route to the concentrator passes the failure to a random neighbor */
ZTEST(zzb_nwk_src_route, test_many_to_one_failure_is_relayed)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = CONC,
		.src = ROUTER_B,
		.src_ext = ROUTER_B_EUI64,
		.radius = 10,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_NWK_STATUS,
		.nwk_status = {.code = ZZB_NWK_CODE_MANY_TO_ONE_FAILURE,
			       .has_addr = true,
			       .addr = OTHER},
	};

	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_parent(router));
	play_neighbor(sender, ROUTER_B_EUI64, ROUTER_B);
	receive_cmd(router, sender, &hdr, &cmd);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	zassert_equal(sent[0].meta.dst.short_addr, ROUTER_A);
	zassert_equal(check_status(0, CONC).nwk_status.addr, OTHER);

	/* Not back to its sender */
	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_find_short(router, ROUTER_A));
	receive_cmd(router, sender, &hdr, &cmd);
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

ZTEST_SUITE(zzb_nwk_src_route, NULL, setup, before, after, NULL);
