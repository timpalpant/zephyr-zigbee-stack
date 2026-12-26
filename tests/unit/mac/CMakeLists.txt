# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_unit_mac)

target_include_directories(app PRIVATE ${ZEPHYR_ZZB_MODULE_DIR}/subsys/zzb)
target_sources(app PRIVATE
  src/assoc.c
  src/fakes.c
  src/frame.c
  src/mac.c
  src/poll.c
  src/scan.c
  src/tx.c
)
target_sources_ifdef(CONFIG_ZZB_ROUTER_CAPABLE app PRIVATE src/coord.c)
target_sources_ifdef(CONFIG_PM app PRIVATE src/pm.c)
