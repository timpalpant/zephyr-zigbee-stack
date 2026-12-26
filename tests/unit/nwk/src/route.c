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
#define CHILD_EUI64    0x0102030405060703ULL
#define FAR            0x7000
#define FAR_EUI64      0x0102030405060770ULL
#define OTHER          0x7001
#define ALL_ROUTERS    0xfffc
#define HANDLE         4

/* nwkcRREQRetryInterval, and the longest jitter of a relayed route request */
#define RREQ_INTERVAL_MS 254
#define RREQ_JITTER_MS   256

/* Node 0 is the router and the child of the coordinator 0x0000. Node 1 plays its neighbors. */
static struct zzb_node *router;
static struct zzb_node *sender;

static const uint8_t payload[] = {0x40, 0x01, 0x02, 0x03};

static void send_data(uint16_t dst)
{
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	zassert_not_null(buf);
	net_buf_reserve(buf, ZZB_NLDE_HEADROOM);
	net_buf_add_mem(buf, payload, sizeof(payload));
	zzb_frame_meta(buf)->handle = HANDLE;
	zassert_ok(zzb_nlde_data_req(router, buf, dst, 0, true));
}

static void receive_cmd_from(uint64_t eui64, uint16_t short_addr, const struct zzb_nwk_hdr *hdr,
			     const struct zzb_nwk_cmd *cmd)
{
	play_neighbor(sender, eui64, short_addr);
	receive_cmd(router, sender, hdr, cmd);
}

/* A route request of orig for dst, from the neighbor short_addr */
static void receive_rreq(uint64_t eui64, uint16_t short_addr, uint16_t orig, uint16_t dst,
			 uint8_t id, uint8_t path_cost)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = ALL_ROUTERS,
		.src = orig,
		.src_ext = FAR_EUI64,
		.radius = 10,
		.seq = id + 100,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_REQ,
		.route_req = {.id = id, .dst = dst, .path_cost = path_cost},
	};

	receive_cmd_from(eui64, short_addr, &hdr, &cmd);
}

/* A route reply of resp to orig, from the neighbor short_addr */
static void receive_rrep(uint64_t eui64, uint16_t short_addr, uint16_t orig, uint16_t resp,
			 uint8_t id, uint8_t path_cost)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = CHILD_SHORT,
		.src = short_addr,
		.src_ext = eui64,
		.radius = 1,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_REPLY,
		.route_reply = {.id = id, .orig = orig, .resp = resp, .path_cost = path_cost},
	};

	receive_cmd_from(eui64, short_addr, &hdr, &cmd);
}

static void receive_data_from(uint64_t eui64, uint16_t short_addr, uint16_t src, uint16_t dst,
			      uint16_t flags)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY | flags,
		.dst = dst,
		.src = src,
		.radius = 10,
		.seq = 77,
	};

	play_neighbor(sender, eui64, short_addr);
	receive_frame(router, sender, &hdr, payload, sizeof(payload));
}

/* Checks that sent frame i is a command id to the MAC destination mac_dst */
static struct zzb_nwk_cmd check_cmd(int i, enum zzb_nwk_cmd_id id, uint16_t mac_dst,
				    struct zzb_nwk_hdr *hdr)
{
	struct zzb_nwk_cmd cmd;

	zassert_true(i < zzb_mcps_data_req_fake.call_count);
	parse_sent_cmd(i, sender, hdr, &cmd);
	zassert_equal(cmd.id, id);
	zassert_equal(sent[i].meta.dst.short_addr, mac_dst);
	zassert_equal(sent[i].meta.flags, mac_dst == 0xffff ? 0 : ZZB_FRAME_ACK_REQ);
	return cmd;
}

static void check_data(int i, uint16_t mac_dst, uint16_t src, uint16_t dst)
{
	uint8_t data[ZZB_BUF_SIZE];
	struct zzb_nwk_hdr hdr;

	zassert_equal(parse_sent_data(i, sender, &hdr, data), sizeof(payload));
	zassert_mem_equal(data, payload, sizeof(payload));
	zassert_equal(sent[i].meta.dst.short_addr, mac_dst);
	zassert_true(sent[i].meta.flags & ZZB_FRAME_ACK_REQ);
	zassert_equal(hdr.src, src);
	zassert_equal(hdr.dst, dst);
	zassert_false(hdr.flags & ZZB_NWK_ED_INITIATOR);
	if (src != CHILD_SHORT) {
		zassert_equal(hdr.radius, 9);
		zassert_equal(hdr.seq, 77);
	}
}

/* The route to FAR over next_hop, from a route discovery of the router */
static void discover(uint64_t eui64, uint16_t next_hop)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	send_data(FAR);
	run_stack();
	cmd = check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
	receive_rrep(eui64, next_hop, CHILD_SHORT, FAR, cmd.route_req.id, 3);
	k_msleep(4 * RREQ_INTERVAL_MS);
	reset_fakes();
}

static void check_next_hop(uint16_t dst, uint16_t next_hop)
{
	reset_fakes();
	send_data(dst);
	check_data(0, next_hop, CHILD_SHORT, dst);
}

static void fail_tx(int i)
{
	struct zzb_frame_meta meta = sent[i].meta;

	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_NO_ACK);
}

/* R22 3.6.3.5.1: the frame waits for the route, which the next frame uses at once */
ZTEST(zzb_nwk_route, test_discovery)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;
	uint8_t seq;

	send_data(FAR);
	run_stack();
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	cmd = check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
	zassert_equal(hdr.dst, ALL_ROUTERS);
	zassert_equal(hdr.src, CHILD_SHORT);
	zassert_equal(hdr.radius, ZZB_NWK_DEFAULT_RADIUS);
	zassert_equal(cmd.route_req.options, 0);
	zassert_equal(cmd.route_req.dst, FAR);
	zassert_equal(cmd.route_req.path_cost, 0);
	seq = hdr.seq;

	/* A reply to another request does not count */
	receive_rrep(ROUTER_A_EUI64, ROUTER_A, CHILD_SHORT, FAR, cmd.route_req.id + 1, 3);
	receive_rrep(ROUTER_A_EUI64, ROUTER_A, CHILD_SHORT, OTHER, cmd.route_req.id, 3);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);

	receive_rrep(ROUTER_A_EUI64, ROUTER_A, CHILD_SHORT, FAR, cmd.route_req.id, 3);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	check_data(1, ROUTER_A, CHILD_SHORT, FAR);
	zassert_equal(sent[1].meta.handle, HANDLE);

	/* nwkcInitialRREQRetries */
	k_msleep(10 * RREQ_INTERVAL_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 5);
	cmd = check_cmd(4, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
	zassert_equal(hdr.seq, seq);
	check_next_hop(FAR, ROUTER_A);

	/* The better reply replaces the route, an equal one does not */
	receive_rrep(ROUTER_B_EUI64, ROUTER_B, CHILD_SHORT, FAR, cmd.route_req.id, 3);
	check_next_hop(FAR, ROUTER_A);
	receive_rrep(ROUTER_B_EUI64, ROUTER_B, CHILD_SHORT, FAR, cmd.route_req.id, 2);
	check_next_hop(FAR, ROUTER_B);
}

ZTEST(zzb_nwk_route, test_discovery_without_reply)
{
	struct zzb_nwk_hdr hdr;
	uint8_t id;

	send_data(FAR);
	send_data(FAR);
	run_stack();
	id = check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr).route_req.id;
	k_msleep(2000);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 4, "one discovery for both frames");
	zassert_equal(zzb_nlde_data_conf_fake.call_count, 0);
	k_msleep(1100);
	zassert_equal(zzb_nlde_data_conf_fake.call_count, 2);
	zassert_equal(zzb_nlde_data_conf_fake.arg1_val, HANDLE);
	zassert_equal(zzb_nlde_data_conf_fake.arg2_val, ZZB_NWK_STATUS_ROUTE_ERROR);

	/* The next frame starts a new discovery */
	reset_fakes();
	send_data(FAR);
	run_stack();
	zassert_not_equal(check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr).route_req.id, id);
}

/* The frames that wait for a route leave buffers for reception */
ZTEST(zzb_nwk_route, test_waiting_frames_are_limited)
{
	struct net_buf *buf;
	int err = 0;
	int count;

	for (count = 0; err == 0; count++) {
		buf = zzb_buf_alloc(K_NO_WAIT);
		zassert_not_null(buf);
		net_buf_reserve(buf, ZZB_NLDE_HEADROOM);
		net_buf_add_mem(buf, payload, sizeof(payload));
		err = zzb_nlde_data_req(router, buf, FAR + count, 0, true);
	}

	net_buf_unref(buf);
	zassert_equal(err, -ENOBUFS);
	zassert_between_inclusive(count, 5, CONFIG_ZZB_BUF_COUNT / 4);
}

/* R22 3.6.3.5.2: relayed with the cost of the link, unless it came on a better path before */
ZTEST(zzb_nwk_route, test_rreq_is_relayed)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	receive_rreq(ROUTER_A_EUI64, ROUTER_A, OTHER, FAR, 9, 4);
	k_msleep(3);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
	k_msleep(RREQ_JITTER_MS);
	cmd = check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
	zassert_equal(hdr.src, OTHER);
	zassert_equal(hdr.src_ext, FAR_EUI64);
	zassert_equal(hdr.dst, ALL_ROUTERS);
	zassert_equal(hdr.radius, 9);
	zassert_equal(hdr.seq, 109);
	zassert_equal(cmd.route_req.id, 9);
	zassert_equal(cmd.route_req.dst, FAR);
	zassert_equal(cmd.route_req.path_cost, 5);

	/* nwkcRREQRetries */
	k_msleep(10 * RREQ_INTERVAL_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);
	receive_rreq(ROUTER_B_EUI64, ROUTER_B, OTHER, FAR, 9, 4);
	k_msleep(10 * RREQ_INTERVAL_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);

	/* The better path replaces the request that waits */
	reset_fakes();
	receive_rreq(ROUTER_A_EUI64, ROUTER_A, OTHER, FAR, 10, 4);
	receive_rreq(ROUTER_B_EUI64, ROUTER_B, OTHER, FAR, 10, 2);
	k_msleep(10 * RREQ_INTERVAL_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);
	zassert_equal(check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr).route_req.path_cost, 3);
}

ZTEST(zzb_nwk_route, test_rreq_over_a_link_in_one_direction_is_dropped)
{
	zzb_nwk_neighbor_find_short(router, ROUTER_A)->out_cost = 0;
	receive_rreq(ROUTER_A_EUI64, ROUTER_A, OTHER, FAR, 9, 4);
	receive_rreq(ROUTER_A_EUI64, ROUTER_A, OTHER, CHILD_SHORT, 10, 4);
	k_msleep(RREQ_JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
}

/* The destination and the parent of an end device reply, and have a route back */
ZTEST(zzb_nwk_route, test_rreq_is_answered)
{
	uint16_t child = add_child(router, CHILD_EUI64, 0)->short_addr;
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	zzb_nwk_neighbor_find_short(router, ROUTER_A)->out_cost = 2;
	receive_rreq(ROUTER_A_EUI64, ROUTER_A, FAR, CHILD_SHORT, 11, 4);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	cmd = check_cmd(0, ZZB_NWK_CMD_ROUTE_REPLY, ROUTER_A, &hdr);
	zassert_equal(hdr.src, CHILD_SHORT);
	zassert_equal(hdr.dst, ROUTER_A);
	zassert_equal(hdr.dst_ext, ROUTER_A_EUI64);
	zassert_equal(hdr.radius, 1);
	zassert_equal(cmd.route_reply.id, 11);
	zassert_equal(cmd.route_reply.orig, FAR);
	zassert_equal(cmd.route_reply.resp, CHILD_SHORT);
	zassert_equal(cmd.route_reply.path_cost, 2);
	check_next_hop(FAR, ROUTER_A);

	/* Only a better path gets another reply */
	reset_fakes();
	receive_rreq(ROUTER_B_EUI64, ROUTER_B, FAR, CHILD_SHORT, 11, 5);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
	receive_rreq(ROUTER_B_EUI64, ROUTER_B, FAR, CHILD_SHORT, 11, 4);
	check_cmd(0, ZZB_NWK_CMD_ROUTE_REPLY, ROUTER_B, &hdr);
	check_next_hop(FAR, ROUTER_B);

	reset_fakes();
	receive_rreq(ROUTER_A_EUI64, ROUTER_A, OTHER, child, 12, 4);
	cmd = check_cmd(0, ZZB_NWK_CMD_ROUTE_REPLY, ROUTER_A, &hdr);
	zassert_equal(cmd.route_reply.resp, child);
	zassert_equal(cmd.route_reply.resp_ext, CHILD_EUI64);
	k_msleep(RREQ_JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
}

/* R22 3.6.3.5.3: the reply goes back along the request; the router has routes to both ends */
ZTEST(zzb_nwk_route, test_rrep_is_relayed)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	receive_rrep(ROUTER_B_EUI64, ROUTER_B, OTHER, FAR, 13, 2);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0, "no request");

	zzb_nwk_neighbor_find_short(router, ROUTER_A)->out_cost = 2;
	receive_rreq(ROUTER_A_EUI64, ROUTER_A, OTHER, FAR, 13, 4);
	k_msleep(10 * RREQ_INTERVAL_MS);
	reset_fakes();
	receive_rrep(ROUTER_B_EUI64, ROUTER_B, OTHER, FAR, 13, 2);
	cmd = check_cmd(0, ZZB_NWK_CMD_ROUTE_REPLY, ROUTER_A, &hdr);
	zassert_equal(hdr.src, CHILD_SHORT);
	zassert_equal(hdr.dst, ROUTER_A);
	zassert_equal(hdr.radius, 1);
	zassert_equal(cmd.route_reply.id, 13);
	zassert_equal(cmd.route_reply.orig, OTHER);
	zassert_equal(cmd.route_reply.resp, FAR);
	zassert_equal(cmd.route_reply.path_cost, 4);
	receive_rrep(ROUTER_B_EUI64, ROUTER_B, OTHER, FAR, 13, 2);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1, "no better");

	check_next_hop(FAR, ROUTER_B);
	check_next_hop(OTHER, ROUTER_A);
	reset_fakes();
	receive_data_from(ROUTER_A_EUI64, ROUTER_A, OTHER, FAR, 0);
	check_data(0, ROUTER_B, OTHER, FAR);
	receive_data_from(ROUTER_B_EUI64, ROUTER_B, FAR, OTHER, 0);
	check_data(1, ROUTER_A, FAR, OTHER);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 0);
}

/* R22 3.6.3.3: to an end device child and to a neighbor with a good link without a route */
ZTEST(zzb_nwk_route, test_direct_destinations)
{
	uint16_t child = add_child(router, CHILD_EUI64, 0)->short_addr;
	struct zzb_nwk_hdr hdr;

	receive_data_from(ROUTER_A_EUI64, ROUTER_A, FAR, child, 0);
	check_data(0, child, FAR, child);
	zassert_true(sent[0].meta.flags & ZZB_FRAME_INDIRECT);
	receive_data_from(CHILD_EUI64, child, child, PARENT_SHORT,
			  ZZB_NWK_ED_INITIATOR | ZZB_NWK_DISCOVER_ROUTE);
	check_data(1, PARENT_SHORT, child, PARENT_SHORT);

	/* A poor link is the last choice, so the route discovery looks for a better path */
	zzb_nwk_neighbor_find_short(router, ROUTER_B)->out_cost = 5;
	send_data(ROUTER_B);
	run_stack();
	zassert_equal(check_cmd(2, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr).route_req.dst, ROUTER_B);
}

/* The Tunnel command brings the network key to a child before it is authenticated */
ZTEST(zzb_nwk_route, test_unauthenticated_router_child)
{
	uint16_t child = zzb_nwk_child_add(router, CHILD_EUI64, 0,
					   ZZB_NWK_CAP_ROUTER | ZZB_NWK_CAP_RX_ON_IDLE)->short_addr;

	send_data(child);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	zassert_equal(sent[0].meta.dst.short_addr, child);
}

ZTEST(zzb_nwk_route, test_route_over_an_old_link)
{
	discover(ROUTER_A_EUI64, ROUTER_A);
	reset_fakes();
	zzb_nwk_neighbor_find_short(router, ROUTER_A)->link_expires = 0;
	send_data(FAR);
	run_stack();
	check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &(struct zzb_nwk_hdr){0});
}

/* The child does not ask for a route discovery */
ZTEST(zzb_nwk_route, test_child_without_discover_route)
{
	uint16_t child = add_child(router, CHILD_EUI64, ZZB_NWK_CAP_RX_ON_IDLE)->short_addr;
	struct zzb_nwk_hdr hdr;

	receive_data_from(CHILD_EUI64, child, child, FAR, 0);
	check_cmd(0, ZZB_NWK_CMD_NWK_STATUS, child, &hdr);
}

/* R22 3.6.13. A command that is new to the node can be known to its destination. */
ZTEST(zzb_nwk_route, test_unknown_command)
{
	static const uint8_t unknown[] = {0x42, 0x01};
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY,
		.dst = CHILD_SHORT,
		.src = FAR,
		.radius = 10,
	};
	uint8_t data[ZZB_BUF_SIZE];
	struct zzb_nwk_cmd cmd;

	play_neighbor(sender, ROUTER_A_EUI64, ROUTER_A);
	receive_frame(router, sender, &hdr, unknown, sizeof(unknown));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	cmd = check_cmd(0, ZZB_NWK_CMD_NWK_STATUS, ROUTER_A, &hdr);
	zassert_equal(hdr.dst, FAR);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_UNKNOWN_CMD);
	zassert_equal(cmd.nwk_status.cmd_id, 0x42);

	hdr = (struct zzb_nwk_hdr){
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY,
		.dst = ROUTER_B,
		.src = FAR,
		.radius = 10,
	};
	receive_frame(router, sender, &hdr, unknown, sizeof(unknown));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 2);
	zassert_equal(parse_sent_data(1, sender, &hdr, data), sizeof(unknown));
	zassert_mem_equal(data, unknown, sizeof(unknown));
	zassert_equal(sent[1].meta.dst.short_addr, ROUTER_B);
}

/* Requests at the end of their radius, or whose options do not fit the destination */
ZTEST(zzb_nwk_route, test_rreq_is_dropped)
{
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = ALL_ROUTERS,
		.src = FAR,
		.src_ext = FAR_EUI64,
		.radius = 1,
	};
	struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_ROUTE_REQ,
		.route_req = {.id = 1, .dst = OTHER, .path_cost = 1},
	};

	receive_cmd_from(ROUTER_A_EUI64, ROUTER_A, &hdr, &cmd);
	hdr.radius = 10;
	cmd.route_req.id = 2;
	cmd.route_req.dst = ALL_ROUTERS;
	receive_cmd_from(ROUTER_A_EUI64, ROUTER_A, &hdr, &cmd);
	cmd.route_req.id = 3;
	cmd.route_req.dst = CHILD_SHORT;
	cmd.route_req.options = FIELD_PREP(ZZB_NWK_ROUTE_REQ_MANY_TO_ONE, 1);
	receive_cmd_from(ROUTER_A_EUI64, ROUTER_A, &hdr, &cmd);
	k_msleep(RREQ_JITTER_MS);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
	zassert_is_null(zzb_nwk_route_find(router, FAR));
}

ZTEST(zzb_nwk_route, test_radius_ends)
{
	struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_DATA,
		.flags = ZZB_NWK_SECURITY,
		.dst = ROUTER_B,
		.src = FAR,
		.radius = 1,
	};

	play_neighbor(sender, ROUTER_A_EUI64, ROUTER_A);
	receive_frame(router, sender, &hdr, payload, sizeof(payload));
	hdr.dst = CHILD_SHORT;
	receive_frame(router, sender, &hdr, payload, sizeof(payload));
	zassert_equal(zzb_mcps_data_req_fake.call_count, 0);
	zassert_equal(zzb_nlde_data_ind_fake.call_count, 1);
}

/* The router discovers routes for its children, and tells other sources of the failure */
ZTEST(zzb_nwk_route, test_relay_without_a_route)
{
	uint16_t child = add_child(router, CHILD_EUI64, ZZB_NWK_CAP_RX_ON_IDLE)->short_addr;
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	receive_data_from(ROUTER_A_EUI64, ROUTER_A, OTHER, FAR, ZZB_NWK_DISCOVER_ROUTE);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	cmd = check_cmd(0, ZZB_NWK_CMD_NWK_STATUS, ROUTER_A, &hdr);
	zassert_equal(hdr.dst, OTHER);
	zassert_equal(hdr.src, CHILD_SHORT);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_LINK_FAILURE);
	zassert_true(cmd.nwk_status.has_addr);
	zassert_equal(cmd.nwk_status.addr, FAR);

	reset_fakes();
	receive_data_from(CHILD_EUI64, child, child, FAR,
			  ZZB_NWK_ED_INITIATOR | ZZB_NWK_DISCOVER_ROUTE);
	run_stack();
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	cmd = check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
	zassert_equal(hdr.src, CHILD_SHORT);
	receive_rrep(ROUTER_B_EUI64, ROUTER_B, CHILD_SHORT, FAR, cmd.route_req.id, 3);
	check_data(1, ROUTER_B, child, FAR);

	/* Without a reply the child gets the status */
	k_msleep(4 * RREQ_INTERVAL_MS);
	reset_fakes();
	receive_data_from(CHILD_EUI64, child, child, OTHER,
			  ZZB_NWK_ED_INITIATOR | ZZB_NWK_DISCOVER_ROUTE);
	k_msleep(3100);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 5);
	cmd = check_cmd(4, ZZB_NWK_CMD_NWK_STATUS, child, &hdr);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_NO_ROUTE);
	zassert_equal(cmd.nwk_status.addr, OTHER);
	zassert_equal(zzb_nlde_data_conf_fake.call_count, 0);
}

/* A frame that comes back from the next hop would circle */
ZTEST(zzb_nwk_route, test_loop)
{
	struct zzb_nwk_hdr hdr;

	discover(ROUTER_A_EUI64, ROUTER_A);
	receive_data_from(ROUTER_A_EUI64, ROUTER_A, OTHER, FAR, 0);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	check_cmd(0, ZZB_NWK_CMD_NWK_STATUS, ROUTER_A, &hdr);
	receive_data_from(ROUTER_A_EUI64, ROUTER_A, CHILD_SHORT, FAR, 0);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1, "its own frame");

	send_data(FAR);
	run_stack();
	check_cmd(1, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
}

/* R22 3.6.3.7.1: the route ends with its link, and the source learns of it */
ZTEST(zzb_nwk_route, test_link_failure)
{
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;

	discover(ROUTER_A_EUI64, ROUTER_A);
	receive_data_from(ROUTER_B_EUI64, ROUTER_B, OTHER, FAR, 0);
	check_data(0, ROUTER_A, OTHER, FAR);
	fail_tx(0);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 1);
	receive_data_from(ROUTER_B_EUI64, ROUTER_B, OTHER, FAR, 0);
	fail_tx(1);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);
	cmd = check_cmd(2, ZZB_NWK_CMD_NWK_STATUS, ROUTER_B, &hdr);
	zassert_equal(hdr.dst, OTHER);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_LINK_FAILURE);
	zassert_equal(cmd.nwk_status.addr, FAR);
	zassert_equal(zzb_nlde_data_conf_fake.call_count, 0);

	/* No status for a status that fails */
	fail_tx(2);
	fail_tx(2);
	zassert_equal(zzb_mcps_data_req_fake.call_count, 3);

	send_data(FAR);
	run_stack();
	check_cmd(3, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
}

/* A frame that a sleepy child has not fetched */
ZTEST(zzb_nwk_route, test_indirect_expiry)
{
	uint16_t child = add_child(router, CHILD_EUI64, 0)->short_addr;
	struct zzb_nwk_hdr hdr;
	struct zzb_nwk_cmd cmd;
	struct zzb_frame_meta meta;

	receive_data_from(ROUTER_A_EUI64, ROUTER_A, FAR, child, 0);
	meta = sent[0].meta;
	zzb_mcps_data_conf(router, &meta, ZZB_MAC_STATUS_TRANSACTION_EXPIRED);
	cmd = check_cmd(1, ZZB_NWK_CMD_NWK_STATUS, ROUTER_A, &hdr);
	zassert_equal(cmd.nwk_status.code, ZZB_NWK_CODE_INDIRECT_EXPIRY);
	zassert_equal(cmd.nwk_status.addr, child);
}

static void receive_status(uint16_t dst, uint8_t code, uint16_t addr)
{
	const struct zzb_nwk_hdr hdr = {
		.type = ZZB_NWK_FRAME_CMD,
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = dst,
		.src = ROUTER_A,
		.src_ext = ROUTER_A_EUI64,
		.radius = 10,
	};
	const struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_NWK_STATUS,
		.nwk_status = {.code = code, .has_addr = true, .addr = addr},
	};

	receive_cmd_from(ROUTER_A_EUI64, ROUTER_A, &hdr, &cmd);
}

/* R22 3.6.3.7.1: also for a status that goes to an end device child */
ZTEST(zzb_nwk_route, test_status_ends_a_route)
{
	uint16_t child = add_child(router, CHILD_EUI64, ZZB_NWK_CAP_RX_ON_IDLE)->short_addr;
	struct zzb_nwk_hdr hdr;

	discover(ROUTER_A_EUI64, ROUTER_A);
	receive_status(CHILD_SHORT, ZZB_NWK_CODE_INDIRECT_EXPIRY, FAR);
	check_next_hop(FAR, ROUTER_A);
	receive_status(CHILD_SHORT, ZZB_NWK_CODE_LINK_FAILURE, FAR);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.arg1_val, ZZB_NWK_CODE_LINK_FAILURE);
	zassert_equal(zzb_nlme_nwk_status_ind_fake.arg2_val, FAR);
	reset_fakes();
	discover(ROUTER_B_EUI64, ROUTER_B);

	receive_status(child, ZZB_NWK_CODE_LINK_FAILURE, FAR);
	zassert_equal(check_cmd(0, ZZB_NWK_CMD_NWK_STATUS, child, &hdr).nwk_status.addr, FAR);
	send_data(FAR);
	run_stack();
	check_cmd(1, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
}

/* The route that has not been used for the longest time makes room */
ZTEST(zzb_nwk_route, test_full_route_table)
{
	for (int i = 0; i < CONFIG_ZZB_NWK_ROUTE_COUNT; i++) {
		zzb_nwk_route_set(router, FAR + i, ROUTER_A);
		k_msleep(1);
	}

	check_next_hop(FAR, ROUTER_A);
	k_msleep(1);
	zzb_nwk_route_set(router, 0x6000, ROUTER_B);
	check_next_hop(FAR, ROUTER_A);
	check_next_hop(0x6000, ROUTER_B);
	check_next_hop(FAR + 2, ROUTER_A);
	zassert_is_null(zzb_nwk_route_find(router, FAR + 1));
}

/* The routes over a neighbor end when the neighbor leaves */
ZTEST(zzb_nwk_route, test_next_hop_leaves)
{
	struct zzb_nwk_hdr hdr;

	discover(ROUTER_A_EUI64, ROUTER_A);
	zzb_nwk_neighbor_remove(zzb_nwk_neighbor_find_short(router, ROUTER_A));
	send_data(FAR);
	run_stack();
	check_cmd(0, ZZB_NWK_CMD_ROUTE_REQ, 0xffff, &hdr);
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

ZTEST_SUITE(zzb_nwk_route, NULL, setup, before, after, NULL);
