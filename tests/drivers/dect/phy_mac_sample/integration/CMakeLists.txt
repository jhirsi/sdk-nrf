#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dect_phy_mac_sample_integration)

zephyr_include_directories(${ZEPHYR_NRFXLIB_MODULE_DIR}/nrf_modem/include)
target_include_directories(app PRIVATE
  ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/dect_phy_mac_sample/common
  ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/dect_phy_mac_sample/mac
  ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/dect_phy_mac_sample/phy
)
target_sources(app PRIVATE src/main.c src/modem.c)
if(CONFIG_NET_L2_DECT_CVG)
  target_include_directories(app PRIVATE
    ${ZEPHYR_NRF_MODULE_DIR}/subsys/net/dect/l2
    ${ZEPHYR_BASE}/subsys/net/ip
  )
endif()
