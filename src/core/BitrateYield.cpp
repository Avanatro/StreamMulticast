/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "BitrateYield.hpp"

#include <algorithm>

namespace smulti::bitrate_yield {

bool active(const Endpoint &ep)
{
	return ep.yield_first && !ep.dynamic_bitrate;
}

int floor_kbps(int configured)
{
	return std::min(configured, std::max(kFloorMinKbps, configured / 2));
}

void reset(State &s, int configured)
{
	s.current_kbps = configured > 0 ? configured : 0;
	s.congested_samples = 0;
	s.last_change_ms = kNeverMs;
	s.clear_since_ms = -1;
}

namespace {
// A missing metric (NaN) carries no signal and counts as 0.
float sane(float v)
{
	return v == v ? v : 0.0f;
}
} // namespace

int on_sample(State &s, int configured, float main_congestion, float own_congestion, int64_t now_ms)
{
	if (configured <= 0) {
		reset(s, 0);
		return 0;
	}
	if (s.current_kbps <= 0)
		reset(s, configured);
	// The configured bitrate was lowered while a session runs: apply at once.
	if (s.current_kbps > configured)
		s.current_kbps = configured;

	const float congestion = std::max(sane(main_congestion), sane(own_congestion));
	const int floor = floor_kbps(configured);

	if (congestion >= kCongestedAt) {
		s.clear_since_ms = -1;
		if (s.congested_samples < kCongestedSamples)
			++s.congested_samples;
		if (s.congested_samples >= kCongestedSamples && s.current_kbps > floor &&
		    now_ms - s.last_change_ms >= kStepDownIntervalMs) {
			const int step = std::max(1, configured / 5);
			s.current_kbps = std::max(floor, s.current_kbps - step);
			s.last_change_ms = now_ms;
		}
	} else if (congestion < kClearBelow) {
		s.congested_samples = 0;
		if (s.clear_since_ms < 0)
			s.clear_since_ms = now_ms;
		if (s.current_kbps < configured && now_ms - s.clear_since_ms >= kRecoverAfterMs &&
		    now_ms - s.last_change_ms >= kStepUpIntervalMs) {
			const int step = std::max(1, configured / 10);
			s.current_kbps = std::min(configured, s.current_kbps + step);
			s.last_change_ms = now_ms;
		}
	} else {
		// Neutral band [kClearBelow, kCongestedAt): breaks both streaks, changes nothing.
		s.congested_samples = 0;
		s.clear_since_ms = -1;
	}
	return s.current_kbps;
}

std::string capability_note(bool encoder_has_dyn_cap, bool dynamic_bitrate, bool yield_first)
{
	if (!encoder_has_dyn_cap && (dynamic_bitrate || yield_first))
		return "The selected encoder cannot change its bitrate while live "
		       "(OBS_ENCODER_CAP_DYN_BITRATE missing), so dynamic bitrate and yield first have no effect.";
	if (dynamic_bitrate && yield_first)
		return "Yield first is ignored while dynamic bitrate is on: OBS then controls this output's bitrate.";
	return std::string();
}

} // namespace smulti::bitrate_yield
