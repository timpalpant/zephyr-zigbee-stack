# SPDX-License-Identifier: Apache-2.0

zephyr_library_named(zzb)
zephyr_library_include_directories(.)
zephyr_library_sources(
  common/buf.c
  common/eui64.c
  common/node.c
  common/queue.c
  common/timer.c
  mac/frame.c
  sec/aux_hdr.c
  sec/ccm.c
  sec/hmac.c
  sec/install_code.c
  sec/key_cache.c
  sec/mmo.c
)
zephyr_library_sources_ifdef(CONFIG_DT_HAS_ESPRESSIF_ESP32_IEEE802154_ENABLED common/eui64_esp32.c)
zephyr_library_sources_ifdef(CONFIG_ZZB_MAC mac/assoc.c mac/mac.c mac/poll.c mac/scan.c mac/tx.c)
if(CONFIG_ZZB_ROUTER_CAPABLE AND CONFIG_ZZB_MAC)
  zephyr_library_sources(
    mac/coord/assoc_resp.c
    mac/coord/beacon.c
    mac/coord/coord.c
    mac/coord/fpb.c
    mac/coord/indirect.c
  )
endif()
zephyr_library_sources_ifdef(CONFIG_ZZB_NWK
  nwk/addr_map.c
  nwk/ed_timeout.c
  nwk/frame.c
  nwk/join.c
  nwk/leave.c
  nwk/neighbor.c
  nwk/nib.c
  nwk/nwk.c
  nwk/poll.c
  nwk/rejoin.c
  nwk/security.c
  nwk/status.c
)
if(CONFIG_ZZB_ROUTER_CAPABLE AND CONFIG_ZZB_NWK)
  zephyr_library_sources(
    nwk/router/addr_alloc.c
    nwk/router/aging.c
    nwk/router/child.c
    nwk/router/child_rejoin.c
    nwk/router/start.c
    nwk/router/store.c
  )
endif()
if(CONFIG_ZZB_NWK OR CONFIG_ZZB_APS)
  zephyr_library_sources(common/fc.c)
endif()
if(CONFIG_ZZB_NWK OR CONFIG_ZZB_APS OR CONFIG_ZZB_ZCL)
  zephyr_library_sources(storage/settings.c)
endif()
zephyr_library_sources_ifdef(CONFIG_ZZB_APS
  aps/ack_dup.c
  aps/aps.c
  aps/apsde.c
  aps/binding.c
  aps/cmd.c
  aps/frame.c
  aps/group.c
  aps/keys.c
  aps/security.c
)
if(CONFIG_ZZB_ROUTER_CAPABLE AND CONFIG_ZZB_APS)
  zephyr_library_sources(aps/parent.c)
endif()
zephyr_library_sources_ifdef(CONFIG_ZZB_ZDO
  zdo/client.c
  zdo/desc.c
  zdo/mgmt.c
  zdo/server.c
  zdo/zdo.c
)
if(CONFIG_ZZB_ROUTER_CAPABLE AND CONFIG_ZZB_ZDO)
  zephyr_library_sources(zdo/parent.c)
endif()
zephyr_library_sources_ifdef(CONFIG_ZZB_BDB
  bdb/bdb.c
  bdb/fb.c
  bdb/init.c
  bdb/reset.c
  bdb/steering.c
  bdb/tclk.c
)
zephyr_library_sources_ifdef(CONFIG_ZZB_ZCL
  zcl/attr.c
  zcl/clusters/alarms.c
  zcl/clusters/appliance_control.c
  zcl/clusters/appliance_events.c
  zcl/clusters/appliance_id.c
  zcl/clusters/appliance_stats.c
  zcl/clusters/ballast.c
  zcl/clusters/basic.c
  zcl/clusters/binary_input.c
  zcl/clusters/color.c
  zcl/clusters/device_temp.c
  zcl/clusters/door_lock.c
  zcl/clusters/electrical_measurement.c
  zcl/clusters/fan.c
  zcl/clusters/groups.c
  zcl/clusters/ias_ace.c
  zcl/clusters/ias_wd.c
  zcl/clusters/ias_zone.c
  zcl/clusters/identify.c
  zcl/clusters/illuminance.c
  zcl/clusters/level.c
  zcl/clusters/measurement.c
  zcl/clusters/meter_id.c
  zcl/clusters/metering.c
  zcl/clusters/occupancy.c
  zcl/clusters/on_off.c
  zcl/clusters/on_off_switch_config.c
  zcl/clusters/poll_control.c
  zcl/clusters/power_config.c
  zcl/clusters/power_profile.c
  zcl/clusters/pump.c
  zcl/clusters/scenes.c
  zcl/clusters/schedule.c
  zcl/clusters/thermostat.c
  zcl/clusters/thermostat_ui.c
  zcl/clusters/time.c
  zcl/clusters/window_covering.c
  zcl/foundation.c
  zcl/frame.c
  zcl/report.c
  zcl/transition.c
  zcl/zcl.c
)
zephyr_library_sources_ifdef(CONFIG_ZZB_ZCL_OTA zcl/clusters/ota.c)
zephyr_library_sources_ifdef(CONFIG_IEEE802154_RAW_MODE radio/port.c radio/raw.c)
zephyr_library_sources_ifdef(CONFIG_NET_L2_CUSTOM_IEEE802154 radio/port.c radio/custom_l2.c)
