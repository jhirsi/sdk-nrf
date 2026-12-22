#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dect_mac_stats)

set(DECT_MAC_SOURCE_DIR ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/dect_phy_mac_sample)
target_include_directories(app PRIVATE
  ${DECT_MAC_SOURCE_DIR}/common
  ${DECT_MAC_SOURCE_DIR}/phy
  ${DECT_MAC_SOURCE_DIR}/mac
  ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/common
  ${ZEPHYR_NRFXLIB_MODULE_DIR}/nrf_modem/include
)
target_compile_definitions(app PRIVATE
  CONFIG_DECT_PHY_MAC_SAMPLE_STATS=1
)
target_sources(app PRIVATE
  src/main.c
  ${DECT_MAC_SOURCE_DIR}/common/dect_phy_mac_stats.c
)
