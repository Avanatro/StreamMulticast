/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "ObsServiceImport.hpp"

#include <string>

namespace smulti {

/**
 * Pure mapping from the three strings of OBS's streaming-service settings
 * (`service`, `server`, `key`) to an ObsServiceConfig. No OBS calls, so it
 * is unit-tested without libobs running.
 *
 * `server` "auto" or empty is resolved from the service name (Twitch,
 * YouTube, ...). Any other server passes through unchanged. Sets ok=false
 * with a user-facing error_message when the key is empty or the server
 * cannot be resolved. The key is never copied into an error message.
 */
ObsServiceConfig map_obs_service_settings(const std::string &service, const std::string &server,
                                          const std::string &key);

} // namespace smulti
