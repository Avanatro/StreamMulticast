/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "Endpoint.hpp"

#include <cstdint>
#include <string>

namespace smulti::bitrate_yield {

/*
 * Yield-first bitrate policy. Pure and OBS-free: there is no clock inside, every
 * time is a parameter. The endpoint's configured video_bitrate_kbps is the single
 * source of truth; State::current_kbps is a session value and is never persisted.
 */

constexpr float kCongestedAt = 0.10f;       ///< congestion >= this counts as congested
constexpr float kClearBelow = 0.02f;        ///< congestion < this counts as clear (band in between is neutral)
constexpr int kCongestedSamples = 2;        ///< consecutive congested samples before a step down (1 s at 2 Hz)
constexpr int64_t kStepDownIntervalMs = 2000;
constexpr int64_t kRecoverAfterMs = 10000;  ///< continuous clear time before the first step up
constexpr int64_t kStepUpIntervalMs = 4000; ///< libobs DBR_INC_TIMER
constexpr int kFloorMinKbps = 500;

/** "No step taken yet": far enough in the past that the first step is never delayed, overflow-safe. */
constexpr int64_t kNeverMs = INT64_MIN / 2;

struct State {
	int current_kbps = 0; ///< 0 = not initialised; on_sample() starts at the configured bitrate
	int congested_samples = 0;
	int64_t last_change_ms = 0;
	int64_t clear_since_ms = -1; ///< -1 = not currently in a clear run
};

/** The policy only acts when yield_first is on and libobs DBR is NOT driving the bitrate. A config with
 *  both flags set is tolerated and reads as inactive; the endpoint is never normalised here. */
bool active(const Endpoint &ep);

/** min(configured, max(kFloorMinKbps, configured / 2)). */
int floor_kbps(int configured);

/** Start (or restart) a session at the configured bitrate. */
void reset(State &s, int configured);

/**
 * Feed one congestion sample (0..1 each). congestion = max(main, own).
 * Lowers by configured/5 after kCongestedSamples consecutive congested samples, at most every
 * kStepDownIntervalMs, never below floor_kbps(). Once congestion stays below kClearBelow for
 * kRecoverAfterMs, raises by configured/10 every kStepUpIntervalMs up to configured.
 * Returns the bitrate to use now (s.current_kbps), or 0 when `configured` is unusable (<= 0): callers
 * must then leave the encoder alone. Idempotent: call it every tick and compare the result with the
 * previous s.current_kbps to detect a change.
 */
int on_sample(State &s, int configured, float main_congestion, float own_congestion, int64_t now_ms);

/** Dialog hint. "" when there is nothing to say. */
std::string capability_note(bool encoder_has_dyn_cap, bool dynamic_bitrate, bool yield_first);

} // namespace smulti::bitrate_yield
