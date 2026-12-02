/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_MESH_STATUS_H_
#define DECT_MESH_STATUS_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Mesh recovery phase. */
enum dect_mesh_recovery_state {
	/** Normal operation. */
	DECT_MESH_RECOVERY_IDLE,
	/** Local cluster paused for bounded parent discovery. */
	DECT_MESH_RECOVERY_DISCOVERY,
	/** Restoring the local cluster after discovery. */
	DECT_MESH_RECOVERY_RESTORING,
};

/** @brief Optional application-core Mesh status. */
struct dect_mesh_status {
	/** Driver provides this snapshot, including when Mesh is stopped. */
	bool supported;
	/** A connection has been requested through network management. */
	bool connection_requested;
	/** Mesh management is running. */
	bool enabled;
	/** Mesh route selection and Route Info advertisement are enabled. */
	bool route_info_enabled;
	/** Mesh automatically manages parent discovery and the local cluster. */
	bool automatic;
	/** Discovery covers the configured band rather than explicit channels. */
	bool auto_band;
	/** Local cluster is owned by Mesh management. */
	bool cluster_owned;
	/** A usable route to the sink exists; a root has cost zero. */
	bool reachable;
	/** Required parent long RD ID, or zero for any eligible parent. */
	uint32_t target_parent_long_rd_id;
	/** Most recently selected parent long RD ID, or zero. */
	uint32_t attempting_parent_long_rd_id;
	/** Advertised sink long RD ID, or zero when unknown. */
	uint32_t sink_long_rd_id;
	/** Route cost, or UINT8_MAX when unreachable. */
	uint8_t route_cost;
	/** A discovery RX is scheduled or awaiting completion processing. */
	bool scan_pending;
	/** Current or most recently scheduled scan channel. */
	uint16_t scan_channel;
	/** Current or most recently scheduled scan duration in milliseconds. */
	uint16_t scan_duration_ms;
	/** Number of scans admitted since Mesh was started. */
	uint32_t scans_scheduled;
	/** Number of scan completions processed since Mesh was started. */
	uint32_t scans_completed;
	/** Most recent scan completion or admission error; zero means success. */
	int scan_status;
	/** Recovery phase. */
	enum dect_mesh_recovery_state recovery;
	/** Remaining bounded discovery pause in milliseconds. */
	uint32_t recovery_remaining_ms;
};

#ifdef __cplusplus
}
#endif

#endif /* DECT_MESH_STATUS_H_ */
