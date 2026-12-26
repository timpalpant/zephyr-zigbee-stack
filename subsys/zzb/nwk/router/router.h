/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_
#define ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/settings/settings.h>

#include "mac/mac.h"
#include "nwk/frame.h"

struct net_buf;
struct zzb_frame_meta;
struct zzb_node;
struct zzb_nwk_neighbor;
struct zzb_nwk_rebroadcast;
struct zzb_nwk_route;

/* Settings record of the parent side */
#define ZZB_NWK_ROUTER_KEY "nwk/router"

/* The parent side of NWK. Built with CONFIG_ZZB_ROUTER_CAPABLE. */

void zzb_nwk_router_init(struct zzb_node *node);

/* Ends permit joining and the parent side of the MAC, for a node that leaves its network */
void zzb_nwk_router_stop(struct zzb_node *node);

/*
 * Saves the record nwk/router: the depth of the node and its children that have the network key.
 * Errors are ignored; the next save writes the whole record again.
 */
void zzb_nwk_router_save(struct zzb_node *node);

/*
 * Loads the record nwk/router. A record for more children than CONFIG_ZZB_CHILD_COUNT is ignored;
 * its children are told to rejoin. Returns -EINVAL for an unknown version or length.
 */
int zzb_nwk_router_load(struct zzb_node *node, size_t len, settings_read_cb read_cb, void *cb_arg);

/* Passes the beacon payload to the MAC, after a change of the network or of the capacity */
void zzb_nwk_beacon_update(struct zzb_node *node);

/* Whether the child table and the neighbor table have room for another child */
bool zzb_nwk_child_capacity(struct zzb_node *node);

void zzb_nwk_child_remove(struct zzb_node *node, struct zzb_nwk_neighbor *child);

/*
 * The entry of a device that joins, as an unauthenticated child. It gets the address wanted unless
 * that is in use or not a device address. Returns NULL without capacity.
 */
struct zzb_nwk_neighbor *zzb_nwk_child_add(struct zzb_node *node, uint64_t ext_addr,
					   uint16_t wanted, uint8_t capability);

/* Sets the capability of a child and what follows from it; the MAC learns of a sleepy child */
void zzb_nwk_child_set_capability(struct zzb_node *node, struct zzb_nwk_neighbor *child,
				  uint8_t capability);

/* Whether a join of ext_addr is refused: the parent, the node itself or no address */
bool zzb_nwk_child_refused(struct zzb_node *node, uint64_t ext_addr);

/* Handles a received rejoin request from the MAC source mac_src */
void zzb_nwk_rejoin_req_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			   const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

/* Sends a leave command with request to a neighbor */
int zzb_nwk_send_leave_req(struct zzb_node *node, uint16_t short_addr, bool rejoin);

/* Tells a device that is not a child to leave and rejoin */
void zzb_nwk_send_rejoin(struct zzb_node *node, uint16_t short_addr);

/* The highest link cost (R22 3.6.3.1) */
#define ZZB_NWK_LINK_COST_MAX 7

/* A link has failed after so many transmissions in a row without an ACK */
#define ZZB_NWK_LINK_FAILURES 2

void zzb_nwk_link_init(struct zzb_node *node);

/* Sends the link status within 1 s, then every nwkLinkStatusPeriod */
void zzb_nwk_link_start(struct zzb_node *node);

/* Whether nb is a router whose link status is not too old and whose link has not failed */
bool zzb_nwk_link_up(const struct zzb_nwk_neighbor *nb);

/* The higher cost of both directions, 1 to 7, or 0 for a link that is not up in both directions */
uint8_t zzb_nwk_link_cost(const struct zzb_nwk_neighbor *nb);

/* Adds the RSSI of a received frame to the average of nb */
void zzb_nwk_link_rssi(struct zzb_nwk_neighbor *nb, int8_t rssi);

/*
 * A join has used the link in both directions, so Outgoing Cost starts with the incoming cost until
 * the link status of nb arrives
 */
void zzb_nwk_link_assume(struct zzb_nwk_neighbor *nb);

/* Handles a received link status command from a frame with meta */
void zzb_nwk_link_status_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			    const struct zzb_nwk_cmd *cmd, const struct zzb_frame_meta *meta);

/* Counts a unicast transmission to the neighbor mac_dst */
void zzb_nwk_link_tx_status(struct zzb_node *node, uint16_t mac_dst, enum zzb_mac_status status);

/* The NWK frame of hdr and payload without security, or NULL without a buffer */
struct net_buf *zzb_nwk_store(const struct zzb_nwk_hdr *hdr, const uint8_t *payload, size_t len);

/* Sends a copy of a frame of zzb_nwk_store() to the neighbor mac_dst or as a MAC broadcast */
int zzb_nwk_send_stored(struct zzb_node *node, const struct net_buf *frame, uint16_t mac_dst);

void zzb_nwk_bcast_init(struct zzb_node *node);
void zzb_nwk_bcast_stop(struct zzb_node *node);

/*
 * Broadcasts frame, which it takes, for the first time after delay_ms. The caller sets the other
 * members. Returns NULL when the table is full.
 */
struct zzb_nwk_rebroadcast *zzb_nwk_rebroadcast_add(struct zzb_node *node, struct net_buf *frame,
						    uint32_t delay_ms);

/* Drops the frame of src with the sequence number seq */
void zzb_nwk_rebroadcast_cancel(struct zzb_node *node, uint16_t src, uint8_t seq);

/* Broadcasts a frame of the node with the complete header hdr (R22 3.6.5); see zzb_nwk_send() */
int zzb_nwk_bcast_send(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr);

/* As zzb_nwk_bcast_send() for a payload, after a random delay up to nwkcMaxBroadcastJitter */
int zzb_nwk_bcast_send_later(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			     const uint8_t *payload, size_t len);

/* Relays a broadcast that the node has received from mac_src for the first time */
void zzb_nwk_bcast_relay(struct zzb_node *node, const struct net_buf *buf,
			 const struct zzb_nwk_hdr *received, size_t hdr_len, uint16_t mac_src);

/* Relays a multicast frame that the node has received for the first time (R22 3.6.6.3) */
void zzb_nwk_multicast_relay(struct zzb_node *node, const struct net_buf *buf,
			     const struct zzb_nwk_hdr *received, size_t hdr_len);

/* The neighbor mac_src has relayed the broadcast hdr, a passive acknowledgement */
void zzb_nwk_bcast_heard(struct zzb_node *node, const struct zzb_nwk_hdr *hdr, uint16_t mac_src);

void zzb_nwk_route_init(struct zzb_node *node);
void zzb_nwk_route_stop(struct zzb_node *node);

/* The route to dst, or NULL */
struct zzb_nwk_route *zzb_nwk_route_find(struct zzb_node *node, uint16_t dst);

/* Adds the route to dst or changes its next hop; a many-to-one route stays one */
struct zzb_nwk_route *zzb_nwk_route_set(struct zzb_node *node, uint16_t dst, uint16_t next_hop);

/* Whether addr is the address of an end device child */
bool zzb_nwk_is_ed_child(struct zzb_node *node, uint16_t addr);

/*
 * Sends a frame with the complete header hdr to the next hop (R22 3.6.3.3). A frame of the node or
 * of an end device child without a route waits for a route discovery. Returns -EHOSTUNREACH
 * without a route, -ENOBUFS when too many frames wait, or an error of zzb_nwk_transmit(), and then
 * buf stays with the caller.
 */
int zzb_nwk_unicast(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr);

/* Sets the route to a concentrator that has sent a many-to-one route request */
void zzb_nwk_mtorr_route(struct zzb_node *node, uint16_t concentrator, uint16_t next_hop,
			 bool no_cache);

/* The concentrator has sent a source-routed frame, so its route cache has the route */
void zzb_nwk_src_route_seen(struct zzb_node *node, uint16_t concentrator);

/* Sends a route record before the frame data to next_hop if needed (R22 3.6.3.5.4) */
void zzb_nwk_record_route(struct zzb_node *node, const struct zzb_nwk_hdr *data,
			  uint16_t next_hop);

/* Appends the node to the route record in buf, which has count relays */
int zzb_nwk_record_append(struct zzb_node *node, struct net_buf *buf, uint8_t count);

/* Sends a received source-routed frame to its next relay (R22 3.6.3.3.2); see zzb_nwk_unicast() */
int zzb_nwk_src_route_relay(struct zzb_node *node, struct net_buf *buf, struct zzb_nwk_hdr *hdr);

/* Relays a received unicast frame without security, which it takes */
void zzb_nwk_relay(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *received,
		   size_t hdr_len);

/* Handles the confirm of a unicast frame, after zzb_nwk_link_tx_status() */
void zzb_nwk_route_tx_status(struct zzb_node *node, const struct zzb_frame_meta *meta,
			     enum zzb_mac_status status);

/*
 * Sends the network status cmd to dst. Without a route the command goes to the neighbor fallback
 * unless that is 0xffff.
 */
void zzb_nwk_send_status(struct zzb_node *node, const struct zzb_nwk_cmd *cmd, uint16_t dst,
			 uint16_t fallback);

/* Handles the network status command that the node or an end device child receives */
void zzb_nwk_route_status_rx(struct zzb_node *node, const struct zzb_nwk_cmd *cmd);

/* Sends the frames that wait for the route to dst */
void zzb_nwk_route_found(struct zzb_node *node, uint16_t dst);

/* Starts a route discovery for dst unless one runs */
void zzb_nwk_discover(struct zzb_node *node, uint16_t dst);

/* Handle a received route request and route reply from the MAC source mac_src */
void zzb_nwk_rreq_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
		     const struct zzb_nwk_cmd *cmd, uint16_t mac_src);
void zzb_nwk_rrep_rx(struct zzb_node *node, const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

void zzb_nwk_aging_init(struct zzb_node *node);

/* Gives a new child, or one that leaves, ms to become a child or to leave */
void zzb_nwk_child_wait(struct zzb_node *node, struct zzb_nwk_neighbor *child, uint32_t ms);

/* Starts the timeout of a child again, after a sign of life */
void zzb_nwk_child_alive(struct zzb_node *node, struct zzb_nwk_neighbor *child);

/* Handles a received End Device Timeout Request from the MAC source mac_src */
void zzb_nwk_ed_timeout_req_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			       const struct zzb_nwk_cmd *cmd, uint16_t mac_src);

/*
 * Whether addr belongs to the node, a neighbor or an entry of nwkAddressMap other than ext_addr
 */
bool zzb_nwk_addr_in_use(struct zzb_node *node, uint16_t addr, uint64_t ext_addr);

/* A random address that is not in use (stochastic addressing) */
uint16_t zzb_nwk_alloc_addr(struct zzb_node *node);

/* Tells a child with a secured rejoin response to its address old that it has a new one */
void zzb_nwk_send_new_addr(struct zzb_node *node, const struct zzb_nwk_neighbor *child,
			   uint16_t old);

/*
 * Two devices use addr: gives the node or an end device child another address, and tells the
 * network
 */
void zzb_nwk_conflict_detected(struct zzb_node *node, uint16_t addr);

/* Another device has told the network of a conflict on addr */
void zzb_nwk_conflict_rx(struct zzb_node *node, uint16_t addr);

/*
 * Returns false after zzb_nwk_conflict_detected() when the node or a neighbor has the address
 * short_addr and another IEEE address
 */
bool zzb_nwk_check_addr(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr);

/*
 * Relays a received frame, without security, as needed. Returns whether the node processes it.
 */
bool zzb_nwk_router_rx(struct zzb_node *node, struct net_buf *buf,
		       const struct zzb_nwk_hdr *hdr, size_t hdr_len);

/* Handles a command that only a router uses; returns false for the others. buf holds cmd. */
bool zzb_nwk_router_cmd(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr,
			const struct zzb_nwk_cmd *cmd);

#endif /* ZZB_SUBSYS_NWK_ROUTER_ROUTER_H_ */
