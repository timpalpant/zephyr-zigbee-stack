# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_fuzz)

# net_buf_add_mem() copies 0 bytes from NULL for an empty payload
zephyr_compile_options(-fno-sanitize=nonnull-attribute)

target_include_directories(app PRIVATE ${ZEPHYR_ZZB_MODULE_DIR}/subsys/zzb)
target_sources(app PRIVATE
  src/device.c
  src/main.c
  src/radio.c
  src/settings.c
  src/tail.c
)

# src/tail.c
foreach(function
    zzb_aps_cmd_parse
    zzb_aps_hdr_parse
    zzb_apsde_data_ind
    zzb_mac_beacon_parse
    zzb_mac_cmd_parse
    zzb_nwk_beacon_parse
    zzb_nwk_cmd_parse
    zzb_nwk_hdr_parse
    zzb_sec_aux_hdr_parse
)
  zephyr_ld_options(-Wl,--wrap=${function})
endforeach()
