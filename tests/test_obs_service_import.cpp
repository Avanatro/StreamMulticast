// Pure mapping from OBS's streaming-service settings (service, server, key) to
// an ObsServiceConfig. No OBS calls: the running-OBS fetch is a thin wrapper.
#include "TestRunner.hpp"
#include "core/ObsServiceMapping.hpp"

#include <string>

using smulti::map_obs_service_settings;
using smulti::ObsServiceConfig;

SMULTI_TEST(obs_import_twitch_auto_resolves_server)
{
	ObsServiceConfig cfg = map_obs_service_settings("Twitch", "auto", "live_123_abc");
	EXPECT_TRUE(cfg.ok);
	EXPECT_EQ(cfg.service_name, "Twitch");
	EXPECT_EQ(cfg.server_url, "rtmp://live.twitch.tv/app");
	EXPECT_EQ(cfg.stream_key, "live_123_abc");
	EXPECT_EQ(cfg.error_message, "");
}

SMULTI_TEST(obs_import_empty_server_resolves_like_auto)
{
	ObsServiceConfig cfg = map_obs_service_settings("YouTube - RTMPS", "", "abcd-efgh");
	EXPECT_TRUE(cfg.ok);
	EXPECT_EQ(cfg.server_url, "rtmps://a.rtmps.youtube.com/live2");
}

SMULTI_TEST(obs_import_explicit_server_passes_through)
{
	ObsServiceConfig cfg = map_obs_service_settings("Twitch", "rtmp://ingest.example.tv/app", "k1");
	EXPECT_TRUE(cfg.ok);
	EXPECT_EQ(cfg.server_url, "rtmp://ingest.example.tv/app");
}

SMULTI_TEST(obs_import_custom_service_without_name_passes_through)
{
	// OBS's "Custom..." service type has no `service` setting at all.
	ObsServiceConfig cfg = map_obs_service_settings("", "rtmp://my.host/live", "secret");
	EXPECT_TRUE(cfg.ok);
	EXPECT_EQ(cfg.service_name, "");
	EXPECT_EQ(cfg.server_url, "rtmp://my.host/live");
	EXPECT_EQ(cfg.stream_key, "secret");
}

SMULTI_TEST(obs_import_empty_key_is_an_error)
{
	ObsServiceConfig cfg = map_obs_service_settings("Twitch", "auto", "");
	EXPECT_TRUE(!cfg.ok);
	EXPECT_TRUE(cfg.error_message.find("No stream key") != std::string::npos);
}

SMULTI_TEST(obs_import_unknown_service_with_auto_server_is_an_error)
{
	ObsServiceConfig cfg = map_obs_service_settings("SomeNewPlatform", "auto", "k1");
	EXPECT_TRUE(!cfg.ok);
	EXPECT_TRUE(cfg.error_message.find("Unknown service 'SomeNewPlatform'") != std::string::npos);
}

SMULTI_TEST(obs_import_nothing_configured_reports_the_missing_key)
{
	ObsServiceConfig cfg = map_obs_service_settings("", "", "");
	EXPECT_TRUE(!cfg.ok);
	EXPECT_TRUE(cfg.error_message.find("No stream key") != std::string::npos);
}

SMULTI_TEST(obs_import_error_message_never_contains_the_key)
{
	const std::string key = "live_super_secret_key_42";
	ObsServiceConfig cfg = map_obs_service_settings("SomeNewPlatform", "auto", key);
	EXPECT_TRUE(!cfg.ok);
	EXPECT_TRUE(cfg.error_message.find(key) == std::string::npos);
}
