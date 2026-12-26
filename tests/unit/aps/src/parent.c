/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/net_buf.h>
#include <zephyr/ztest.h>

#include "aps/aps.h"
#include "aps/frame.h"
#include "common/buf.h"
#include "common/node.h"
#include "fakes.h"

#define ROUTER_ADDR 0x2222
#define CHILD_ADDR  0x3333
#define CHILD_EUI64 0x0011223344556677ULL

/* A secured command: header, auxiliary header, command ID and MIC */
#define TUNNELED_LEN 20

static struct zzb_node *router;
static struct zzb_node *tc;
static struct zzb_nwk_neighbor child;
static uint8_t tc_counter;

static void set_key(enum zzb_aps_key_attr attr, enum zzb_aps_link_key_type type)
{
	router->aps.aib.tc_addr = TC_EUI64;
	zassert_ok(zzb_apsme_set_link_key(router, TC_EUI64, key_b, attr, type));
}

static void *setup(void)
{
	router = test_node(0);
	tc = test_node(1);
	/* The suite before this one ends with records that do not load */
	zzb_aps_reset(router);
	zassert_ok(reboot(router));
	zassert_ok(zzb_apsme_set_link_key(tc, NODE_EUI64, key_b, ZZB_APS_KEY_VERIFIED,
					  ZZB_APS_LINK_KEY_UNIQUE));
	return NULL;
}

static void before(void *fixture)
{
	reset_fakes();
	/* Saves the frame counters */
	run_stack();
	zzb_aps_reset(router);
	router->router = true;
	set_key(ZZB_APS_KEY_VERIFIED, ZZB_APS_LINK_KEY_UNIQUE);
	child = (struct zzb_nwk_neighbor){
		.in_use = true,
		.ext_addr = CHILD_EUI64,
		.short_addr = CHILD_ADDR,
		.relationship = ZZB_NWK_REL_UNAUTH_CHILD,
	};
	zzb_nwk_neighbor_find_ext_fake.return_val = &child;
}

static void after(void *fixture)
{
	router->router = false;
	check_no_buffer_leak();
}

/* Checks that sent frame i is an Update Device to the trust center, which decrypts it */
static void check_update_device(int i, uint8_t flags, enum zzb_aps_device_status status)
{
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);
	struct zzb_aps_sec sec;
	struct zzb_aps_hdr hdr;
	struct zzb_aps_cmd cmd;

	zassert_equal(zzb_nlde_data_req_fake.arg2_history[i], 0x0000);
	zassert_true(zzb_nlde_data_req_fake.arg4_history[i]);
	zassert_equal(sent[i].meta.handle, ZZB_APS_OWN_HANDLE);

	net_buf_add_mem(buf, sent[i].data, sent[i].len);
	zassert_equal(zzb_aps_hdr_parse(buf->data, buf->len, &hdr), 2);
	zassert_equal(hdr.flags, flags);
	if (flags & ZZB_APS_SECURITY) {
		zassert_ok(zzb_aps_unsecure(tc, buf, 2, ROUTER_ADDR, &sec));
		zassert_equal(sec.key_id, ZZB_SEC_KEY_DATA);
	}

	zassert_equal(zzb_aps_cmd_parse(buf->data + 2, buf->len - 2, &cmd), buf->len - 2);
	net_buf_unref(buf);
	zassert_equal(cmd.id, ZZB_APS_CMD_UPDATE_DEVICE);
	zassert_equal(cmd.update_device.ext_addr, CHILD_EUI64);
	zassert_equal(cmd.update_device.short_addr, CHILD_ADDR);
	zassert_equal(cmd.update_device.status, status);
}

/* R22 Table 4-32 */
ZTEST(zzb_aps_parent, test_joined_device_is_reported)
{
	zzb_nlme_join_ind(router, CHILD_ADDR, CHILD_EUI64, 0x80, ZZB_NWK_JOIN_ASSOC, false);
	zzb_nlme_join_ind(router, CHILD_ADDR, CHILD_EUI64, 0x80, ZZB_NWK_JOIN_REJOIN, true);
	zzb_nlme_join_ind(router, CHILD_ADDR, CHILD_EUI64, 0x80, ZZB_NWK_JOIN_REJOIN, false);

	zassert_equal(zzb_nlde_data_req_fake.call_count, 3);
	check_update_device(0, ZZB_APS_SECURITY, ZZB_APS_DEVICE_UNSECURED_JOIN);
	check_update_device(1, ZZB_APS_SECURITY, ZZB_APS_DEVICE_SECURED_REJOIN);
	check_update_device(2, ZZB_APS_SECURITY, ZZB_APS_DEVICE_TC_REJOIN);
}

/* R22 4.6.3.6.2: a child that rejoins is reported by its next parent */
ZTEST(zzb_aps_parent, test_left_device_is_reported)
{
	zzb_nlme_child_leave_ind(router, CHILD_ADDR, CHILD_EUI64, true);
	zassert_equal(zzb_nlde_data_req_fake.call_count, 0);

	zzb_nlme_child_leave_ind(router, CHILD_ADDR, CHILD_EUI64, false);
	zassert_equal(zzb_nlde_data_req_fake.call_count, 1);
	check_update_device(0, ZZB_APS_SECURITY, ZZB_APS_DEVICE_LEFT);
}

/* R22 4.4.1.4: a trust center with a global key can require either form */
ZTEST(zzb_aps_parent, test_update_device_under_a_global_key)
{
	set_key(ZZB_APS_KEY_PROVISIONAL, ZZB_APS_LINK_KEY_GLOBAL);
	zzb_nlme_join_ind(router, CHILD_ADDR, CHILD_EUI64, 0x80, ZZB_NWK_JOIN_ASSOC, false);

	zassert_equal(zzb_nlde_data_req_fake.call_count, 2);
	check_update_device(0, ZZB_APS_SECURITY, ZZB_APS_DEVICE_UNSECURED_JOIN);
	check_update_device(1, 0, ZZB_APS_DEVICE_UNSECURED_JOIN);
}

ZTEST(zzb_aps_parent, test_update_device_without_a_key)
{
	set_key(ZZB_APS_KEY_UNVERIFIED, ZZB_APS_LINK_KEY_UNIQUE);
	zzb_nlme_join_ind(router, CHILD_ADDR, CHILD_EUI64, 0x80, ZZB_NWK_JOIN_ASSOC, false);
	zzb_aps_reset(router);
	zzb_nlme_join_ind(router, CHILD_ADDR, CHILD_EUI64, 0x80, ZZB_NWK_JOIN_ASSOC, false);
	zassert_equal(zzb_nlde_data_req_fake.call_count, 0);
}

/* The trust center sends cmd, with APS security under key_id unless flags is 0 */
static void receive_cmd(const struct zzb_aps_cmd *cmd, uint8_t flags, enum zzb_sec_key_id key_id,
			uint16_t nwk_src, bool nwk_security)
{
	const struct zzb_aps_hdr hdr = {
		.type = ZZB_APS_FRAME_CMD,
		.flags = flags,
		.counter = tc_counter++,
	};
	struct net_buf *buf = zzb_buf_alloc(K_NO_WAIT);

	net_buf_reserve(buf, ZZB_APS_AUX_MAX_LEN);
	zzb_aps_hdr_write(&hdr, net_buf_add(buf, 2));
	net_buf_add(buf, zzb_aps_cmd_write(cmd, net_buf_tail(buf)));
	if (flags & ZZB_APS_SECURITY) {
		zassert_ok(zzb_aps_secure(tc, buf, 2, key_b, key_id, true));
	}

	zzb_nlde_data_ind(router, buf, ROUTER_ADDR, nwk_src, nwk_security);
}

static const uint8_t tunneled[TUNNELED_LEN] = {0x21, 0x95, 0x30, [19] = 0xaa};
static const struct zzb_aps_cmd tunnel = {
	.id = ZZB_APS_CMD_TUNNEL,
	.tunnel = {.dst = CHILD_EUI64, .frame = tunneled, .len = sizeof(tunneled)},
};

/* R22 4.6.3.7.2: the child has no network key */
ZTEST(zzb_aps_parent, test_tunnel)
{
	receive_cmd(&tunnel, 0, 0, 0x0000, true);

	zassert_equal(zzb_nwk_neighbor_find_ext_fake.arg1_val, CHILD_EUI64);
	zassert_equal(zzb_nlde_data_req_fake.call_count, 1);
	zassert_equal(zzb_nlde_data_req_fake.arg2_val, CHILD_ADDR);
	zassert_false(zzb_nlde_data_req_fake.arg4_val);
	zassert_equal(sent[0].meta.handle, ZZB_APS_OWN_HANDLE);
	zassert_equal(sent[0].len, sizeof(tunneled));
	zassert_mem_equal(sent[0].data, tunneled, sizeof(tunneled));

	/* R22 Table 4-6: APS security is not required, and accepted */
	receive_cmd(&tunnel, ZZB_APS_SECURITY, ZZB_SEC_KEY_DATA, 0x0000, true);
	zassert_equal(zzb_nlde_data_req_fake.call_count, 2);
}

ZTEST(zzb_aps_parent, test_rejected_tunnels)
{
	receive_cmd(&tunnel, 0, 0, ROUTER_ADDR + 1, true);
	receive_cmd(&tunnel, 0, 0, 0x0000, false);
	receive_cmd(&tunnel, ZZB_APS_SECURITY, ZZB_SEC_KEY_LOAD, 0x0000, true);

	/* Only an unauthenticated child gets frames without NWK security (R22 4.6.3.2.3) */
	child.relationship = ZZB_NWK_REL_CHILD;
	receive_cmd(&tunnel, 0, 0, 0x0000, true);
	zzb_nwk_neighbor_find_ext_fake.return_val = NULL;
	receive_cmd(&tunnel, 0, 0, 0x0000, true);

	child.relationship = ZZB_NWK_REL_UNAUTH_CHILD;
	zzb_nwk_neighbor_find_ext_fake.return_val = &child;
	router->router = false;
	receive_cmd(&tunnel, 0, 0, 0x0000, true);
	zassert_equal(zzb_nlde_data_req_fake.call_count, 0);
}

/* R22 4.4.4.2 and Table 4-6: APS security is required */
ZTEST(zzb_aps_parent, test_remove_device)
{
	const struct zzb_aps_cmd cmd = {
		.id = ZZB_APS_CMD_REMOVE_DEVICE,
		.remove_device = CHILD_EUI64,
	};

	receive_cmd(&cmd, 0, 0, 0x0000, true);
	receive_cmd(&cmd, ZZB_APS_SECURITY, ZZB_SEC_KEY_LOAD, 0x0000, true);
	router->router = false;
	receive_cmd(&cmd, ZZB_APS_SECURITY, ZZB_SEC_KEY_DATA, 0x0000, true);
	zassert_equal(zzb_apsme_remove_device_ind_fake.call_count, 0);

	router->router = true;
	receive_cmd(&cmd, ZZB_APS_SECURITY, ZZB_SEC_KEY_DATA, 0x0000, true);
	zassert_equal(zzb_apsme_remove_device_ind_fake.call_count, 1);
	zassert_equal_ptr(zzb_apsme_remove_device_ind_fake.arg0_val, router);
	zassert_equal(zzb_apsme_remove_device_ind_fake.arg1_val, CHILD_EUI64);
}

ZTEST_SUITE(zzb_aps_parent, NULL, setup, before, after, NULL);
