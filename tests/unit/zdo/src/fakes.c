/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>
#include <zephyr/fff.h>
#include <zephyr/ztest.h>
#include <zzb/zzb.h>

#include "common/node.h"
#include "fakes.h"
#include "zdo/zdo.h"

DEFINE_FFF_GLOBALS;

DEFINE_FAKE_VALUE_FUNC(int, zzb_apsde_data_req, struct zzb_node *, struct net_buf *,
		       const struct zzb_apsde_req *);
DEFINE_FAKE_VALUE_FUNC(int, zzb_apsme_set_tc_addr, struct zzb_node *, uint64_t);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nlme_set_active_key, struct zzb_node *, uint8_t);
DEFINE_FAKE_VALUE_FUNC(uint16_t, zzb_nlme_get_short_addr, const struct zzb_node *);
DEFINE_FAKE_VALUE_FUNC(uint8_t, zzb_nlme_get_capability, const struct zzb_node *);
DEFINE_FAKE_VALUE_FUNC(uint64_t, zzb_nlme_get_ext_pan_id, const struct zzb_node *);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nlme_set_channel, struct zzb_node *, uint8_t, uint8_t);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nwk_addr_map_find, struct zzb_node *, uint64_t, uint16_t *);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nlme_set_addr_map, struct zzb_node *, uint64_t, uint16_t);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nlme_permit_joining_req, struct zzb_node *, uint8_t);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nlme_remove_child_req, struct zzb_node *, uint64_t, bool);
DEFINE_FAKE_VOID_FUNC(zzb_nwk_child_remove, struct zzb_node *, struct zzb_nwk_neighbor *);
DEFINE_FAKE_VOID_FUNC(zzb_nwk_verify_addr, struct zzb_node *, uint16_t, uint64_t);
DEFINE_FAKE_VALUE_FUNC(bool, zzb_nwk_link_up, const struct zzb_nwk_neighbor *);
DEFINE_FAKE_VOID_FUNC(zzb_nwk_poll_hold, struct zzb_node *, enum zzb_nwk_hold, bool);
DEFINE_FAKE_VOID_FUNC(zzb_bdb_nwk_key_ind, struct zzb_node *);
DEFINE_FAKE_VOID_FUNC(zzb_bdb_leave, struct zzb_node *, bool);
DEFINE_FAKE_VOID_FUNC(zzb_bdb_tc_link_key_ind, struct zzb_node *, uint64_t, const uint8_t *);
DEFINE_FAKE_VOID_FUNC(zzb_zdo_node_desc_conf, struct zzb_node *, uint8_t, uint16_t, uint16_t);
DEFINE_FAKE_VOID_FUNC(zzb_zdo_simple_desc_conf, struct zzb_node *, uint8_t, uint16_t,
		      const struct zzb_zdo_simple_desc *);
DEFINE_FAKE_VOID_FUNC(zzb_zdo_ieee_addr_conf, struct zzb_node *, uint8_t, uint16_t, uint64_t);
DEFINE_FAKE_VALUE_FUNC(int, zzb_apsme_bind_req, struct zzb_node *, const struct zzb_aps_binding *);
DEFINE_FAKE_VALUE_FUNC(int, zzb_apsme_unbind_req, struct zzb_node *,
		       const struct zzb_aps_binding *);
DEFINE_FAKE_VOID_FUNC(zzb_zcl_data_ind, struct zzb_node *, struct net_buf *,
		      const struct zzb_apsde_ind *);

struct frame_copy sent[8];
struct set_nwk_key_calls set_nwk_key;
struct zzb_aps_binding binding;

static void zcl_data_ind_drop(struct zzb_node *node, struct net_buf *buf,
			      const struct zzb_apsde_ind *ind)
{
	net_buf_unref(buf);
}

static int bind_copy(struct zzb_node *node, const struct zzb_aps_binding *arg)
{
	binding = *arg;
	return 0;
}

void zzb_nlme_set_nwk_key(struct zzb_node *node, const uint8_t key[ZZB_SEC_KEY_LEN], uint8_t seq)
{
	set_nwk_key.count++;
	set_nwk_key.key = key;
	set_nwk_key.seq = seq;
}

/* Basic, Identify and On/Off servers of an On/Off Light */
static const struct zzb_zcl_cluster light[] = {
	{.id = 0x0000, .server = true},
	{.id = 0x0003, .server = true},
	{.id = 0x0006, .server = true},
};

/* Basic and Identify servers, Identify and On/Off clients of an On/Off Light Switch */
static const struct zzb_zcl_cluster light_switch[] = {
	{.id = 0x0000, .server = true},
	{.id = 0x0003, .server = true},
	{.id = 0x0003},
	{.id = 0x0006},
};

static const struct zzb_endpoint endpoints[] = {
	{
		.id = 1,
		.profile = 0x0104,
		.device_id = 0x0100,
		.device_version = 1,
		.clusters = light,
		.cluster_count = ARRAY_SIZE(light),
	},
	{
		.id = 2,
		.profile = 0x0104,
		.device_id = 0x0103,
		.clusters = light_switch,
		.cluster_count = ARRAY_SIZE(light_switch),
	},
};

static const struct zzb_device device = {
	.manufacturer_code = 0x1234,
	.power_source = ZZB_POWER_MAINS,
	.endpoints = endpoints,
	.endpoint_count = ARRAY_SIZE(endpoints),
};

static int apsde_data_req_take(struct zzb_node *node, struct net_buf *buf,
			       const struct zzb_apsde_req *req)
{
	struct frame_copy *copy = &sent[zzb_apsde_data_req_fake.call_count - 1];

	zassert_true(zzb_apsde_data_req_fake.call_count <= ARRAY_SIZE(sent));
	zassert_true(buf->len <= sizeof(copy->data));
	copy->req = *req;
	copy->handle = zzb_frame_meta(buf)->handle;
	memcpy(copy->data, buf->data, buf->len);
	copy->len = buf->len;
	net_buf_unref(buf);
	return 0;
}

struct zzb_node *test_node(void)
{
	static struct zzb_node *node;
	const struct zzb_node_config cfg = {
		.eui64 = NODE_EUI64,
		.device = &device,
	};

	if (node == NULL) {
		zassert_ok(zzb_node_init(&cfg, &node));
	}

	return node;
}

struct zzb_zdo_simple_desc simple_desc;
uint8_t simple_desc_in[16];
uint8_t simple_desc_out[16];

static void simple_desc_copy(struct zzb_node *node, uint8_t status, uint16_t addr,
			     const struct zzb_zdo_simple_desc *desc)
{
	if (desc == NULL) {
		return;
	}

	zassert_true(2 * desc->in_count <= sizeof(simple_desc_in));
	zassert_true(2 * desc->out_count <= sizeof(simple_desc_out));
	simple_desc = *desc;
	memcpy(simple_desc_in, desc->in, 2 * desc->in_count);
	memcpy(simple_desc_out, desc->out, 2 * desc->out_count);
}

void reset_fakes(void)
{
	RESET_FAKE(zzb_apsde_data_req);
	RESET_FAKE(zzb_apsme_set_tc_addr);
	RESET_FAKE(zzb_nlme_set_active_key);
	RESET_FAKE(zzb_nlme_get_short_addr);
	RESET_FAKE(zzb_nlme_get_capability);
	RESET_FAKE(zzb_nlme_get_ext_pan_id);
	RESET_FAKE(zzb_nlme_set_channel);
	RESET_FAKE(zzb_nwk_addr_map_find);
	RESET_FAKE(zzb_nlme_set_addr_map);
	RESET_FAKE(zzb_nlme_permit_joining_req);
	RESET_FAKE(zzb_nlme_remove_child_req);
	RESET_FAKE(zzb_nwk_child_remove);
	RESET_FAKE(zzb_nwk_verify_addr);
	RESET_FAKE(zzb_nwk_link_up);
	RESET_FAKE(zzb_nwk_poll_hold);
	RESET_FAKE(zzb_bdb_nwk_key_ind);
	RESET_FAKE(zzb_bdb_leave);
	RESET_FAKE(zzb_bdb_tc_link_key_ind);
	RESET_FAKE(zzb_zdo_node_desc_conf);
	RESET_FAKE(zzb_zdo_simple_desc_conf);
	RESET_FAKE(zzb_zdo_ieee_addr_conf);
	RESET_FAKE(zzb_apsme_bind_req);
	RESET_FAKE(zzb_apsme_unbind_req);
	RESET_FAKE(zzb_zcl_data_ind);
	FFF_RESET_HISTORY();
	set_nwk_key = (struct set_nwk_key_calls){0};

	zzb_apsde_data_req_fake.custom_fake = apsde_data_req_take;
	zzb_apsme_bind_req_fake.custom_fake = bind_copy;
	zzb_apsme_unbind_req_fake.custom_fake = bind_copy;
	zzb_zcl_data_ind_fake.custom_fake = zcl_data_ind_drop;
	zzb_zdo_simple_desc_conf_fake.custom_fake = simple_desc_copy;
	binding = (struct zzb_aps_binding){0};
	zzb_nlme_get_short_addr_fake.return_val = NODE_ADDR;
	zzb_nwk_addr_map_find_fake.return_val = -ENOENT;
	/* Receiver on when idle, allocate address */
	zzb_nlme_get_capability_fake.return_val = 0x88;
}

void check_no_buffer_leak(void)
{
	struct net_buf *bufs[CONFIG_ZZB_BUF_COUNT];

	ARRAY_FOR_EACH(bufs, i) {
		bufs[i] = zzb_buf_alloc(K_NO_WAIT);
		zassert_not_null(bufs[i], "buffer leak");
	}

	ARRAY_FOR_EACH(bufs, i) {
		net_buf_unref(bufs[i]);
	}
}

void receive_ind(const struct zzb_apsde_ind *ind, const uint8_t *asdu, size_t len)
{
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	zassert_not_null(buf);
	net_buf_add_mem(buf, asdu, len);
	zzb_apsde_data_ind(test_node(), buf, ind);
}

void receive(uint16_t cluster, uint16_t dst_addr, const uint8_t *asdu, size_t len)
{
	const struct zzb_apsde_ind ind = {
		.dst_addr = dst_addr,
		.src_addr = REQUESTER_ADDR,
		.cluster = cluster,
		.security = ZZB_APS_SECURED_NWK_KEY,
	};

	receive_ind(&ind, asdu, len);
}

void check_response(int i, uint16_t cluster, const uint8_t *asdu, size_t len)
{
	const struct frame_copy *copy = &sent[i];

	zassert_true(zzb_apsde_data_req_fake.call_count > i);
	zassert_equal(copy->req.dst_mode, ZZB_APS_ADDR_SHORT);
	zassert_equal(copy->req.dst_addr, REQUESTER_ADDR);
	zassert_equal(copy->req.dst_ep, 0);
	zassert_equal(copy->req.src_ep, 0);
	zassert_equal(copy->req.profile, 0x0000);
	zassert_equal(copy->req.cluster, cluster);
	zassert_equal(copy->req.tx_options, ZZB_APS_TX_ACK);
	zassert_equal(copy->handle, ZZB_ZDO_HANDLE);
	zassert_equal(copy->len, len);
	zassert_mem_equal(copy->data, asdu, len);
}
