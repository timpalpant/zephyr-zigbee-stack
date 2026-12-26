# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_integration_mesh)

target_include_directories(app PRIVATE
  ${ZEPHYR_ZZB_MODULE_DIR}/subsys/zzb
  ${ZEPHYR_ZZB_MODULE_DIR}/tests/common
)
# One radio per node
target_compile_definitions(app PRIVATE FAKE_RADIO_COUNT=${CONFIG_ZZB_NODE_COUNT})
target_sources(app PRIVATE
  src/main.c
  ${ZEPHYR_ZZB_MODULE_DIR}/tests/common/fake_radio.c
)
