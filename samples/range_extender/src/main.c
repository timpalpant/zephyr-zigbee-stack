/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include <zzb/zcl/basic.h>
#include <zzb/zcl/identify.h>
#include <zzb/zzb.h>

#include "sample.h"

LOG_MODULE_REGISTER(range_extender, LOG_LEVEL_INF);

#define RANGE_EXTENDER_EP 1

static struct zzb_zcl_basic basic = {
	.manufacturer_name = "zzb",
	.model_id = "range_extender",
	.power_source = ZZB_ZCL_BASIC_POWER_SOURCE_MAINS_SINGLE_PHASE,
	.generic_device_class = ZZB_ZCL_BASIC_GENERIC_DEVICE_CLASS_UNSPECIFIED,
	.generic_device_type = ZZB_ZCL_BASIC_GENERIC_DEVICE_TYPE_UNSPECIFIED,
};

static struct zzb_zcl_identify identify;

static const struct zzb_zcl_cluster clusters[] = {
	ZZB_ZCL_BASIC_SERVER(&basic),
	ZZB_ZCL_IDENTIFY_SERVER(&identify),
};

static const struct zzb_endpoint endpoints[] = {
	{
		.id = RANGE_EXTENDER_EP,
		.profile = ZZB_PROFILE_HA,
		.device_id = ZZB_DEVICE_RANGE_EXTENDER,
		.device_version = ZZB_DEVICE_VERSION(ZZB_DEVICE_RANGE_EXTENDER),
		.clusters = clusters,
		.cluster_count = ARRAY_SIZE(clusters),
	},
};

static const struct zzb_device device = {
	.power_source = ZZB_POWER_MAINS,
	.endpoints = endpoints,
	.endpoint_count = ARRAY_SIZE(endpoints),
};

static void bdb_event(struct zzb_node *node, enum zzb_bdb_event event, enum zzb_bdb_status status)
{
	sample_bdb_event(node, event, status);
	sample_led(sample_on_network());
}

static void zcl_changed(struct zzb_node *node, uint8_t ep, uint16_t cluster, uint16_t attr)
{
	if (cluster == ZZB_ZCL_IDENTIFY) {
		sample_identify(identify.identify_time > 0);
	}
}

/* Steering on a network opens it for new devices */
void sample_button(struct zzb_node *node)
{
	LOG_INF("steering %d", zzb_bdb_steering(node));
}

void sample_finding_binding(struct zzb_node *node)
{
	LOG_INF("finding & binding %d", zzb_bdb_finding_binding_target(node, RANGE_EXTENDER_EP));
}

int main(void)
{
	const struct zzb_node_config cfg = {
		.radio = DEVICE_DT_GET(DT_CHOSEN(zephyr_ieee802154)),
		.device = &device,
		.bdb_cb = bdb_event,
		.zcl_cb = zcl_changed,
		.router = true,
	};
	struct zzb_node *node;
	int err = sample_init(&cfg, &node);

	if (err) {
		return err;
	}

	return zzb_bdb_start(node);
}
