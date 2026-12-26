# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_unit_aps)

target_include_directories(app PRIVATE ${ZEPHYR_ZZB_MODULE_DIR}/subsys/zzb)
target_sources(app PRIVATE
  src/binding.c
  src/cmd.c
  src/data.c
  src/fakes.c
  src/frame.c
  src/group.c
  src/keys.c
  src/security.c
)
target_sources_ifdef(CONFIG_ZZB_ROUTER_CAPABLE app PRIVATE src/parent.c)
