#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

zephyr_library()
zephyr_library_include_directories(common mac phy)
zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE
  dect_phy_mac_sample.c
  dect_phy_mac_sample_settings.c
)
zephyr_library_sources(
  common/dect_app_time.c
  common/dect_common_settings.c
  common/dect_common_utils.c
  common/dect_phy_api_scheduler.c
  common/dect_phy_common_rx.c
  common/dect_phy_mac_mem.c
  common/dect_phy_mac_sample_log.c
  phy/dect_phy_ctrl.c
  phy/dect_phy_ctrl_scheduler_integration.c
  phy/dect_phy_rx.c
  phy/dect_phy_scan.c
  mac/dect_phy_mac.c
  mac/dect_phy_mac_capability.c
  mac/dect_phy_mac_channel.c
  mac/dect_phy_mac_client.c
  mac/dect_phy_mac_cluster_beacon.c
  mac/dect_phy_mac_ctrl.c
  mac/dect_phy_mac_dlc.c
  mac/dect_phy_mac_dlc_rx.c
  mac/dect_phy_mac_ft_assoc.c
  mac/dect_phy_mac_liveness.c
  mac/dect_phy_mac_mesh.c
  mac/dect_phy_mac_nbr.c
  mac/dect_phy_mac_nbr_bg_scan.c
  mac/dect_phy_mac_nwb.c
  mac/dect_phy_mac_pdu.c
  mac/dect_phy_mac_radio.c
  mac/dect_phy_mac_rd_id.c
  mac/dect_phy_mac_route.c
)
if(CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE)
  if(CONFIG_NRF_MODEM_LIB_TRACE_BACKEND_UART)
    message(FATAL_ERROR
      "The DECT MAC capture (CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE) and the modem trace UART "
      "backend (CONFIG_NRF_MODEM_LIB_TRACE_BACKEND_UART) cannot be enabled together. "
      "Do not use the nrf91-dect-mac-capture-uart and nrf91-modem-trace-uart snippets "
      "in the same build.")
  endif()
  zephyr_library_sources(common/dect_phy_mac_capture.c)
endif()
zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_STATS
  common/dect_phy_mac_stats.c
)
zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ
  mac/dect_phy_mac_harq.c
)
zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL
  mac/dect_phy_mac_link.c
)
zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR
  mac/dect_phy_mac_ssr.c
)
zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
  mac/dect_phy_mac_sa.c
  mac/dect_phy_mac_slot_status.c
  mac/dect_phy_mac_slot_scan.c
)
if(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
  zephyr_library_sources(mac/dect_phy_mac_sec.c)
  zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ
    mac/dect_phy_mac_security.c
  )
  zephyr_library_link_libraries(nrfxlib_crypto)
endif()
zephyr_library_sources_ifdef(CONFIG_DECT_PHY_MAC_SAMPLE_SHELL
  shell/dect_phy_mac_sample_shell.c
)
