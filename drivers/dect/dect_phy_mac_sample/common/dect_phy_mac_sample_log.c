/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/logging/log.h>

#include "dect_phy_mac_sample_log.h"

LOG_MODULE_REGISTER(dect_phy_mac_sample, CONFIG_DECT_PHY_MAC_SAMPLE_LOG_LEVEL);

void dect_phy_mac_sample_log_valist(enum dect_phy_mac_sample_log_level level, const char *fmt,
				    va_list args)
{
	uint8_t log_level;

	switch (level) {
	case DECT_MAC_LOG_PRINT:
		log_level = LOG_LEVEL_INF;
		break;
	case DECT_MAC_LOG_WARN:
		log_level = LOG_LEVEL_WRN;
		break;
	case DECT_MAC_LOG_ERROR:
		log_level = LOG_LEVEL_ERR;
		break;
	default:
		LOG_ERR("Invalid MAC log level: %d", level);
		return;
	}
	if (!Z_LOG_LEVEL_ALL_CHECK(log_level, 0, Z_LOG_CURRENT_DATA())) {
		return;
	}
#if defined(CONFIG_LOG_MODE_MINIMAL)
	printk("%c: ", z_log_minimal_level_to_char(log_level));
	z_log_minimal_vprintk(fmt, args);
	printk("\n");
#elif defined(CONFIG_LOG)
	z_log_msg_runtime_vcreate(Z_LOG_LOCAL_DOMAIN_ID, Z_LOG_CURRENT_DATA(), log_level,
				 NULL, 0, 0, fmt, args);
#endif
}

void dect_phy_mac_sample_log(enum dect_phy_mac_sample_log_level level, const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	dect_phy_mac_sample_log_valist(level, fmt, args);
	va_end(args);
}

void dect_phy_mac_sample_log_text(const char *text)
{
	dect_mac_print("%s", text);
}
