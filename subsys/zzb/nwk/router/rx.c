/* SPDX-License-Identifier: Apache-2.0 */

#include "common/buf.h"
#include "common/node.h"
#include "nwk/frame.h"
#include "nwk/nwk.h"
#include "nwk/router/router.h"

bool zzb_nwk_router_cmd(struct zzb_node *node, struct net_buf *buf, const struct zzb_nwk_hdr *hdr,
			const struct zzb_nwk_cmd *cmd)
{
	const struct zzb_frame_meta *meta = zzb_frame_meta(buf);

	switch (cmd->id) {
	case ZZB_NWK_CMD_LINK_STATUS:
		zzb_nwk_link_status_rx(node, hdr, cmd, meta);
		return true;
	default:
		return false;
	}
}
