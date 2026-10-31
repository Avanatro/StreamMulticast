// Harness smoke test: exercises Endpoint serialization using only obs_data
// (libobs util), no obs_startup, no frontend, no Qt.
#include "TestRunner.hpp"
#include "core/Endpoint.hpp"

#include <obs-data.h>

using smulti::Endpoint;

SMULTI_TEST(endpoint_roundtrip_preserves_all_fields)
{
	Endpoint ep = Endpoint::make_default("Twitch Main");
	ep.server_url = "rtmp://live.example.com/app";
	ep.stream_key = "k";
	ep.video_bitrate_kbps = 4500;
	ep.enabled = false;
	ep.linked_to_main = false;
	ep.sort_order = 3;

	obs_data_t *data = ep.serialize();
	Endpoint out = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_EQ(out.id, ep.id);
	EXPECT_EQ(out.name, ep.name);
	EXPECT_EQ(out.server_url, ep.server_url);
	EXPECT_EQ(out.stream_key, ep.stream_key);
	EXPECT_EQ(out.video_bitrate_kbps, 4500);
	EXPECT_EQ(out.enabled, false);
	EXPECT_EQ(out.linked_to_main, false);
	EXPECT_EQ(out.sort_order, 3);
}

SMULTI_TEST(endpoint_bitrate_keys_roundtrip)
{
	Endpoint ep = Endpoint::make_default("Bitrate keys");
	EXPECT_EQ(ep.dynamic_bitrate, false);
	EXPECT_EQ(ep.yield_first, false);
	ep.dynamic_bitrate = true;
	ep.yield_first = true;

	obs_data_t *data = ep.serialize();
	EXPECT_EQ(obs_data_get_bool(data, "dynamic_bitrate"), true);
	EXPECT_EQ(obs_data_get_bool(data, "yield_first"), true);
	Endpoint out = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_EQ(out.dynamic_bitrate, true);
	EXPECT_EQ(out.yield_first, true);

	/* Each key is independent. */
	ep.yield_first = false;
	data = ep.serialize();
	out = Endpoint::deserialize(data);
	obs_data_release(data);
	EXPECT_EQ(out.dynamic_bitrate, true);
	EXPECT_EQ(out.yield_first, false);
}

SMULTI_TEST(endpoint_v110_fixture_loads_bitrate_keys_false)
{
	obs_data_t *data = obs_data_create_from_json_file(SMULTI_TEST_FIXTURE_DIR "/endpoint_v1_1_0.json");
	EXPECT_TRUE(data != nullptr);
	if (!data)
		return;
	EXPECT_EQ(obs_data_has_user_value(data, "dynamic_bitrate"), false);
	EXPECT_EQ(obs_data_has_user_value(data, "yield_first"), false);
	Endpoint ep = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_EQ(ep.dynamic_bitrate, false);
	EXPECT_EQ(ep.yield_first, false);
	EXPECT_EQ(ep.id, std::string("11111111-2222-4333-8444-555555555555"));
	EXPECT_EQ(ep.name, std::string("Fixture v1.1.0 endpoint"));
	EXPECT_EQ(ep.server_url, std::string("rtmp://live.example.com/app"));
	EXPECT_EQ(ep.stream_key, std::string("FIXTURE-NOT-A-KEY-v110-endpoint"));
	EXPECT_EQ(static_cast<int>(ep.encoder_backend), 1);
	EXPECT_EQ(ep.video_bitrate_kbps, 4500);
	EXPECT_EQ(ep.keyframe_interval_sec, 3);
	EXPECT_EQ(ep.audio_bitrate_kbps, 128);
	EXPECT_EQ(ep.canvas_name, std::string("StreamMulticast Vertical"));
	EXPECT_EQ(ep.enabled, true);
	EXPECT_EQ(ep.linked_to_main, false);
	EXPECT_EQ(ep.sort_order, 2);
}
