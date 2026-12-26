# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_unit_nwk)

target_include_directories(app PRIVATE ${ZEPHYR_ZZB_MODULE_DIR}/subsys/zzb)
target_sources(app PRIVATE
  src/addr_map.c
  src/data.c
  src/ed_timeout.c
  src/fakes.c
  src/fc.c
  src/frame.c
  src/join.c
  src/leave.c
  src/neighbor.c
  src/nib.c
  src/poll.c
  src/rejoin.c
  src/security.c
  src/status.c
)
target_sources_ifdef(CONFIG_ZZB_ROUTER_CAPABLE app PRIVATE
  src/addr_conflict.c
  src/bcast.c
  src/link_status.c
  src/mesh.c
  src/route.c
  src/router.c
  src/src_route.c
)
