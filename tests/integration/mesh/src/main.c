/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/ztest.h>
#include <zzb/zzb.h>

#include "common/buf.h"
#include "common/node.h"
#include "common/queue.h"
#include "fake_radio.h"
#include "nwk/nwk.h"

#define PAN_ID     0x1a62
#define EXT_PAN_ID 0x00124b0000001a62ULL
#define NODES      CONFIG_ZZB_NODE_COUNT

/* Two link status periods of 15 s, after which every link has a cost in both directions */
#define LINK_SETUP K_SECONDS(35)

/* apsAckWaitDuration and the transmissions of an APS frame with ACK request (R22 2.2.7.1) */
#define ACK_WAIT K_MSEC(1600)
#define ATTEMPTS 4

/* A weak link has a higher cost than two good ones */
#define WEAK_RSSI -92

/* The test network key, also in ci/check-frame-log.sh */
static const uint8_t nwk_key[ZZB_SEC_KEY_LEN] = {
	0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
	0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
};

static struct zzb_node *nodes[NODES];

/* How often each node has received the last frame, which counter identifies */
static int received[NODES];
static uint8_t counter;

/* Offset of the APS counter in toggle[] */
#define APS_COUNTER 7

static uint16_t addr(int i)
{
	return i == 0 ? 0x0000 : 0x1000 + i;
}

void zzb_nlde_data_ind(struct zzb_node *node, struct net_buf *buf, uint16_t dst_addr,
		       uint16_t src_addr, bool security_use)
{
	if (buf->data[APS_COUNTER] == counter) {
		received[zzb_node_index(node)]++;
	}

	net_buf_unref(buf);
}

void zzb_nlde_data_conf(struct zzb_node *node, uint8_t handle, uint8_t status)
{
}

void zzb_nlme_network_discovery_conf(struct zzb_node *node, uint8_t status,
				     const struct zzb_nwk_network *networks, size_t count)
{
}

void zzb_nlme_join_conf(struct zzb_node *node, uint8_t status)
{
}

void zzb_nlme_join_ind(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr,
		       uint8_t capability, enum zzb_nwk_join_method method, bool secure)
{
}

void zzb_nlme_nwk_status_ind(struct zzb_node *node, uint8_t code, uint16_t addr)
{
}

void zzb_nlme_leave_conf(struct zzb_node *node, uint8_t status)
{
}

void zzb_nlme_leave_ind(struct zzb_node *node, uint64_t ext_addr, bool rejoin)
{
}

bool zzb_nlme_group_member(struct zzb_node *node, uint16_t group)
{
	return false;
}

void zzb_nlme_child_leave_ind(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr,
			      bool rejoin)
{
}

static void connect(int a, int b, int8_t rssi)
{
	fake_radio_set_link(a, b, true);
	fake_radio_set_link(b, a, true);
	fake_radio_set_rssi(a, b, rssi);
	fake_radio_set_rssi(b, a, rssi);
}

static void disconnect(int node)
{
	for (int i = 0; i < NODES; i++) {
		fake_radio_set_link(i, node, false);
		fake_radio_set_link(node, i, false);
	}
}

/* A call on the stack thread */
struct call {
	struct k_work work;
	int from;
	uint16_t dst;
	int err;
};

static void start_handler(struct k_work *work)
{
	struct call *call = CONTAINER_OF(work, struct call, work);
	struct zzb_node *node = nodes[call->from];

	zzb_nlme_set_pan_id(node, PAN_ID);
	zzb_nlme_set_short_addr(node, addr(call->from));
	zzb_nlme_set_ext_pan_id(node, EXT_PAN_ID);
	zzb_nlme_set_nwk_key(node, nwk_key, 0);
	call->err = zzb_nlme_start_router_req(node);
}

/* Starts the nodes below count as routers, which learn of each other from the link status */
static void start_mesh(int count)
{
	for (int i = 0; i < count; i++) {
		struct call call = {.from = i};

		zzb_call_sync(&call.work, start_handler);
		zassert_ok(call.err);
	}

	k_sleep(LINK_SETUP);
}

static void send_handler(struct k_work *work)
{
	struct call *call = CONTAINER_OF(work, struct call, work);
	/* The APS and ZCL frame of On/Off Toggle, which tshark decodes */
	uint8_t toggle[] = {0x00, 0x01, 0x06, 0x00, 0x04, 0x01, 0x01, counter, 0x01, counter, 0x02};
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	zassert_not_null(buf);
	net_buf_reserve(buf, ZZB_NLDE_HEADROOM);
	net_buf_add_mem(buf, toggle, sizeof(toggle));
	call->err = zzb_nlde_data_req(nodes[call->from], buf, call->dst, 0, true);
	if (call->err) {
		net_buf_unref(buf);
	}
}

static void send(int from, uint16_t dst)
{
	struct call call = {.from = from, .dst = dst};

	memset(received, 0, sizeof(received));
	counter++;
	zzb_call_sync(&call.work, send_handler);
}

/* Sends to a node as APS does, and returns the number of transmissions or 0 */
static int deliver(int from, int to)
{
	for (int i = 1; i <= ATTEMPTS; i++) {
		send(from, addr(to));
		k_sleep(ACK_WAIT);
		if (received[to] > 0) {
			return i;
		}
	}

	return 0;
}

/* Returns how many nodes below count have received a broadcast of node from */
static int broadcast(int from, int count)
{
	int reached = 0;

	send(from, 0xfffd);
	k_sleep(K_SECONDS(3));
	for (int i = 0; i < count; i++) {
		zassert_true(received[i] <= 1, "node %d has the broadcast %d times", i, received[i]);
		reached += received[i];
	}

	zassert_equal(received[from], 0);
	return reached;
}

static const struct zzb_nwk_route *route(int from, int to)
{
	ARRAY_FOR_EACH_PTR(nodes[from]->nwk.routes, entry) {
		if (entry->in_use && entry->dst == addr(to)) {
			return entry;
		}
	}

	return NULL;
}

#define LINE 6

ZTEST(zzb_mesh, test_line)
{
	for (int i = 0; i < LINE - 1; i++) {
		connect(i, i + 1, -60);
	}

	start_mesh(LINE);
	zassert_equal(deliver(0, LINE - 1), 1);
	zassert_equal(deliver(LINE - 1, 0), 1);
	zassert_equal(route(0, LINE - 1)->next_hop, addr(1));
	zassert_equal(received[1], 0);
	zassert_equal(broadcast(2, LINE), LINE - 1);
}

/* Node 0 reaches node 3 through node 1 over a weak link or through node 2 */
ZTEST(zzb_mesh, test_diamond)
{
	connect(0, 1, -60);
	connect(1, 3, WEAK_RSSI);
	connect(0, 2, -60);
	connect(2, 3, -60);
	start_mesh(4);
	zassert_equal(deliver(0, 3), 1);
	zassert_equal(route(0, 3)->next_hop, addr(2));

	disconnect(2);
	zassert_not_equal(deliver(0, 3), 0);
	zassert_equal(route(0, 3)->next_hop, addr(1));
	zassert_not_equal(deliver(3, 0), 0);
}

#define COLUMNS 5

/* Each node hears the nodes beside, above and below it, and with a weaker signal the diagonal ones */
static void connect_grid(void)
{
	for (int i = 0; i < NODES; i++) {
		int x = i % COLUMNS;

		if (x + 1 < COLUMNS) {
			connect(i, i + 1, -70);
		}

		if (i + COLUMNS < NODES) {
			connect(i, i + COLUMNS, -70);
		}

		if (x + 1 < COLUMNS && i + COLUMNS < NODES) {
			connect(i, i + COLUMNS + 1, -88);
		}

		if (x > 0 && i + COLUMNS < NODES) {
			connect(i, i + COLUMNS - 1, -88);
		}
	}
}

/* Exchanges frames between node 0 and each other node, and returns how many arrive */
static int exchange(void)
{
	int delivered = 0;
	int sent = 0;

	for (int i = 1; i < NODES; i++) {
		int there = deliver(0, i);
		int back = deliver(i, 0);

		delivered += (there > 0) + (back > 0);
		sent += (there > 0 ? there : ATTEMPTS) + (back > 0 ? back : ATTEMPTS);
	}

	TC_PRINT("%d of %d frames with %d transmissions\n", delivered, 2 * (NODES - 1), sent);
	return delivered;
}

/* Broadcasts from each node, and returns the percentage of receptions */
static int broadcast_all(void)
{
	int reached = 0;

	for (int i = 0; i < NODES; i++) {
		reached += broadcast(i, NODES);
	}

	TC_PRINT("%d of %d broadcast receptions\n", reached, NODES * (NODES - 1));
	return 100 * reached / (NODES * (NODES - 1));
}

ZTEST(zzb_mesh, test_grid)
{
	connect_grid();
	start_mesh(NODES);
	zassert_equal(exchange(), 2 * (NODES - 1));
	zassert_equal(broadcast_all(), 100);
}

ZTEST(zzb_mesh, test_grid_with_10_percent_loss)
{
	connect_grid();
	fake_radio_set_loss(10);
	start_mesh(NODES);
	zassert_equal(exchange(), 2 * (NODES - 1));
	zassert_true(broadcast_all() >= 99);
}

ZTEST(zzb_mesh, test_grid_with_30_percent_loss)
{
	connect_grid();
	fake_radio_set_loss(30);
	start_mesh(NODES);
	zassert_true(exchange() >= 2 * (NODES - 1) * 95 / 100);
	zassert_true(broadcast_all() >= 98);
}

/* The network recovers when the next hop of the longest route stops */
ZTEST(zzb_mesh, test_removed_router)
{
	int hop;

	connect_grid();
	start_mesh(NODES);
	zassert_equal(deliver(0, NODES - 1), 1);
	zassert_equal(deliver(NODES - 1, 0), 1);
	hop = route(0, NODES - 1)->next_hop - addr(1) + 1;
	disconnect(hop);
	zassert_not_equal(deliver(0, NODES - 1), 0);
	zassert_not_equal(deliver(NODES - 1, 0), 0);
	zassert_not_equal(route(0, NODES - 1)->next_hop, addr(hop));
}

static void *setup(void)
{
	fake_radio_reset();
	for (int i = 0; i < NODES; i++) {
		const struct zzb_node_config cfg = {.radio = fake_radios[i], .router = true};

		zassert_ok(zzb_node_init(&cfg, &nodes[i]));
	}

	return NULL;
}

static void before(void *fixture)
{
	fake_radio_reset();
	for (int i = 0; i < NODES; i++) {
		zassert_ok(zzb_nlme_reset_req(nodes[i]));
		disconnect(i);
	}
}

/* Every buffer is free when the relays and the repetitions have ended */
static void after(void *fixture)
{
	struct net_buf *bufs[CONFIG_ZZB_BUF_COUNT];

	for (int i = 0; i < NODES; i++) {
		zzb_nlme_reset_req(nodes[i]);
	}

	k_sleep(K_SECONDS(1));
	ARRAY_FOR_EACH(bufs, i) {
		bufs[i] = zzb_buf_alloc(K_NO_WAIT);
		zassert_not_null(bufs[i], "%d buffers are not free", CONFIG_ZZB_BUF_COUNT - (int)i);
	}

	ARRAY_FOR_EACH(bufs, i) {
		net_buf_unref(bufs[i]);
	}
}

ZTEST_SUITE(zzb_mesh, NULL, setup, before, after, NULL);
