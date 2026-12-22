#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dect_mac_liveness)

set(DECT_MAC_SOURCE_DIR ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/dect_phy_mac_sample)
target_include_directories(app PRIVATE ${DECT_MAC_SOURCE_DIR}/mac)
target_sources(app PRIVATE
  src/main.c
  ${DECT_MAC_SOURCE_DIR}/mac/dect_phy_mac_liveness.c
)
