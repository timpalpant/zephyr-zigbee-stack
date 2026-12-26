/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/ieee802154_radio.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/sys/byteorder.h>

#include "fake_radio.h"
#include "mac/frame.h"

LOG_MODULE_REGISTER(fake_radio, LOG_LEVEL_DBG);

/* Entries for sleepy children in the table of a radio */
#define IDLE_COUNT 20
#define FREE_IDLE  0xffff

struct fake_radio {
	struct net_if *iface;
	fake_radio_rx_cb rx_cb;
	uint8_t eui64[8];
	uint64_t ext_addr;
	uint16_t short_addr;
	uint16_t pan_id;
	uint16_t channel;
	bool rx_on_when_idle;
	bool rx_off;
	/* Zigbee address matching: data requests get frame pending unless their source is in idle */
	bool auto_fpb;
	uint16_t idle[IDLE_COUNT];
};

/* The receivers start on, since radio 0 of the scripted parent never calls start() */
#define RADIO(i, _) [i] = {.eui64 = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77 + i}, .rx_on_when_idle = true}

static struct fake_radio radios[FAKE_RADIO_COUNT] = {
	LISTIFY(FAKE_RADIO_COUNT, RADIO, (,)),
};

/* link_down[from][to] */
static bool link_down[FAKE_RADIO_COUNT][FAKE_RADIO_COUNT];
static int8_t rssi[FAKE_RADIO_COUNT][FAKE_RADIO_COUNT];

#define DEFAULT_RSSI -60

static int loss_percent;
/* State of the generator of the losses, which every test starts with the same value */
static uint32_t loss_state;
#define LOSS_SEED 1

/* The generator of C99 7.20.2.2 */
static bool lost(void)
{
	loss_state = loss_state * 1103515245 + 12345;
	return loss_state / 65536 % 100 < loss_percent;
}

void fake_radio_reset(void)
{
	memset(link_down, 0, sizeof(link_down));
	memset(rssi, DEFAULT_RSSI, sizeof(rssi));
	loss_percent = 0;
	loss_state = LOSS_SEED;
	ARRAY_FOR_EACH_PTR(radios, radio) {
		radio->rx_cb = NULL;
		radio->ext_addr = 0;
		radio->short_addr = 0xfffe;
		radio->pan_id = 0xffff;
		radio->rx_on_when_idle = true;
		radio->rx_off = false;
		radio->auto_fpb = false;
	}
}

void fake_radio_set_link(int from, int to, bool up)
{
	link_down[from][to] = !up;
}

void fake_radio_set_loss(int percent)
{
	loss_percent = percent;
}

void fake_radio_set_rssi(int from, int to, int8_t dbm)
{
	rssi[from][to] = dbm;
}

void fake_radio_set_rx_cb(int radio, fake_radio_rx_cb cb)
{
	radios[radio].rx_cb = cb;
}

bool fake_radio_rx_on(int radio)
{
	return !radios[radio].rx_off;
}

static void iface_init(struct net_if *iface)
{
	struct fake_radio *radio = net_if_get_device(iface)->data;

	radio->iface = iface;
	/* net_if_up() asserts that the interface has a link address */
	net_if_set_link_addr(iface, radio->eui64, sizeof(radio->eui64), NET_LINK_IEEE802154);
	ieee802154_init(iface);
}

static enum ieee802154_hw_caps get_capabilities(const struct device *dev)
{
	return IEEE802154_HW_TX_RX_ACK | IEEE802154_HW_RX_TX_ACK | IEEE802154_HW_FILTER |
	       IEEE802154_HW_CSMA | IEEE802154_RX_ON_WHEN_IDLE;
}

static int start(const struct device *dev)
{
	struct fake_radio *radio = dev->data;

	radio->rx_off = false;
	return 0;
}

static int stop(const struct device *dev)
{
	struct fake_radio *radio = dev->data;

	radio->rx_off = true;
	return 0;
}

static void clear_idle(struct fake_radio *radio)
{
	ARRAY_FOR_EACH_PTR(radio->idle, addr) {
		*addr = FREE_IDLE;
	}
}

static uint16_t *find_idle(struct fake_radio *radio, uint16_t short_addr)
{
	ARRAY_FOR_EACH_PTR(radio->idle, addr) {
		if (*addr == short_addr) {
			return addr;
		}
	}

	return NULL;
}

static int set_idle(struct fake_radio *radio, uint16_t short_addr, bool idle)
{
	uint16_t *addr = find_idle(radio, short_addr);

	if (!idle && addr != NULL) {
		*addr = FREE_IDLE;
	}

	if (!idle || addr != NULL) {
		return 0;
	}

	addr = find_idle(radio, FREE_IDLE);
	if (addr == NULL) {
		return -ENOMEM;
	}

	*addr = short_addr;
	return 0;
}

/* As on esp32, RxOnWhenIdle takes effect at the next TX */
static int configure(const struct device *dev, enum ieee802154_config_type type,
		     const struct ieee802154_config *config)
{
	struct fake_radio *radio = dev->data;

	switch (type) {
	case IEEE802154_CONFIG_RX_ON_WHEN_IDLE:
		radio->rx_on_when_idle = config->rx_on_when_idle;
		return 0;
	case IEEE802154_CONFIG_AUTO_ACK_FPB:
		if (config->auto_ack_fpb.mode != IEEE802154_FPB_ADDR_MATCH_ZIGBEE) {
			return -ENOTSUP;
		}

		radio->auto_fpb = config->auto_ack_fpb.enabled;
		return 0;
	case IEEE802154_CONFIG_ACK_FPB:
		if (config->ack_fpb.addr == NULL) {
			clear_idle(radio);
			return 0;
		}

		return set_idle(radio, sys_get_le16(config->ack_fpb.addr), config->ack_fpb.enabled);
	default:
		return -ENOTSUP;
	}
}

static int set_channel(const struct device *dev, uint16_t channel)
{
	struct fake_radio *radio = dev->data;

	radio->channel = channel;
	return 0;
}

static int filter(const struct device *dev, bool set, enum ieee802154_filter_type type,
		  const struct ieee802154_filter *filter)
{
	struct fake_radio *radio = dev->data;

	if (!set) {
		return -ENOTSUP;
	}

	switch (type) {
	case IEEE802154_FILTER_TYPE_IEEE_ADDR:
		radio->ext_addr = sys_get_le64(filter->ieee_addr);
		return 0;
	case IEEE802154_FILTER_TYPE_SHORT_ADDR:
		radio->short_addr = filter->short_addr;
		return 0;
	case IEEE802154_FILTER_TYPE_PAN_ID:
		radio->pan_id = filter->pan_id;
		return 0;
	default:
		return -ENOTSUP;
	}
}

/* Destination address rules of the third-level filtering (802.15.4 5.1.6.2) */
static bool accepts(const struct fake_radio *radio, const uint8_t *frame, size_t len)
{
	struct zzb_mac_hdr hdr;

	if (zzb_mac_hdr_parse(frame, len, &hdr) < 0) {
		return false;
	}

	if (hdr.dst.mode == ZZB_MAC_ADDR_NONE) {
		return true;
	}

	if (hdr.dst.pan_id != 0xffff && hdr.dst.pan_id != radio->pan_id) {
		return false;
	}

	if (hdr.dst.mode == ZZB_MAC_ADDR_SHORT) {
		return hdr.dst.short_addr == 0xffff || hdr.dst.short_addr == radio->short_addr;
	}

	return hdr.dst.ext_addr == radio->ext_addr;
}

/* The frame pending bit of the ACK for a frame that radio accepts */
static bool ack_fpb(struct fake_radio *radio, const uint8_t *frame, size_t len)
{
	struct zzb_mac_hdr hdr;
	int hdr_len = zzb_mac_hdr_parse(frame, len, &hdr);

	if (!radio->auto_fpb || hdr.type != ZZB_MAC_FRAME_CMD || hdr_len >= len ||
	    frame[hdr_len] != ZZB_MAC_CMD_DATA_REQ) {
		return false;
	}

	return hdr.src.mode != ZZB_MAC_ADDR_SHORT || find_idle(radio, hdr.src.short_addr) == NULL;
}

static struct net_pkt *alloc_pkt(struct fake_radio *radio, const uint8_t *data, size_t len)
{
	struct net_pkt *pkt =
		net_pkt_rx_alloc_with_buffer(radio->iface, len, NET_AF_UNSPEC, 0, K_NO_WAIT);

	__ASSERT_NO_MSG(pkt != NULL);
	net_pkt_write(pkt, data, len);
	return pkt;
}

static bool deliver(struct fake_radio *radio, const uint8_t *frame, size_t len, int8_t dbm)
{
	bool fpb = ack_fpb(radio, frame, len);
	struct net_pkt *pkt = alloc_pkt(radio, frame, len);

	net_pkt_set_ieee802154_rssi_dbm(pkt, dbm);
	net_pkt_set_ieee802154_ack_fpb(pkt, fpb);
	if (net_recv_data(radio->iface, pkt) < 0) {
		net_pkt_unref(pkt);
	}

	return fpb;
}

static void send_ack(struct fake_radio *radio, uint8_t seq, bool pending)
{
	const uint8_t ack[] = {pending ? 0x12 : 0x02, 0x00, seq};
	struct net_pkt *pkt = alloc_pkt(radio, ack, sizeof(ack));

	ieee802154_handle_ack(radio->iface, pkt);
	net_pkt_unref(pkt);
}

/*
 * Logs the frame for ci/check-frame-log.sh and passes it to the radios that receive it. Returns
 * whether one accepted it; pending is set when a receiver asks for frame pending in the ACK.
 */
static bool transmit(int from, const uint8_t *frame, size_t len, bool *pending)
{
	bool received = false;

	LOG_HEXDUMP_DBG(frame, len, fake_radios[from]->name);

	ARRAY_FOR_EACH(radios, to) {
		if (to == from || link_down[from][to] || radios[to].rx_off ||
		    radios[to].channel != radios[from].channel ||
		    !accepts(&radios[to], frame, len) || lost()) {
			continue;
		}

		received = true;
		if (radios[to].rx_cb != NULL) {
			*pending |= radios[to].rx_cb(frame, len);
			continue;
		}

		*pending |= deliver(&radios[to], frame, len, rssi[from][to]);
	}

	return received;
}

void fake_radio_send(int from, const uint8_t *frame, size_t len)
{
	bool pending = false;

	transmit(from, frame, len, &pending);
}

static int fake_tx(const struct device *dev, enum ieee802154_tx_mode mode, struct net_pkt *pkt,
		   struct net_buf *frag)
{
	struct fake_radio *src = dev->data;
	bool pending = false;
	bool received;

	/* The replies that a callback sends within tx() arrive only with RxOnWhenIdle TRUE */
	src->rx_off = !src->rx_on_when_idle;
	received = transmit(src - radios, frag->data, frag->len, &pending);

	if (!ieee802154_is_ar_flag_set(frag)) {
		return 0;
	}

	if (!received || lost()) {
		return -ENOMSG;
	}

	send_ack(src, frag->data[2], pending);
	return 0;
}

static DEVICE_API(ieee802154_radio, api) = {
	.iface_api.init = iface_init,
	.get_capabilities = get_capabilities,
	.start = start,
	.stop = stop,
	.set_channel = set_channel,
	.filter = filter,
	.tx = fake_tx,
	.configure = configure,
};

#define DEVICE(i, _)                                                                               \
	NET_DEVICE_INIT(fake_radio_##i, "fake_radio_" #i, NULL, NULL, &radios[i], NULL,            \
			CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &api, CUSTOM_IEEE802154_L2,           \
			NET_L2_GET_CTX_TYPE(CUSTOM_IEEE802154_L2),                                 \
			CONFIG_NET_L2_CUSTOM_IEEE802154_MTU)

LISTIFY(FAKE_RADIO_COUNT, DEVICE, (;));

#define DEVICE_PTR(i, _) DEVICE_GET(fake_radio_##i)

const struct device *const fake_radios[] = {
	LISTIFY(FAKE_RADIO_COUNT, DEVICE_PTR, (,)),
};
