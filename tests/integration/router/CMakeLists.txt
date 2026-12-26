# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_integration_router)

target_include_directories(app PRIVATE
  ${ZEPHYR_ZZB_MODULE_DIR}/subsys/zzb
  ${ZEPHYR_ZZB_MODULE_DIR}/tests/common
)
# Radio 0 is the trust center and the others belong to the nodes
math(EXPR radio_count "${CONFIG_ZZB_NODE_COUNT} + 1")
target_compile_definitions(app PRIVATE FAKE_RADIO_COUNT=${radio_count})
target_sources(app PRIVATE
  src/main.c
  ${ZEPHYR_ZZB_MODULE_DIR}/tests/common/fake_radio.c
  ${ZEPHYR_ZZB_MODULE_DIR}/tests/common/parent.c
)
