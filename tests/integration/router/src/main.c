/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>
#include <zzb/zcl/basic.h>
#include <zzb/zcl/identify.h>
#include <zzb/zzb.h>

#include "aps/aps.h"
#include "bdb/bdb.h"
#include "common/fc.h"
#include "common/node.h"
#include "common/queue.h"
#include "fake_radio.h"
#include "nwk/nwk.h"
#include "parent.h"
#include "storage/settings.h"
#include "zcl/zcl.h"
#include "zdo/zdo.h"

#define TC_ADDR     0x0000
#define TC_EUI64    0x00124b0000000001ULL
#define ROUTER_ADDR 0x1234

/* The nodes on fake radios 1 to 3. The trust center on radio 0 hears only the first router. */
enum {
	ROUTER,
	SENSOR,
	FAR_ROUTER,
};

#define RADIO(node) ((node) + 1)

static struct zzb_node *nodes[CONFIG_ZZB_NODE_COUNT];

/* The events of the BDB callback per node */
static struct {
	int count;
	enum zzb_bdb_event event;
	enum zzb_bdb_status status;
} events[CONFIG_ZZB_NODE_COUNT];

static void record_event(struct zzb_node *node, enum zzb_bdb_event event,
			 enum zzb_bdb_status status)
{
	int i = zzb_node_index(node);

	events[i].count++;
	events[i].event = event;
	events[i].status = status;
}

static struct zzb_zcl_basic basic[CONFIG_ZZB_NODE_COUNT];
static struct zzb_zcl_identify identify[CONFIG_ZZB_NODE_COUNT];

#define NODE_DEVICE(i, source)                                                                     \
	static const struct zzb_zcl_cluster clusters_##i[] = {                                     \
		ZZB_ZCL_BASIC_SERVER(&basic[i]),                                                   \
		ZZB_ZCL_IDENTIFY_SERVER(&identify[i]),                                             \
	};                                                                                         \
	static const struct zzb_endpoint endpoints_##i[] = {{                                      \
		.id = 1,                                                                           \
		.profile = 0x0104,                                                                 \
		.device_id = 0x0008,                                                               \
		.clusters = clusters_##i,                                                          \
		.cluster_count = ARRAY_SIZE(clusters_##i),                                         \
	}};                                                                                        \
	static const struct zzb_device device_##i = {                                              \
		.power_source = source,                                                            \
		.endpoints = endpoints_##i,                                                        \
		.endpoint_count = 1,                                                               \
	}

NODE_DEVICE(0, ZZB_POWER_MAINS);
NODE_DEVICE(1, ZZB_POWER_DISPOSABLE);
NODE_DEVICE(2, ZZB_POWER_MAINS);

static const struct zzb_device *const devices[] = {&device_0, &device_1, &device_2};

static void set_link(int a, int b, bool up)
{
	fake_radio_set_link(a, b, up);
	fake_radio_set_link(b, a, up);
}

static void check_event(int node, enum zzb_bdb_event event)
{
	zassert_equal(events[node].count, 1);
	zassert_equal(events[node].event, event);
	zassert_equal(events[node].status, ZZB_BDB_SUCCESS);
	events[node].count = 0;
}

static struct zzb_nwk_neighbor *child_entry(int router, int child)
{
	struct zzb_nwk_neighbor *nb =
		zzb_nwk_neighbor_find_ext(nodes[router], nodes[child]->eui64);

	return nb != NULL && nb->relationship == ZZB_NWK_REL_CHILD ? nb : NULL;
}

static void steer(int node)
{
	const struct zzb_aps_key_pair *pair;

	zassert_ok(zzb_bdb_steering(nodes[node]));
	k_sleep(K_SECONDS(8));
	check_event(node, ZZB_BDB_EVENT_STEERING);

	pair = zzb_aps_key_pair_find(nodes[node], TC_EUI64);
	zassert_not_null(pair);
	zassert_mem_equal(pair->key, tc_link_key_b, ZZB_SEC_KEY_LEN);
	zassert_equal(pair->attr, ZZB_APS_KEY_VERIFIED);
}

/* Opens the network with Mgmt_Permit_Joining_req to the router, then node joins through it */
static void join_through_router(int node)
{
	static const uint8_t permit[] = {0x01, 180, 1};

	parent_select(0);
	parent_send_zdo(ZZB_ZDP_MGMT_PERMIT_JOINING_REQ, permit, sizeof(permit));
	steer(node);
	zassert_not_null(child_entry(ROUTER, node));
	zassert_equal(zzb_nwk_neighbor_parent(nodes[node])->ext_addr, nodes[ROUTER]->eui64);
}

/* The trust center reads ZCLVersion of node and gets a Read Attributes Response */
static void check_read(int node)
{
	static const uint8_t read[] = {0x00, 0x10, 0x00, 0x00, 0x00};
	int frames = parent_log.zcl_frames;

	parent_select(nodes[node]->eui64);
	parent_send_zcl(0x0000, read, sizeof(read));
	k_sleep(K_SECONDS(8));
	zassert_equal(parent_log.zcl_frames, frames + 1);
	zassert_equal(parent_log.zcl[1], 0x10);
	zassert_equal(parent_log.zcl[2], 0x01);
}

struct reboot_call {
	struct k_work work;
	struct zzb_node *node;
	int err;
};

/* The layers above the MAC start again from their records, as zzb_node_init() does */
static void reboot_handler(struct k_work *work)
{
	struct reboot_call *call = CONTAINER_OF(work, struct reboot_call, work);
	struct zzb_node *node = call->node;

	zzb_nwk_init(node);
	zzb_aps_init(node);
	zzb_zdo_init(node);
	zzb_zcl_init(node);
	call->err = zzb_settings_load(node);
	if (call->err == 0) {
		call->err = zzb_fc_start(&node->nwk.fc);
	}

	if (call->err == 0) {
		call->err = zzb_fc_start(&node->aps.fc);
	}

	zzb_zcl_start(node);
	zzb_bdb_init(node);
}

static void reboot(int node)
{
	struct reboot_call call = {.node = nodes[node]};

	zzb_call_sync(&call.work, reboot_handler);
	zassert_ok(call.err);
	zassert_ok(zzb_bdb_start(call.node));
}

ZTEST(zzb_router, test_router_joins)
{
	zassert_true(nodes[ROUTER]->nwk.started);
	zassert_equal(nodes[ROUTER]->nwk.nib.short_addr, ROUTER_ADDR);
	zassert_equal(parent_log.device_annces, 1);
	k_sleep(K_SECONDS(20));
	zassert_true(parent_log.link_statuses > 0);
	check_read(ROUTER);
}

/* The network key comes in a Tunnel command, and the router has one link key with the trust center */
ZTEST(zzb_router, test_sleepy_device_joins_through_router)
{
	join_through_router(SENSOR);
	zassert_equal(parent_log.update_devices, 1);
	zassert_equal(parent_log.update_device.update_device.ext_addr, nodes[SENSOR]->eui64);
	zassert_equal(parent_log.update_device.update_device.status,
		      ZZB_APS_DEVICE_UNSECURED_JOIN);
	zassert_equal(parent_log.device_annces, 2);
	check_read(SENSOR);
}

ZTEST(zzb_router, test_child_stays_after_a_reboot_of_the_router)
{
	uint16_t addr;

	join_through_router(SENSOR);
	addr = nodes[SENSOR]->nwk.nib.short_addr;
	reboot(ROUTER);
	k_sleep(K_SECONDS(1));
	check_event(ROUTER, ZZB_BDB_EVENT_INIT);
	zassert_true(nodes[ROUTER]->nwk.started);

	check_read(SENSOR);
	k_sleep(K_SECONDS(60));
	zassert_equal(nodes[SENSOR]->nwk.nib.short_addr, addr);
	zassert_not_null(child_entry(ROUTER, SENSOR));
	zassert_equal(events[SENSOR].count, 0);
	check_read(SENSOR);
}

/* The second hop: the far router reaches the trust center over a route */
ZTEST(zzb_router, test_child_rejoins_through_another_router)
{
	join_through_router(SENSOR);
	join_through_router(FAR_ROUTER);
	zassert_true(nodes[FAR_ROUTER]->nwk.started);
	check_read(FAR_ROUTER);
	k_sleep(K_SECONDS(35));

	set_link(RADIO(SENSOR), RADIO(FAR_ROUTER), true);
	set_link(RADIO(SENSOR), RADIO(ROUTER), false);
	k_sleep(K_SECONDS(60));
	check_event(SENSOR, ZZB_BDB_EVENT_REJOIN);
	zassert_not_null(child_entry(FAR_ROUTER, SENSOR));
	zassert_is_null(child_entry(ROUTER, SENSOR));
	zassert_equal(parent_log.update_device.update_device.ext_addr, nodes[SENSOR]->eui64);
	zassert_equal(parent_log.update_device.update_device.status,
		      ZZB_APS_DEVICE_SECURED_REJOIN);

	parent_select(nodes[SENSOR]->eui64);
	parent_discover_route();
	k_sleep(K_SECONDS(3));
	zassert_true(parent_log.route_replies > 0);
	check_read(SENSOR);
}

ZTEST(zzb_router, test_child_leaves)
{
	join_through_router(SENSOR);
	parent_select(nodes[SENSOR]->eui64);
	parent_send_mgmt_leave(false);
	k_sleep(K_SECONDS(10));
	zassert_equal(parent_log.mgmt_leave_rsps, 1);
	zassert_equal(parent_log.update_devices, 2);
	zassert_equal(parent_log.update_device.update_device.status, ZZB_APS_DEVICE_LEFT);
	zassert_is_null(child_entry(ROUTER, SENSOR));
}

/* The router is off while the network changes, then searches for it (BDB 7.1) */
static void restart_after_change(void)
{
	reboot(ROUTER);
	set_link(0, RADIO(ROUTER), true);
	k_sleep(K_MINUTES(4));
	check_event(ROUTER, ZZB_BDB_EVENT_INIT);
	k_sleep(K_MINUTES(2));
	check_event(ROUTER, ZZB_BDB_EVENT_REJOIN);
	zassert_true(nodes[ROUTER]->nwk.started);
	check_read(ROUTER);
}

ZTEST(zzb_router, test_router_finds_another_channel)
{
	set_link(0, RADIO(ROUTER), false);
	parent_set_channel(CHANNEL + 5);
	restart_after_change();
	zassert_equal(parent_log.rejoin_reqs, 1);
	zassert_equal(nodes[ROUTER]->nwk.nib.channel, CHANNEL + 5);

	/* The new channel is stored */
	reboot(ROUTER);
	k_sleep(K_SECONDS(1));
	check_read(ROUTER);
}

ZTEST(zzb_router, test_router_gets_a_changed_network_key)
{
	set_link(0, RADIO(ROUTER), false);
	parent_change_nwk_key();
	restart_after_change();
	zassert_equal(parent_log.nwk_key_seq, 1);

	reboot(ROUTER);
	k_sleep(K_SECONDS(1));
	check_read(ROUTER);
}

/* The searches during an outage of the trust center leave the router and its child as they are */
ZTEST(zzb_router, test_trust_center_offline)
{
	uint16_t addr;

	join_through_router(SENSOR);
	addr = nodes[SENSOR]->nwk.nib.short_addr;
	set_link(0, RADIO(ROUTER), false);
	k_sleep(K_MINUTES(60));
	zassert_equal(events[ROUTER].count, 1);
	zassert_equal(events[ROUTER].event, ZZB_BDB_EVENT_REJOIN);
	zassert_equal(events[ROUTER].status, ZZB_BDB_NO_NETWORK);
	events[ROUTER].count = 0;
	zassert_true(nodes[ROUTER]->nwk.started);
	zassert_equal(nodes[ROUTER]->nwk.nib.channel, CHANNEL);
	zassert_not_null(child_entry(ROUTER, SENSOR));
	zassert_equal(nodes[SENSOR]->nwk.nib.short_addr, addr);
	zassert_equal(events[SENSOR].count, 0);

	set_link(0, RADIO(ROUTER), true);
	k_sleep(K_SECONDS(20));
	check_read(SENSOR);
	k_sleep(K_MINUTES(15));
	check_event(ROUTER, ZZB_BDB_EVENT_REJOIN);
	check_read(ROUTER);
	check_read(SENSOR);
}

static void *setup(void)
{
	fake_radio_reset();
	ARRAY_FOR_EACH(nodes, i) {
		const struct zzb_node_config cfg = {
			.radio = fake_radios[RADIO(i)],
			.device = devices[i],
			.bdb_cb = record_event,
			.sleepy = i == SENSOR,
			.router = i != SENSOR,
		};

		zassert_ok(zzb_node_init(&cfg, &nodes[i]));
	}

	return NULL;
}

/* Every test starts with the first router on the network and the other nodes off it */
static void before(void *fixture)
{
	ARRAY_FOR_EACH(nodes, i) {
		zassert_ok(zzb_bdb_reset(nodes[i]));
	}

	k_sleep(K_MSEC(100));
	set_link(0, RADIO(ROUTER), true);
	set_link(0, RADIO(SENSOR), false);
	set_link(0, RADIO(FAR_ROUTER), false);
	set_link(RADIO(ROUTER), RADIO(SENSOR), true);
	set_link(RADIO(SENSOR), RADIO(FAR_ROUTER), false);
	parent_start(TC_ADDR, TC_EUI64, ROUTER_ADDR, ZZB_NWK_PARENT_POLL_KEEPALIVE);
	parent_send_key_after_join(true);
	memset(events, 0, sizeof(events));
	steer(ROUTER);
}

ZTEST_SUITE(zzb_router, NULL, setup, before, NULL, NULL);
