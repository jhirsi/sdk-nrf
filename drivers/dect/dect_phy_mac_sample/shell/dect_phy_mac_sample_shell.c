/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include <zephyr/kernel.h>

#include <zephyr/shell/shell.h>
#include <zephyr/sys/sys_getopt.h>
#include <zephyr/sys/util.h>

#include "dect_phy_mac_sample_log.h"

#include "dect_common.h"
#include "dect_common_utils.h"
#include "dect_common_settings.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_stats.h"

#include "dect_phy_ctrl.h"

#include "dect_phy_mac_common.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_nwb.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_radio.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_route.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_ft_assoc.h"
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
#include "dect_phy_mac_sa.h"
#include "dect_phy_mac_slot_scan.h"
#endif
#include "dect_phy_mac_link.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_rd_id.h"
#include "dect_phy_mac_dlc_rx.h"
#include "../dect_phy_mac_l2_tx_stats.h"
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
#include "dect_phy_mac_sec.h"
#if defined(CONFIG_PSA_WANT_KEY_TYPE_AES) && defined(CONFIG_PSA_WANT_ALG_CTR) && \
	defined(CONFIG_PSA_WANT_ALG_CMAC)
#define SEC_BENCH_PSA 1
#include <psa/crypto.h>
#endif
#endif

/**************************************************************************************************/

static int dect_phy_mac_cmd_print_help(const struct shell *shell, size_t argc, char **argv)
{
	int ret = 1;

	if (argc > 1) {
		shell_error(shell, "%s: subcommand not found", argv[1]);
		ret = -1;
	}

	shell_help(shell);

	return ret;
}

static int dect_phy_mac_cmd(const struct shell *shell, size_t argc, char **argv)
{
	return dect_phy_mac_cmd_print_help(shell, argc, argv);
}

/**************************************************************************************************/

static const char dect_phy_mac_beacon_scan_usage_str[] =
	"Usage: dect mac beacon_scan stop | [-c <channel>] [<other_options>]\n"
	"Subcommands:\n"
	"  stop,                Stop an on-going beacon scan (RX).\n"
	"Options:\n"
	"  -c <integer>,                        Channel nbr to be scanned for a beacon.\n"
	"                                       Ranges: band #1: 1657-1677, band #2 1680-1700,\n"
	"                                       band #4 525-551, band #9 1703-1711,\n"
	"                                       band #22 1691-1711.\n"
	"                                       Zero value: all in a set band.\n"
	"                                       Default: 1665.\n"
	"  -t, --scan_time <integer>,           Scanning duration in seconds (default: 4 "
	"seconds).\n"
	"  -e, --rx_exp_rssi_level <integer>,   Set expected RSSI level on a scan RX (dBm).\n"
	"                                       Default: from common rx settings.\n"
	"  -D, --clear_nbr_cache,               Clear neighbor storage.\n"
	"  -f, --force,                         Use special force to override current items\n"
	"                                       in a scheduler so that beacon scans have priority.\n"
	"                                       Note: when used, other running items are\n"
	"                                       not scheduled to modem.\n"
	"Following options only impacts on RSSI measurements during RX:\n"
	"  -i <interval_secs>,        RSSI measurement reporting interval in seconds.\n"
	"                             Default: 1 seconds, use zero to disable.\n"
	"  --free_th <dbm_value>,     Channel access - considered as free:\n"
	"                             measured signal level <= <value>.\n"
	"                             Set a threshold for RSSI scan free threshold (dBm).\n"
	"                             Default from rssi_scan_busy_th\n"
	"                             Channel access - considered as possible:\n"
	"                             busy_th >= measured signal level > free_th\n"
	"  --busy_th <dbm_value>,     Channel access - considered as busy:\n"
	"                             measured signal level > <value>.\n"
	"                             Set a threshold for RSSI scan busy threshold (dBm).\n"
	"                             Default from rssi_scan_free_th\n";

/* The following do not have short options: */
enum {
	DECT_PHY_MAC_SHELL_BEACON_SCAN_RSSI_SCAN_FREE_TH = 1001,
	DECT_PHY_MAC_SHELL_BEACON_SCAN_RSSI_SCAN_BUSY_TH,
};

/* Specifying the expected options (both long and short): */
static struct sys_getopt_option long_options_beacon_scan[] = {
	{"scan_time", sys_getopt_required_argument, 0, 't'},
	{"rx_exp_rssi_level", sys_getopt_required_argument, 0, 'e'},
	{"clear_nbr_cache", sys_getopt_no_argument, 0, 'D'},
	{"force", sys_getopt_no_argument, 0, 'f'},
	{"free_th", sys_getopt_required_argument, 0,
	 DECT_PHY_MAC_SHELL_BEACON_SCAN_RSSI_SCAN_FREE_TH},
	{"busy_th", sys_getopt_required_argument, 0,
	 DECT_PHY_MAC_SHELL_BEACON_SCAN_RSSI_SCAN_BUSY_TH},
	{0, 0, 0, 0}
};

static void dect_phy_mac_beacon_scan_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_mac_beacon_scan_params params = {
		.clear_nbr_cache_before_scan = false,
		.duration_secs = 4,
		.channel = 1665,
		.suspend_scheduler = false,
	};
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	int ret;
	int long_index = 0;
	int opt;

	if (argc > 1 && !strcmp(argv[1], "stop")) {
		dect_phy_mac_ctrl_beacon_scan_stop();
		return;
	}

	sys_getopt_init();

	params.expected_rssi_level = current_settings->rx.expected_rssi_level;
	params.busy_rssi_limit = current_settings->rssi_scan.busy_threshold;
	params.free_rssi_limit = current_settings->rssi_scan.free_threshold;
	params.rssi_interval_secs = 1;

	while ((opt = sys_getopt_long(argc, argv, "c:t:e:i:Dfh", long_options_beacon_scan,
				  &long_index)) != -1) {
		switch (opt) {
		case 'c': {
			params.channel = atoi(sys_getopt_optarg);
			break;
		}
		case 't': {
			params.duration_secs = atoi(sys_getopt_optarg);
			break;
		}
		case 'e': {
			params.expected_rssi_level = atoi(sys_getopt_optarg);
			break;
		}
		case 'D': {
			params.clear_nbr_cache_before_scan = true;
			break;
		}
		case 'f': {
			params.suspend_scheduler = true;
			break;
		}
		case DECT_PHY_MAC_SHELL_BEACON_SCAN_RSSI_SCAN_FREE_TH: {
			params.free_rssi_limit = atoi(sys_getopt_optarg);
			break;
		}
		case DECT_PHY_MAC_SHELL_BEACON_SCAN_RSSI_SCAN_BUSY_TH: {
			params.busy_rssi_limit = atoi(sys_getopt_optarg);
			break;
		}
		case 'i': {
			params.rssi_interval_secs = atoi(sys_getopt_optarg);
			break;
		}
		case 'h':
			goto show_usage;
		case '?':
		default:
			shell_error(shell, "Unknown option (%s). See usage:",
				       argv[sys_getopt_optind - 1]);
			goto show_usage;
		}
	}
	if (sys_getopt_optind < argc) {
		shell_error(shell, "Arguments without '-' not supported: %s", argv[argc - 1]);
		goto show_usage;
	}

	ret = dect_phy_mac_ctrl_beacon_scan_start(&params);
	if (ret) {
		shell_error(shell, "Cannot start beacon scan, err %d", ret);
	} else {
		shell_print(shell, "Beacon scan started.");
	}
	return;

show_usage:
	shell_print(shell, "%s", dect_phy_mac_beacon_scan_usage_str);
}

/**************************************************************************************************/

static const char dect_phy_mac_beacon_start_cmd_usage_str[] =
	"Starts a cluster beacon with the configured settings and given parameters.\n"
	"\n"
	"Usage: dect mac beacon_start [<options>]\n"
	"Options:\n"
	"  -c <integer>,               Used channel for a beacon.\n"
	"                              Ranges: band #1: 1657-1677 (only odd numbers),\n"
	"                              band #2 1680-1700, band #4 525-551, band #9 1703-1711,\n"
	"                              band #22 1691-1711.\n"
	"                              Default: 0, i.e. automatic selection of\n"
	"                              free/possible channel on a set band.\n"
	"  --cluster_beacon_period <ms>, Beacon period: 500,1000,1500,2000,4000 ms.\n"
	"                              Default: persistent sett value; minimum: 500 ms.\n"
	"  -p, --tx_pwr <dbm>,         Set beacon broadcast power (dBm). It also limits the\n"
	"                              unicast TX power in the cluster.\n"
	"                              Default: the cluster beacon TX power and the cluster\n"
	"                              maximum power of the settings.\n"
	"                              [-40,-30,-20,-16,-12,-8,-4,0,4,7,10,13,16,19,21,23]\n";

/* Specifying the expected options (both long and short): */
static struct sys_getopt_option long_options_beacon_start[] = {
	{"tx_pwr", sys_getopt_required_argument, 0, 'p'},
	{"cluster_beacon_period", sys_getopt_required_argument, 0, 'i'},
	{0, 0, 0, 0}
};

static int beacon_period_parse(const char *text, uint32_t *interval_ms)
{
	if (!text || !*text) {
		return -EINVAL;
	}
	for (const char *p = text; *p; p++) {
		if (*p < '0' || *p > '9') {
			return -EINVAL;
		}
	}
	errno = 0;
	unsigned long value = strtoul(text, NULL, 10);

	if (errno == ERANGE || value > UINT32_MAX || value == 0 ||
	    !dect_phy_mac_cluster_beacon_interval_valid(value)) {
		return -EINVAL;
	}
	*interval_ms = value;
	return 0;
}

static void dect_phy_mac_beacon_start_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_beacon_start_params params = {
		.tx_power_dbm = dect_common_settings_mac_cluster_beacon_tx_power_get(),
		.cluster_max_tx_power_dbm = dect_common_settings_mac_cluster_max_tx_power_get(),
		.beacon_channel = 0,
	};
	int ret;
	int long_index = 0;
	int opt;

	sys_getopt_init();

	while ((opt = sys_getopt_long(argc, argv, "p:c:h", long_options_beacon_start,
				  &long_index)) != -1) {
		switch (opt) {
		case 'i':
			if (beacon_period_parse(sys_getopt_optarg, &params.beacon_interval_ms)) {
				shell_error(shell, "Invalid beacon period: %s", sys_getopt_optarg);
				goto show_usage;
			}
			break;
		case 'c': {
			params.beacon_channel = atoi(sys_getopt_optarg);
			break;
		}
		case 'p': {
			params.tx_power_dbm = atoi(sys_getopt_optarg);
			/* An explicit beacon power also limits the unicast TX in the cluster */
			params.cluster_max_tx_power_dbm = params.tx_power_dbm;
			break;
		}
		case 'h':
			goto show_usage;
		case '?':
		default:
			shell_error(shell, "Unknown option (%s). See usage:",
				       argv[sys_getopt_optind - 1]);
			goto show_usage;
		}
	}
	if (sys_getopt_optind < argc) {
		shell_error(shell, "Arguments without '-' not supported: %s", argv[argc - 1]);
		goto show_usage;
	}

	if (params.beacon_channel != 0 &&
	    !dect_common_utils_channel_is_supported(current_settings->common.band_nbr,
						    params.beacon_channel, true)) {
		shell_error(shell, "Channel %d is not supported at band #%d", params.beacon_channel,
			   current_settings->common.band_nbr);
		goto show_usage;
	}

	ret = dect_phy_mac_ctrl_cluster_beacon_start(&params);
	if (ret) {
		shell_error(shell, "Cannot start beacon, err %d", ret);
	} else {
		shell_print(shell, "Beacon starting");
	}

	return;

show_usage:
	shell_print(shell, "%s", dect_phy_mac_beacon_start_cmd_usage_str);
}

static void dect_phy_mac_beacon_stop_cmd(const struct shell *shell, size_t argc, char **argv)
{
	shell_print(shell, "Stopping beacon.");
	dect_phy_mac_ctrl_cluster_beacon_stop(DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
}

/**************************************************************************************************/

static const char dect_phy_mac_associate_cmd_usage_str[] =
	"Usage: dect mac associate [<options>]\n"
	"Sends Association Request.\n"
	"Options:\n"
	"  -t, --long_rd_id <id>,  Target long rd id. Default: 38.\n"
	"  -p, --tx_pwr <integer>, TX power (dBm). Default: from common tx settings.\n"
	"  -m, --tx_mcs <integer>, TX MCS (integer). Default: from common tx settings.\n"
	"Note: LBT (Listen Before Talk) is enabled as a default for a min period,\n"
	"      but the LBT max RSSI threshold can be configured in settings\n"
	"      (dect sett --rssi_scan_busy_th <dbm>).\n";

/* Specifying the expected options (both long and short): */
static struct sys_getopt_option long_options_associate[] = {
	{"tx_pwr", sys_getopt_required_argument, 0, 'p'},
	{"tx_mcs", sys_getopt_required_argument, 0, 'm'},
	{"long_rd_id", sys_getopt_required_argument, 0, 't'},
	{0, 0, 0, 0}
};

static int dect_phy_mac_associate_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_associate_params params;
	int ret = 0;
	int long_index = 0;
	int opt;

	sys_getopt_init();

	params.tx_power_dbm = current_settings->tx.power_dbm;
	params.mcs = current_settings->tx.mcs;
	params.target_long_rd_id = 38;

	while ((opt = sys_getopt_long(argc, argv, "p:m:t:h", long_options_associate,
				  &long_index)) != -1) {
		switch (opt) {
		case 't': {
			params.target_long_rd_id = shell_strtoul(sys_getopt_optarg, 10, &ret);
			if (ret) {
				shell_error(shell, "Give decent tx id (> 0)");
				return -EINVAL;
			}
			break;
		}
		case 'p': {
			params.tx_power_dbm = atoi(sys_getopt_optarg);
			break;
		}
		case 'm': {
			params.mcs = atoi(sys_getopt_optarg);
			break;
		}
		case 'h':
			goto show_usage;
		case '?':
		default:
			shell_error(shell, "Unknown option (%s). See usage:",
				       argv[sys_getopt_optind - 1]);
			goto show_usage;
		}
	}
	if (sys_getopt_optind < argc) {
		shell_error(shell, "Arguments without '-' not supported: %s", argv[argc - 1]);
		goto show_usage;
	}

	shell_print(shell, "Sending association_req to FT %u's random access resource",
		params.target_long_rd_id);

	ret = dect_phy_mac_ctrl_associate(&params);
	if (ret) {
		shell_error(shell, "Cannot send association request to PT %u "
			   "a random access resource, err %d",
				params.target_long_rd_id, ret);
	} else {
		shell_print(shell, "Association attempt started.");
	}
	return 0;

show_usage:
	shell_print(shell, "%s", dect_phy_mac_associate_cmd_usage_str);
	return 0;
}

/**************************************************************************************************/

static const char dect_phy_mac_dissociate_cmd_usage_str[] =
	"Usage: dect mac dissociate [<options>]\n"
	"Releases the parent or child association matching the target ID.\n"
	"Unknown or ambiguous IDs are rejected. Child release pages for a TX opportunity.\n"
	"Options:\n"
	"  -t, --long_rd_id <id>,  Target long rd id. Default: 38.\n"
	"  -p, --tx_pwr <integer>, TX power (dBm). Default: from common tx settings.\n"
	"  -m, --tx_mcs <integer>, TX MCS (integer). Default: from common tx settings.\n"
	"Note: LBT (Listen Before Talk) is enabled as a default for a min period,\n"
	"      but the LBT max RSSI threshold can be configured in settings\n"
	"      (dect sett --rssi_scan_busy_th <dbm>).\n";

/* Specifying the expected options (both long and short): */
static struct sys_getopt_option long_options_dissociate[] = {
	{"tx_pwr", sys_getopt_required_argument, 0, 'p'},
	{"tx_mcs", sys_getopt_required_argument, 0, 'm'},
	{"long_rd_id", sys_getopt_required_argument, 0, 't'},
	{0, 0, 0, 0}
};

static int dect_phy_mac_dissociate_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_associate_params params;
	int ret = 0;
	int long_index = 0;
	int opt;

	sys_getopt_init();

	params.tx_power_dbm = current_settings->tx.power_dbm;
	params.mcs = current_settings->tx.mcs;
	params.target_long_rd_id = 38;

	while ((opt = sys_getopt_long(argc, argv, "p:m:t:h", long_options_dissociate,
				  &long_index)) != -1) {
		switch (opt) {
		case 't': {
			params.target_long_rd_id = shell_strtoul(sys_getopt_optarg, 10, &ret);
			if (ret) {
				shell_error(shell, "Give decent tx id (> 0)");
				return -EINVAL;
			}
			break;
		}
		case 'p': {
			params.tx_power_dbm = atoi(sys_getopt_optarg);
			break;
		}
		case 'm': {
			params.mcs = atoi(sys_getopt_optarg);
			break;
		}
		case 'h':
			goto show_usage;
		case '?':
		default:
			shell_error(shell, "Unknown option (%s). See usage:",
				       argv[sys_getopt_optind - 1]);
			goto show_usage;
		}
	}
	if (sys_getopt_optind < argc) {
		shell_error(shell, "Arguments without '-' not supported: %s", argv[argc - 1]);
		goto show_usage;
	}

	ret = dect_phy_mac_ctrl_dissociate(&params);
	if (ret) {
		shell_error(shell, "Cannot release association with RD ID %u, err %d",
				params.target_long_rd_id, ret);
	} else {
		shell_print(shell, "Association release requested.");
	}
	return 0;

show_usage:
	shell_print(shell, "%s", dect_phy_mac_dissociate_cmd_usage_str);
	return 0;
}

/**************************************************************************************************/

static const char dect_phy_mac_rach_tx_cmd_usage_str[] =
	"Usage: dect mac rach_tx [stop] | -d <data> [<options>]\n"
	"Options:\n"
	"  -d, --data <data_str>,  Data to be sent.\n"
	"  -p, --tx_pwr <integer>, TX power (dBm). Default: from common tx settings.\n"
	"  -m, --tx_mcs <integer>, TX MCS (integer). Default: from common tx settings.\n"
	"  -t, --long_rd_id <id>,  Target long rd id. Default: 38.\n"
	"  -i, --interval <interval_secs>, Data sending interval in seconds.\n"
	"                                  Default: 0, data sent only once.\n"
	"  -j, --get_mdm_temp,             Include modem temperature in the payload. The payload\n"
	"                                  is encoded in JSON.\n"
	"Note: LBT (Listen Before Talk) is enabled as a default for a min period,\n"
	"      but the LBT max RSSI threshold can be configured in settings\n"
	"      (dect sett --rssi_scan_busy_th <dbm>).\n";

#define DECT_PHY_MAC_RACH_TX_DATA_JSON_OVERHEAD 30

/* Specifying the expected options (both long and short): */
static struct sys_getopt_option long_options_rach_tx[] = {
	{"data", sys_getopt_required_argument, 0, 'd'},
	{"tx_pwr", sys_getopt_required_argument, 0, 'p'},
	{"tx_mcs", sys_getopt_required_argument, 0, 'm'},
	{"long_rd_id", sys_getopt_required_argument, 0, 't'},
	{"interval", sys_getopt_required_argument, 0, 'i'},
	{"get_mdm_temp", sys_getopt_no_argument, 0, 'j'},
	{0, 0, 0, 0}
};

static int dect_phy_mac_rach_tx_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_rach_tx_params params = {0};
	int ret = 0;
	int long_index = 0;
	int opt;

	if (argc < 2) {
		goto show_usage;
	}
	if (argv[1] != NULL && !strcmp(argv[1], "stop")) {
		dect_phy_mac_ctrl_rach_tx_stop();
		shell_print(shell, "rach_tx stopped.");
		return 0;
	}

	sys_getopt_init();

	params.tx_power_dbm = current_settings->tx.power_dbm;
	params.mcs = current_settings->tx.mcs;
	params.target_long_rd_id = 38;
	params.interval_secs = 0;
	params.get_mdm_temp = false;

	while ((opt = sys_getopt_long(argc, argv, "d:p:m:t:i:jh", long_options_rach_tx,
				  &long_index)) != -1) {
		switch (opt) {
		case 't': {
			params.target_long_rd_id = shell_strtoul(sys_getopt_optarg, 10, &ret);
			if (ret) {
				shell_error(shell, "Give decent tx id (> 0)");
				return -EINVAL;
			}
			break;
		}
		case 'd': {
			if (strlen(sys_getopt_optarg) >= (DECT_DATA_MAX_LEN - 1)) {
				shell_error(shell, "RACH TX data (%s) too long.",
					    sys_getopt_optarg);
				return -EINVAL;
			}
			strcpy(params.tx_data_str, sys_getopt_optarg);
			break;
		}
		case 'p': {
			params.tx_power_dbm = atoi(sys_getopt_optarg);
			break;
		}
		case 'm': {
			params.mcs = atoi(sys_getopt_optarg);
			break;
		}
		case 'i': {
			params.interval_secs = atoi(sys_getopt_optarg);
			if (params.interval_secs < 0) {
				shell_error(shell, "The interval must be positive.");
				return -EINVAL;
			}
			break;
		}
		case 'j': {
			params.get_mdm_temp = true;
			break;
		}

		case 'h':
			goto show_usage;
		case '?':
		default:
			shell_error(shell, "Unknown option (%s). See usage:",
				       argv[sys_getopt_optind - 1]);
			goto show_usage;
		}
	}
	if (sys_getopt_optind < argc) {
		shell_error(shell, "Arguments without '-' not supported: %s", argv[argc - 1]);
		goto show_usage;
	}
	if (params.get_mdm_temp &&
	    ((strlen(params.tx_data_str) + DECT_PHY_MAC_RACH_TX_DATA_JSON_OVERHEAD) >=
	     (DECT_DATA_MAX_LEN - 1))) {
		shell_error(shell,
			"The given data is too long to be encoded into JSON with modem temperature.");
		goto show_usage;
	}

	shell_print(shell, "Sending data %s to FT %u's random access resource", params.tx_data_str,
		   params.target_long_rd_id);

	ret = dect_phy_mac_ctrl_rach_tx_start(&params);
	if (ret) {
		shell_error(shell, "Cannot send data %s to FT %u's random access resource, err %d",
			   params.tx_data_str, params.target_long_rd_id, ret);
	} else {
		shell_print(shell, "Client TX to RACH started.");
	}
	return 0;

show_usage:
	shell_print(shell, "%s", dect_phy_mac_rach_tx_cmd_usage_str);
	return 0;
}

/**************************************************************************************************/

static const char dect_phy_mac_ul_tx_cmd_usage_str[] =
	"Usage: dect mac ul_tx [stop] | -t <long_rd_id> -d <data> [<options>]\n"
	"Queues data to be sent from the FT to an associated PT. The FT pages the PT\n"
	"in its cluster beacons, the PT responds with a Keep Alive to the FT's random\n"
	"access resource and the FT sends the queued data in the response window.\n"
	"Requires a running cluster beacon (dect mac beacon_start).\n"
	"Subcommands:\n"
	"  stop,                   Stop periodic data sending.\n"
	"Options:\n"
	"  -t, --long_rd_id <id>,  Target PT long rd id. Mandatory.\n"
	"  -d, --data <data_str>,  Data to be sent. Mandatory.\n"
	"  -p, --tx_pwr <integer>, TX power (dBm). Default: from common tx settings.\n"
	"  -m, --tx_mcs <integer>, TX MCS (integer). Default: from common tx settings.\n"
	"  -i, --interval <interval_secs>, Data sending interval in seconds.\n"
	"                                  Default: 0, data sent only once.\n"
	"  -j, --get_mdm_temp,             Include modem temperature in the payload. The payload\n"
	"                                  is encoded in JSON.\n"
	"Note: data that does not fit into a single PDU is rejected (no segmentation).\n";

static struct sys_getopt_option long_options_ul_tx[] = {
	{"long_rd_id", sys_getopt_required_argument, 0, 't'},
	{"data", sys_getopt_required_argument, 0, 'd'},
	{"tx_pwr", sys_getopt_required_argument, 0, 'p'},
	{"tx_mcs", sys_getopt_required_argument, 0, 'm'},
	{"interval", sys_getopt_required_argument, 0, 'i'},
	{"get_mdm_temp", sys_getopt_no_argument, 0, 'j'},
	{0, 0, 0, 0}
};

static int dect_phy_mac_ul_tx_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_ul_tx_params params = {0};
	bool target_given = false;
	bool data_given = false;
	int ret = 0;
	int long_index = 0;
	int opt;

	if (argc < 2) {
		goto show_usage;
	}
	if (argv[1] != NULL && !strcmp(argv[1], "stop")) {
		dect_phy_mac_ctrl_ul_tx_stop();
		shell_print(shell, "ul_tx stopped.");
		return 0;
	}

	sys_getopt_init();

	params.tx_power_dbm = current_settings->tx.power_dbm;
	params.mcs = current_settings->tx.mcs;

	while ((opt = sys_getopt_long(argc, argv, "t:d:p:m:i:jh", long_options_ul_tx,
				      &long_index)) != -1) {
		switch (opt) {
		case 't': {
			params.target_long_rd_id = shell_strtoul(sys_getopt_optarg, 10, &ret);
			if (ret || params.target_long_rd_id == 0) {
				shell_error(shell, "Give decent target long rd id (> 0)");
				return -EINVAL;
			}
			target_given = true;
			break;
		}
		case 'd': {
			if (strlen(sys_getopt_optarg) >= (DECT_DATA_MAX_LEN - 1)) {
				shell_error(shell, "UL TX data (%s) too long.", sys_getopt_optarg);
				return -EINVAL;
			}
			strcpy(params.tx_data_str, sys_getopt_optarg);
			data_given = true;
			break;
		}
		case 'p': {
			params.tx_power_dbm = atoi(sys_getopt_optarg);
			break;
		}
		case 'm': {
			params.mcs = atoi(sys_getopt_optarg);
			break;
		}
		case 'i': {
			ret = atoi(sys_getopt_optarg);
			if (ret < 0 || ret > UINT16_MAX) {
				shell_error(shell, "The interval must be 0-%d seconds.",
					    UINT16_MAX);
				return -EINVAL;
			}
			params.interval_secs = ret;
			ret = 0;
			break;
		}
		case 'j': {
			params.get_mdm_temp = true;
			break;
		}
		case 'h':
			goto show_usage;
		case '?':
		default:
			shell_error(shell, "Unknown option (%s). See usage:",
				       argv[sys_getopt_optind - 1]);
			goto show_usage;
		}
	}
	if (sys_getopt_optind < argc) {
		shell_error(shell, "Arguments without '-' not supported: %s", argv[argc - 1]);
		goto show_usage;
	}
	if (!target_given || !data_given) {
		shell_error(shell, "Both target long rd id and data are mandatory.");
		goto show_usage;
	}
	if (params.get_mdm_temp &&
	    ((strlen(params.tx_data_str) + DECT_PHY_MAC_RACH_TX_DATA_JSON_OVERHEAD) >=
	     (DECT_DATA_MAX_LEN - 1))) {
		shell_error(shell,
			"The given data is too long to be encoded into JSON with modem temperature.");
		goto show_usage;
	}

	ret = dect_phy_mac_ctrl_ul_tx(&params);
	if (ret) {
		shell_error(shell, "Cannot queue data %s to PT %u, err %d", params.tx_data_str,
			   params.target_long_rd_id, ret);
	} else if (params.interval_secs) {
		shell_print(shell, "Data %s queued to PT %u every %d seconds, paging started.",
			   params.tx_data_str, params.target_long_rd_id, params.interval_secs);
	} else {
		shell_print(shell, "Data %s queued to PT %u, paging started.", params.tx_data_str,
			   params.target_long_rd_id);
	}
	return 0;

show_usage:
	shell_print(shell, "%s", dect_phy_mac_ul_tx_cmd_usage_str);
	return 0;
}

/**************************************************************************************************/

static int dect_phy_mac_shell_hex_to_bytes(const char *hex_in, uint8_t *out, uint16_t *out_len)
{
	char compact[(DECT_DATA_MAX_LEN * 2) + 1];
	size_t compact_len = 0;
	size_t bin_len;

	for (size_t i = 0; hex_in[i] != '\0'; i++) {
		if (isspace((unsigned char)hex_in[i])) {
			continue;
		}
		if (!isxdigit((unsigned char)hex_in[i])) {
			return -EINVAL;
		}
		if (compact_len >= sizeof(compact) - 1) {
			return -EINVAL;
		}
		compact[compact_len++] = hex_in[i];
	}

	if (compact_len == 0 || (compact_len % 2) != 0) {
		return -EINVAL;
	}

	bin_len = compact_len / 2;
	if (bin_len > DECT_DATA_MAX_LEN) {
		return -EINVAL;
	}

	if (hex2bin(compact, compact_len, out, bin_len) != bin_len) {
		return -EINVAL;
	}

	*out_len = bin_len;
	return 0;
}

static const char dect_phy_mac_tx_raw_cmd_usage_str[] =
	"Usage: dect mac tx_raw -d <hex_bytes> [<options>]\n"
	"Transmits a raw MAC-layer PDU (PDC payload) once on the target FT RACH.\n"
	"For lab use only. Hex digits may be separated by spaces.\n"
	"Options:\n"
	"  -d, --data <hex>,        MAC PDU as hex (e.g. \"00 00 00 41 00 10\").\n"
	"  -p, --tx_pwr <integer>,  TX power (dBm). Default: from common tx settings.\n"
	"  -m, --tx_mcs <integer>,  TX MCS. Default: from common tx settings.\n"
	"  -t, --long_rd_id <id>,   Target long RD id. Default: 38.\n"
	"Requires a prior beacon scan that saw the target FT (same as rach_tx).\n";

static struct sys_getopt_option long_options_tx_raw[] = {
	{"data", sys_getopt_required_argument, 0, 'd'},
	{"tx_pwr", sys_getopt_required_argument, 0, 'p'},
	{"tx_mcs", sys_getopt_required_argument, 0, 'm'},
	{"long_rd_id", sys_getopt_required_argument, 0, 't'},
	{0, 0, 0, 0}
};

static int dect_phy_mac_tx_raw_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_tx_raw_params params = {0};
	int ret = 0;
	int long_index = 0;
	int opt;
	bool data_given = false;

	if (argc < 2) {
		goto show_usage;
	}

	sys_getopt_init();

	params.tx_power_dbm = current_settings->tx.power_dbm;
	params.mcs = current_settings->tx.mcs;
	params.target_long_rd_id = 38;

	while ((opt = sys_getopt_long(argc, argv, "d:p:m:t:h", long_options_tx_raw,
				      &long_index)) != -1) {
		switch (opt) {
		case 't':
			params.target_long_rd_id = shell_strtoul(sys_getopt_optarg, 10, &ret);
			if (ret) {
				shell_error(shell, "Invalid target long RD id");
				return -EINVAL;
			}
			break;
		case 'd':
			ret = dect_phy_mac_shell_hex_to_bytes(sys_getopt_optarg, params.pdu_data,
							      &params.pdu_len);
			if (ret) {
				shell_error(shell, "Invalid hex data for -d");
				return -EINVAL;
			}
			data_given = true;
			break;
		case 'p':
			params.tx_power_dbm = atoi(sys_getopt_optarg);
			break;
		case 'm':
			params.mcs = atoi(sys_getopt_optarg);
			break;
		case 'h':
			goto show_usage;
		case '?':
		default:
			shell_error(shell, "Unknown option (%s). See usage:",
				       argv[sys_getopt_optind - 1]);
			goto show_usage;
		}
	}

	if (sys_getopt_optind < argc) {
		shell_error(shell, "Arguments without '-' not supported: %s", argv[argc - 1]);
		goto show_usage;
	}

	if (!data_given) {
		shell_error(shell, "Option -d <hex> is required");
		goto show_usage;
	}

	shell_print(shell, "Sending raw MAC PDU (%u bytes) to FT %u RACH", params.pdu_len,
		   params.target_long_rd_id);

	ret = dect_phy_mac_ctrl_tx_raw(&params);
	if (ret) {
		shell_error(shell, "tx_raw failed, err %d", ret);
	} else {
		shell_print(shell, "Raw MAC PDU TX scheduled.");
	}

	return ret;

show_usage:
	shell_print(shell, "%s", dect_phy_mac_tx_raw_cmd_usage_str);
	return 0;
}

/**************************************************************************************************/

static int dect_phy_mac_route_tx_cmd(const struct shell *shell, size_t argc, char **argv)
{
	uint32_t destination = 0;
	uint32_t hop_limit = 8;
	const char *data = NULL;
	uint8_t sdu[DECT_PHY_MAC_ROUTE_MAX_DATA_LEN - DECT_PHY_MAC_ROUTE_HEADER_LEN];
	int error = 0;
	int opt;

	sys_getopt_init();
	while ((opt = sys_getopt(argc, argv, "t:d:l:h")) != -1) {
		switch (opt) {
		case 't':
			if (!strcmp(sys_getopt_optarg, "backend")) {
				destination = DECT_PHY_MAC_ROUTE_BACKEND_ID;
			} else if (!strcmp(sys_getopt_optarg, "broadcast")) {
				destination = DECT_PHY_MAC_ROUTE_BROADCAST_ID;
			} else {
				destination = shell_strtoul(sys_getopt_optarg, 10, &error);
			}
			break;
		case 'd':
			data = sys_getopt_optarg;
			break;
		case 'l':
			hop_limit = shell_strtoul(sys_getopt_optarg, 10, &error);
			break;
		case 'h':
			shell_print(shell,
				    "Usage: dect mac route_tx -t <Long RD ID|backend|broadcast> "
				    "-d <text> [-l <hop limit 1..255, default 8>]");
			return 0;
		default:
			error = -EINVAL;
			break;
		}
		if (error) {
			shell_error(shell, "Invalid route_tx option");
			return -EINVAL;
		}
	}
	if (!destination || !data || !data[0] || !hop_limit || hop_limit > UINT8_MAX ||
	    sys_getopt_optind != argc || strlen(data) > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN -
						      DECT_PHY_MAC_ROUTE_HEADER_LEN - 1) {
		shell_error(shell, "Invalid route_tx arguments; see dect mac route_tx -h");
		return -EINVAL;
	}
	/* Lab upper-layer fixture: CVG Data Transparent IE, not a CVG entity. */
	sdu[0] = 0x03;
	memcpy(sdu + 1, data, strlen(data));
	int ret = dect_phy_mac_route_tx(destination, sdu, strlen(data) + 1,
				       hop_limit);

	if (ret) {
		shell_error(shell, "route_tx failed: %d", ret);
	} else {
		shell_print(shell,
			"Routed data accepted locally; end-to-end delivery is not confirmed");
	}
	return ret;
}

static int dect_phy_mac_route_mcast_cmd(const struct shell *shell, size_t argc, char **argv)
{
	uint32_t groups[CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_MEMBERSHIPS];
	uint32_t group;
	int error = 0;
	int ret;

	if (argc == 2 && !strcmp(argv[1], "list")) {
		int count = dect_phy_mac_route_mcast_groups_get(groups, ARRAY_SIZE(groups));

		if (!CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_COUNT) {
			shell_print(shell, "Multicast range not configured");
			return 0;
		}
		shell_print(shell, "Multicast range: %u..%u, joined %d",
			    CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_FIRST,
			    CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_FIRST +
				    CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_COUNT - 1,
			    count);
		for (int i = 0; i < count; i++) {
			shell_print(shell, "  %u (0x%08x)", groups[i], groups[i]);
		}
		return 0;
	}
	if (argc != 3 || (strcmp(argv[1], "join") && strcmp(argv[1], "leave"))) {
		shell_error(shell, "Usage: dect mac route_mcast join|leave <Long RD ID> | list");
		return -EINVAL;
	}
	group = shell_strtoul(argv[2], 10, &error);
	if (error) {
		shell_error(shell, "Invalid multicast Long RD ID");
		return -EINVAL;
	}
	ret = !strcmp(argv[1], "join") ? dect_phy_mac_route_mcast_join(group) :
		dect_phy_mac_route_mcast_leave(group);
	if (ret) {
		shell_error(shell, "route_mcast %s %u failed: %d", argv[1], group, ret);
	}
	return ret;
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
static int dect_phy_mac_sa_cmd(const struct shell *shell, size_t argc, char **argv)
{
	struct dect_phy_mac_sa_service service;
	uint32_t long_rd_id;
	uint32_t value;
	int error = 0;
	int ret;

	if (argc == 2 && !strcmp(argv[1], "list")) {
		shell_print(shell, "Scheduled access PTs: %u of %u",
			    dect_phy_mac_sa_table_count(), DECT_PHY_MAC_SA_MAX_DEVICES);
		for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
			const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_at(i);

			if (!entry) {
				break;
			}
			shell_print(shell, "  Long RD ID %u (0x%08x): %s, %s",
				    entry->long_rd_id, entry->long_rd_id,
				    entry->automatic ? "share" : "set",
				    entry->allocated ? "places:" : "not allocated");
			for (uint8_t p = 0; p < entry->place_count; p++) {
				const struct dect_phy_mac_sa_place *place = &entry->places[p];

				shell_print(shell, "    DL %u slots from slot %u, UL %u slots from "
					    "slot %u, every %u frames from the frame %u",
					    place->service.dl_slots, place->alloc.dl_start_slot,
					    place->service.ul_slots, place->alloc.ul_start_slot,
					    place->service.period_frames, place->alloc.first_frame);
			}
		}
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "clear")) {
		dect_phy_mac_sa_table_clear();
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "scan") && !strcmp(argv[2], "start")) {
		ret = dect_phy_mac_slot_scan_start();
		if (ret == -EPERM) {
			shell_error(shell, "Scheduled access needs the throughput profile");
		} else if (ret == -EALREADY) {
			shell_print(shell, "Slot scan is already running");
			ret = 0;
		} else if (ret == -EINVAL) {
			shell_error(shell, "Slot scan needs a running cluster");
		} else if (ret) {
			shell_error(shell, "sa scan start failed: %d", ret);
		} else {
			shell_print(shell, "Slot scan started");
		}
		return ret;
	}
	if (argc == 3 && !strcmp(argv[1], "scan") && !strcmp(argv[2], "stop")) {
		dect_phy_mac_slot_scan_stop();
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "status")) {
		struct dect_phy_mac_slot_scan_info info;

		dect_phy_mac_slot_scan_info_get(&info);
		shell_print(shell, "Slot scan %s, channel %u, scan status %s, %u measurements, "
			    "%u failed", info.active ? "running" : "stopped", info.channel,
			    info.scan_valid ? "valid" : "not valid", info.measurements,
			    info.failures);
		if (info.refresh_in_ms != UINT32_MAX) {
			shell_print(shell, "  Refresh of the scan status in %u ms",
				    info.refresh_in_ms);
		}
		shell_print(shell, "  Slots 0 to 23 (F free, P possible, B busy, U not measured, "
			    "lower case: used by the FT): %s", info.classes);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "del")) {
		long_rd_id = shell_strtoul(argv[2], 10, &error);
		if (error) {
			shell_error(shell, "Invalid Long RD ID");
			return -EINVAL;
		}
		ret = dect_phy_mac_sa_table_del(long_rd_id);
		if (ret) {
			shell_error(shell, "sa del %u failed: %d", long_rd_id, ret);
		}
		return ret;
	}
	if (argc != 6 || strcmp(argv[1], "set")) {
		shell_error(shell, "Usage: dect mac sa set <Long RD ID> <DL slots> <UL slots> "
			    "<period frames> | del <Long RD ID> | list | clear | "
			    "scan start|stop | status");
		return -EINVAL;
	}
	long_rd_id = shell_strtoul(argv[2], 10, &error);
	if (error) {
		shell_error(shell, "Invalid Long RD ID");
		return -EINVAL;
	}
	value = shell_strtoul(argv[3], 10, &error);
	service.dl_slots = MIN(value, UINT8_MAX);
	value = shell_strtoul(argv[4], 10, &error);
	service.ul_slots = MIN(value, UINT8_MAX);
	value = shell_strtoul(argv[5], 10, &error);
	service.period_frames = MIN(value, UINT16_MAX);
	if (error) {
		shell_error(shell, "Invalid slots or period");
		return -EINVAL;
	}
	ret = dect_phy_mac_sa_table_set(long_rd_id, &service);
	if (ret == -ENOTSUP) {
		shell_error(shell, "Scheduled access needs the throughput profile");
	} else if (ret) {
		shell_error(shell, "sa set %u failed: %d (slots in a frame at most %u, period "
			    "above 0, at least one direction)", long_rd_id, ret,
			    DECT_PHY_MAC_SA_FRAME_SLOTS);
	} else {
		/* The place is searched in the work queue, and the result is in the log */
		dect_phy_mac_cluster_beacon_sa_allocate_request();
	}
	return ret;
}
#endif

static void status_print(const void *context, const char *fmt, ...);

static int dect_phy_mac_mesh_cmd(const struct shell *shell, size_t argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "status")) {
		dect_phy_mac_mesh_status_print(status_print, shell);
		return 0;
	}
	uint16_t channels[DECT_PHY_MAC_MESH_MAX_CHANNELS];
	uint8_t count = 0;
	int error = 0;
	bool automatic = false;

	if (argc == 2 && !strcmp(argv[1], "stop")) {
		dect_phy_mac_mesh_stop();
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "reset")) {
		return dect_phy_mac_mesh_reset();
	}
	if (argc < 2 || strcmp(argv[1], "start")) {
		goto usage;
	}
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--auto") && !automatic) {
			automatic = true;
			continue;
		}
		if (strcmp(argv[i], "-c") || i + 1 >= argc || count == ARRAY_SIZE(channels)) {
			goto usage;
		}
		unsigned long channel = shell_strtoul(argv[++i], 10, &error);

		if (error || !channel || channel > UINT16_MAX) {
			goto usage;
		}
		channels[count++] = channel;
	}
	return automatic ? dect_phy_mac_mesh_start_auto(channels, count) :
		dect_phy_mac_mesh_start(channels, count);
usage:
	shell_error(shell, "Usage: dect mac mesh start [--auto] [-c <channel>] (up to 4), "
		   "stop, status, reset");
	return -EINVAL;
}

static void status_print(const void *context, const char *fmt, ...)
{
	const struct shell *shell = context;
	va_list args;

	va_start(args, fmt);
	shell_vfprintf(shell, SHELL_NORMAL, fmt, args);
	va_end(args);
	shell_print(shell, "");
}

static void dect_phy_mac_status_cmd(const struct shell *shell, size_t argc, char **argv)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	struct dect_phy_mac_radio_status radio;
	struct dect_phy_mac_mem_stats mem;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
	struct dect_phy_mac_sample_l2_tx_stats l2_tx;
#endif
	struct dect_phy_mac_route_stats route;

	dect_phy_mac_radio_status_get(&radio);
	dect_phy_mac_mem_stats_get(&mem);
	shell_print(shell, "dect-phy-mac status:");
	shell_print(shell, "  Device type: %s", dect_common_settings_mac_device_type_str(
					       dect_common_settings_mac_device_type_get()));
	shell_print(shell, "  Local long RD ID: %u (0x%08x), short RD ID: %u (0x%04x)",
		   settings->common.transmitter_id, settings->common.transmitter_id,
		   settings->common.short_rd_id, settings->common.short_rd_id);
	shell_print(shell, "  Radio: %u reservations, %u operations, "
		   "%u submitted, %u cancel pending",
		   radio.reservations, radio.operations, radio.submitted, radio.cancel_pending);
	if (mem.usage_valid) {
		shell_print(shell, "  MAC heap: %zu bytes, %zu allocated, %zu peak, "
			   "%u allocation failures",
			   mem.size, mem.allocated, mem.max_allocated, mem.alloc_failures);
	} else {
		shell_print(shell, "  MAC heap: %zu bytes, %u allocation failures", mem.size,
			   mem.alloc_failures);
	}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
	dect_phy_mac_sample_l2_tx_stats_get(&l2_tx);
	shell_print(shell, "  L2 TX: %u sends waited for MAC queue room (up to %u ms), %u gave up; "
		   "TX data buffers %u of %u free, %u at most in use",
		   l2_tx.waits, l2_tx.max_wait_ms, l2_tx.giveups, l2_tx.tx_bufs_free,
		   l2_tx.tx_bufs_total, l2_tx.tx_bufs_max_used);
#endif

	dect_phy_mac_route_stats_get(&route);
	shell_print(shell, "  Relay: %u SDUs forwarded, dropped after ACK: %u queue full, "
		   "%u memory, %u other; flow control (memory full) sent %u times",
		   route.forwarded, route.dropped_queue_full, route.dropped_memory,
		   route.dropped_other, route.flow_control_sent);

	dect_phy_mac_rd_id_status_print(status_print, shell);
	dect_phy_mac_security_status_print(status_print, shell);
	dect_phy_mac_cluster_beacon_status_print(status_print, shell);
	dect_phy_mac_nwb_status_print(status_print, shell, k_uptime_get());
	dect_phy_mac_client_status_print(status_print, shell);
	dect_phy_mac_ft_assoc_status_print(status_print, shell);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	dect_phy_mac_sa_status_print(status_print, shell);
#endif
	dect_phy_mac_dlc_rx_status_print(status_print, shell);
	dect_phy_mac_link_status_print(status_print, shell);
	dect_phy_mac_nbr_status_print(status_print, shell);
	dect_phy_mac_mesh_status_print(status_print, shell);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)
	dect_phy_mac_stats_summary_print(status_print, shell);
#endif
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)
static int dect_phy_mac_stats_cmd(const struct shell *shell, size_t argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "reset")) {
		dect_phy_mac_stats_reset();
		shell_print(shell, "Statistics cleared");
		return 0;
	}
	if (argc != 1) {
		shell_error(shell, "Usage: dect mac stats [reset]");
		return -EINVAL;
	}
	dect_phy_mac_stats_print(status_print, shell);
	return 0;
}
#endif

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
/* Type and common header plus the Security IE of a MAC PDU stay in the clear */
#define SEC_BENCH_CLEAR_LENGTH 10
#define SEC_BENCH_MAX_LENGTH   700
#define SEC_BENCH_BATCHES      16
#define SEC_BENCH_BATCH_OPS    64

enum sec_bench_op {
	SEC_BENCH_CTR,
	SEC_BENCH_CMAC,
	SEC_BENCH_KEYED_CTR,
	SEC_BENCH_KEYED_CMAC,
	SEC_BENCH_KEYED_PROTECT,
#if defined(SEC_BENCH_PSA)
	SEC_BENCH_PSA_CTR,
	SEC_BENCH_PSA_CMAC,
#endif
	SEC_BENCH_OP_COUNT,
};

static const char *const sec_bench_names[] = {
	[SEC_BENCH_CTR] = "CTR",
	[SEC_BENCH_CMAC] = "CMAC",
	[SEC_BENCH_KEYED_CTR] = "Keyed CTR",
	[SEC_BENCH_KEYED_CMAC] = "Keyed CMAC",
	[SEC_BENCH_KEYED_PROTECT] = "Keyed protect",
#if defined(SEC_BENCH_PSA)
	[SEC_BENCH_PSA_CTR] = "PSA CTR",
	[SEC_BENCH_PSA_CMAC] = "PSA CMAC",
#endif
};

struct sec_bench {
	struct dect_phy_mac_sec_keys keys;
	uint8_t buffer[SEC_BENCH_MAX_LENGTH];
#if defined(SEC_BENCH_PSA)
	uint8_t output[SEC_BENCH_MAX_LENGTH];
	psa_key_id_t psa_ctr_key;
	psa_key_id_t psa_cmac_key;
#endif
};

static const uint8_t sec_bench_key[DECT_PHY_MAC_SEC_KEY_SIZE];
static const uint8_t sec_bench_iv[DECT_PHY_MAC_SEC_IV_SIZE];

#if defined(SEC_BENCH_PSA)
static int sec_bench_psa_init(struct sec_bench *bench)
{
	psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
	psa_status_t status = psa_crypto_init();

	if (status != PSA_SUCCESS) {
		return status;
	}
	psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&attributes, 128);
	psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_ENCRYPT);
	psa_set_key_algorithm(&attributes, PSA_ALG_CTR);
	status = psa_import_key(&attributes, sec_bench_key, sizeof(sec_bench_key),
				&bench->psa_ctr_key);
	if (status != PSA_SUCCESS) {
		return status;
	}
	psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
	psa_set_key_algorithm(&attributes, PSA_ALG_CMAC);
	return psa_import_key(&attributes, sec_bench_key, sizeof(sec_bench_key),
			      &bench->psa_cmac_key);
}

/* The explicit DECT IV needs the multi-part API: four calls into the secure image */
static int sec_bench_psa_ctr(struct sec_bench *bench, size_t length)
{
	psa_cipher_operation_t operation = PSA_CIPHER_OPERATION_INIT;
	size_t update_length = 0;
	size_t finish_length;
	psa_status_t status;

	status = psa_cipher_encrypt_setup(&operation, bench->psa_ctr_key, PSA_ALG_CTR);
	if (status == PSA_SUCCESS) {
		status = psa_cipher_set_iv(&operation, sec_bench_iv, sizeof(sec_bench_iv));
	}
	if (status == PSA_SUCCESS) {
		status = psa_cipher_update(&operation, bench->buffer, length, bench->output,
					   sizeof(bench->output), &update_length);
	}
	if (status == PSA_SUCCESS) {
		status = psa_cipher_finish(&operation, bench->output + update_length,
					   sizeof(bench->output) - update_length, &finish_length);
	}
	if (status != PSA_SUCCESS) {
		(void)psa_cipher_abort(&operation);
	}
	return status;
}
#endif

static int sec_bench_op_run(struct sec_bench *bench, enum sec_bench_op op, size_t length)
{
	uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE];

	switch (op) {
	case SEC_BENCH_CTR:
		return dect_phy_mac_sec_ctr(bench->buffer, length, sec_bench_key, sec_bench_iv);
	case SEC_BENCH_CMAC:
		return dect_phy_mac_sec_cmac(tag, bench->buffer, length, sec_bench_key);
	case SEC_BENCH_KEYED_CTR:
		return dect_phy_mac_sec_keyed_ctr(bench->buffer, length, &bench->keys,
						  sec_bench_iv);
	case SEC_BENCH_KEYED_CMAC:
		return dect_phy_mac_sec_keyed_cmac(tag, bench->buffer, length, &bench->keys);
	case SEC_BENCH_KEYED_PROTECT:
		return dect_phy_mac_sec_keyed_protect(bench->buffer, length,
						      SEC_BENCH_CLEAR_LENGTH, &bench->keys,
						      sec_bench_iv);
#if defined(SEC_BENCH_PSA)
	case SEC_BENCH_PSA_CTR:
		return sec_bench_psa_ctr(bench, length);
	case SEC_BENCH_PSA_CMAC: {
		size_t mac_length;

		return psa_mac_compute(bench->psa_cmac_key, PSA_ALG_CMAC, bench->buffer, length,
				       tag, sizeof(tag), &mac_length);
	}
#endif
	default:
		return -EINVAL;
	}
}

static int dect_phy_mac_sec_bench_cmd(const struct shell *shell, size_t argc, char **argv)
{
	static const size_t lengths[] = {17, 50, 200, SEC_BENCH_MAX_LENGTH};
	struct sec_bench *bench = k_calloc(1, sizeof(*bench));
	int failed = 0;
	int ret;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (!bench) {
		shell_error(shell, "Cannot allocate crypto benchmark buffers");
		return -ENOMEM;
	}
	ret = dect_phy_mac_sec_keys_init(&bench->keys, sec_bench_key, sec_bench_key);
#if defined(SEC_BENCH_PSA)
	if (!ret) {
		ret = sec_bench_psa_init(bench);
		if (ret) {
			shell_error(shell, "PSA crypto setup failed: %d", ret);
		}
	}
#endif
	if (ret) {
		goto out;
	}
	shell_print(shell, "AES-128, thread context, %d batches of %d, clock %u Hz",
		    SEC_BENCH_BATCHES, SEC_BENCH_BATCH_OPS, sys_clock_hw_cycles_per_sec());
	shell_print(shell, "CTR/CMAC: ocrypto expands the key per call. Keyed: cached key "
		    "schedule. Protect: CMAC and CTR of a PDU with %d clear bytes.",
		    SEC_BENCH_CLEAR_LENGTH);
#if defined(SEC_BENCH_PSA)
	shell_print(shell, "PSA: TF-M crypto service, key imported once.");
#endif
	shell_print(shell, "On-air security remains disabled; measure under radio load too.");
	for (size_t i = 0; i < ARRAY_SIZE(lengths); i++) {
		for (int op = 0; op < SEC_BENCH_OP_COUNT; op++) {
			uint32_t minimum = UINT32_MAX;
			uint32_t maximum = 0;
			uint64_t total = 0;

			/* The first batch only warms up */
			for (int iteration = 0; iteration <= SEC_BENCH_BATCHES; iteration++) {
				memset(bench->buffer, 0x5a, lengths[i]);
				uint32_t start = k_cycle_get_32();

				for (int batch = 0; batch < SEC_BENCH_BATCH_OPS; batch++) {
					ret = sec_bench_op_run(bench, op, lengths[i]);
					if (ret) {
						break;
					}
				}
				uint32_t elapsed = k_cycle_get_32() - start;

				if (ret) {
					break;
				}
				if (!iteration) {
					continue;
				}
				minimum = MIN(minimum, elapsed);
				maximum = MAX(maximum, elapsed);
				total += elapsed;
			}
			/* A failing row, such as a PSA buffer limit, does not stop the others */
			if (ret) {
				shell_error(shell, "%-13s %3zu bytes: failed: %d",
					    sec_bench_names[op], lengths[i], ret);
				failed = ret;
				continue;
			}
			shell_print(shell, "%-13s %3zu bytes: batch cycles min/avg/max %u/%u/%u; "
				    "ns/op min/avg/max %llu/%llu/%llu",
				    sec_bench_names[op], lengths[i], minimum,
				    (uint32_t)(total / SEC_BENCH_BATCHES), maximum,
				    (unsigned long long)(k_cyc_to_ns_floor64(minimum) /
							 SEC_BENCH_BATCH_OPS),
				    (unsigned long long)(k_cyc_to_ns_floor64(total) /
							 (SEC_BENCH_BATCHES * SEC_BENCH_BATCH_OPS)),
				    (unsigned long long)(k_cyc_to_ns_floor64(maximum) /
							 SEC_BENCH_BATCH_OPS));
		}
	}
	ret = failed;
out:
#if defined(SEC_BENCH_PSA)
	(void)psa_destroy_key(bench->psa_ctr_key);
	(void)psa_destroy_key(bench->psa_cmac_key);
#endif
	k_free(bench);
	return ret;
}
#endif

/**************************************************************************************************/

SHELL_STATIC_SUBCMD_SET_CREATE(
	mac_shell_cmd_sub,
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
	SHELL_CMD_ARG(sec_bench, NULL, "Benchmark Mode 1 CTR/CMAC; does not enable security",
		      dect_phy_mac_sec_bench_cmd, 1, 0),
#endif
	SHELL_CMD_ARG(status, NULL, "Usage options: dect mac status", dect_phy_mac_status_cmd, 1,
		      0),
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)
	SHELL_CMD_ARG(stats, NULL,
		      "Print the error statistics, or clear them with reset: dect mac stats [reset]",
		      dect_phy_mac_stats_cmd, 1, 1),
#endif
	SHELL_CMD_ARG(beacon_start, NULL, "Usage options: dect mac beacon_start -h",
		      dect_phy_mac_beacon_start_cmd, 1, 8),
	SHELL_CMD_ARG(beacon_stop, NULL, "Usage: dect mac beacon_stop",
		      dect_phy_mac_beacon_stop_cmd, 1, 0),
	SHELL_CMD_ARG(beacon_scan, NULL, "Usage options: dect mac beacon_scan -h",
		      dect_phy_mac_beacon_scan_cmd, 1, 12),
	SHELL_CMD_ARG(associate, NULL, "Usage: dect mac associate -h",
		      dect_phy_mac_associate_cmd, 1, 11),
	SHELL_CMD_ARG(dissociate, NULL, "Usage: dect mac dissociate -h",
		      dect_phy_mac_dissociate_cmd, 1, 6),
	SHELL_CMD_ARG(rach_tx, NULL, "Usage options: dect mac rach_tx -h",
		      dect_phy_mac_rach_tx_cmd, 1, 11),
	SHELL_CMD_ARG(ul_tx, NULL, "Usage options: dect mac ul_tx -h",
		      dect_phy_mac_ul_tx_cmd, 1, 11),
	SHELL_CMD_ARG(tx_raw, NULL, "Usage options: dect mac tx_raw -h",
		      dect_phy_mac_tx_raw_cmd, 1, 11),
	SHELL_CMD_ARG(route_tx, NULL, "Usage options: dect mac route_tx -h",
		      dect_phy_mac_route_tx_cmd, 1, 6),
	SHELL_CMD_ARG(route_mcast, NULL,
		      "Routed multicast membership: join <Long RD ID>, leave <Long RD ID>, list",
		      dect_phy_mac_route_mcast_cmd, 2, 1),
	SHELL_CMD_ARG(mesh, NULL,
		      "Experimental Mesh: start [--auto] [-c <channel>], stop, status, reset",
		      dect_phy_mac_mesh_cmd, 2, 9),
	COND_CODE_1(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS,
		(SHELL_CMD_ARG(sa, NULL,
			       "Scheduled access PTs of an FT: set <Long RD ID> <DL slots> "
			       "<UL slots> <period frames>, del <Long RD ID>, list, clear, "
			       "scan start|stop (slot measurements), status",
			       dect_phy_mac_sa_cmd, 2, 4),),
		())
	SHELL_SUBCMD_SET_END);

SHELL_SUBCMD_ADD((dect), mac, &mac_shell_cmd_sub,
		 "Commands for using sample MAC commands on top of libmodem PHY API.",
		 dect_phy_mac_cmd, 1, 0);
