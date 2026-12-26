/* SPDX-License-Identifier: Apache-2.0 */

/*
 * libFuzzer target for the receive path. An input is a flags byte and a sequence of records:
 * operation, length and data. The records reach the stack as frames of the parent, which is also
 * the trust center, or of another neighbor, with valid security, so the fuzzer gets past the MIC
 * checks.
 */

#include <string.h>
#include <irq_ctrl.h>
#include <nsi_cpu_if.h>
#include <nsi_main_semipublic.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zzb/bdb.h>
#include <zzb/zcl.h>
#include <zzb/zzb.h>

#include "aps/aps.h"
#include "aps/frame.h"
#include "bdb/bdb.h"
#include "common/buf.h"
#include "common/node.h"
#include "common/queue.h"
#include "fuzz.h"
#include "mac/frame.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"
#include "sec/aux_hdr.h"
#include "sec/ccm.h"
#include "sec/hmac.h"
#include "sec/key_cache.h"
#include "zcl/frame.h"

#define PAN_ID       0x1a62
#define EXT_PAN_ID   0x00124b0000001a62ULL
#define CHANNEL      15
#define PARENT_ADDR  0x0000
#define PARENT_EUI64 0x00124b0000000001ULL
#define CHILD_ADDR   0x1234
#define CHILD_EUI64  0x00124b0000000002ULL
/* Radius of the frames, enough for a router to relay them */
#define RADIUS       5

/* Flags of the input */
#define INPUT_OFF_NETWORK BIT(0)
#define INPUT_SLEEPY      BIT(1)
#define INPUT_ROUTER      BIT(2)

/* The operation byte: operation in bits 0 to 3, modifiers above */
#define OP_MASK      0x0f
/* The frame waits for the next transmission of the node */
#define OP_ARM       BIT(4)
/* The NWK destination is 0xfffd, or 0xfffc on a router */
#define OP_BROADCAST BIT(5)
/* No NWK security */
#define OP_PLAIN     BIT(6)
/* The APS frame has link key security */
#define OP_LINK_KEY  BIT(7)

enum op {
	/* PSDU */
	OP_MAC,
	/* NWK command: identifier and payload */
	OP_NWK_CMD,
	/* NWK frame from the header on, secured when its header says so */
	OP_NWK_RAW,
	/* APS frame from the header on */
	OP_APS_RAW,
	/* APS command: key identifier, command identifier and payload */
	OP_APS_CMD,
	/* Cluster and payload */
	OP_ZDO,
	/* Endpoint index, cluster index, ZCL frame control, command and payload */
	OP_ZCL,
	/* Time to wait: a 16-bit number of 10 ms */
	OP_WAIT,
	/* Behavior of the radio, and RSSI of the next frames */
	OP_RADIO,
	/* A call of the application */
	OP_CALL,
	/*
	 * Endpoint index, cluster index, 1 for a report configuration or 0 for a write, then
	 * records: attribute index and 8 bytes, the value or the intervals and the reportable
	 * change
	 */
	OP_ATTR,
	/* The device that sends the next frames: index in senders, or a router without an entry */
	OP_SENDER,
};

struct sender {
	uint64_t ext_addr;
	/* Used while the node has no neighbor entry for the sender */
	uint16_t short_addr;
	/* Capability Information of a child, 0 for the other devices */
	uint8_t capability;
	enum zzb_nwk_relationship relationship;
};

static const struct sender senders[] = {
	{PARENT_EUI64, PARENT_ADDR, 0, ZZB_NWK_REL_PARENT},
	{0x00124b0000000003ULL, 0x3333, 0, ZZB_NWK_REL_SIBLING},
	{0x00124b0000000004ULL, 0x4444, ZZB_NWK_CAP_ALLOC_ADDR | ZZB_NWK_CAP_RX_ON_IDLE,
	 ZZB_NWK_REL_CHILD},
	{0x00124b0000000005ULL, 0x5555, ZZB_NWK_CAP_ALLOC_ADDR, ZZB_NWK_REL_CHILD},
	{0x00124b0000000006ULL, 0x6666, ZZB_NWK_CAP_ALLOC_ADDR, ZZB_NWK_REL_UNAUTH_CHILD},
};

/* The routers without an entry have the number of the operation in their addresses */
#define STRANGER_EUI64 0x00124b0000000100ULL
#define STRANGER_ADDR  0x7700

/* Longest frame an operation builds from the data of a record */
#define DATA_MAX 80

/* A record of OP_ATTR, and the longest record it becomes */
#define ATTR_RECORD_LEN       9
#define ATTR_FRAME_RECORD_MAX 12

/* Limits of the time that the node needs to end its procedures */
#define SETTLE_STEP_MS 50
#define SETTLE_MAX_MS  120000

static const uint8_t nwk_key[ZZB_SEC_KEY_LEN] = {
	0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
	0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
};

/* Group and scene commands address it */
#define GROUP 0x0001

static struct zzb_node *node;
static struct sender sender;
static uint32_t nwk_fc;
static uint32_t aps_fc;
static uint8_t nwk_seq;
static uint8_t aps_counter;

static const uint8_t *input;
static size_t input_len;
static volatile bool input_done;

static K_SEM_DEFINE(input_sem, 0, 1);

static uint16_t sender_addr(void)
{
	const struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_ext(node, sender.ext_addr);

	return nb != NULL ? nb->short_addr : sender.short_addr;
}

static void send_mac(const uint8_t *payload, size_t len, uint8_t modifiers)
{
	const struct zzb_mac_hdr hdr = {
		.type = ZZB_MAC_FRAME_DATA,
		.dst = {.mode = ZZB_MAC_ADDR_SHORT,
			.pan_id = PAN_ID,
			.short_addr = node->nwk.nib.short_addr},
		.src = {.mode = ZZB_MAC_ADDR_SHORT, .pan_id = PAN_ID, .short_addr = sender_addr()},
	};
	uint8_t frame[ZZB_BUF_SIZE];
	size_t hdr_len = zzb_mac_hdr_write(&hdr, frame);

	len = MIN(len, sizeof(frame) - 2 - hdr_len);
	memcpy(frame + hdr_len, payload, len);
	if (modifiers & OP_ARM) {
		fuzz_radio_arm(frame, hdr_len + len);
	} else {
		fuzz_radio_rx(frame, hdr_len + len);
	}
}

/* Sends payload after the NWK header in hdr[0, hdr_len) */
static void send_secured(const uint8_t *hdr, size_t hdr_len, const uint8_t *payload, size_t len,
			 uint8_t modifiers)
{
	const struct zzb_sec_aux_hdr aux = {
		.key_id = ZZB_SEC_KEY_NWK,
		.ext_nonce = true,
		.frame_counter = nwk_fc++,
		.src_addr = sender.ext_addr,
	};
	uint8_t frame[2 * ZZB_BUF_SIZE];
	size_t n = hdr_len;
	psa_key_id_t id;
	int err;

	memcpy(frame, hdr, hdr_len);
	n += zzb_sec_aux_hdr_write(&aux, frame + n);
	memcpy(frame + n, payload, len);
	n += len;
	err = zzb_sec_key_get(nwk_key, &id);
	__ASSERT_NO_MSG(err == 0);
	err = zzb_sec_frame_encrypt(id, sender.ext_addr, frame, hdr_len, n);
	__ASSERT_NO_MSG(err == 0);
	send_mac(frame, n + ZZB_SEC_MIC_LEN, modifiers);
}

static void send_nwk(enum zzb_nwk_frame_type type, uint16_t flags, const uint8_t *payload,
		     size_t len, uint8_t modifiers)
{
	bool secure = !(modifiers & OP_PLAIN);
	uint16_t broadcast = node->router ? 0xfffc : 0xfffd;
	const struct zzb_nwk_hdr hdr = {
		.type = type,
		.flags = flags | (secure ? ZZB_NWK_SECURITY : 0),
		.dst = (modifiers & OP_BROADCAST) ? broadcast : node->nwk.nib.short_addr,
		.src = sender_addr(),
		.radius = RADIUS,
		.seq = nwk_seq++,
		.dst_ext = CHILD_EUI64,
		.src_ext = sender.ext_addr,
	};
	uint8_t frame[2 * ZZB_BUF_SIZE];
	size_t hdr_len = zzb_nwk_hdr_write(&hdr, frame);

	if (secure) {
		send_secured(frame, hdr_len, payload, len, modifiers);
		return;
	}

	memcpy(frame + hdr_len, payload, len);
	send_mac(frame, hdr_len + len, modifiers);
}

static void send_nwk_raw(const uint8_t *data, size_t len, uint8_t modifiers)
{
	struct zzb_nwk_hdr hdr;
	int hdr_len = zzb_nwk_hdr_parse(data, len, &hdr);

	if (hdr_len > 0 && (hdr.flags & ZZB_NWK_SECURITY)) {
		send_secured(data, hdr_len, data + hdr_len, len - hdr_len, modifiers);
		return;
	}

	send_mac(data, len, modifiers);
}

static const uint8_t *link_key(void)
{
	const struct zzb_aps_key_pair *pair = zzb_aps_key_pair_find(node, PARENT_EUI64);

	return pair != NULL ? pair->key : zzb_aps_default_tc_link_key;
}

static void frame_key(enum zzb_sec_key_id key_id, psa_key_id_t *id)
{
	/* R22 4.5.3 */
	uint8_t input_byte = key_id == ZZB_SEC_KEY_TRANSPORT ? 0x00 : 0x02;
	uint8_t key[ZZB_SEC_KEY_LEN];
	int err;

	memcpy(key, link_key(), sizeof(key));
	if (key_id != ZZB_SEC_KEY_DATA) {
		err = zzb_sec_hmac(link_key(), input_byte, key);
		__ASSERT_NO_MSG(err == 0);
	}

	err = zzb_sec_key_get(key, id);
	__ASSERT_NO_MSG(err == 0);
}

static void send_aps(struct zzb_aps_hdr hdr, enum zzb_sec_key_id key_id, const uint8_t *payload,
		     size_t len, uint8_t modifiers)
{
	const struct zzb_sec_aux_hdr aux = {
		.key_id = key_id,
		.ext_nonce = true,
		.frame_counter = aps_fc++,
		.src_addr = PARENT_EUI64,
	};
	uint8_t frame[2 * ZZB_BUF_SIZE];
	psa_key_id_t id;
	size_t hdr_len;
	size_t n;
	int err;

	hdr.counter = aps_counter++;
	hdr.flags |= (modifiers & OP_LINK_KEY) ? ZZB_APS_SECURITY : 0;
	hdr_len = zzb_aps_hdr_write(&hdr, frame);
	n = hdr_len;
	if (modifiers & OP_LINK_KEY) {
		n += zzb_sec_aux_hdr_write(&aux, frame + n);
	}

	memcpy(frame + n, payload, len);
	n += len;
	if (modifiers & OP_LINK_KEY) {
		frame_key(key_id, &id);
		err = zzb_sec_frame_encrypt(id, PARENT_EUI64, frame, hdr_len, n);
		__ASSERT_NO_MSG(err == 0);
		n += ZZB_SEC_MIC_LEN;
	}

	send_nwk(ZZB_NWK_FRAME_DATA, 0, frame, n, modifiers);
}

static void send_aps_cmd(const uint8_t *data, size_t len, uint8_t modifiers)
{
	static const enum zzb_sec_key_id key_ids[] = {
		ZZB_SEC_KEY_DATA,
		ZZB_SEC_KEY_TRANSPORT,
		ZZB_SEC_KEY_LOAD,
	};
	const struct zzb_aps_hdr hdr = {
		.type = ZZB_APS_FRAME_CMD,
	};

	if (len > 0) {
		send_aps(hdr, key_ids[data[0] % ARRAY_SIZE(key_ids)], data + 1, len - 1, modifiers);
	}
}

static void send_zdo(const uint8_t *data, size_t len, uint8_t modifiers)
{
	struct zzb_aps_hdr hdr = {
		.type = ZZB_APS_FRAME_DATA,
		.flags = ZZB_APS_ACK_REQ,
	};

	if (len >= 2) {
		hdr.cluster = sys_get_le16(data);
		send_aps(hdr, ZZB_SEC_KEY_DATA, data + 2, len - 2, modifiers);
	}
}

/* A broadcast goes to GROUP */
static void send_zcl(const uint8_t *data, size_t len, uint8_t modifiers)
{
	bool group = modifiers & OP_BROADCAST;
	const struct zzb_zcl_cluster *cl;
	const struct zzb_endpoint *ep;
	uint8_t frame[2 * ZZB_BUF_SIZE];
	struct zzb_aps_hdr hdr = {
		.type = ZZB_APS_FRAME_DATA,
		.delivery = group ? ZZB_APS_DELIVERY_GROUP : ZZB_APS_DELIVERY_UNICAST,
		.flags = group ? 0 : ZZB_APS_ACK_REQ,
		.group = GROUP,
		.src_ep = 1,
	};
	struct zzb_zcl_hdr zcl = {0};
	size_t hdr_len;

	if (len < 4) {
		return;
	}

	ep = &fuzz_device->endpoints[data[0] % fuzz_device->endpoint_count];
	cl = &ep->clusters[data[1] % ep->cluster_count];
	hdr.dst_ep = ep->id;
	hdr.profile = ep->profile;
	hdr.cluster = cl->id;
	zcl.type = data[2] & 1;
	zcl.flags = (data[2] & ZZB_ZCL_DISABLE_DEFAULT_RSP) | (cl->server ? 0 : ZZB_ZCL_TO_CLIENT);
	zcl.cmd = data[3];
	hdr_len = zzb_zcl_hdr_write(&zcl, frame);
	memcpy(frame + hdr_len, data + 4, len - 4);
	send_aps(hdr, ZZB_SEC_KEY_DATA, frame, hdr_len + len - 4, modifiers);
}

/* The records have the data type of their attribute */
static void send_attr(const uint8_t *data, size_t len, uint8_t modifiers)
{
	const struct zzb_endpoint *ep;
	const struct zzb_zcl_cluster *cl;
	uint8_t frame[DATA_MAX];
	size_t n = 4;
	bool report;

	if (len < 3) {
		return;
	}

	ep = &fuzz_device->endpoints[data[0] % fuzz_device->endpoint_count];
	cl = &ep->clusters[data[1] % ep->cluster_count];
	if (cl->def == NULL || cl->def->attr_count == 0) {
		return;
	}

	report = data[2] & 1;
	frame[0] = data[0];
	frame[1] = data[1];
	frame[2] = ZZB_ZCL_FRAME_GLOBAL;
	frame[3] = report ? ZZB_ZCL_CONFIGURE_REPORTING : ZZB_ZCL_WRITE_ATTRIBUTES;
	data += 3;
	len -= 3;
	while (len >= ATTR_RECORD_LEN && n + ATTR_FRAME_RECORD_MAX <= sizeof(frame)) {
		const struct zzb_zcl_attr *attr = &cl->def->attrs[data[0] % cl->def->attr_count];
		int value_len = CLAMP(zzb_zcl_type_len(attr->type), 0, 4);

		if (report) {
			frame[n++] = 0;
		}

		sys_put_le16(attr->id, frame + n);
		frame[n + 2] = attr->type;
		n += 3;
		if (report) {
			memcpy(frame + n, data + 1, 4);
			n += 4;
			value_len = zzb_zcl_type_analog(attr->type) ? value_len : 0;
			memcpy(frame + n, data + 5, value_len);
		} else {
			value_len = MAX(zzb_zcl_type_len(attr->type), 0);
			value_len = MIN(value_len, 8);
			memcpy(frame + n, data + 1, value_len);
		}

		n += value_len;
		data += ATTR_RECORD_LEN;
		len -= ATTR_RECORD_LEN;
	}

	send_zcl(frame, n, modifiers);
}

static void call(const uint8_t *data, size_t len)
{
	const struct zzb_zcl_cluster *cl;
	const struct zzb_endpoint *ep;

	if (len < 3) {
		return;
	}

	ep = &fuzz_device->endpoints[data[1] % fuzz_device->endpoint_count];
	cl = &ep->clusters[data[2] % ep->cluster_count];
	switch (data[0] % 6) {
	case 0:
		zzb_bdb_start(node);
		break;
	case 1:
		zzb_bdb_steering(node);
		break;
	case 2:
		zzb_bdb_finding_binding_target(node, ep->id);
		break;
	case 3:
		zzb_bdb_finding_binding_initiator(node, ep->id, 0xffff);
		break;
	case 4:
		zzb_bdb_reset(node);
		break;
	default:
		zzb_zcl_send_bound(node, ep->id, cl->id, len > 3 ? data[3] : 0, data + 3,
				   MIN(len - 3, 40));
		break;
	}
}

static void set_sender(uint8_t i)
{
	if (i < ARRAY_SIZE(senders)) {
		sender = senders[i];
		return;
	}

	sender = (struct sender){
		.ext_addr = STRANGER_EUI64 + i,
		.short_addr = STRANGER_ADDR + i,
		.relationship = ZZB_NWK_REL_NONE,
	};
}

static void run_record(uint8_t op, const uint8_t *data, size_t len)
{
	switch (op & OP_MASK) {
	case OP_MAC:
		if (op & OP_ARM) {
			fuzz_radio_arm(data, len);
		} else {
			fuzz_radio_rx(data, len);
		}
		break;
	case OP_NWK_CMD:
		send_nwk(ZZB_NWK_FRAME_CMD, ZZB_NWK_SRC_IEEE | ZZB_NWK_DST_IEEE, data, len, op);
		break;
	case OP_NWK_RAW:
		send_nwk_raw(data, len, op);
		break;
	case OP_APS_RAW:
		send_nwk(ZZB_NWK_FRAME_DATA, 0, data, len, op);
		break;
	case OP_APS_CMD:
		send_aps_cmd(data, len, op);
		break;
	case OP_ZDO:
		send_zdo(data, len, op);
		break;
	case OP_ZCL:
		send_zcl(data, len, op);
		break;
	case OP_ATTR:
		send_attr(data, len, op);
		break;
	case OP_WAIT:
		if (len >= 2) {
			k_sleep(K_MSEC(10 * sys_get_le16(data)));
		}
		break;
	case OP_RADIO:
		if (len > 0) {
			fuzz_radio_set(data[0]);
		}

		if (len > 1) {
			fuzz_radio_set_rssi((int8_t)data[1]);
		}
		break;
	case OP_CALL:
		call(data, len);
		break;
	case OP_SENDER:
		if (len > 0) {
			set_sender(data[0]);
		}
		break;
	default:
		break;
	}
}

static void run_input(const uint8_t *p, size_t len)
{
	while (len >= 2) {
		size_t n = MIN(MIN(p[1], len - 2), DATA_MAX);

		run_record(p[0], p + 2, n);
		/* The stack thread processes the frame */
		k_sleep(K_TICKS(1));
		p += 2 + n;
		len -= 2 + n;
	}
}

static void assume_link(struct zzb_nwk_neighbor *nb)
{
	zzb_nwk_link_rssi(nb, FUZZ_RADIO_RSSI);
	zzb_nwk_link_assume(nb);
}

static void add_neighbor(const struct sender *s)
{
	struct zzb_nwk_neighbor *nb;

	if (s->relationship == ZZB_NWK_REL_SIBLING) {
		nb = zzb_nwk_neighbor_add(node, s->ext_addr, s->short_addr, s->relationship);
		__ASSERT_NO_MSG(nb != NULL);
		nb->device_type = ZZB_NWK_DEVICE_ROUTER;
		nb->rx_on_when_idle = true;
		assume_link(nb);
		return;
	}

	nb = zzb_nwk_child_add(node, s->ext_addr, 0, s->capability);
	__ASSERT_NO_MSG(nb != NULL);
	nb->short_addr = s->short_addr;
	nb->relationship = s->relationship;
	zzb_nwk_child_alive(node, nb);
}

static void start_router(void)
{
	int err;

	assume_link(zzb_nwk_neighbor_parent(node));
	ARRAY_FOR_EACH_PTR(senders, s) {
		if (s->relationship != ZZB_NWK_REL_PARENT) {
			add_neighbor(s);
		}
	}

	err = zzb_nlme_start_router_req(node);
	__ASSERT_NO_MSG(err == 0);
}

static void join_handler(struct k_work *work)
{
	struct zzb_nwk_neighbor *parent;
	int err;

	/* Counters that a frame of the input repeats */
	node->mac.dsn = 0;
	node->nwk.nib.seq = 0;
	node->nwk.rreq_id = 0;
	node->aps.counter = 0;
	node->zdo.tsn = 0;
	node->zcl.tsn = 0;

	set_sender(0);
	node->router = input[0] & INPUT_ROUTER;
	node->sleepy = !node->router && (input[0] & INPUT_SLEEPY);
	if (input[0] & INPUT_OFF_NETWORK) {
		return;
	}

	zzb_nlme_set_pan_id(node, PAN_ID);
	zzb_nlme_set_short_addr(node, CHILD_ADDR);
	zzb_nlme_set_ext_pan_id(node, EXT_PAN_ID);
	zzb_nlme_set_nwk_key(node, nwk_key, 0);
	err = zzb_nlme_set_channel(node, CHANNEL, 0);
	__ASSERT_NO_MSG(err == 0);
	parent = zzb_nwk_neighbor_add(node, PARENT_EUI64, PARENT_ADDR, ZZB_NWK_REL_PARENT);
	__ASSERT_NO_MSG(parent != NULL);
	parent->pan_id = PAN_ID;
	parent->channel = CHANNEL;
	parent->beacon.ext_pan_id = EXT_PAN_ID;
	err = zzb_apsme_set_tc_addr(node, PARENT_EUI64);
	__ASSERT_NO_MSG(err == 0);
	err = zzb_apsme_add_group(node, GROUP, 1);
	__ASSERT_NO_MSG(err == 0);
	node->bdb.on_network = true;
	if (node->router) {
		start_router();
	}

	zzb_nwk_poll_start(node);
}

struct settle_call {
	struct k_work work;
	bool reset;
	bool idle;
};

/* Resets the node once no NLME procedure runs, then waits for its last transmissions */
static void settle_handler(struct k_work *work)
{
	struct settle_call *settle = CONTAINER_OF(work, struct settle_call, work);

	settle->reset = settle->reset || zzb_bdb_factory_reset(node) == 0;
	settle->idle = settle->reset && node->bdb.state == ZZB_BDB_IDLE &&
		       node->nwk.op == ZZB_NWK_OP_NONE && node->mac.op == ZZB_MAC_OP_NONE &&
		       k_fifo_is_empty(&node->mac.tx_fifo);
	ARRAY_FOR_EACH_PTR(node->aps.tx, tx) {
		settle->idle = settle->idle && !tx->in_use;
	}
}

static void check_buffers(void)
{
	struct net_buf *bufs[CONFIG_ZZB_BUF_COUNT];

	ARRAY_FOR_EACH(bufs, i) {
		bufs[i] = zzb_buf_alloc(K_NO_WAIT);
		__ASSERT(bufs[i] != NULL, "%zu buffers leaked", ARRAY_SIZE(bufs) - i);
	}

	ARRAY_FOR_EACH(bufs, i) {
		net_buf_unref(bufs[i]);
	}
}

static void settle(void)
{
	struct settle_call settle = {0};

	fuzz_radio_reset();
	for (int ms = 0; !settle.idle; ms += SETTLE_STEP_MS) {
		__ASSERT(ms < SETTLE_MAX_MS, "stuck: bdb %d nwk %d mac %d", node->bdb.state,
			 node->nwk.op, node->mac.op);
		zzb_call_sync(&settle.work, settle_handler);
		if (!settle.idle) {
			k_sleep(K_MSEC(SETTLE_STEP_MS));
		}
	}

	__ASSERT_NO_MSG(!node->nwk.started);
	check_buffers();
}

static void bdb_event(struct zzb_node *n, enum zzb_bdb_event event, enum zzb_bdb_status status)
{
}

static void zcl_changed(struct zzb_node *n, uint8_t ep, uint16_t cluster, uint16_t attr)
{
}

static void zcl_effect(struct zzb_node *n, uint8_t ep, uint16_t cluster, uint8_t effect,
		       uint8_t variant)
{
}

static uint8_t zcl_cmd(struct zzb_node *n, const struct zzb_zcl_cmd *cmd)
{
	return ZZB_ZCL_SUCCESS;
}

static void ota_upgrade(struct zzb_node *n)
{
}

static void input_isr(const void *arg)
{
	k_sem_give(&input_sem);
}

int main(void)
{
	const struct zzb_node_config cfg = {
		.radio = fuzz_radio,
		.device = fuzz_device,
		.eui64 = CHILD_EUI64,
		.bdb_cb = bdb_event,
		.zcl_cb = zcl_changed,
		.zcl_effect_cb = zcl_effect,
		.zcl_cmd_cb = zcl_cmd,
		.ota_cb = ota_upgrade,
	};
	int err = zzb_node_init(&cfg, &node);

	__ASSERT(err == 0, "init %d", err);
	fuzz_radio_reset();
	IRQ_CONNECT(CONFIG_ZZB_FUZZ_IRQ, 0, input_isr, NULL, 0);
	irq_enable(CONFIG_ZZB_FUZZ_IRQ);

	while (true) {
		struct k_work join;

		k_sem_take(&input_sem, K_FOREVER);
		if (input_len > 0) {
			zzb_call_sync(&join, join_handler);
			run_input(input + 1, input_len - 1);
			settle();
		}

		input_done = true;
	}

	return 0;
}

/* Runs in the host environment: passes the input to the simulated CPU and runs it to the end */
NATIVE_SIMULATOR_IF int LLVMFuzzerTestOneInput(const uint8_t *data, size_t len)
{
	static char arg0[] = "zzb_fuzz";
	static char arg1[] = "--flash_in_ram";
	static char *argv[] = {arg0, arg1, NULL};
	static bool started;

	if (!started) {
		nsi_init(ARRAY_SIZE(argv) - 1, argv);
		nsi_exec_for(k_ticks_to_us_ceil64(1));
		started = true;
	}

	input = data;
	input_len = len;
	input_done = false;
	hw_irq_ctrl_set_irq(CONFIG_ZZB_FUZZ_IRQ);
	while (!input_done) {
		nsi_exec_for(k_ticks_to_us_ceil64(1));
	}

	return 0;
}
