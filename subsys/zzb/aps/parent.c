/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/net_buf.h>

#include "aps/aps.h"
#include "aps/frame.h"
#include "common/buf.h"
#include "common/node.h"
#include "nwk/nwk.h"

/* APSME-UPDATE-DEVICE.request to the trust center; an error drops the report */
static void update_device(struct zzb_node *node, uint64_t ext_addr, uint16_t short_addr,
			  enum zzb_aps_device_status status)
{
	const struct zzb_aps_cmd cmd = {
		.id = ZZB_APS_CMD_UPDATE_DEVICE,
		.update_device = {
			.ext_addr = ext_addr,
			.short_addr = short_addr,
			.status = status,
		},
	};
	const struct zzb_aps_key_pair *pair = zzb_aps_key_pair_find(node, node->aps.aib.tc_addr);

	if (pair == NULL || pair->attr == ZZB_APS_KEY_UNVERIFIED) {
		return;
	}

	zzb_aps_send_to_tc(node, &cmd, pair);
	/* A trust center of R20 or earlier does not take APS security here (R22 4.4.1.4) */
	if (pair->type == ZZB_APS_LINK_KEY_GLOBAL) {
		zzb_aps_send_to_tc(node, &cmd, NULL);
	}
}

/* R22 4.6.3.2.1, Table 4-32 */
void zzb_nlme_join_ind(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr,
		       uint8_t capability, enum zzb_nwk_join_method method, bool secure)
{
	enum zzb_aps_device_status status = ZZB_APS_DEVICE_UNSECURED_JOIN;

	if (method == ZZB_NWK_JOIN_REJOIN) {
		status = secure ? ZZB_APS_DEVICE_SECURED_REJOIN : ZZB_APS_DEVICE_TC_REJOIN;
	}

	update_device(node, ext_addr, short_addr, status);
}

/* R22 4.6.3.6.2 */
void zzb_nlme_child_leave_ind(struct zzb_node *node, uint16_t short_addr, uint64_t ext_addr,
			      bool rejoin)
{
	if (!rejoin) {
		update_device(node, ext_addr, short_addr, ZZB_APS_DEVICE_LEFT);
	}
}

/* R22 4.6.3.7.2. Only a child without the network key gets frames without NWK security. */
void zzb_aps_tunnel_rx(struct zzb_node *node, const struct zzb_aps_cmd *cmd)
{
	const struct zzb_nwk_neighbor *nb = zzb_nwk_neighbor_find_ext(node, cmd->tunnel.dst);
	struct net_buf *buf;

	if (nb == NULL || nb->relationship != ZZB_NWK_REL_UNAUTH_CHILD) {
		return;
	}

	buf = zzb_buf_alloc(K_NO_WAIT);
	if (buf == NULL) {
		return;
	}

	net_buf_reserve(buf, ZZB_NLDE_HEADROOM);
	net_buf_add_mem(buf, cmd->tunnel.frame, cmd->tunnel.len);
	zzb_frame_meta(buf)->handle = ZZB_APS_OWN_HANDLE;
	if (zzb_nlde_data_req(node, buf, nb->short_addr, 0, false) != 0) {
		net_buf_unref(buf);
	}
}
