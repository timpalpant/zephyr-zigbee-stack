/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_SUBSYS_ZDO_ZDO_H_
#define ZZB_SUBSYS_ZDO_ZDO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util_macro.h>

struct zzb_node;
struct zzb_nwk_neighbor;

/* The cluster of a response is the cluster of its request with bit 15 set (R22 2.4.4.1) */
#define ZZB_ZDP_RSP BIT(15)

/* ZDP clusters (R22 Tables 2-44, 2-68, 2-80) */
enum zzb_zdp_cluster {
	ZZB_ZDP_NWK_ADDR_REQ = 0x0000,
	ZZB_ZDP_IEEE_ADDR_REQ = 0x0001,
	ZZB_ZDP_NODE_DESC_REQ = 0x0002,
	ZZB_ZDP_POWER_DESC_REQ = 0x0003,
	ZZB_ZDP_SIMPLE_DESC_REQ = 0x0004,
	ZZB_ZDP_ACTIVE_EP_REQ = 0x0005,
	ZZB_ZDP_MATCH_DESC_REQ = 0x0006,
	ZZB_ZDP_DEVICE_ANNCE = 0x0013,
	ZZB_ZDP_PARENT_ANNCE = 0x001f,
	ZZB_ZDP_BIND_REQ = 0x0021,
	ZZB_ZDP_UNBIND_REQ = 0x0022,
	ZZB_ZDP_MGMT_LQI_REQ = 0x0031,
	ZZB_ZDP_MGMT_RTG_REQ = 0x0032,
	ZZB_ZDP_MGMT_BIND_REQ = 0x0033,
	ZZB_ZDP_MGMT_LEAVE_REQ = 0x0034,
	ZZB_ZDP_MGMT_PERMIT_JOINING_REQ = 0x0036,
	ZZB_ZDP_MGMT_NWK_UPDATE_REQ = 0x0038,
};

/* ZDP status values (R22 Table 2-145) */
enum zzb_zdp_status {
	ZZB_ZDP_SUCCESS = 0x00,
	ZZB_ZDP_INV_REQUESTTYPE = 0x80,
	ZZB_ZDP_DEVICE_NOT_FOUND = 0x81,
	ZZB_ZDP_INVALID_EP = 0x82,
	ZZB_ZDP_NOT_ACTIVE = 0x83,
	ZZB_ZDP_NOT_SUPPORTED = 0x84,
	ZZB_ZDP_TIMEOUT = 0x85,
	ZZB_ZDP_NO_ENTRY = 0x88,
	ZZB_ZDP_NO_DESCRIPTOR = 0x89,
	ZZB_ZDP_TABLE_FULL = 0x8c,
};

/* Wait of the ZDO client for a response: bdbcTCLinkKeyExchangeTimeout (BDB 10.2.5) */
#define ZZB_ZDO_RSP_TIMEOUT_MS 5000

/* ASDU handles of ZDO frames: Mgmt_Leave_rsp, whose confirm starts the leave, and the others */
#define ZZB_ZDO_LEAVE_HANDLE 0xfe
#define ZZB_ZDO_HANDLE       0xff

/* A request of the ZDO client waiting for its response */
struct zzb_zdo_transaction {
	bool in_use;
	uint8_t tsn;
	uint16_t cluster;
	uint16_t dst;
	/* k_uptime_get() at the end of the wait */
	int64_t deadline;
};

struct zzb_zdo {
	/* Transaction sequence number of the next frame ZDO originates */
	uint8_t tsn;
	/* Mgmt_Leave_rsp waits for its confirm */
	bool leave_pending;
	/* The Rejoin flag of the Mgmt_Leave_req whose response waits */
	bool leave_rejoin;
	/* Channel change of Mgmt_NWK_Update_req after nwkNetworkBroadcastDeliveryTime */
	struct k_work_delayable channel_timer;
	uint8_t channel;
	uint8_t update_id;
	struct zzb_zdo_transaction transactions[CONFIG_ZZB_ZDO_TRANSACTION_COUNT];
	/* Ends the waits of the transactions */
	struct k_work_delayable client_timer;
	/* apsParentAnnounceTimer, and the first neighbor entry of the next Parent_annce */
	struct k_work_delayable parent_timer;
	size_t parent_next;
};

/* A received request */
struct zzb_zdo_req {
	uint16_t cluster;
	uint16_t src_addr;
	bool broadcast;
	uint8_t tsn;
	const uint8_t *payload;
	size_t len;
};

void zzb_zdo_init(struct zzb_node *node);

/*
 * Sends a ZDO frame of tsn and the payload to the network address dst, with an APS ACK request
 * when dst is not a broadcast address. Returns -ENOBUFS without a buffer or an error of
 * APSDE-DATA.request.
 */
int zzb_zdo_send(struct zzb_node *node, uint16_t dst, uint16_t cluster, uint8_t tsn,
		 const uint8_t *payload, size_t len, uint8_t handle);

/* Sends the response of req with the payload; an error drops it */
void zzb_zdo_respond(struct zzb_node *node, const struct zzb_zdo_req *req, const uint8_t *payload,
		     size_t len);

/* Processes a request */
void zzb_zdo_server(struct zzb_node *node, const struct zzb_zdo_req *req);

/* Server of the descriptor requests */
void zzb_zdo_serve_node_desc(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_power_desc(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_simple_desc(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_active_ep(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_match_desc(struct zzb_node *node, const struct zzb_zdo_req *req);

/* Server of the management requests */
void zzb_zdo_serve_mgmt_lqi(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_mgmt_rtg(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_mgmt_bind(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_mgmt_permit_joining(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_mgmt_leave(struct zzb_node *node, const struct zzb_zdo_req *req);
void zzb_zdo_serve_mgmt_nwk_update(struct zzb_node *node, const struct zzb_zdo_req *req);

void zzb_zdo_mgmt_init(struct zzb_node *node);

/*
 * Node_Desc_req to the network address addr for addr (R22 2.4.3.1.3). Returns -ENOBUFS when the
 * transaction table is full or no buffer is free, or an error of APSDE-DATA.request; otherwise
 * one zzb_zdo_node_desc_conf() follows.
 */
int zzb_zdo_node_desc_req(struct zzb_node *node, uint16_t addr);

/*
 * Defined by BDB. status is the status of Node_Desc_rsp or ZZB_ZDP_TIMEOUT; server_mask is valid
 * with SUCCESS.
 */
void zzb_zdo_node_desc_conf(struct zzb_node *node, uint8_t status, uint16_t addr,
			    uint16_t server_mask);

/* A simple descriptor of Simple_Desc_rsp (R22 2.3.2.5); the cluster lists point into the frame */
struct zzb_zdo_simple_desc {
	uint8_t ep;
	uint16_t profile;
	uint16_t device_id;
	uint8_t in_count;
	/* Little-endian cluster IDs */
	const uint8_t *in;
	uint8_t out_count;
	const uint8_t *out;
};

/*
 * Simple_Desc_req to addr for endpoint ep of addr (R22 2.4.3.1.5). Returns the errors of
 * zzb_zdo_node_desc_req(); otherwise one zzb_zdo_simple_desc_conf() follows.
 */
int zzb_zdo_simple_desc_req(struct zzb_node *node, uint16_t addr, uint8_t ep);

/*
 * Defined by BDB. status is the status of Simple_Desc_rsp or ZZB_ZDP_TIMEOUT; desc is valid with
 * SUCCESS during the call, otherwise NULL.
 */
void zzb_zdo_simple_desc_conf(struct zzb_node *node, uint8_t status, uint16_t addr,
			      const struct zzb_zdo_simple_desc *desc);

/*
 * IEEE_addr_req to addr for addr with request type 0x00 (R22 2.4.3.1.2). Returns the errors of
 * zzb_zdo_node_desc_req(); otherwise one zzb_zdo_ieee_addr_conf() follows.
 */
int zzb_zdo_ieee_addr_req(struct zzb_node *node, uint16_t addr);

/*
 * Defined by BDB. status is the status of IEEE_addr_rsp or ZZB_ZDP_TIMEOUT; ext_addr is valid
 * with SUCCESS, which has set the nwkAddressMap entry of addr.
 */
void zzb_zdo_ieee_addr_conf(struct zzb_node *node, uint8_t status, uint16_t addr,
			    uint64_t ext_addr);

/* Broadcasts Device_annce (R22 2.4.3.1.11). Returns an error of zzb_zdo_send(). */
int zzb_zdo_device_annce_req(struct zzb_node *node);

/*
 * Broadcasts Mgmt_Permit_Joining_req (R22 2.4.3.3.7) to the routers and the coordinator. Returns
 * an error of zzb_zdo_send().
 */
int zzb_zdo_mgmt_permit_joining_req(struct zzb_node *node, uint8_t duration, bool tc_significance);

/*
 * Announces the end device children after a restart of a router with Parent_annce broadcasts
 * (R22 2.4.3.1.12), the first after 10 to 20 s
 */
void zzb_zdo_parent_annce_start(struct zzb_node *node);

/* The parent side of ZDO. Built with CONFIG_ZZB_ROUTER_CAPABLE. */

void zzb_zdo_parent_init(struct zzb_node *node);

/* The child that has the network key with a network or an IEEE address, or NULL */
struct zzb_nwk_neighbor *zzb_zdo_child_short(struct zzb_node *node, uint16_t short_addr);
struct zzb_nwk_neighbor *zzb_zdo_child_ext(struct zzb_node *node, uint64_t ext_addr);

/* Writes the network addresses of up to max children from index start and returns their number */
uint8_t zzb_zdo_put_children(struct zzb_node *node, uint8_t start, uint8_t *p, uint8_t max);

void zzb_zdo_serve_parent_annce(struct zzb_node *node, const struct zzb_zdo_req *req);

/* Handles a received Parent_annce_rsp */
void zzb_zdo_parent_annce_rsp(struct zzb_node *node, const struct zzb_zdo_req *rsp);

void zzb_zdo_client_init(struct zzb_node *node);

/* Ends the transaction of a received response */
void zzb_zdo_client(struct zzb_node *node, const struct zzb_zdo_req *rsp);

/* Passes the leave to BDB after the confirm of Mgmt_Leave_rsp */
void zzb_zdo_leave(struct zzb_node *node);

#endif /* ZZB_SUBSYS_ZDO_ZDO_H_ */
