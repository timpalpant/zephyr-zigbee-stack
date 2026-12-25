# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zzb_build_radio)

target_sources(app PRIVATE src/main.c)

if(CONFIG_ZZB_MAC)
  add_custom_target(check_ack ALL
    COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=${ZEPHYR_BINARY_DIR}/${KERNEL_ELF_NAME}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_ack.cmake
    DEPENDS ${logical_target_for_zephyr_elf}
  )
endif()
