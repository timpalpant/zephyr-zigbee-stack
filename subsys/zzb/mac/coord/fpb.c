/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/net/ieee802154_radio.h>
#include <zephyr/sys/byteorder.h>

#include "common/node.h"
#include "mac/coord/coord.h"
#include "mac/mac.h"

#define FREE_CHILD 0xffff

static int configure(struct zzb_node *node, enum ieee802154_config_type type,
		     const struct ieee802154_config *config)
{
	const struct ieee802154_radio_driver_api *api = node->port.dev->api;

	return api->configure(node->port.dev, type, config);
}

static void clear_table(struct zzb_node *node)
{
	const struct ieee802154_config clear = {
		.ack_fpb = {.addr = NULL, .extended = false, .enabled = false},
	};

	if (node->mac.parent.fpb) {
		configure(node, IEEE802154_CONFIG_ACK_FPB, &clear);
	}
}

void zzb_mac_fpb_start(struct zzb_node *node)
{
	const struct ieee802154_config mode = {
		.auto_ack_fpb = {.enabled = true, .mode = IEEE802154_FPB_ADDR_MATCH_ZIGBEE},
	};
	node->mac.parent.fpb = configure(node, IEEE802154_CONFIG_AUTO_ACK_FPB, &mode) == 0;
	clear_table(node);
}

void zzb_mac_fpb_stop(struct zzb_node *node)
{
	ARRAY_FOR_EACH_PTR(node->mac.parent.children, child) {
		*child = FREE_CHILD;
	}

	clear_table(node);
}

static uint16_t *find_child(struct zzb_node *node, uint16_t short_addr)
{
	ARRAY_FOR_EACH_PTR(node->mac.parent.children, child) {
		if (*child == short_addr) {
			return child;
		}
	}

	return NULL;
}

/* In Zigbee matching the table lists the addresses whose data requests get no frame pending */
static void set_idle(struct zzb_node *node, uint16_t short_addr, bool idle)
{
	uint8_t addr[2];
	const struct ieee802154_config config = {
		.ack_fpb = {.addr = addr, .extended = false, .enabled = idle},
	};

	if (!node->mac.parent.fpb) {
		return;
	}

	/* An address that does not fit gets frame pending, then an empty frame */
	sys_put_le16(short_addr, addr);
	configure(node, IEEE802154_CONFIG_ACK_FPB, &config);
}

void zzb_mac_fpb_update(struct zzb_node *node, const struct zzb_mac_addr *dst)
{
	if (dst->mode != ZZB_MAC_ADDR_SHORT || find_child(node, dst->short_addr) == NULL) {
		return;
	}

	set_idle(node, dst->short_addr, zzb_mac_indirect_find(node, dst) == NULL);
}

int zzb_mac_add_child(struct zzb_node *node, uint16_t short_addr)
{
	const struct zzb_mac_addr addr = {.mode = ZZB_MAC_ADDR_SHORT, .short_addr = short_addr};
	uint16_t *child = find_child(node, short_addr);

	if (child == NULL) {
		child = find_child(node, FREE_CHILD);
	}

	if (child == NULL) {
		return -ENOMEM;
	}

	*child = short_addr;
	zzb_mac_fpb_update(node, &addr);
	return 0;
}

void zzb_mac_remove_child(struct zzb_node *node, uint16_t short_addr)
{
	uint16_t *child = find_child(node, short_addr);

	if (child == NULL) {
		return;
	}

	*child = FREE_CHILD;
	set_idle(node, short_addr, false);
}
