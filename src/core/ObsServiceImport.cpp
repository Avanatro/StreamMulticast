/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "ObsServiceImport.hpp"
#include "ObsServiceMapping.hpp"
#include "../plugin-support.h"

#include <obs.h>
#include <obs-frontend-api.h>

#include <string>

namespace smulti {

/* -----------------------------------------------------------------------
 * import_from_active_obs_profile
 *
 * Asks the running OBS for its streaming service instead of reading
 * %APPDATA%\obs-studio: a portable OBS (--portable) or a second install keeps
 * its config elsewhere, so the files under %APPDATA% can belong to a
 * different OBS than the one hosting this plugin.
 * ----------------------------------------------------------------------- */
ObsServiceConfig import_from_active_obs_profile()
{
	/* Borrowed pointer owned by OBS's main window: do not release. */
	obs_service_t *service = obs_frontend_get_streaming_service();
	if (!service) {
		ObsServiceConfig cfg;
		cfg.error_message = "OBS has no streaming service configured "
		                    "(set one up under Settings → Stream)";
		return cfg;
	}

	/* The caller owns the returned settings; the strings read from it are
	 * only valid until the release, so copy them first. */
	obs_data_t *settings = obs_service_get_settings(service);
	const char *svc    = settings ? obs_data_get_string(settings, "service") : nullptr;
	const char *server = settings ? obs_data_get_string(settings, "server") : nullptr;
	const char *key    = settings ? obs_data_get_string(settings, "key") : nullptr;

	ObsServiceConfig cfg = map_obs_service_settings(svc ? svc : "", server ? server : "",
	                                                key ? key : "");
	obs_data_release(settings);

	if (cfg.ok) {
		/* Never log the stream key. */
		obs_log(LOG_INFO,
		        "ObsServiceImport: imported '%s' from the running OBS profile (server=%s)",
		        cfg.service_name.c_str(), cfg.server_url.c_str());
	}
	return cfg;
}

} // namespace smulti
