/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>
#include <zephyr/net/ieee802154_radio.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_pkt.h>

#include "common/buf.h"
#include "fuzz.h"

#define ARMED_MAX 8

static struct {
	uint8_t data[ZZB_BUF_SIZE];
	size_t len;
} armed[ARMED_MAX];

static size_t armed_first;
static size_t armed_count;
static uint8_t behavior;
static int8_t rssi;

void fuzz_radio_reset(void)
{
	armed_first = 0;
	armed_count = 0;
	behavior = 0;
	rssi = FUZZ_RADIO_RSSI;
}

void fuzz_radio_set(uint8_t value)
{
	behavior = value;
}

void fuzz_radio_set_rssi(int8_t dbm)
{
	rssi = dbm;
}

static struct net_pkt *alloc_pkt(const uint8_t *data, size_t len)
{
	struct net_pkt *pkt = net_pkt_rx_alloc_with_buffer(NULL, len, NET_AF_UNSPEC, 0, K_NO_WAIT);

	__ASSERT_NO_MSG(pkt != NULL);
	net_pkt_write(pkt, data, len);
	net_pkt_set_ieee802154_rssi_dbm(pkt, rssi);
	return pkt;
}

void fuzz_radio_rx(const uint8_t *frame, size_t len)
{
	struct net_pkt *pkt;

	if (len == 0) {
		return;
	}

	pkt = alloc_pkt(frame, len);
	if (net_recv_data(NULL, pkt) < 0) {
		net_pkt_unref(pkt);
	}
}

void fuzz_radio_arm(const uint8_t *frame, size_t len)
{
	if (armed_count == ARMED_MAX || len == 0) {
		return;
	}

	memcpy(armed[armed_count].data, frame, len);
	armed[armed_count++].len = len;
}

static enum ieee802154_hw_caps get_capabilities(const struct device *dev)
{
	return IEEE802154_HW_TX_RX_ACK | IEEE802154_HW_CSMA | IEEE802154_RX_ON_WHEN_IDLE;
}

static int nop(const struct device *dev)
{
	return 0;
}

static int set_channel(const struct device *dev, uint16_t channel)
{
	__ASSERT_NO_MSG(channel >= 11 && channel <= 26);
	return 0;
}

static int filter(const struct device *dev, bool set, enum ieee802154_filter_type type,
		  const struct ieee802154_filter *value)
{
	return 0;
}

static int configure(const struct device *dev, enum ieee802154_config_type type,
		     const struct ieee802154_config *config)
{
	return 0;
}

static int tx(const struct device *dev, enum ieee802154_tx_mode mode, struct net_pkt *pkt,
	      struct net_buf *frag)
{
	const uint8_t ack[] = {(behavior & FUZZ_RADIO_PENDING) || armed_first < armed_count ? 0x12
											    : 0x02,
			       0x00, frag->data[2]};
	struct net_pkt *ack_pkt;

	__ASSERT_NO_MSG(frag->len >= 3 && frag->len <= 125);

	if (behavior & FUZZ_RADIO_BUSY) {
		return -EBUSY;
	}

	if (ieee802154_is_ar_flag_set(frag)) {
		if (behavior & FUZZ_RADIO_NO_ACK) {
			return -ENOMSG;
		}

		ack_pkt = alloc_pkt(ack, sizeof(ack));
		ieee802154_handle_ack(NULL, ack_pkt);
		net_pkt_unref(ack_pkt);
	}

	if (armed_first < armed_count) {
		fuzz_radio_rx(armed[armed_first].data, armed[armed_first].len);
		armed_first++;
	}

	return 0;
}

static DEVICE_API(ieee802154_radio, api) = {
	.get_capabilities = get_capabilities,
	.cca = nop,
	.start = nop,
	.stop = nop,
	.set_channel = set_channel,
	.filter = filter,
	.configure = configure,
	.tx = tx,
};

DEVICE_DEFINE(fuzz_radio_dev, "fuzz_radio", NULL, NULL, NULL, NULL, POST_KERNEL,
	      CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &api);

const struct device *const fuzz_radio = DEVICE_GET(fuzz_radio_dev);
