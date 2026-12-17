#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dect_phy_mac_sample_security)

set(mac_dir ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/dect_phy_mac_sample/mac)
target_include_directories(app PRIVATE
  ${mac_dir}
  ${mac_dir}/../common
  ${mac_dir}/../phy
  ${ZEPHYR_NRF_MODULE_DIR}/drivers/dect/common
  ${ZEPHYR_NRFXLIB_MODULE_DIR}/nrf_modem/include
)
target_compile_definitions(app PRIVATE
  CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO=1
  CONFIG_DECT_PHY_MAC_SAMPLE_STATS=1
  CONFIG_DECT_PHY_MAC_SAMPLE_HARQ=1
  CONFIG_DECT_PHY_MAC_SAMPLE_HEAP_SIZE=32768
)
target_sources(app PRIVATE
  src/main.c
  src/protocol.c
  ${mac_dir}/dect_phy_mac_sec.c
  ${mac_dir}/dect_phy_mac_security.c
  ${mac_dir}/dect_phy_mac_pdu.c
  ${mac_dir}/../common/dect_common_utils.c
  ${mac_dir}/../common/dect_phy_mac_mem.c
  ${mac_dir}/../common/dect_phy_mac_stats.c
)
target_link_libraries(app PRIVATE nrfxlib_crypto)
