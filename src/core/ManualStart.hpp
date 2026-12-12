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

/** Outcome of a user-requested start of one endpoint. */
struct ManualStartDecision {
	bool allowed = false;
	DuplicateKind duplicate = DuplicateKind::None; ///< Why it was refused (None for a disabled endpoint)
	std::string other_name;                        ///< Name of the other endpoint (OtherEndpoint only). Never the key.
};

/**
 * Pure decision for a Start click (and for start-on-enable). No OBS or Qt
 * dependency, so it is unit-testable.
 *
 * Refused when the endpoint is disabled (duplicate stays None), or when it would
 * stream to the same server+key as a running endpoint or as the OBS main stream.
 *
 * `running` is every endpoint whose output is active, a reconnecting one included
 * (it still owns its server+key); the endpoint itself is ignored by id.
 * `main_target_if_live` is the main service target ONLY while the main stream is
 * streaming (nullopt otherwise, so an idle main service never blocks a start).
 */
ManualStartDecision decide_manual_start(const Endpoint &ep, const std::vector<Endpoint> &running,
					const std::optional<StreamTarget> &main_target_if_live);

/**
 * Should enabling `ep` mid-stream start it at once? Only when it is enabled, linked
 * to the main stream and the main stream is streaming — an unlinked endpoint is
 * started by hand.
 */
bool should_start_on_enable(const Endpoint &ep, bool main_streaming);

} // namespace smulti
