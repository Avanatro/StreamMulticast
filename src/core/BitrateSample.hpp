/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include <cstdint>
#include <optional>

namespace smulti {

/**
 * Pure bitrate sample from two byte-counter readings (OBS-free, no clock inside).
 *
 * Returns the average bitrate in kbps over `elapsed_sec`: (total - last) * 8 / elapsed / 1000.
 * Returns nullopt, i.e. "no sample", when the reading cannot be trusted:
 *   - last_bytes == 0       : first reading of a window, nothing to diff against
 *   - total_bytes < last_bytes : the output's byte counter restarted (a new connection after a
 *                              reconnect); an unsigned subtraction would underflow into a huge value
 *   - elapsed_sec <= 0      : no time passed, the rate would be infinite or negative
 *
 * A caller that sees nullopt while total_bytes < last_bytes should also drop its rolling window,
 * because the older samples describe a connection that no longer exists.
 */
std::optional<double> bitrate_kbps_sample(uint64_t last_bytes, uint64_t total_bytes, double elapsed_sec);

} // namespace smulti
