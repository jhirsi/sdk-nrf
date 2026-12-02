/*
 * Copyright (c) 2025 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_NET_L2_INTERNAL_H_
#define DECT_NET_L2_INTERNAL_H_

/* The application-core MAC supplies network-wide RD and broadcast routing. */
#define DECT_NET_L2_MAC_ROUTING IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE)

#ifdef __cplusplus
extern "C" {
#endif

struct dect_net_l2_association_data {
	bool in_use;
	uint32_t target_long_rd_id;

	bool local_ipv6_addr_set;
	struct in6_addr local_ipv6_addr;
	bool global_ipv6_addr_set;
	struct in6_addr global_ipv6_addr;
};

void dect_net_l2_status_info_fill_association_data(struct net_if *iface,
						   struct dect_status_info *status_info_out);
void dect_net_l2_status_info_fill_sink_data(struct net_if *iface,
					    struct dect_status_info *status_info_out);

#if defined(CONFIG_NET_L2_DECT_CVG)
void dect_net_l2_status_info_fill_cvg_data(struct net_if *iface,
					   struct dect_status_info *status_info_out);
#endif

void dect_net_l2_sink_ipv6_config_changed(struct net_if *iface,
					  struct dect_net_ipv6_prefix_config *ipv6_prefix_config);

/**
 * @brief True if @p addr is a global IPv6 address of a DECT child association.
 *
 * Used by the Ethernet sink border router ND proxy for NS target lookup.
 *
 * @param addr Global unicast address to test.
 * @return true if a child association has this GUA, false otherwise.
 */
bool dect_net_l2_child_global_ipv6_match(const struct in6_addr *addr);

/**
 * @brief net_pkt_filter rule callback variant of
 *        dect_net_l2_child_global_ipv6_match().
 *
 * Restricted to the net_pkt_filter rule callback path: the pkt_filter
 * framework evaluates rules with a k_spinlock held, so the implementation
 * cannot take associations_mutex and returns a best-effort result. A slot
 * mutation concurrent with this read may at most produce one false-negative
 * for the in-flight call; the peer's NS retransmission recovers in that case.
 *
 * Do not reuse from other call sites: write the lookup against the
 * mutex-guarded internal helpers instead.
 *
 * Internal to the DECT L2 implementation; not part of the public API surface.
 *
 * @param addr Address to test (must be a global unicast address).
 * @return true if @p addr matches the global IPv6 address of any currently
 *         associated DECT child, false otherwise.
 */
bool dect_net_l2_npf_child_global_ipv6_match(const struct in6_addr *addr);

/** Invoke @p cb for each associated child long RD ID (holds associations_mutex). */
typedef void (*dect_net_l2_child_visit_fn)(uint32_t child_long_rd_id, void *user_data);

void dect_net_l2_foreach_child(dect_net_l2_child_visit_fn cb, void *user_data);

/** Number of associated children (holds associations_mutex). */
unsigned int dect_net_l2_child_association_count(void);

/** True if @p target_long_rd_id is an associated parent or child (holds associations_mutex). */
bool dect_net_l2_association_peer_known(uint32_t target_long_rd_id);

/** True if @p target_long_rd_id is an associated child (FT topology). */
bool dect_net_l2_association_child_known(uint32_t target_long_rd_id);

/**
 * @brief Parent long RD ID for PT/PP devices on @p iface.
 *
 * @return true if a parent association exists and @p parent_long_rd_id_out is set.
 */
bool dect_net_l2_association_parent_long_rd_id(struct net_if *iface,
						 uint32_t *parent_long_rd_id_out);

/**
 * @brief Run @p fn on the PT parent association while holding associations_mutex.
 *
 * @return 0 if @p fn returned 0, -ENOENT if no parent, else @p fn's negative errno.
 */
int dect_net_l2_parent_association_locked(
	struct net_if *iface,
	int (*fn)(struct dect_net_l2_association_data *parent, struct net_if *iface, void *arg),
	void *arg);

/**
 * @brief Set up own addressing when a cluster was created without associations.
 *
 * A root FT is the sink of its network, so its addressing does not wait for the first child.
 */
void dect_net_l2_cluster_created(struct net_if *iface);

#ifdef __cplusplus
}
#endif

#endif /* DECT_NET_L2_INTERNAL_H_ */
