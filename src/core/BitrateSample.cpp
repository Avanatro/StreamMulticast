/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "BitrateSample.hpp"

namespace smulti {

std::optional<double> bitrate_kbps_sample(uint64_t last_bytes, uint64_t total_bytes, double elapsed_sec)
{
	if (last_bytes == 0 || total_bytes < last_bytes || !(elapsed_sec > 0.0))
		return std::nullopt;
	return (static_cast<double>(total_bytes - last_bytes) * 8.0) / elapsed_sec / 1000.0;
}

} // namespace smulti
