/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "Endpoint.hpp"
#include "EndpointValidation.hpp"

#include <optional>
#include <string>
#include <vector>

namespace smulti {

/**
 * Pure selection of the endpoints that start together with the OBS main
 * stream. No OBS or Qt dependency, so it is unit-testable.
 *
 * An endpoint is selected only when it is enabled AND linked to the main
 * stream. Order of the input is preserved.
 */
std::vector<Endpoint> select_linked_for_start(const std::vector<Endpoint> &all);

/** An endpoint that was selected for start but skipped because it duplicates a target. */
struct SkippedStart {
	std::string name; ///< Endpoint name (never the stream key)
	DuplicateKind reason = DuplicateKind::None;
};

struct LinkedStartPlan {
	std::vector<Endpoint> to_start;
	std::vector<SkippedStart> skipped_duplicates;
	/** Active endpoints that stream to the OBS main target: the main stream wins, so they stop. */
	std::vector<Endpoint> to_stop;
};

/**
 * Like select_linked_for_start, but additionally drops endpoints that would
 * stream to the same server+key as the OBS main service or as an endpoint
 * earlier in the selection (the first one wins).
 *
 * `active_ids` are the endpoints whose output is running right now (a reconnecting one
 * included), for example started by hand with the per-endpoint Start button before the
 * main stream began. They are handled before the selection:
 *  - an active endpoint with the main service's server+key goes to `to_stop`;
 *  - every other active endpoint keeps its target: it is not started again, and a linked
 *    endpoint with the same target is skipped (reason OtherEndpoint) even when it is
 *    listed before the active one.
 */
LinkedStartPlan plan_linked_start(const std::vector<Endpoint> &all, const std::optional<StreamTarget> &main_target,
				  const std::vector<std::string> &active_ids);

} // namespace smulti
