/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>

#include "common/node.h"
#include "common/queue.h"
#include "common/timer.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

#define MAC_BROADCAST 0xffff
#define ALL_ROUTERS   0xfffc

/* nwkLinkStatusPeriod with the jitter of R22 3.6.3.4.1 */
#define PERIOD_MS 15000
#define JITTER_MS 2000

/* nwkRouterAgeLimit periods may pass without a link status */
#define EXPIRY_MS (4 * PERIOD_MS)

/* A router that hears no other router for this time may have missed a change of its network */
#define ISOLATED_MS (5 * 60 * MSEC_PER_SEC)

/* The first link status, and the next one after a neighbor asks for it */
#define SOON_MS     1000
#define SOON_GAP_MS 3000

/* Link status entries in a frame with the MAC, NWK and auxiliary headers and the MIC */
#define ENTRIES_MAX 26

/* The neighbors that are not children leave room for CONFIG_ZZB_CHILD_COUNT children */
#define ROUTERS_MAX (CONFIG_ZZB_NEIGHBOR_COUNT - CONFIG_ZZB_CHILD_COUNT)
BUILD_ASSERT(ROUTERS_MAX > 1, "CONFIG_ZZB_NEIGHBOR_COUNT has no room for routers");

/* A new neighbor replaces another one whose cost is higher by this */
#define REPLACE_MARGIN 2

/* Shares of the neighbor address and the costs in a link status entry (R22 3.4.8.3.2) */
#define ENTRY_IN_COST  GENMASK(2, 0)
#define ENTRY_OUT_COST GENMASK(6, 4)

/* Link cost by the lowest average RSSI in dBm; radios of 2.4 GHz receive down to about -100 dBm */
static const struct {
	int8_t rssi;
	uint8_t cost;
} costs[] = {{-80, 1}, {-86, 2}, {-90, 3}, {-94, 5}};

static uint8_t in_cost(const struct zzb_nwk_neighbor *nb)
{
	if (nb->rssi == 0) {
		return ZZB_NWK_LINK_COST_MAX;
	}

	ARRAY_FOR_EACH_PTR(costs, entry) {
		if (nb->rssi >= entry->rssi * 8) {
			return entry->cost;
		}
	}

	return ZZB_NWK_LINK_COST_MAX;
}

static bool is_router(const struct zzb_nwk_neighbor *nb)
{
	return nb->in_use && nb->device_type != ZZB_NWK_DEVICE_END_DEVICE &&
	       nb->relationship != ZZB_NWK_REL_NONE &&
	       nb->relationship != ZZB_NWK_REL_UNAUTH_CHILD;
}

static bool is_fresh(const struct zzb_nwk_neighbor *nb)
{
	return is_router(nb) && nb->link_expires > k_uptime_get();
}

bool zzb_nwk_link_up(const struct zzb_nwk_neighbor *nb)
{
	return is_fresh(nb) && nb->tx_failures < ZZB_NWK_LINK_FAILURES;
}

uint8_t zzb_nwk_link_cost(const struct zzb_nwk_neighbor *nb)
{
	return zzb_nwk_link_up(nb) && nb->out_cost != 0 ? MAX(in_cost(nb), nb->out_cost) : 0;
}

void zzb_nwk_link_rssi(struct zzb_nwk_neighbor *nb, int8_t rssi)
{
	nb->rssi = nb->rssi == 0 ? rssi * 8 : nb->rssi + rssi - nb->rssi / 8;
}

void zzb_nwk_link_assume(struct zzb_nwk_neighbor *nb)
{
	nb->out_cost = in_cost(nb);
	nb->link_expires = k_uptime_get() + EXPIRY_MS;
}

/* The router neighbor with the lowest address from min */
static const struct zzb_nwk_neighbor *next_router(struct zzb_node *node, uint32_t min)
{
	const struct zzb_nwk_neighbor *next = NULL;

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (is_fresh(nb) && nb->short_addr >= min &&
		    (next == NULL || nb->short_addr < next->short_addr)) {
			next = nb;
		}
	}

	return next;
}

/* The entries from the address min on; returns the last address, or ALL_ROUTERS at the end */
static uint16_t send_frame(struct zzb_node *node, uint16_t min, uint8_t flags)
{
	uint8_t entries[ENTRIES_MAX * ZZB_NWK_LINK_STATUS_ENTRY_LEN];
	struct zzb_nwk_hdr hdr = {
		.flags = ZZB_NWK_SECURITY | ZZB_NWK_SRC_IEEE,
		.dst = ALL_ROUTERS,
		.radius = 1,
	};
	struct zzb_nwk_cmd cmd = {
		.id = ZZB_NWK_CMD_LINK_STATUS,
		.link_status = {.entries = entries},
	};
	const struct zzb_nwk_neighbor *nb = next_router(node, min);
	uint16_t last = min;
	uint8_t count = 0;

	while (nb != NULL && count < ENTRIES_MAX) {
		uint8_t *p = entries + count++ * ZZB_NWK_LINK_STATUS_ENTRY_LEN;

		last = nb->short_addr;
		sys_put_le16(last, p);
		p[2] = FIELD_PREP(ENTRY_IN_COST, in_cost(nb)) |
		       FIELD_PREP(ENTRY_OUT_COST, nb->out_cost);
		nb = next_router(node, last + 1);
	}

	cmd.link_status.count = count;
	cmd.link_status.flags = flags | (nb == NULL ? ZZB_NWK_LINK_STATUS_LAST_FRAME : 0);
	zzb_nwk_send_cmd(node, &hdr, &cmd, MAC_BROADCAST, false);
	return nb == NULL ? ALL_ROUTERS : last;
}

/* A router without its parent stays on the network, so its entry becomes free for new neighbors */
static void release_routers(struct zzb_node *node)
{
	bool changed = false;

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (is_router(nb) && nb->relationship == ZZB_NWK_REL_CHILD && !is_fresh(nb)) {
			nb->relationship = ZZB_NWK_REL_SIBLING;
			changed = true;
		}
	}

	if (changed) {
		zzb_nwk_router_save(node);
		zzb_nwk_beacon_update(node);
	}
}

static void schedule(struct zzb_node *node, uint32_t ms)
{
	k_work_reschedule_for_queue(&zzb_workq, &node->nwk.link_timer, K_MSEC(ms));
}

static void timer_handler(struct k_work *work)
{
	struct zzb_node *node =
		CONTAINER_OF(k_work_delayable_from_work(work), struct zzb_node, nwk.link_timer);
	uint8_t flags = ZZB_NWK_LINK_STATUS_FIRST_FRAME;
	uint16_t addr = 0;

	schedule(node, PERIOD_MS - sys_rand32_get() % JITTER_MS);
	node->nwk.link_sent = k_uptime_get();
	release_routers(node);
	if (node->nwk.op != ZZB_NWK_OP_NONE) {
		return;
	}

	/* The last address of a frame is the first one of the next frame (R22 3.4.8.3.2) */
	do {
		addr = send_frame(node, addr, flags);
		flags = 0;
	} while (addr != ALL_ROUTERS);

	if (k_uptime_get() - node->nwk.router_heard >= ISOLATED_MS) {
		zzb_nwk_parent_link_failure(node);
	}
}

void zzb_nwk_link_init(struct zzb_node *node)
{
	k_work_init_delayable(&node->nwk.link_timer, timer_handler);
}

void zzb_nwk_link_start(struct zzb_node *node)
{
	node->nwk.router_heard = k_uptime_get();
	schedule(node, sys_rand32_get() % SOON_MS);
}

/* The neighbor learns the cost of the link before it can use the link */
static void send_soon(struct zzb_node *node)
{
	int64_t gap = node->nwk.link_sent + SOON_GAP_MS - k_uptime_get();

	zzb_timer_arm(&node->nwk.link_timer,
		      K_MSEC(MAX(gap, 0) + sys_rand32_get() % SOON_MS));
}

static uint8_t rank(const struct zzb_nwk_neighbor *nb)
{
	return is_fresh(nb) ? MAX(in_cost(nb), nb->out_cost) : UINT8_MAX;
}

/* An entry for a new router neighbor, which can replace an old or a worse neighbor */
static struct zzb_nwk_neighbor *entry_for(struct zzb_node *node, uint8_t cost)
{
	struct zzb_nwk_neighbor *worst = NULL;
	int count = 0;

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (!nb->in_use || zzb_nwk_is_child(nb)) {
			continue;
		}

		count++;
		if (nb->relationship != ZZB_NWK_REL_PARENT &&
		    (worst == NULL || rank(nb) > rank(worst))) {
			worst = nb;
		}
	}

	if (count >= ROUTERS_MAX) {
		return worst != NULL && rank(worst) >= cost + REPLACE_MARGIN ? worst : NULL;
	}

	ARRAY_FOR_EACH_PTR(node->nwk.neighbors, nb) {
		if (!nb->in_use) {
			return nb;
		}
	}

	return NULL;
}

/* The sender of the current frame, which nwk.stranger holds */
static struct zzb_nwk_neighbor *add_router(struct zzb_node *node, uint16_t short_addr, int8_t rssi,
					   uint8_t lqi)
{
	struct zzb_nwk_neighbor new = node->nwk.stranger;
	struct zzb_nwk_neighbor *nb;

	new.short_addr = short_addr;
	new.device_type = short_addr == 0 ? ZZB_NWK_DEVICE_COORDINATOR : ZZB_NWK_DEVICE_ROUTER;
	new.relationship = ZZB_NWK_REL_SIBLING;
	new.rx_on_when_idle = true;
	new.lqi = lqi;
	zzb_nwk_link_rssi(&new, rssi);
	nb = entry_for(node, in_cost(&new));
	if (nb != NULL) {
		*nb = new;
	}

	return nb;
}

static uint16_t entry_addr(const struct zzb_nwk_cmd *cmd, int i)
{
	return sys_get_le16(cmd->link_status.entries + i * ZZB_NWK_LINK_STATUS_ENTRY_LEN);
}

/* Whether the addresses that the frame covers include addr (R22 3.6.3.4.2) */
static bool covers(const struct zzb_nwk_cmd *cmd, uint16_t addr)
{
	uint8_t flags = cmd->link_status.flags;
	uint8_t count = cmd->link_status.count;

	if (count == 0) {
		return flags & ZZB_NWK_LINK_STATUS_LAST_FRAME;
	}

	return ((flags & ZZB_NWK_LINK_STATUS_FIRST_FRAME) || addr >= entry_addr(cmd, 0)) &&
	       ((flags & ZZB_NWK_LINK_STATUS_LAST_FRAME) || addr <= entry_addr(cmd, count - 1));
}

/* The incoming cost of the sender for addr, or 0 without an entry */
static uint8_t listed_cost(const struct zzb_nwk_cmd *cmd, uint16_t addr)
{
	for (int i = 0; i < cmd->link_status.count; i++) {
		if (entry_addr(cmd, i) == addr) {
			return FIELD_GET(ENTRY_IN_COST,
					 cmd->link_status.entries[i * ZZB_NWK_LINK_STATUS_ENTRY_LEN + 2]);
		}
	}

	return 0;
}

void zzb_nwk_link_status_rx(struct zzb_node *node, const struct zzb_nwk_hdr *hdr,
			    const struct zzb_nwk_cmd *cmd, const struct zzb_frame_meta *meta)
{
	uint16_t own = node->nwk.nib.short_addr;
	struct zzb_nwk_neighbor *nb;

	if (!node->nwk.started || !(hdr->flags & ZZB_NWK_SRC_IEEE) ||
	    meta->src.mode != ZZB_MAC_ADDR_SHORT || meta->src.short_addr != hdr->src) {
		return;
	}

	node->nwk.router_heard = k_uptime_get();
	nb = zzb_nwk_neighbor_find_ext(node, hdr->src_ext);
	if (nb == NULL && node->nwk.stranger.in_use &&
	    node->nwk.stranger.ext_addr == hdr->src_ext) {
		nb = add_router(node, hdr->src, meta->rssi, meta->lqi);
	}

	if (nb == NULL || !is_router(nb)) {
		return;
	}

	/* The router has a new address after an address conflict */
	nb->short_addr = hdr->src;
	nb->link_expires = k_uptime_get() + EXPIRY_MS;
	if (!covers(cmd, own)) {
		return;
	}

	nb->out_cost = listed_cost(cmd, own);
	if (nb->out_cost == 0) {
		send_soon(node);
		return;
	}

	/* The neighbor hears the node, so a failed link gets another try */
	nb->tx_failures = 0;
}

void zzb_nwk_link_tx_status(struct zzb_node *node, uint16_t mac_dst, enum zzb_mac_status status)
{
	struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_short(node, mac_dst);

	if (nb == NULL) {
		return;
	}

	if (status == ZZB_MAC_STATUS_SUCCESS) {
		nb->tx_failures = 0;
	} else if (status == ZZB_MAC_STATUS_NO_ACK && nb->tx_failures < UINT8_MAX) {
		nb->tx_failures++;
	}
}
