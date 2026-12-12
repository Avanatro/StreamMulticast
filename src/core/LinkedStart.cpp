/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "LinkedStart.hpp"

#include <algorithm>
#include <utility>

namespace smulti {

std::vector<Endpoint> select_linked_for_start(const std::vector<Endpoint> &all)
{
	std::vector<Endpoint> out;
	for (const auto &ep : all) {
		if (ep.enabled && ep.linked_to_main)
			out.push_back(ep);
	}
	return out;
}

LinkedStartPlan plan_linked_start(const std::vector<Endpoint> &all, const std::optional<StreamTarget> &main_target,
				  const std::vector<std::string> &active_ids)
{
	const auto is_active = [&](const Endpoint &ep) {
		return std::find(active_ids.begin(), active_ids.end(), ep.id) != active_ids.end();
	};

	LinkedStartPlan plan;

	/* Targets that are taken: running endpoints that keep streaming, then every endpoint accepted
	 * for start below (the first one wins). The main service is passed to find_duplicate separately. */
	std::vector<Endpoint> claimed;
	for (const auto &ep : all) {
		if (!is_active(ep))
			continue;
		if (main_target && is_duplicate_target(StreamTarget{ep.server_url, ep.stream_key}, *main_target)) {
			plan.to_stop.push_back(ep); // the main stream wins; it no longer claims anything
			continue;
		}
		Endpoint running = ep;
		running.enabled = true; // find_duplicate ignores disabled endpoints, a running one still owns its target
		claimed.push_back(std::move(running));
	}

	for (const auto &ep : select_linked_for_start(all)) {
		if (is_active(ep))
			continue; // already running (kept above) or being stopped: never started a second time
		DuplicateResult dup = find_duplicate(ep, claimed, main_target);
		if (dup.kind != DuplicateKind::None) {
			plan.skipped_duplicates.push_back({ep.name, dup.kind});
		} else {
			plan.to_start.push_back(ep);
			claimed.push_back(ep);
		}
	}
	return plan;
}

} // namespace smulti
