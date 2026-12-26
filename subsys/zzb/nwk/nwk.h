/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_SUBSYS_NWK_NWK_H_
#define ZZB_SUBSYS_NWK_NWK_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/settings/settings.h>

#include "common/fc.h"
#include "mac/mac.h"
#include "nwk/frame.h"
#include "sec/mmo.h"

struct zzb_node;

/* Auxiliary header of a NWK frame: security control, frame counter, source address, key sequence */
#define ZZB_NWK_AUX_LEN 14

/*
 * Headroom of NLDE-DATA.request: MAC header of a NWK frame, NWK header of a data frame, auxiliary
 * header
 */
#define ZZB_NLDE_HEADROOM (ZZB_MAC_DATA_HDR_LEN + 8 + ZZB_NWK_AUX_LEN)

/* MSDU handles from 0xf0 belong to NWK command frames: 0xf0 | command identifier */
#define ZZB_NWK_CMD_HANDLE 0xf0

/* The handle of a frame that NWK relays or repeats */
#define ZZB_NWK_RELAY_HANDLE ZZB_NWK_CMD_HANDLE

/* nwkNetworkBroadcastDeliveryTime at 2.4 GHz (R22 3.5.2.1) */
#define ZZB_NWK_BROADCAST_DELIVERY_MS 9000

/* nwkMaxDepth of the Zigbee PRO stack profile, and the default radius of twice its value */
#define ZZB_NWK_MAX_DEPTH      15
#define ZZB_NWK_DEFAULT_RADIUS (2 * ZZB_NWK_MAX_DEPTH)

/* Capability Information (R22 Table 3-62) */
#define ZZB_NWK_CAP_ROUTER     BIT(1)
#define ZZB_NWK_CAP_MAINS      BIT(2)
#define ZZB_NWK_CAP_RX_ON_IDLE BIT(3)
#define ZZB_NWK_CAP_ALLOC_ADDR BIT(7)

/* The device timeout of R22 Table 3.52 in seconds, for the values 0 to 14 */
#define ZZB_NWK_ED_TIMEOUT_S(timeout) ((timeout) == 0 ? 10 : 60 * BIT(timeout))
#define ZZB_NWK_ED_TIMEOUT_MAX        14
/* nwkEndDeviceTimeoutDefault, 256 minutes */
#define ZZB_NWK_ED_TIMEOUT_DEFAULT    8

/* Status of the End Device Timeout Response */
enum zzb_nwk_ed_timeout_status {
	ZZB_NWK_ED_TIMEOUT_SUCCESS = 0x00,
	ZZB_NWK_ED_TIMEOUT_INCORRECT_VALUE = 0x01,
};

/* nwkParentInformation (R22 Table 3-55) */
#define ZZB_NWK_PARENT_POLL_KEEPALIVE       BIT(0)
#define ZZB_NWK_PARENT_ED_TIMEOUT_KEEPALIVE BIT(1)

/* Broadcast addresses (R22 Table 3-69) */
static inline bool zzb_nwk_is_broadcast(uint16_t addr)
{
	return addr == 0xffff || addr == 0xfffd || addr == 0xfffc || addr == 0xfffb;
}

/* Whether the destination is a broadcast address or, in a multicast frame, a group */
static inline bool zzb_nwk_is_group(const struct zzb_nwk_hdr *hdr)
{
	return (hdr->flags & ZZB_NWK_MULTICAST) || zzb_nwk_is_broadcast(hdr->dst);
}

/* NWK layer status values (R22 Table 3-73) */
enum zzb_nwk_status {
	ZZB_NWK_STATUS_SUCCESS = 0x00,
	ZZB_NWK_STATUS_INVALID_REQUEST = 0xc2,
	ZZB_NWK_STATUS_NOT_PERMITTED = 0xc3,
	ZZB_NWK_STATUS_UNKNOWN_DEVICE = 0xc8,
	ZZB_NWK_STATUS_NO_NETWORKS = 0xca,
	ZZB_NWK_STATUS_ROUTE_ERROR = 0xd0,
};

/* Status codes of the network status command and NLME-NWK-STATUS.indication (R22 Table 3-51) */
enum zzb_nwk_status_code {
	ZZB_NWK_CODE_NO_ROUTE = 0x00,
	ZZB_NWK_CODE_TREE_LINK_FAILURE = 0x01,
	/* Non-tree link failure */
	ZZB_NWK_CODE_LINK_FAILURE = 0x02,
	ZZB_NWK_CODE_INDIRECT_EXPIRY = 0x06,
	ZZB_NWK_CODE_PARENT_LINK_FAILURE = 0x09,
	ZZB_NWK_CODE_SRC_ROUTE_FAILURE = 0x0b,
	ZZB_NWK_CODE_MANY_TO_ONE_FAILURE = 0x0c,
	ZZB_NWK_CODE_ADDR_CONFLICT = 0x0d,
	ZZB_NWK_CODE_ADDR_UPDATE = 0x10,
	ZZB_NWK_CODE_UNKNOWN_CMD = 0x13,
};

/* Entry of nwkSecurityMaterialSet */
struct zzb_nwk_key {
	bool valid;
	uint8_t seq;
	uint8_t key[ZZB_SEC_KEY_LEN];
};

/* Entry of nwkAddressMap (R22 Table 3-60) */
struct zzb_nwk_addr_map {
	bool in_use;
	uint64_t ext_addr;
	uint16_t short_addr;
};

struct zzb_nib {
	uint16_t pan_id;
	uint16_t short_addr;
	uint64_t ext_pan_id;
	uint8_t seq;
	uint8_t update_id;
	/* Hops to the coordinator when the node joined, at most ZZB_NWK_MAX_DEPTH */
	uint8_t depth;
	uint8_t capability;
	uint8_t parent_info;
	/* The channel of the network, as in nwkMacInterfaceTable */
	uint8_t channel;
	struct zzb_nwk_key keys[2];
	/* The slot of nwkActiveKeySeqNumber and the slot written last */
	uint8_t active_key;
	uint8_t newest_key;
	struct zzb_nwk_addr_map addr_map[CONFIG_ZZB_NWK_ADDR_MAP_COUNT];
};

enum zzb_nwk_relationship {
	ZZB_NWK_REL_PARENT = 0x00,
	ZZB_NWK_REL_CHILD = 0x01,
	ZZB_NWK_REL_SIBLING = 0x02,
	ZZB_NWK_REL_NONE = 0x03,
	ZZB_NWK_REL_PREVIOUS_CHILD = 0x04,
	ZZB_NWK_REL_UNAUTH_CHILD = 0x05,
};

enum zzb_nwk_device_type {
	ZZB_NWK_DEVICE_COORDINATOR = 0x00,
	ZZB_NWK_DEVICE_ROUTER = 0x01,
	ZZB_NWK_DEVICE_END_DEVICE = 0x02,
};

struct zzb_nwk_neighbor {
	bool in_use;
	uint64_t ext_addr;
	uint16_t short_addr;
	enum zzb_nwk_device_type device_type;
	enum zzb_nwk_relationship relationship;
	/* Capability Information of a child, and its receiver on when idle bit */
	uint8_t capability;
	bool rx_on_when_idle;
	/* Device timeout of a child (R22 Table 3.52), and k_uptime_get() at its end */
	uint8_t timeout;
	int64_t expires;
	/* The child has sent a frame since the router started (Keepalive Received) */
	bool alive;
	/* A leave command is on its way to the child */
	bool leaving;
	uint8_t lqi;
	/* Average RSSI in 1/8 dBm; 0 without a measurement */
	int16_t rssi;
	/* A router neighbor: Outgoing Cost, and k_uptime_get() at which its link status is too old */
	uint8_t out_cost;
	int64_t link_expires;
	/* Consecutive transmissions without an ACK */
	uint8_t tx_failures;
	/* Lowest accepted incoming frame counter per key slot (R22 4.3.1.2 step 6) */
	uint32_t in_fc[2];
	/* Network discovery fields (R22 Table 3-64), from the beacon of a router */
	struct zzb_nwk_beacon beacon;
	uint16_t pan_id;
	uint8_t channel;
	bool permit_join;
	bool potential_parent;
};

/* Broadcast transaction record (R22 Table 3-70); expires is an uptime in ms, 0 without a record */
struct zzb_nwk_btr {
	uint16_t src;
	uint8_t seq;
	int64_t expires;
};

/* A frame that a router broadcasts again */
struct zzb_nwk_rebroadcast {
	/* The NWK frame without security, or NULL in a free entry */
	struct net_buf *frame;
	uint16_t src;
	uint8_t seq;
	/* Transmissions left, the time of the next one and their interval */
	uint8_t left;
	int64_t due;
	uint16_t interval_ms;
	/* The repetitions end when all router neighbors, one bit per entry, have relayed the frame */
	bool passive_ack;
	bool sent;
	uint8_t relayed[DIV_ROUND_UP(CONFIG_ZZB_NEIGHBOR_COUNT, 8)];
};

/* Route table entry (R22 Table 3-66); the table holds only active routes */
struct zzb_nwk_route {
	bool in_use;
	uint16_t dst;
	uint16_t next_hop;
	/* k_uptime_get() of the last frame */
	int64_t used;
	/* From a many-to-one route request of a concentrator, which can have no route cache */
	bool many_to_one;
	bool no_cache;
	/* A route record goes before the next data frame */
	bool record_required;
};

/* Route discovery table entry (R22 Table 3-68); expires is an uptime in ms */
struct zzb_nwk_discovery {
	uint16_t orig;
	uint8_t id;
	uint16_t dst;
	/* The previous hop of the best request */
	uint16_t sender;
	uint8_t forward_cost;
	uint8_t residual_cost;
	int64_t expires;
};

/* A frame that waits for a route: the NWK frame without security, or NULL in a free entry */
struct zzb_nwk_pending {
	struct net_buf *frame;
	uint16_t dst;
	int64_t expires;
};

/* The size of a table that only a router has */
#define ZZB_NWK_ROUTER_TABLE(count) COND_CODE_1(CONFIG_ZZB_ROUTER_CAPABLE, (count), (0))

/* Frames that wait to be broadcast again or for a route, together below half of the buffers */
#define ZZB_NWK_REBROADCAST_COUNT ZZB_NWK_ROUTER_TABLE(CONFIG_ZZB_BUF_COUNT / 4)
#define ZZB_NWK_PENDING_COUNT     ZZB_NWK_ROUTER_TABLE(CONFIG_ZZB_BUF_COUNT / 6)

/* Network descriptor of NLME-NETWORK-DISCOVERY.confirm (R22 Table 3-12) */
struct zzb_nwk_network {
	uint64_t ext_pan_id;
	uint16_t pan_id;
	uint8_t channel;
	uint8_t update_id;
	/* ORed over the routers of the network */
	bool permit_join;
	bool router_capacity;
	bool ed_capacity;
};

/* The NLME procedure in progress */
enum zzb_nwk_op {
	ZZB_NWK_OP_NONE,
	ZZB_NWK_OP_DISCOVERY,
	ZZB_NWK_OP_JOIN,
	ZZB_NWK_OP_REJOIN,
	ZZB_NWK_OP_LEAVE,
};

/* RejoinNetwork parameter of NLME-JOIN.request */
enum zzb_nwk_join_method {
	ZZB_NWK_JOIN_ASSOC = 0x00,
	ZZB_NWK_JOIN_REJOIN = 0x02,
};

struct zzb_nwk {
	struct zzb_nib nib;
	struct zzb_fc fc;
	struct zzb_nwk_neighbor neighbors[CONFIG_ZZB_NEIGHBOR_COUNT];
	struct zzb_nwk_network networks[CONFIG_ZZB_NWK_NETWORK_COUNT];
	size_t network_count;
	enum zzb_nwk_op op;
	/* The network to join, the parent tried and whether a rejoin is secured */
	uint64_t join_ext_pan_id;
	struct zzb_nwk_neighbor *candidate;
	bool join_secure;
	/* Waits for the rejoin response */
	struct k_work_delayable timer;
	/* A sleepy node has polled the candidate for the rejoin response */
	bool rejoin_polled;
	/* PAN ID, network address and channel before a rejoin, restored when it fails */
	uint16_t prev_pan_id;
	uint16_t prev_short_addr;
	uint8_t prev_channel;
	/* The leave in progress: its rejoin flag, and whether the parent requested it */
	bool leave_rejoin;
	bool leave_requested;
	/* Set by an association join or a trust center rejoin until NLME-SET of a network key */
	bool key_pending;
	/* Sends the End Device Timeout Request and the keepalives */
	struct k_work_delayable keepalive;
	bool ed_timeout_due;
	/* A keepalive End Device Timeout Request waits for its response */
	bool ed_timeout_wait;
	/* Consecutive transmissions to the parent without an ACK */
	uint8_t parent_failures;
	/* Polls the parent of a sleepy node */
	struct k_work_delayable poll_timer;
	uint32_t long_poll_ms;
	uint32_t short_poll_ms;
	/* k_uptime_get() of the last poll and of the end of zzb_nwk_poll_fast() */
	int64_t poll_last;
	int64_t fast_poll_end;
	uint8_t poll_holds;
	struct zzb_nwk_btr btt[CONFIG_ZZB_NWK_BTT_COUNT];
	/* NLME-START-ROUTER.request has started the node, at the uptime started_at */
	bool started;
	int64_t started_at;
	/* The sender of the current frame, verified by a router that has no entry for it */
	struct zzb_nwk_neighbor stranger;
	/* Removes children whose timeout has ended */
	struct k_work_delayable aging;
	/* Ends permit joining */
	struct k_work_delayable permit_timer;
	/* Sends the link status */
	struct k_work_delayable link_timer;
	int64_t link_sent;
	/* Uptime of the last link status of another router, or of the router start */
	int64_t router_heard;
	struct zzb_nwk_rebroadcast rebroadcasts[ZZB_NWK_REBROADCAST_COUNT];
	struct k_work_delayable bcast_timer;
	struct zzb_nwk_route routes[ZZB_NWK_ROUTER_TABLE(CONFIG_ZZB_NWK_ROUTE_COUNT)];
	struct zzb_nwk_discovery discoveries[ZZB_NWK_ROUTER_TABLE(CONFIG_ZZB_NWK_DISCOVERY_COUNT)];
	/* The identifier of the last route request */
	uint8_t rreq_id;
	struct zzb_nwk_pending pending[ZZB_NWK_PENDING_COUNT];
	struct k_work_delayable route_timer;
};

/* Clears the NWK state. The NIB has no PAN ID, no network address and a random sequence number. */
void zzb_nwk_init(struct zzb_node *node);

/* NLME-SET of nwkPANId and nwkNetworkAddress, which also set macPANId and macShortAddress */
void zzb_nlme_set_pan_id(struct zzb_node *node, uint16_t pan_id);
void zzb_nlme_set_short_addr(struct zzb_node *node, uint16_t short_addr);

void zzb_nlme_set_ext_pan_id(struct zzb_node *node, uint64_t ext_pan_id);

/*
 * NLME-SET of a network key in nwkSecurityMaterialSet. The key replaces the key with the same
 * sequence number, otherwise the key that is not active, and the incoming frame counters of its
 * slot are reset. The first key becomes the active key. A pending key ends, and the End Device
 * Timeout Request follows.
 */
void zzb_nlme_set_nwk_key(struct zzb_node *node, const uint8_t key[ZZB_SEC_KEY_LEN], uint8_t seq);

/*
 * NLME-SET of nwkActiveKeySeqNumber: the key with sequence number seq becomes active. Returns
 * -ENOENT without such a key.
 */
int zzb_nlme_set_active_key(struct zzb_node *node, uint8_t seq);

/*
 * NLME-SET of the channel of nwkMacInterfaceTable and of nwkUpdateId. MLME-SET of the channel
 * comes first, and the NIB and the records change only when it succeeds. Returns -EINVAL for a
 * channel outside 11 to 26, -EBUSY while an NLME procedure runs, or an error of MLME-SET.
 */
int zzb_nlme_set_channel(struct zzb_node *node, uint8_t channel, uint8_t update_id);

/* NLME-GET of nwkNetworkAddress, nwkExtendedPANID and nwkCapabilityInformation */
uint16_t zzb_nlme_get_short_addr(const struct zzb_node *node);
uint64_t zzb_nlme_get_ext_pan_id(const struct zzb_node *node);
uint8_t zzb_nlme_get_capability(const struct zzb_node *node);

/* Whether the network key is pending: joined and unauthorized (R22 4.4.1.2 step 2) */
bool zzb_nwk_key_pending(const struct zzb_node *node);

/* The layers that hold the fast poll rate of a sleepy node */
enum zzb_nwk_hold {
	ZZB_NWK_HOLD_APS = BIT(0),
	ZZB_NWK_HOLD_ZDO = BIT(1),
	ZZB_NWK_HOLD_BDB = BIT(2),
	ZZB_NWK_HOLD_ZCL = BIT(3),
	ZZB_NWK_HOLD_OTA = BIT(4),
};

/* Sets or clears the hold of a layer; the node polls at the short interval while one is set */
void zzb_nwk_poll_hold(struct zzb_node *node, enum zzb_nwk_hold hold, bool on);

/* The node polls at the short interval for CONFIG_ZZB_NWK_FAST_POLL_MS from now */
void zzb_nwk_poll_fast(struct zzb_node *node);

/* Poll intervals of a sleepy node, set by Poll Control */
void zzb_nwk_set_poll_intervals(struct zzb_node *node, uint32_t long_ms, uint32_t short_ms);

/*
 * Saves the records nwk/net and nwk/keys while the node is on a network and its key is not
 * pending. Errors are ignored; the next save writes the whole records again.
 */
void zzb_nwk_save(struct zzb_node *node);

/* Deletes the records nwk/net, nwk/keys and nwk/addr/<i> */
void zzb_nwk_delete(struct zzb_node *node);

/* Load the records nwk/net and nwk/keys; -EINVAL for an unknown version or length */
int zzb_nwk_net_load(struct zzb_node *node, size_t len, settings_read_cb read_cb, void *cb_arg);
int zzb_nwk_keys_load(struct zzb_node *node, size_t len, settings_read_cb read_cb, void *cb_arg);

/*
 * NLME-SET of the nwkAddressMap entry of ext_addr: updates or adds it and saves its record. Returns
 * -ENOMEM when the table is full.
 */
int zzb_nlme_set_addr_map(struct zzb_node *node, uint64_t ext_addr, uint16_t short_addr);

/* The network address of ext_addr in nwkAddressMap; -ENOENT without an entry */
int zzb_nwk_addr_map_find(struct zzb_node *node, uint64_t ext_addr, uint16_t *short_addr);

/* The IEEE address of short_addr in nwkAddressMap, or 0 */
uint64_t zzb_nwk_addr_map_ext(struct zzb_node *node, uint16_t short_addr);

/* Deletes the records nwk/addr/<i> */
void zzb_nwk_addr_map_delete(struct zzb_node *node);

/* Loads the record nwk/addr/<index>; -EINVAL for an unknown version or length */
int zzb_nwk_addr_map_load(struct zzb_node *node, int index, size_t len, settings_read_cb read_cb,
			  void *cb_arg);

/*
 * NLDE-DATA.request. buf holds the NSDU after ZZB_NLDE_HEADROOM bytes of headroom, and its
 * metadata the NSDU handle. Radius 0 selects ZZB_NWK_DEFAULT_RADIUS. The frame goes to the
 * neighbor with the network address dst_addr, otherwise to the parent, and on a started router
 * over a route. Returns -EINVAL for a
 * reserved destination or a handle from ZZB_NWK_CMD_HANDLE, -EBUSY while an NLME procedure runs,
 * -ENOTCONN without a network address or a parent, -EMSGSIZE without the headroom, or an error of
 * zzb_nwk_secure() or MCPS-DATA.request.
 */
int zzb_nlde_data_req(struct zzb_node *node, struct net_buf *buf, uint16_t dst_addr, uint8_t radius,
		      bool secure);

/* Defined by APS. status is the status of MCPS-DATA.confirm or ROUTE_ERROR. */
void zzb_nlde_data_conf(struct zzb_node *node, uint8_t handle, uint8_t status);

/* Defined by APS. buf holds the NSDU, and its metadata the LQI. */
void zzb_nlde_data_ind(struct zzb_node *node, struct net_buf *buf, uint16_t dst_addr,
		       uint16_t src_addr, bool security_use);

/*
 * Secures a frame in place (R22 4.3.1.1). buf holds the NWK header of hdr_len bytes with
 * ZZB_NWK_SECURITY set, then the payload, and has ZZB_NWK_AUX_LEN bytes of headroom and
 * ZZB_SEC_MIC_LEN bytes of tailroom. Returns -ENOENT without an active key, -EMSGSIZE without
 * the headroom or tailroom, or an error of zzb_fc_next().
 */
int zzb_nwk_secure(struct zzb_node *node, struct net_buf *buf, size_t hdr_len);

/*
 * Verifies and decrypts a frame in place (R22 4.3.1.2), then removes the auxiliary header and the
 * MIC. Returns -EINVAL for a malformed auxiliary header or one without the network key identifier
 * and extended nonce, -EALREADY for a stale frame counter, -ENOENT if the key or the sender is not
 * known, or -EBADMSG if the MIC does not match. A router records a sender that is not known in
 * nwk.stranger.
 */
int zzb_nwk_unsecure(struct zzb_node *node, struct net_buf *buf, size_t hdr_len);

/*
 * NLME-NETWORK-DISCOVERY.request: an active scan of channels, bit n selecting channel n, for
 * aBaseSuperframeDuration * (2^duration + 1) symbols per channel. Returns -EBUSY while an NLME
 * procedure runs, or an error of MLME-SCAN.request.
 */
int zzb_nlme_network_discovery_req(struct zzb_node *node, uint32_t channels, uint8_t duration);

/*
 * Defined by BDB. status is the status of MLME-SCAN.confirm. networks stay valid until the next
 * discovery.
 */
void zzb_nlme_network_discovery_conf(struct zzb_node *node, uint8_t status,
				     const struct zzb_nwk_network *networks, size_t count);

/*
 * NLME-JOIN.request. An association uses the neighbor entries of the last discovery and ignores
 * channels and duration. A rejoin scans channels, or the channel of the network when channels is
 * 0. Returns -EINVAL for extended PAN ID 0, -ENOTSUP for another method or the router device type,
 * -EBUSY while an NLME procedure runs, -EALREADY for an association on a network, -ENETUNREACH for
 * an association without a suitable parent, -ENOENT for a secure rejoin without a network key, or
 * an error of MLME-ASSOCIATE.request or MLME-SCAN.request.
 */
int zzb_nlme_join_req(struct zzb_node *node, uint64_t ext_pan_id, enum zzb_nwk_join_method method,
		      uint32_t channels, uint8_t duration, uint8_t capability, bool secure);

/*
 * Defined by BDB. status is SUCCESS, the status of the last MLME-ASSOCIATE.confirm of an
 * association, or NO_NETWORKS or NOT_PERMITTED of a rejoin.
 */
void zzb_nlme_join_conf(struct zzb_node *node, uint8_t status);

/*
 * NLME-START-ROUTER.request: the node answers beacon requests and accepts children. Returns
 * -ENOTSUP on a node that is not a router, -EBUSY while an NLME procedure runs, -ENOTCONN off a
 * network or without a network key, or an error of MLME-START.request.
 */
int zzb_nlme_start_router_req(struct zzb_node *node);

/*
 * NLME-PERMIT-JOINING.request for duration seconds; 0 ends it and 0xff has no time limit. Returns
 * -ENOTCONN on a router that is not started.
 */
int zzb_nlme_permit_joining_req(struct zzb_node *node, uint8_t duration);

/*
 * Defined by APS. NLME-JOIN.indication: a device has joined the node as its child. secure tells
 * whether a rejoin had NWK security.
 */
void zzb_nlme_join_ind(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr,
		       uint8_t capability, enum zzb_nwk_join_method method, bool secure);

/*
 * NLME-LEAVE.request for the node itself; a router does not ask its children to leave. Returns
 * -EBUSY while an NLME procedure runs, -ENOTCONN off a network or, on an end device, without a
 * parent, or an error of zzb_nwk_send_cmd(), -ENOENT without a network key.
 */
int zzb_nlme_leave_req(struct zzb_node *node, bool rejoin);

/*
 * NLME-LEAVE.request for the child ext_addr. zzb_nlme_child_leave_ind() follows when the child has
 * left, or after 10 s. An unauthenticated child is removed at once without it. Returns -ENOTCONN on
 * a router that is not started, -ENOENT without such a child, or an error of zzb_nwk_send_cmd().
 */
int zzb_nlme_remove_child_req(struct zzb_node *node, uint64_t ext_addr, bool rejoin);

/* Defined by BDB. status is the status of MCPS-DATA.confirm of the leave command. */
void zzb_nlme_leave_conf(struct zzb_node *node, uint8_t status);

/*
 * Defined by BDB. NLME-LEAVE.indication: the neighbor ext_addr has left, or the node has left
 * when ext_addr is 0.
 */
void zzb_nlme_leave_ind(struct zzb_node *node, uint64_t ext_addr, bool rejoin);

/* Defined by APS. Whether the node is a member of group (nwkGroupIDTable). */
bool zzb_nlme_group_member(struct zzb_node *node, uint16_t group);

/* Defined by APS. NLME-LEAVE.indication for a child, whose entry is removed. */
void zzb_nlme_child_leave_ind(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr,
			      bool rejoin);

/*
 * NLME-RESET.request with WarmStart FALSE: clears the NIB and the tables except the outgoing frame
 * counter and nwkSequenceNumber, and deletes the NWK records. Returns -EBUSY while an NLME
 * procedure runs.
 */
int zzb_nlme_reset_req(struct zzb_node *node);

/*
 * Defined by BDB. NLME-NWK-STATUS.indication with a status code of R22 Table 3-51 and the network
 * address it concerns.
 */
void zzb_nlme_nwk_status_ind(struct zzb_node *node, uint8_t code, uint16_t addr);

/* Adds a neighbor, or returns NULL if the table is full. The caller checks for a duplicate. */
struct zzb_nwk_neighbor *zzb_nwk_neighbor_add(struct zzb_node *node, uint64_t ext_addr,
					      uint16_t short_addr,
					      enum zzb_nwk_relationship relationship);

void zzb_nwk_neighbor_remove(struct zzb_nwk_neighbor *neighbor);

struct zzb_nwk_neighbor *zzb_nwk_neighbor_find_ext(struct zzb_node *node, uint64_t ext_addr);

/* Skips the entries without relationship, which come from beacons */
struct zzb_nwk_neighbor *zzb_nwk_neighbor_find_short(struct zzb_node *node, uint16_t short_addr);
struct zzb_nwk_neighbor *zzb_nwk_neighbor_parent(struct zzb_node *node);

static inline bool zzb_nwk_is_child(const struct zzb_nwk_neighbor *nb)
{
	return nb->relationship == ZZB_NWK_REL_CHILD ||
	       nb->relationship == ZZB_NWK_REL_UNAUTH_CHILD;
}

/* Within NWK */

/* The slot of the valid network key with sequence number seq, or -ENOENT */
int zzb_nwk_key_slot(const struct zzb_nib *nib, uint8_t seq);

/*
 * Completes hdr with the source addresses, the sequence number and the end device initiator bit
 * and sends it with the payload in buf to the neighbor mac_dst. buf has ZZB_MAC_DATA_HDR_LEN bytes
 * of headroom for the MAC header, then room for the NWK and auxiliary headers. On error buf stays
 * with the caller.
 */
int zzb_nwk_send(struct zzb_node *node, struct net_buf *buf, struct zzb_nwk_hdr *hdr,
		 uint16_t mac_dst, bool ack);

/* Sends a frame with the complete header hdr; see zzb_nwk_send() */
int zzb_nwk_transmit(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr,
		     uint16_t mac_dst, bool ack);

/* Sets the source, the sequence number and the end device initiator bit of a frame of the node */
void zzb_nwk_complete_hdr(const struct zzb_node *node, struct zzb_nwk_hdr *hdr);

/* A buffer with cmd and room for the headers of a frame with hdr, or NULL */
struct net_buf *zzb_nwk_cmd_buf(const struct zzb_nwk_hdr *hdr, const struct zzb_nwk_cmd *cmd);

/* The IEEE address of the node, a neighbor or an entry of nwkAddressMap, or 0 */
uint64_t zzb_nwk_ext_addr(struct zzb_node *node, uint16_t short_addr);

/* Whether the frame in buf, without security, holds the command id */
bool zzb_nwk_is_cmd(const struct net_buf *buf, const struct zzb_nwk_hdr *hdr, int hdr_len,
		    enum zzb_nwk_cmd_id id);

/*
 * Records a broadcast of src. Returns -EALREADY when it has a record, or -ENOMEM on a router whose
 * table is full.
 */
int zzb_nwk_btt_add(struct zzb_node *node, uint16_t src, uint8_t seq);

/* Deletes the record of a broadcast, so that the node accepts another copy */
void zzb_nwk_btt_remove(struct zzb_node *node, uint16_t src, uint8_t seq);

/* Sends cmd as a command frame with hdr; see zzb_nwk_send(). Returns -ENOBUFS without a buffer. */
int zzb_nwk_send_cmd(struct zzb_node *node, struct zzb_nwk_hdr *hdr, const struct zzb_nwk_cmd *cmd,
		     uint16_t mac_dst, bool ack);

/* R22 3.6.1.4.2: a random address excluding 0x0000 and the broadcast addresses */
uint16_t zzb_nwk_random_addr(void);

/* Removes the entries without relationship; the beacons of the scan mark the potential parents */
void zzb_nwk_start_scan(struct zzb_node *node);

/* Starts a join or rejoin of ext_pan_id: nwkParentInformation 0, no keepalive */
void zzb_nwk_start_join(struct zzb_node *node, uint64_t ext_pan_id, uint8_t capability);

/* The suitable parent with the highest LQI, or NULL */
struct zzb_nwk_neighbor *zzb_nwk_select_parent(struct zzb_node *node, bool rejoin);

/* The NIB takes the network of parent. Only parent and the children of the node stay neighbors. */
void zzb_nwk_become_child(struct zzb_node *node, struct zzb_nwk_neighbor *parent);

void zzb_nwk_rejoin_init(struct zzb_node *node);
int zzb_nwk_rejoin_req(struct zzb_node *node, uint64_t ext_pan_id, uint32_t channels,
		       uint8_t duration, uint8_t capability, bool secure);
void zzb_nwk_rejoin_scan_conf(struct zzb_node *node, enum zzb_mac_status status);
void zzb_nwk_rejoin_req_conf(struct zzb_node *node, enum zzb_mac_status status);
void zzb_nwk_rejoin_rsp_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			   const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

/* Clears the NWK state as NLME-RESET.request does */
void zzb_nwk_reset(struct zzb_node *node);

void zzb_nwk_leave_conf(struct zzb_node *node, enum zzb_mac_status status);

/* Handles a received leave command from the MAC source mac_src */
void zzb_nwk_leave_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
		      const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

/* MLME-POLL.request to addr with the PAN ID of the NIB */
int zzb_nwk_poll(struct zzb_node *node, uint16_t addr);

void zzb_nwk_poll_init(struct zzb_node *node);

/* Starts the polls of a sleepy node with a parent, the first after one interval */
void zzb_nwk_poll_start(struct zzb_node *node);

/* Polls the parent of a sleepy node after delay, unless the next poll is due earlier */
void zzb_nwk_poll_after(struct zzb_node *node, k_timeout_t delay);

void zzb_nwk_ed_timeout_init(struct zzb_node *node);

/* Sends the End Device Timeout Request from the stack queue, again after 1 s if that fails */
void zzb_nwk_ed_timeout_start(struct zzb_node *node);

/* Starts the keepalive of a node loaded from its records (R22 3.6.10.8) */
void zzb_nwk_keepalive_resume(struct zzb_node *node);

/* Cancels the End Device Timeout Request and the keepalive */
void zzb_nwk_keepalive_stop(struct zzb_node *node);

/* Handles a received End Device Timeout Response from the MAC source mac_src */
void zzb_nwk_ed_timeout_rsp_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			       const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

/* NLME-NWK-STATUS.indication with parent link failure; the failure count starts again */
void zzb_nwk_parent_link_failure(struct zzb_node *node);

/* Counts a transmission to the parent with the status of its confirm */
void zzb_nwk_parent_tx_status(struct zzb_node *node, enum zzb_mac_status status);

/*
 * Returns true and reports the conflict if a frame for the address of the node carries another
 * destination IEEE address (R22 3.6.1.9.2)
 */
bool zzb_nwk_addr_conflict(struct zzb_node *node, const struct zzb_nwk_hdr *hdr);

/*
 * Compares a network address and an IEEE address of Device_annce with the node and its neighbors
 * (R22 3.6.1.9.2). Resolves a conflict, and otherwise applies a new address of a neighbor.
 */
void zzb_nwk_verify_addr(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr);

/* Answers the unicast command id, which is not known, with a network status (R22 3.6.13) */
void zzb_nwk_unknown_cmd(struct zzb_node *node, const struct zzb_nwk_hdr *hdr, uint8_t id,
			 uint16_t mac_src);

/* Handles a received network status command */
void zzb_nwk_status_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
		       const struct zzb_nwk_cmd *cmd);

#endif /* ZZB_SUBSYS_NWK_NWK_H_ */
