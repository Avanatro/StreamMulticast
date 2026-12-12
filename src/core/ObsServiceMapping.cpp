/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "ObsServiceMapping.hpp"

namespace smulti {

/* -----------------------------------------------------------------------
 * Known service → RTMP URL mapping
 *
 * OBS's rtmp-services plugin ships a full services.json (~50 platforms),
 * but for v1.0.6 we hardcode the major ones to avoid having to parse
 * OBS's data folder.  Unknown services fall through with an error.
 *
 * Servers are taken from OBS's services.json (rtmp_common service type)
 * as of OBS 31.x.
 * ----------------------------------------------------------------------- */
static std::string resolve_service_server(const std::string &service_name)
{
	if (service_name == "Twitch")
		return "rtmp://live.twitch.tv/app";
	if (service_name == "YouTube - HLS")
		return "rtmps://a.rtmps.youtube.com/live2";
	if (service_name == "YouTube - RTMPS")
		return "rtmps://a.rtmps.youtube.com/live2";
	if (service_name == "Facebook Live")
		return "rtmps://live-api-s.facebook.com:443/rtmp";
	if (service_name == "Kick")
		return "rtmps://fa723fc1b171.global-contribute.live-video.net/app";
	if (service_name == "Trovo")
		return "rtmp://livepush.trovo.live/push";
	if (service_name == "Restream.io - RTMP")
		return "rtmp://live.restream.io/live";
	return {};
}

ObsServiceConfig map_obs_service_settings(const std::string &service, const std::string &server,
                                          const std::string &key)
{
	ObsServiceConfig cfg;
	cfg.service_name = service;
	cfg.server_url   = server;
	cfg.stream_key   = key;

	/* "auto" / empty server: resolve via service-name → RTMP-URL map */
	if (cfg.server_url == "auto" || cfg.server_url.empty()) {
		std::string resolved = resolve_service_server(cfg.service_name);
		if (!resolved.empty()) {
			cfg.server_url = resolved;
		}
	}

	if (cfg.stream_key.empty()) {
		cfg.error_message = "No stream key in the running OBS profile "
		                    "(have you connected an account in OBS?)";
		return cfg;
	}
	if (cfg.server_url.empty() || cfg.server_url == "auto") {
		cfg.error_message = "Unknown service '" + cfg.service_name +
		                    "' — please enter the server URL manually";
		return cfg;
	}

	cfg.ok = true;
	return cfg;
}

} // namespace smulti
