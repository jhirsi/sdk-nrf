/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <modem/nrf_modem_lib.h>

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SHELL)
#include <zephyr/shell/shell.h>

SHELL_SUBCMD_SET_CREATE(runtime_commands, (dect));
SHELL_CMD_REGISTER(dect, &runtime_commands, "Runtime link-test commands", NULL);
#endif

int main(void)
{
	int ret = nrf_modem_lib_init();

	if (ret) {
		printk("Modem initialization failed: %d\n", ret);
		return ret;
	}
	printk("Modem library initialized; inspect PHY events for activation status\n");
	return 0;
}
