/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "ManualStart.hpp"

namespace smulti {

ManualStartDecision decide_manual_start(const Endpoint &ep, const std::vector<Endpoint> &running,
					const std::optional<StreamTarget> &main_target_if_live)
{
	if (!ep.enabled)
		return {false, DuplicateKind::None, {}};

	DuplicateResult dup = find_duplicate(ep, running, main_target_if_live);
	if (dup.kind != DuplicateKind::None)
		return {false, dup.kind, dup.other_name};

	return {true, DuplicateKind::None, {}};
}

bool should_start_on_enable(const Endpoint &ep, bool main_streaming)
{
	return ep.enabled && ep.linked_to_main && main_streaming;
}

} // namespace smulti
