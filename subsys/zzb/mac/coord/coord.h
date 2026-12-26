/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_SUBSYS_MAC_COORD_COORD_H_
#define ZZB_SUBSYS_MAC_COORD_COORD_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/slist.h>

#include "common/buf.h"
#include "mac/frame.h"

struct zzb_node;

/* Length of the Zigbee beacon payload (R22 3.6.7) */
#define ZZB_MAC_BEACON_PAYLOAD_MAX 15

/* The parent side of the MAC, a coordinator in the terms of 802.15.4 */
struct zzb_mac_parent {
	/* The node has started and answers commands */
	bool started;
	/* MAC PIB attributes */
	bool assoc_permit;
	uint8_t bsn;
	uint8_t beacon_payload_len;
	uint8_t beacon_payload[ZZB_MAC_BEACON_PAYLOAD_MAX];
	/* The beacon in the TX FIFO, or NULL */
	struct net_buf *beacon;
	/* Frames that wait for a data request, oldest first for each destination */
	sys_slist_t indirect;
	struct k_work_delayable expiry;
	/* The radio has a frame pending table */
	bool fpb;
#ifdef CONFIG_ZZB_ROUTER_CAPABLE
	/* Short addresses of the sleepy children, 0xffff in a free entry */
	uint16_t children[CONFIG_ZZB_CHILD_COUNT];
#endif
};

/* Within the MAC */

void zzb_mac_coord_init(struct zzb_node *node);

/* Takes a command frame received outside a scan */
void zzb_mac_coord_rx(struct zzb_node *node, struct net_buf *buf);

/* Takes a sent frame with ZZB_FRAME_INDIRECT or ZZB_FRAME_NO_CONF */
void zzb_mac_coord_tx_done(struct zzb_node *node, struct net_buf *buf, enum zzb_mac_status status);

void zzb_mac_beacon_send(struct zzb_node *node);

void zzb_mac_indirect_init(struct zzb_node *node);
bool zzb_mac_indirect_full(struct zzb_node *node);
/* Queues a complete frame until a data request of its destination or its expiry */
void zzb_mac_indirect_put(struct zzb_node *node, struct net_buf *buf);
/* Returns the first frame for dst in the queue, or NULL */
struct net_buf *zzb_mac_indirect_find(struct zzb_node *node, const struct zzb_mac_addr *dst);
/* Removes a frame from the queue and releases it without a confirm */
void zzb_mac_indirect_drop(struct zzb_node *node, struct net_buf *buf);
/* Answers a data request of src; ack_fpb is the frame pending bit of the ACK it got */
void zzb_mac_indirect_send(struct zzb_node *node, const struct zzb_mac_addr *src, bool ack_fpb);
/* Ends every frame of the queue with TRANSACTION_EXPIRED */
void zzb_mac_indirect_flush(struct zzb_node *node);
void zzb_mac_indirect_done(struct zzb_node *node, struct net_buf *buf, enum zzb_mac_status status);

/* Selects Zigbee matching in the radio and clears its table */
void zzb_mac_fpb_start(struct zzb_node *node);
/* Removes the children and clears the table of the radio */
void zzb_mac_fpb_stop(struct zzb_node *node);
/* Sets the entry of dst in the radio from the child table and the indirect queue */
void zzb_mac_fpb_update(struct zzb_node *node, const struct zzb_mac_addr *dst);

#endif /* ZZB_SUBSYS_MAC_COORD_COORD_H_ */
