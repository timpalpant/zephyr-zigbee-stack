/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>
#include <zephyr/fff.h>
#include <zephyr/ztest.h>
#include <zzb/zzb.h>

#include "common/node.h"
#include "common/queue.h"
#include "fakes.h"
#include "storage/settings.h"

DEFINE_FFF_GLOBALS;

DEFINE_FAKE_VALUE_FUNC(bool, zzb_nwk_key_pending, const struct zzb_node *);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nlde_data_req, struct zzb_node *, struct net_buf *, uint16_t,
		       uint8_t, bool);
DEFINE_FAKE_VALUE_FUNC(struct zzb_nwk_neighbor *, zzb_nwk_neighbor_find_short, struct zzb_node *,
		       uint16_t);
DEFINE_FAKE_VALUE_FUNC(struct zzb_nwk_neighbor *, zzb_nwk_neighbor_find_ext, struct zzb_node *,
		       uint64_t);
DEFINE_FAKE_VALUE_FUNC(int, zzb_nwk_addr_map_find, struct zzb_node *, uint64_t, uint16_t *);
DEFINE_FAKE_VALUE_FUNC(uint64_t, zzb_nwk_addr_map_ext, struct zzb_node *, uint16_t);
DEFINE_FAKE_VOID_FUNC(zzb_nwk_poll_hold, struct zzb_node *, enum zzb_nwk_hold, bool);
DEFINE_FAKE_VOID_FUNC(zzb_nwk_poll_fast, struct zzb_node *);
DEFINE_FAKE_VOID_FUNC(zzb_apsde_data_conf, struct zzb_node *, uint8_t, uint8_t);
DEFINE_FAKE_VOID_FUNC(zzb_apsde_data_ind, struct zzb_node *, struct net_buf *,
		      const struct zzb_apsde_ind *);
DEFINE_FAKE_VOID_FUNC(zzb_apsme_transport_key_ind, struct zzb_node *, uint64_t,
		      enum zzb_aps_key_type, const uint8_t *, uint8_t);
DEFINE_FAKE_VOID_FUNC(zzb_apsme_switch_key_ind, struct zzb_node *, uint64_t, uint8_t);
DEFINE_FAKE_VOID_FUNC(zzb_apsme_remove_device_ind, struct zzb_node *, uint64_t);
DEFINE_FAKE_VOID_FUNC(zzb_apsme_confirm_key_ind, struct zzb_node *, uint8_t, uint64_t,
		      enum zzb_aps_key_type);

struct frame_copy sent[8];
struct frame_copy data_ind;
struct zzb_apsde_ind ind;
uint8_t transported_key[ZZB_SEC_KEY_LEN];

const uint8_t key_b[ZZB_SEC_KEY_LEN] = {
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
	0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
};

static void copy_frame(struct frame_copy *copy, struct net_buf *buf)
{
	zassert_true(buf->len <= sizeof(copy->data));
	memcpy(copy->data, buf->data, buf->len);
	copy->len = buf->len;
	copy->meta = *zzb_frame_meta(buf);
}

static int nlde_data_req_take(struct zzb_node *node, struct net_buf *buf, uint16_t dst_addr,
			      uint8_t radius, bool secure)
{
	zassert_true(zzb_nlde_data_req_fake.call_count <= ARRAY_SIZE(sent));
	copy_frame(&sent[zzb_nlde_data_req_fake.call_count - 1], buf);
	net_buf_unref(buf);
	return 0;
}

static void apsde_data_ind_take(struct zzb_node *node, struct net_buf *buf,
				const struct zzb_apsde_ind *params)
{
	copy_frame(&data_ind, buf);
	ind = *params;
	net_buf_unref(buf);
}

static void transport_key_ind_copy(struct zzb_node *node, uint64_t src_addr,
				   enum zzb_aps_key_type type, const uint8_t *key, uint8_t seq)
{
	memcpy(transported_key, key, ZZB_SEC_KEY_LEN);
}

/* BDB 10.1.1: "83FE D340 7A93 9723 A5C6 39B2 6916 D505 C3B5" and the key of BDB 10.1.2 */
static const uint8_t install_code[] = {
	0x83, 0xfe, 0xd3, 0x40, 0x7a, 0x93, 0x97, 0x23, 0xa5,
	0xc6, 0x39, 0xb2, 0x69, 0x16, 0xd5, 0x05, 0xc3, 0xb5,
};

const uint8_t install_code_key[ZZB_SEC_KEY_LEN] = {
	0x66, 0xb6, 0x90, 0x09, 0x81, 0xe1, 0xee, 0x3c,
	0xa4, 0x20, 0x6b, 0x6b, 0x86, 0x1c, 0x02, 0xbb,
};

struct zzb_node *test_node(int index)
{
	static const uint64_t eui64[] = {NODE_EUI64, TC_EUI64, IC_NODE_EUI64};
	static struct zzb_node *nodes[ARRAY_SIZE(eui64)];

	if (nodes[0] == NULL) {
		ARRAY_FOR_EACH(nodes, i) {
			const struct zzb_node_config cfg = {
				.eui64 = eui64[i],
				.install_code = eui64[i] == IC_NODE_EUI64 ? install_code : NULL,
				.install_code_len = sizeof(install_code),
			};

			zassert_ok(zzb_node_init(&cfg, &nodes[i]));
		}
	}

	return nodes[index];
}

void reset_fakes(void)
{
	RESET_FAKE(zzb_nwk_key_pending);
	RESET_FAKE(zzb_nlde_data_req);
	RESET_FAKE(zzb_nwk_neighbor_find_short);
	RESET_FAKE(zzb_nwk_neighbor_find_ext);
	RESET_FAKE(zzb_nwk_addr_map_find);
	RESET_FAKE(zzb_nwk_addr_map_ext);
	RESET_FAKE(zzb_nwk_poll_hold);
	RESET_FAKE(zzb_nwk_poll_fast);
	RESET_FAKE(zzb_apsde_data_conf);
	RESET_FAKE(zzb_apsde_data_ind);
	RESET_FAKE(zzb_apsme_transport_key_ind);
	RESET_FAKE(zzb_apsme_switch_key_ind);
	RESET_FAKE(zzb_apsme_remove_device_ind);
	RESET_FAKE(zzb_apsme_confirm_key_ind);
	FFF_RESET_HISTORY();

	zzb_nlde_data_req_fake.custom_fake = nlde_data_req_take;
	zzb_nwk_addr_map_find_fake.return_val = -ENOENT;
	zzb_apsde_data_ind_fake.custom_fake = apsde_data_ind_take;
	zzb_apsme_transport_key_ind_fake.custom_fake = transport_key_ind_copy;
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

struct reboot_call {
	struct k_work work;
	struct zzb_node *node;
	int err;
};

static void reboot_handler(struct k_work *work)
{
	struct reboot_call *call = CONTAINER_OF(work, struct reboot_call, work);

	zzb_aps_init(call->node);
	call->err = zzb_settings_load(call->node);
	if (call->err == 0) {
		call->err = zzb_fc_start(&call->node->aps.fc);
	}
}

int reboot(struct zzb_node *node)
{
	struct reboot_call call = {.node = node};

	zzb_call_sync(&call.work, reboot_handler);
	return call.err;
}

/* The test thread is cooperative and has a lower priority than the stack thread */
void run_stack(void)
{
	k_yield();
}
