# SPDX-License-Identifier: Apache-2.0

if(CONFIG_ZZB)
  zephyr_include_directories(include)
  add_subdirectory(subsys/zzb)
endif()

# Wi-Fi and IEEE 802.15.4 share the radio of the ESP32-C6, and a router has to receive at any time
if(CONFIG_ZZB_ROUTER_CAPABLE AND CONFIG_WIFI AND CONFIG_SOC_SERIES_ESP32C6)
  message(WARNING "A Zigbee router loses frames while Wi-Fi uses the radio of the ESP32-C6")
endif()
