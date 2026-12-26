# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_unit_bdb)

target_include_directories(app PRIVATE ${ZEPHYR_ZZB_MODULE_DIR}/subsys/zzb)
target_sources(app PRIVATE
  src/fakes.c
  src/fb.c
  src/init.c
  src/reset.c
  src/steering.c
  src/tclk.c
)
target_sources_ifdef(CONFIG_ZZB_ROUTER_CAPABLE app PRIVATE src/router.c)
