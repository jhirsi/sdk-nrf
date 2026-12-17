/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>
#ifdef CONFIG_SETTINGS
#include <zephyr/settings/settings.h>
#endif

#include "dect_phy_common.h"
#include "dect_phy_api_scheduler.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_nonce.h"
#include "dect_phy_mac_sec.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_stats.h"

/* TODO R2-07: Mode 1 is incomplete. Missing: the Data Nonce procedure, key indexes other than 0,
 * key update and non-HARQ secured TX. Beacon Nonce and Association Nonce exchange (ETSI TS 103
 * 636-4 V2.2.1, clauses 5.8.4 and 5.8.5) and monotonic TX HPC persistence across reboot (clause
 * 5.9.1.1) are implemented. See DESIGN_mac.rst.
 */
#define SECURITY_IE_LENGTH (2 + DECT_PHY_MAC_SEC_INFO_SIZE)
#define SECURITY_OVERHEAD (SECURITY_IE_LENGTH + DECT_PHY_MAC_SEC_MIC_SIZE)
#define SECURITY_PEERS (DECT_PHY_MAC_FT_ASSOC_MAX_PTS + DECT_PHY_MAC_MAX_NEIGBORS)
#define HPC_PERSIST_VERSION 1U
#define HPC_PERSIST_STEP 4096U
#define HPC_PERSIST_REFILL_MARGIN (HPC_PERSIST_STEP / 2U)
#define HPC_STORAGE_TREE "dect_phy_mac_sample_sec"
#define HPC_STORAGE_KEY HPC_STORAGE_TREE "/hpc"

struct hpc_persisted {
	uint32_t version;
	uint32_t own_id;
	uint8_t key_tag[DECT_PHY_MAC_SEC_TAG_SIZE];
	uint32_t beacon_ceiling;
	uint32_t link_ceiling;
};

struct security_peer {
	uint32_t id;
	uint32_t epoch;
	struct dect_phy_mac_sec_link link;
	uint32_t beacon_hpc;
	/* HPC of the last Association Request that was sent to this peer, the Association Nonce */
	uint32_t association_nonce;
	bool beacon_valid;
	bool association_nonce_valid;
};

/* The latest Association Request of a PT that this FT accepted: the Beacon Nonce and the HPC of
 * the request. It is kept after the PT is released, so that a captured request cannot be
 * replayed while its Beacon Nonce is still accepted.
 */
struct request_record {
	uint32_t id;
	uint32_t beacon_nonce;
	uint32_t hpc;
};

enum resync_kind {
	RESYNC_OTHER,
	RESYNC_REQUEST,
	RESYNC_RESPONSE,
};

static struct security_peer peers[SECURITY_PEERS];
/* Only the FT keeps records, one for each PT that it can have associated. The oldest record is
 * replaced when it is full, and a replaced record only matters when more PTs than that
 * associate within the age of a Beacon Nonce.
 */
static struct request_record request_records[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
static struct {
	bool enabled;
	uint8_t integrity_key[DECT_PHY_MAC_SEC_KEY_SIZE];
	uint8_t cipher_key[DECT_PHY_MAC_SEC_KEY_SIZE];
} security_config;
static struct dect_phy_mac_sec_keys security_keys;
static bool security_keys_valid;
static uint32_t own_id;
static uint32_t beacon_hpc;
static struct dect_phy_mac_nonce_window beacon_window;
static uint32_t nonce_age_ms = DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS;
static bool beacon_initialized;
static struct k_spinlock security_lock;
static uint32_t next_epoch;
static atomic_t mic_failures;
static atomic_t replay_drops;
static atomic_t duplicates;
static atomic_t resynchronizations;
static bool hpc_persist_active;
static bool hpc_persist_pending;
static uint32_t hpc_config_epoch;
static uint32_t hpc_beacon_floor;
static uint32_t hpc_beacon_ceiling;
static uint32_t hpc_link_floor;
static uint32_t hpc_link_ceiling;
static uint8_t hpc_key_tag[DECT_PHY_MAC_SEC_TAG_SIZE];
#if defined(CONFIG_ZTEST)
static const struct dect_phy_mac_security_hpc_store *test_hpc_store;
#endif
#ifdef CONFIG_SETTINGS
static struct hpc_persisted hpc_settings_record;
static bool hpc_settings_loaded;

static int hpc_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *arg)
{
	if (strcmp(name, "hpc")) {
		return -ENOENT;
	}
	if (len != sizeof(hpc_settings_record)) {
		return -EINVAL;
	}
	int ret = read_cb(arg, &hpc_settings_record, len);

	if (ret != (int)len) {
		return ret < 0 ? ret : -EINVAL;
	}
	hpc_settings_loaded = true;
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(dect_phy_mac_sample_sec, HPC_STORAGE_TREE, NULL, hpc_settings_set,
			       NULL, NULL);
#endif

static uint32_t hpc_sat_add(uint32_t base, uint32_t step)
{
	return base > UINT32_MAX - step ? UINT32_MAX : base + step;
}

static bool hpc_need_refill(uint32_t current, uint32_t ceiling)
{
	return ceiling < UINT32_MAX &&
	       (current >= ceiling || ceiling - current <= HPC_PERSIST_REFILL_MARGIN);
}

static bool hpc_store_available(void)
{
#if defined(CONFIG_ZTEST)
	if (test_hpc_store && test_hpc_store->load && test_hpc_store->save) {
		return true;
	}
#endif
	return IS_ENABLED(CONFIG_SETTINGS);
}

static int hpc_store_load(struct hpc_persisted *out)
{
#if defined(CONFIG_ZTEST)
	if (test_hpc_store && test_hpc_store->load) {
		return test_hpc_store->load(out, sizeof(*out));
	}
#endif
#ifdef CONFIG_SETTINGS
	hpc_settings_loaded = false;
	int ret = settings_load_subtree(HPC_STORAGE_TREE);

	if (ret) {
		return ret;
	}
	if (!hpc_settings_loaded) {
		return -ENOENT;
	}
	*out = hpc_settings_record;
	return 0;
#else
	(void)out;
	return -ENOTSUP;
#endif
}

static int hpc_store_save(const struct hpc_persisted *in)
{
#if defined(CONFIG_ZTEST)
	if (test_hpc_store && test_hpc_store->save) {
		return test_hpc_store->save(in, sizeof(*in));
	}
#endif
#ifdef CONFIG_SETTINGS
	return settings_save_one(HPC_STORAGE_KEY, in, sizeof(*in));
#else
	(void)in;
	return -ENOTSUP;
#endif
}

static void hpc_persist_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	struct hpc_persisted next;
	uint32_t epoch;
	bool need_save = false;

	k_spinlock_key_t key = k_spin_lock(&security_lock);

	if (hpc_persist_active) {
		uint32_t current_beacon = beacon_initialized ? beacon_hpc : hpc_beacon_floor;
		bool need_beacon = hpc_need_refill(current_beacon, hpc_beacon_ceiling);
		bool need_link = hpc_need_refill(hpc_link_floor, hpc_link_ceiling);

		if (need_beacon || need_link) {
			next = (struct hpc_persisted){
				.version = HPC_PERSIST_VERSION,
				.own_id = own_id,
				.beacon_ceiling = need_beacon ?
					hpc_sat_add(MAX(current_beacon, hpc_beacon_ceiling),
						    HPC_PERSIST_STEP) :
					hpc_beacon_ceiling,
				.link_ceiling = need_link ?
					hpc_sat_add(MAX(hpc_link_floor, hpc_link_ceiling),
						    HPC_PERSIST_STEP) :
					hpc_link_ceiling,
			};
			memcpy(next.key_tag, hpc_key_tag, sizeof(next.key_tag));
			epoch = hpc_config_epoch;
			need_save = true;
		} else {
			hpc_persist_pending = false;
		}
	} else {
		hpc_persist_pending = false;
	}
	k_spin_unlock(&security_lock, key);
	if (!need_save) {
		return;
	}
	int ret = hpc_store_save(&next);

	key = k_spin_lock(&security_lock);
	if (hpc_config_epoch == epoch) {
		if (!ret) {
			hpc_beacon_ceiling = next.beacon_ceiling;
			hpc_link_ceiling = next.link_ceiling;
		}
		hpc_persist_pending = false;
	}
	k_spin_unlock(&security_lock, key);
}

static K_WORK_DEFINE(hpc_persist_work, hpc_persist_work_handler);

#if defined(CONFIG_ZTEST)
void dect_phy_mac_security_hpc_store_set(const struct dect_phy_mac_security_hpc_store *store)
{
	struct k_work_sync work_sync;

	k_work_cancel_sync(&hpc_persist_work, &work_sync);
	test_hpc_store = store;
}
#endif

static struct security_peer *peer_get(uint32_t id, bool allocate)
{
	struct security_peer *free_peer = NULL;

	for (int i = 0; i < ARRAY_SIZE(peers); i++) {
		if (peers[i].id == id) {
			return &peers[i];
		}
		if (!peers[i].id && !free_peer) {
			free_peer = &peers[i];
		}
	}
	if (allocate && free_peer && next_epoch < UINT32_MAX) {
		free_peer->id = id;
		free_peer->epoch = ++next_epoch;
		return free_peer;
	}
	return NULL;
}

uint32_t dect_phy_mac_security_epoch_get(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *peer = peer_get(id, false);
	uint32_t epoch = security_config.enabled && peer ? peer->epoch : 0;

	k_spin_unlock(&security_lock, key);
	return epoch;
}

void dect_phy_mac_security_peer_retire(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *peer = peer_get(id, false);
	bool retired = peer != NULL;

	if (peer) {
		uint32_t latest_beacon_hpc = peer->beacon_hpc;
		bool beacon_known = peer->beacon_valid;

		memset(peer, 0, sizeof(*peer));
		if (beacon_known) {
			/* The latest beacon is not part of the link. A PT retires its link state of
			 * a parent just before the Association Request, which needs the Beacon
			 * Nonce of that beacon, and the beacon HPC check stays in force.
			 */
			peer->id = id;
			peer->epoch = ++next_epoch;
			peer->beacon_hpc = latest_beacon_hpc;
			peer->beacon_valid = true;
		}
	}
	k_spin_unlock(&security_lock, key);
	if (retired) {
		dect_phy_api_scheduler_th_stale_tx_cancel(id);
	}
}

bool dect_phy_mac_security_beacon_nonce_get(uint32_t ft_id, uint32_t *nonce)
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *peer = peer_get(ft_id, false);
	bool valid = security_config.enabled && peer && peer->beacon_valid;

	if (valid) {
		*nonce = peer->beacon_hpc;
	}
	k_spin_unlock(&security_lock, key);
	return valid;
}

static bool beacon_nonce_in_window_locked(uint32_t nonce)
{
	return beacon_initialized &&
	       dect_phy_mac_nonce_window_accepts(&beacon_window, nonce, k_uptime_get(),
						 nonce_age_ms);
}

void dect_phy_mac_security_beacon_nonce_age_set(uint32_t age_ms)
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);

	if (age_ms != nonce_age_ms) {
		/* The marks of the window depend on the age, so older nonces are forgotten */
		nonce_age_ms = age_ms;
		dect_phy_mac_nonce_window_reset(&beacon_window);
	}
	k_spin_unlock(&security_lock, key);
}

bool dect_phy_mac_security_beacon_nonce_valid(uint32_t nonce)
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	bool valid = security_config.enabled && beacon_nonce_in_window_locked(nonce);

	k_spin_unlock(&security_lock, key);
	return valid;
}

static struct request_record *request_record_find_locked(uint32_t id)
{
	for (int i = 0; i < ARRAY_SIZE(request_records); i++) {
		if (request_records[i].id == id) {
			return &request_records[i];
		}
	}
	return NULL;
}

static void request_record_save_locked(uint32_t id, uint32_t beacon_nonce, uint32_t hpc)
{
	struct request_record *record = request_record_find_locked(id);

	if (!record) {
		/* Prefer a free entry, then one whose Beacon Nonce is no longer accepted, which
		 * cannot be replayed anyway, and last the entry with the oldest Beacon Nonce.
		 */
		struct request_record *oldest = NULL;

		for (int i = 0; i < ARRAY_SIZE(request_records) && !record; i++) {
			struct request_record *candidate = &request_records[i];

			if (!candidate->id ||
			    !beacon_nonce_in_window_locked(candidate->beacon_nonce)) {
				record = candidate;
			} else if (!oldest || candidate->beacon_nonce < oldest->beacon_nonce) {
				oldest = candidate;
			}
		}
		record = record ? record : oldest;
	}
	record->id = id;
	record->beacon_nonce = beacon_nonce;
	record->hpc = hpc;
}

/* Reads the Access Token IE nonce in a deciphered MAC PDU payload */
static bool payload_access_token_get(uint8_t *payload, size_t length, uint32_t *nonce)
{
	uint8_t *ptr = payload;

	while (ptr < payload + length) {
		dect_phy_mac_mux_header_t mux;
		const uint8_t *next;

		if (!dect_phy_mac_pdu_mux_header_decode(ptr, payload + length - ptr, &mux)) {
			return false;
		}
		next = mux.payload_ptr ? mux.payload_ptr + mux.payload_length : ptr + 1;
		if (next > payload + length) {
			return false;
		}
		if (mux.mac_ext != DECT_PHY_MAC_EXT_SHORT_IE &&
		    mux.ie_type == DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE &&
		    mux.payload_length == DECT_PHY_MAC_ACCESS_TOKEN_LEN) {
			*nonce = sys_get_be32(mux.payload_ptr);
			return true;
		}
		ptr += next - ptr;
	}
	return false;
}

/* A PDU with Resynchronizing HPC replaces the HPC of the link, so a replayed one would roll the
 * link back. The Access Token IE binds an association to a fresh nonce (TS 103 636-4 V2.2.1,
 * clauses 5.8.4 and 5.8.5), which is how a replayed association is detected, also when the
 * HPC of a device that has just booted is lower, since the counters are not persistent.
 * - An Association Request is fresh when its Beacon Nonce is one of the latest beacons of this FT
 *   and the pair of Beacon Nonce and HPC is newer than the previous request of the same PT.
 * - An Association Response is fresh when its Association Nonce is the HPC of the pending
 *   request, and it is used once.
 * - A token in any other case is a replay.
 * - The standard has no freshness proof for another resynchronization, and a peer may restart
 *   from a lower HPC, so those PDUs are accepted as before.
 */
static int resync_check_locked(const struct security_peer *peer, uint32_t sender, uint32_t hpc,
			       bool has_token, uint32_t token, enum resync_kind *kind)
{
	*kind = RESYNC_OTHER;
	if (has_token && peer && peer->association_nonce_valid) {
		*kind = RESYNC_RESPONSE;
		return token == peer->association_nonce ? 0 : -EALREADY;
	}
	if (has_token && beacon_initialized) {
		const struct request_record *record = request_record_find_locked(sender);

		*kind = RESYNC_REQUEST;
		if (!beacon_nonce_in_window_locked(token)) {
			return -EALREADY;
		}
		if (record && beacon_nonce_in_window_locked(record->beacon_nonce) &&
		    (token < record->beacon_nonce ||
		     (token == record->beacon_nonce && hpc <= record->hpc))) {
			return -EALREADY;
		}
		return 0;
	}
	/* A token that no pending request and no beacon of this device explains is a replay */
	return has_token ? -EALREADY : 0;
}

bool dect_phy_mac_security_association_nonce_valid(uint32_t ft_id, uint32_t nonce)
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *peer = peer_get(ft_id, false);
	bool valid = security_config.enabled && peer && peer->association_nonce_valid &&
		     peer->association_nonce == nonce;

	k_spin_unlock(&security_lock, key);
	return valid;
}

void dect_phy_mac_security_beacons_reset(void)
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);

	for (int i = 0; i < ARRAY_SIZE(peers); i++) {
		peers[i].beacon_valid = false;
		if (!peers[i].link.initialized) {
			peers[i].id = 0;
		}
	}
	k_spin_unlock(&security_lock, key);
}

bool dect_phy_mac_security_enabled(void)
{
	return security_config.enabled;
}

int dect_phy_mac_security_overhead(void)
{
	return dect_phy_mac_security_enabled() ? SECURITY_OVERHEAD : 0;
}

void dect_phy_mac_security_status_print(dect_phy_mac_print_fn print, const void *context)
{
	bool found = false;

	print(context, "MAC security:");
	print(context, "  Mode: %s", dect_phy_mac_security_enabled() ?
	      "Mode 1 (AES-128 CTR/CMAC, 5-byte MIC)" : "none (cleartext)");
	print(context, "  MIC failures: %u", (unsigned int)atomic_get(&mic_failures));
	print(context, "  Replay drops: %u", (unsigned int)atomic_get(&replay_drops));
	print(context, "  Authenticated duplicates: %u", (unsigned int)atomic_get(&duplicates));
	print(context, "  RX resynchronizations: %u",
	      (unsigned int)atomic_get(&resynchronizations));
	if (!dect_phy_mac_security_enabled()) {
		return;
	}
	print(context, "  Peer counters (HPC = Hyper Packet Counter):");
	for (int i = 0; i < ARRAY_SIZE(peers); i++) {
		k_spinlock_key_t key = k_spin_lock(&security_lock);
		struct security_peer snapshot = peers[i];

		k_spin_unlock(&security_lock, key);
		if (!snapshot.id) {
			continue;
		}
		found = true;
		print(context, "    Peer long RD ID %u (0x%08x):", snapshot.id, snapshot.id);
		if (snapshot.link.initialized) {
			print(context, "      Shared link HPC: %u (0x%08x)",
			      snapshot.link.hpc, snapshot.link.hpc);
			print(context, "      Next TX sequence: %u", snapshot.link.tx_sequence);
			print(context, "      TX resynchronization pending: %s",
			      snapshot.link.resync_needed ? "yes" : "no");
		} else {
			print(context, "      Link: not initialized (beacon-only context)");
		}
		if (snapshot.link.rx_valid) {
			print(context, "      Last accepted RX: HPC %u (0x%08x), sequence %u",
			      snapshot.link.rx_hpc, snapshot.link.rx_hpc,
			      snapshot.link.rx_sequence);
		} else {
			print(context, "      Last accepted RX: none");
		}
		if (snapshot.beacon_valid) {
			print(context, "      Last accepted beacon HPC: %u (0x%08x)",
			      snapshot.beacon_hpc, snapshot.beacon_hpc);
		}
	}
	if (!found) {
		print(context, "    none");
	}
}

void dect_phy_mac_security_configure(uint32_t id, bool enabled,
				    const uint8_t integrity_key[16], const uint8_t cipher_key[16])
{
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	bool keys_changed =
		memcmp(security_config.integrity_key, integrity_key,
		       sizeof(security_config.integrity_key)) ||
		memcmp(security_config.cipher_key, cipher_key, sizeof(security_config.cipher_key));
	bool changed = own_id != id || security_config.enabled != enabled || keys_changed;

	k_spin_unlock(&security_lock, key);
	if (!changed) {
		return;
	}

	struct k_work_sync work_sync;

	k_work_cancel_sync(&hpc_persist_work, &work_sync);

	/* ETSI TS 103 636-4 V2.2.1, clause 5.9.1.1: reserve the next monotonic HPC block in
	 * persistent storage before TX starts so a reboot with unchanged keys never reuses
	 * earlier beacon or link HPC values.
	 */
	bool persist_ready = false;
	uint8_t key_tag[DECT_PHY_MAC_SEC_TAG_SIZE] = {0};
	uint32_t beacon_floor = 0;
	uint32_t link_floor = 0;
	struct hpc_persisted next_record = {0};

	if (enabled && hpc_store_available() &&
	    !dect_phy_mac_sec_cmac(key_tag, cipher_key, DECT_PHY_MAC_SEC_KEY_SIZE,
				   integrity_key)) {
		struct hpc_persisted loaded = {0};

		if (!hpc_store_load(&loaded) && loaded.version == HPC_PERSIST_VERSION &&
		    loaded.own_id == id && !memcmp(loaded.key_tag, key_tag, sizeof(key_tag))) {
			beacon_floor = loaded.beacon_ceiling;
			link_floor = loaded.link_ceiling;
		}
		next_record = (struct hpc_persisted){
			.version = HPC_PERSIST_VERSION,
			.own_id = id,
			.beacon_ceiling = hpc_sat_add(beacon_floor, HPC_PERSIST_STEP),
			.link_ceiling = hpc_sat_add(link_floor, HPC_PERSIST_STEP),
		};
		memcpy(next_record.key_tag, key_tag, sizeof(next_record.key_tag));
		if (!hpc_store_save(&next_record)) {
			persist_ready = true;
		}
	}

	key = k_spin_lock(&security_lock);
	own_id = id;
	security_config.enabled = enabled;
	memcpy(security_config.integrity_key, integrity_key,
	       sizeof(security_config.integrity_key));
	memcpy(security_config.cipher_key, cipher_key, sizeof(security_config.cipher_key));
	/* Under the lock so that no PDU uses a partial schedule. This takes about
	 * 130 us, only when the keys change, and every link restarts anyway.
	 */
	if (keys_changed || !security_keys_valid) {
		(void)dect_phy_mac_sec_keys_init(&security_keys, integrity_key, cipher_key);
		security_keys_valid = true;
	}
	memset(peers, 0, sizeof(peers));
	memset(request_records, 0, sizeof(request_records));
	beacon_initialized = false;
	dect_phy_mac_nonce_window_reset(&beacon_window);
	hpc_config_epoch++;
	hpc_persist_pending = false;
	hpc_persist_active = persist_ready;
	if (persist_ready) {
		hpc_beacon_floor = beacon_floor;
		hpc_beacon_ceiling = next_record.beacon_ceiling;
		hpc_link_floor = link_floor;
		hpc_link_ceiling = next_record.link_ceiling;
		memcpy(hpc_key_tag, key_tag, sizeof(hpc_key_tag));
	}
	k_spin_unlock(&security_lock, key);
}

int dect_phy_mac_security_tx(uint32_t receiver, uint8_t *start, uint8_t **end,
			     bool association_request, bool association_response)
{
	return dect_phy_mac_security_tx_epoch(receiver, start, end, association_request,
					      association_response, NULL);
}

static enum dect_phy_mac_stats_sec_gate
security_tx_counter_gate(const struct dect_phy_mac_sec_link *link, uint32_t hpc, uint16_t sequence)
{
	if (!link->initialized) {
		return DECT_PHY_MAC_STATS_SEC_GATE_NOT_INITIALIZED;
	}
	if (link->resync_needed || !link->tx_sequence) {
		return DECT_PHY_MAC_STATS_SEC_GATE_RESYNC;
	}
	if (link->hpc != hpc) {
		return DECT_PHY_MAC_STATS_SEC_GATE_HPC;
	}
	if (link->tx_sequence <= sequence ||
	    link->tx_sequence - sequence >= DECT_PHY_MAC_SEC_REPLAY_WINDOW) {
		return DECT_PHY_MAC_STATS_SEC_GATE_WINDOW;
	}
	return DECT_PHY_MAC_STATS_SEC_GATE_NONE;
}

static bool security_tx_counter_blocked(const struct dect_phy_mac_sec_link *link,
					uint32_t hpc, uint16_t sequence)
{
	return security_tx_counter_gate(link, hpc, sequence) != DECT_PHY_MAC_STATS_SEC_GATE_NONE;
}

bool dect_phy_mac_security_tx_draining(uint32_t id)
{
	uint32_t hpc;
	uint16_t sequence;

	if (!dect_phy_mac_harq_tx_oldest_counter(id, &hpc, &sequence)) {
		return false;
	}
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *peer = peer_get(id, false);
	bool draining = security_config.enabled &&
			(!peer || security_tx_counter_blocked(&peer->link, hpc, sequence));

	k_spin_unlock(&security_lock, key);
	return draining;
}

static int security_tx(uint32_t receiver, uint8_t *start, uint8_t **end,
		       bool association_request, bool association_response, uint32_t *epoch,
		       struct dect_phy_mac_security_tx_stamp *stamp)
{
	struct dect_phy_mac_sec_info info;
	uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE];
	uint16_t sequence = 0;
	uint32_t generation = 0;
	bool resync = false;
	bool submit_persist = false;
	enum dect_phy_mac_stats_sec_gate gate = DECT_PHY_MAC_STATS_SEC_GATE_NONE;
	int ret;

	if (!dect_phy_mac_security_enabled()) {
		if (epoch) {
			*epoch = 0;
		}
		return stamp ? -ENOTSUP : 0;
	}
	size_t length = *end - start;
	uint8_t type = start[0] & 0xf;
	uint8_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(type);
	uint32_t random_hpc;
	uint32_t oldest_hpc;
	uint16_t oldest_sequence;

	if (!header_len || length < header_len || length + SECURITY_OVERHEAD > DECT_DATA_MAX_LEN) {
		return -EMSGSIZE;
	}
	if (stamp && type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *existing = peer_get(receiver, false);
	bool need_entropy = !hpc_persist_active &&
		(type == DECT_PHY_MAC_HEADER_TYPE_BEACON ?
			!beacon_initialized : !existing || !existing->link.initialized);

	k_spin_unlock(&security_lock, key);
	if (need_entropy) {
		if (k_is_in_isr() || stamp) {
			dect_phy_mac_stats_sec_gate(DECT_PHY_MAC_STATS_SEC_GATE_ENTROPY);
			return -EAGAIN;
		}
		/* Fallback when persistent storage is unavailable: start from CSPRNG entropy. */
		ret = sys_csrand_get(&random_hpc, sizeof(random_hpc));
		if (ret) {
			return ret;
		}
	} else {
		random_hpc = 0;
	}
	bool drain = type != DECT_PHY_MAC_HEADER_TYPE_BEACON &&
		     !association_request && !association_response &&
		     dect_phy_mac_harq_tx_oldest_counter(receiver, &oldest_hpc, &oldest_sequence);

	key = k_spin_lock(&security_lock);

	if (type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		if (!beacon_initialized && !need_entropy && !hpc_persist_active) {
			k_spin_unlock(&security_lock, key);
			return -ESTALE;
		}
		if (!beacon_initialized) {
			beacon_hpc = hpc_persist_active ? hpc_beacon_floor : random_hpc;
			beacon_initialized = true;
		}
		if (beacon_hpc == UINT32_MAX) {
			ret = -EOVERFLOW;
		} else {
			info = (struct dect_phy_mac_sec_info){
				.iv_type = DECT_PHY_MAC_SEC_ONE_TIME_HPC,
				.hpc = ++beacon_hpc,
			};
			dect_phy_mac_nonce_window_issue(&beacon_window, beacon_hpc, k_uptime_get(),
							nonce_age_ms);
			if (hpc_persist_active && !hpc_persist_pending &&
			    hpc_need_refill(beacon_hpc, hpc_beacon_ceiling)) {
				hpc_persist_pending = true;
				submit_persist = true;
			}
			ret = 0;
		}
		receiver = UINT32_MAX;
	} else {
		struct security_peer *peer = peer_get(receiver, true);

		if (!peer) {
			ret = -ENOSPC;
		} else if (drain &&
			   (gate = security_tx_counter_gate(&peer->link, oldest_hpc,
							     oldest_sequence)) !=
				   DECT_PHY_MAC_STATS_SEC_GATE_NONE) {
			ret = -EAGAIN;
		} else if (!peer->link.initialized && !need_entropy && !hpc_persist_active) {
			ret = -ESTALE;
		} else if (stamp && (!peer->link.initialized || peer->link.resync_needed)) {
			gate = DECT_PHY_MAC_STATS_SEC_GATE_RESYNC;
			ret = -EAGAIN;
		} else {
			if (!peer->link.initialized) {
				peer->link.hpc = hpc_persist_active ? hpc_link_floor : random_hpc;
				peer->link.initialized = true;
				peer->link.resync_needed = true;
			}
			if (association_response) {
				peer->link.tx_sequence = 0;
			}
			ret = next_epoch == UINT32_MAX &&
				(association_request || peer->link.resync_needed) ? -EOVERFLOW :
				dect_phy_mac_sec_tx_next(&peer->link, association_request,
							 &sequence, &info);
			if (!ret) {
				if (hpc_persist_active && peer->link.hpc > hpc_link_floor &&
				    peer->link.hpc - hpc_link_floor <= HPC_PERSIST_STEP) {
					hpc_link_floor = peer->link.hpc;
					if (!hpc_persist_pending &&
					    hpc_need_refill(hpc_link_floor, hpc_link_ceiling)) {
						hpc_persist_pending = true;
						submit_persist = true;
					}
				}
				resync = info.iv_type == DECT_PHY_MAC_SEC_RESYNC_HPC;
				if (resync) {
					peer->epoch = ++next_epoch;
				}
				if (association_request) {
					peer->association_nonce = info.hpc;
					peer->association_nonce_valid = true;
				}
				generation = peer->epoch;
				if (stamp) {
					*stamp = (struct dect_phy_mac_security_tx_stamp){
						.epoch = peer->epoch,
						.hpc = peer->link.hpc,
						.tx_sequence = peer->link.tx_sequence,
					};
				}
			}
		}
	}
	k_spin_unlock(&security_lock, key);
	if (submit_persist) {
		(void)k_work_submit(&hpc_persist_work);
	}
	if (ret) {
		if (ret == -EAGAIN) {
			dect_phy_mac_stats_sec_gate(gate);
		}
		return ret;
	}
	if (resync) {
		dect_phy_mac_harq_tx_flush(receiver);
		dect_phy_mac_harq_rx_reset(receiver);
		dect_phy_api_scheduler_th_stale_tx_cancel(receiver);
	}
	start[0] = (start[0] & 0xcf) | (DECT_PHY_MAC_SECURITY_USED_WITH_IE << 4);
	if (type != DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		uint16_t common = sys_get_be16(start + 1) & 0xf000;

		if (info.iv_type == DECT_PHY_MAC_SEC_RESYNC_HPC) {
			common |= BIT(12);
		}
		sys_put_be16(common | sequence, start + 1);
	}
	memmove(start + header_len + SECURITY_IE_LENGTH, start + header_len, length - header_len);
	start[header_len] =
		(DECT_PHY_MAC_EXT_8BIT_LEN << 6) | DECT_PHY_MAC_IE_TYPE_SECURITY_INFO_IE;
	start[header_len + 1] = DECT_PHY_MAC_SEC_INFO_SIZE;
	ret = dect_phy_mac_sec_info_encode(start + header_len + 2, &info);
	if (ret) {
		return ret;
	}
	ret = dect_phy_mac_sec_iv(iv, own_id, receiver, info.hpc, sequence);
	if (!ret) {
		ret = dect_phy_mac_sec_keyed_protect(
			start, length + SECURITY_OVERHEAD, header_len + SECURITY_IE_LENGTH,
			&security_keys, iv);
	}
	if (!ret) {
		if (generation && dect_phy_mac_security_epoch_get(receiver) != generation) {
			return -ESTALE;
		}
		*end += SECURITY_OVERHEAD;
		if (epoch) {
			*epoch = generation;
		}
	}
	return ret;
}

int dect_phy_mac_security_tx_epoch(uint32_t receiver, uint8_t *start, uint8_t **end,
				   bool association_request, bool association_response,
				   uint32_t *epoch)
{
	return security_tx(receiver, start, end, association_request, association_response,
			   epoch, NULL);
}

int dect_phy_mac_security_tx_prepare(uint32_t receiver, uint8_t *start, uint8_t **end,
				     struct dect_phy_mac_security_tx_stamp *stamp)
{
	if (!start || !end || !stamp) {
		return -EINVAL;
	}
	return security_tx(receiver, start, end, false, false, NULL, stamp);
}

bool dect_phy_mac_security_tx_is_latest(uint32_t receiver,
					const struct dect_phy_mac_security_tx_stamp *stamp)
{
	if (!stamp) {
		return false;
	}
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *peer = peer_get(receiver, false);
	/* Within an epoch, TX advances the sequence and RX only raises the HPC */
	bool latest = security_config.enabled && peer && peer->link.initialized &&
		      !peer->link.resync_needed && peer->epoch == stamp->epoch &&
		      peer->link.hpc == stamp->hpc &&
		      peer->link.tx_sequence == stamp->tx_sequence;

	k_spin_unlock(&security_lock, key);
	return latest;
}

static int sender_get(struct dect_phy_commmon_op_pdc_rcv_params *params,
		      const dect_phy_mac_type_header_t *type,
		      const dect_phy_mac_common_header_t *common, uint32_t *sender)
{
	uint16_t short_id = params->last_received_pcc_transmitter_short_rd_id;

	if (type->type != DECT_PHY_MAC_HEADER_TYPE_PDU) {
		*sender = common->transmitter_id;
		if (!*sender || *sender > 0xfffffffcU) {
			return -EINVAL;
		}
		return 0;
	}
	if (!dect_phy_mac_ft_assoc_long_rd_id_get(short_id, sender)) {
		return 0;
	}
	uint32_t ids[DECT_PHY_MAC_MAX_NEIGBORS];
	int count = dect_phy_mac_client_parent_ids_get(ids);

	for (int i = 0; i < count; i++) {
		if (dect_phy_mac_client_parent_matches(ids[i], short_id)) {
			*sender = ids[i];
			return 0;
		}
	}
	return -ENOENT;
}

int dect_phy_mac_security_rx(struct dect_phy_commmon_op_pdc_rcv_params *params)
{
	dect_phy_mac_type_header_t type;
	dect_phy_mac_common_header_t common = {0};
	struct dect_phy_mac_sec_info info;
	struct dect_phy_mac_sec_info *info_ptr = NULL;
	struct dect_phy_mac_sec_link snapshot = {0};
	uint32_t sender, receiver, hpc;
	uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE];
	int ret;

	if (params->security_checked) {
		return params->security_result;
	}
	params->security_checked = true;
	params->security_result = -EBADMSG;
	params->security_info_present = false;
	if (!dect_phy_mac_pdu_type_header_decode(params->data, params->data_length, &type) ||
	    !dect_phy_mac_pdu_common_header_decode(params->data + 1, params->data_length - 1,
						 &type, &common)) {
		return params->security_result;
	}
	if (!dect_phy_mac_security_enabled()) {
		params->security_result = type.security == DECT_PHY_MAC_SECURITY_NOT_USED ?
			0 : -EACCES;
		return params->security_result;
	}
	if (type.security != DECT_PHY_MAC_SECURITY_USED &&
	    type.security != DECT_PHY_MAC_SECURITY_USED_WITH_IE) {
		return params->security_result = -EACCES;
	}
	ret = sender_get(params, &type, &common, &sender);
	if (ret) {
		return params->security_result = ret;
	}
	bool beacon = type.type == DECT_PHY_MAC_HEADER_TYPE_BEACON;
	size_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(type.type);
	size_t clear_len = header_len;

	receiver = beacon || type.type == DECT_PHY_MAC_HEADER_TYPE_BROADCAST ?
		UINT32_MAX : own_id;
	if (type.type == DECT_PHY_MAC_HEADER_TYPE_UNICAST && common.receiver_id != own_id) {
		return params->security_result = -EADDRNOTAVAIL;
	}
	if (type.security == DECT_PHY_MAC_SECURITY_USED_WITH_IE) {
		dect_phy_mac_mux_header_t mux;

		if (params->data_length <= header_len + DECT_PHY_MAC_SEC_MIC_SIZE ||
		    !dect_phy_mac_pdu_mux_header_decode(
			    params->data + header_len,
			    params->data_length - header_len - DECT_PHY_MAC_SEC_MIC_SIZE, &mux) ||
		    mux.ie_type != DECT_PHY_MAC_IE_TYPE_SECURITY_INFO_IE ||
		    mux.mac_ext == DECT_PHY_MAC_EXT_SHORT_IE ||
		    mux.payload_length != DECT_PHY_MAC_SEC_INFO_SIZE ||
		    /* TODO R2-07: Only key index 0 is configured; no key set or update. */
		    dect_phy_mac_sec_info_decode(mux.payload_ptr, &info) || info.key_index != 0) {
			return params->security_result;
		}
		info_ptr = &info;
		clear_len = mux.payload_ptr - params->data + DECT_PHY_MAC_SEC_INFO_SIZE;
		hpc = info.hpc;
	} else if (beacon) {
		return params->security_result;
	}
	bool resync = info_ptr && info.iv_type == DECT_PHY_MAC_SEC_RESYNC_HPC && !beacon;
	bool has_token = false;
	uint32_t token = 0;
	enum resync_kind resync_kind = RESYNC_OTHER;
	k_spinlock_key_t key = k_spin_lock(&security_lock);
	struct security_peer *peer = peer_get(sender, false);
	uint32_t snapshot_epoch = peer ? peer->epoch : 0;

	if (peer) {
		snapshot = peer->link;
	}
	k_spin_unlock(&security_lock, key);
	if (!info_ptr) {
		ret = dect_phy_mac_sec_rx_hpc(&snapshot, common.seq_nbr, common.reset, &hpc);
		if (ret) {
			key = k_spin_lock(&security_lock);
			peer = peer_get(sender, false);
			if (peer && !beacon && peer->link.initialized) {
				peer->link.resync_needed = true;
			}
			k_spin_unlock(&security_lock, key);
			return params->security_result = ret;
		}
	}
	ret = dect_phy_mac_sec_iv(iv, sender, receiver, hpc, common.seq_nbr);
	if (!ret) {
		ret = dect_phy_mac_sec_keyed_unprotect(params->data, params->data_length,
						      clear_len, &security_keys, iv);
	}
	if (ret == -EBADMSG && !info_ptr) {
		/* The reference snapshots the link HPC before its own TX, including a wrap. */
		uint32_t candidates[] = {snapshot.hpc, snapshot.hpc ? snapshot.hpc - 1 : 0};

		for (int i = 0; i < ARRAY_SIZE(candidates) && ret == -EBADMSG; i++) {
			if (candidates[i] == hpc) {
				continue;
			}
			hpc = candidates[i];
			ret = dect_phy_mac_sec_iv(iv, sender, receiver, hpc, common.seq_nbr);
			if (!ret) {
				ret = dect_phy_mac_sec_keyed_unprotect(
					params->data, params->data_length, clear_len,
					&security_keys, iv);
			}
		}
	}
	if (ret) {
		if (ret == -EBADMSG) {
			atomic_inc(&mic_failures);
		}
		key = k_spin_lock(&security_lock);
		peer = peer_get(sender, false);
		if (peer && !beacon && peer->link.initialized) {
			peer->link.resync_needed = true;
		}
		k_spin_unlock(&security_lock, key);
		return params->security_result = ret;
	}
	if (resync && type.type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
		has_token = payload_access_token_get(
			params->data + clear_len,
			params->data_length - clear_len - DECT_PHY_MAC_SEC_MIC_SIZE, &token);
	}
	key = k_spin_lock(&security_lock);
	peer = peer_get(sender, false);
	if ((peer ? peer->epoch : 0) != snapshot_epoch) {
		k_spin_unlock(&security_lock, key);
		return params->security_result = -ESTALE;
	}
	if (info_ptr && info.iv_type != DECT_PHY_MAC_SEC_ONE_TIME_HPC &&
	    next_epoch == UINT32_MAX) {
		k_spin_unlock(&security_lock, key);
		return params->security_result = -EOVERFLOW;
	}
	peer = peer_get(sender, true);
	if (!peer) {
		ret = -ENOSPC;
	} else if (beacon) {
		ret = peer->beacon_valid && hpc <= peer->beacon_hpc ? -EALREADY : 0;
		if (!ret) {
			peer->beacon_hpc = hpc;
			peer->beacon_valid = true;
			if (info.iv_type == DECT_PHY_MAC_SEC_RESYNC_HPC) {
				peer->link.hpc = hpc;
				peer->link.initialized = true;
			}
		}
	} else {
		ret = resync ? resync_check_locked(peer, sender, hpc, has_token, token,
						   &resync_kind) : 0;
		if (!ret) {
			ret = dect_phy_mac_sec_rx_accept(&peer->link, hpc, common.seq_nbr,
							common.reset, info_ptr);
		}
		if (!ret && resync_kind == RESYNC_REQUEST) {
			request_record_save_locked(sender, token, hpc);
		} else if (!ret && resync_kind == RESYNC_RESPONSE) {
			/* The response is used once */
			peer->association_nonce_valid = false;
		}
	}
	if (!ret && info_ptr && info.iv_type != DECT_PHY_MAC_SEC_ONE_TIME_HPC) {
		peer->epoch = ++next_epoch;
	}
	k_spin_unlock(&security_lock, key);
	if (!ret && info_ptr && info.iv_type != DECT_PHY_MAC_SEC_ONE_TIME_HPC) {
		atomic_inc(&resynchronizations);
		dect_phy_mac_harq_tx_flush(sender);
		dect_phy_mac_harq_rx_reset(sender);
		dect_phy_api_scheduler_th_stale_tx_cancel(sender);
		dect_phy_mac_cluster_beacon_harq_tx_prepare();
	}
	if (ret == -EALREADY) {
		atomic_inc(&replay_drops);
	} else if (ret == 1) {
		atomic_inc(&duplicates);
	}
	if (ret >= 0) {
		size_t payload_len = params->data_length - clear_len - DECT_PHY_MAC_SEC_MIC_SIZE;

		params->security_info_present = info_ptr != NULL;
		params->security_info_hpc = hpc;
		memmove(params->data + header_len, params->data + clear_len, payload_len);
		params->data_length = header_len + payload_len;
	}
	params->security_result = ret;
	return ret;
}
