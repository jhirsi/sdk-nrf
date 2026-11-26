#
# Copyright (c) 2025 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#
zephyr_include_directories(${CMAKE_CURRENT_LIST_DIR}/common)

add_subdirectory_ifdef(CONFIG_DECT_MDM_DRIVER_NRF dect_mdm)
add_subdirectory_ifdef(CONFIG_DECT_RADIO_RESOURCE_CTRL common)
add_subdirectory_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_RUNTIME dect_phy_mac_sample)
