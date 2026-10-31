// A key that is absent from persisted data must deserialize to the documented
// make_default() value, not to the obs_data zero value (false / 0 / "").
#include "TestRunner.hpp"
#include "core/Endpoint.hpp"

#include <obs-data.h>

using smulti::Endpoint;

SMULTI_TEST(endpoint_missing_bools_deserialize_to_defaults)
{
	Endpoint def = Endpoint::make_default("x");
	obs_data_t *data = def.serialize();
	obs_data_erase(data, "enabled");
	obs_data_erase(data, "linked_to_main");

	Endpoint out = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_EQ(out.enabled, def.enabled);
	EXPECT_EQ(out.linked_to_main, def.linked_to_main);
}

SMULTI_TEST(endpoint_missing_numbers_deserialize_to_defaults)
{
	Endpoint def = Endpoint::make_default("x");
	obs_data_t *data = def.serialize();
	obs_data_erase(data, "keyframe_interval");
	obs_data_erase(data, "video_bitrate");
	obs_data_erase(data, "audio_bitrate");

	Endpoint out = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_EQ(out.keyframe_interval_sec, def.keyframe_interval_sec);
	EXPECT_EQ(out.video_bitrate_kbps, def.video_bitrate_kbps);
	EXPECT_EQ(out.audio_bitrate_kbps, def.audio_bitrate_kbps);
}

SMULTI_TEST(endpoint_present_false_is_kept_not_overridden_by_default)
{
	Endpoint ep = Endpoint::make_default("x");
	ep.enabled = false;
	ep.linked_to_main = false;
	obs_data_t *data = ep.serialize();
	Endpoint out = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_EQ(out.enabled, false);
	EXPECT_EQ(out.linked_to_main, false);
}

// Regression guards (lock current correct behaviour, not a known bug).
SMULTI_TEST(endpoint_missing_name_deserializes_to_default_name)
{
	Endpoint def = Endpoint::make_default();
	obs_data_t *data = Endpoint::make_default("x").serialize();
	obs_data_erase(data, "name");
	Endpoint out = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_EQ(out.name, def.name);
}

SMULTI_TEST(endpoint_missing_id_stays_empty)
{
	obs_data_t *data = Endpoint::make_default("x").serialize();
	obs_data_erase(data, "id");
	Endpoint out = Endpoint::deserialize(data);
	obs_data_release(data);

	EXPECT_TRUE(out.id.empty());
}

SMULTI_TEST(endpoint_bitrate_keys_missing_default_false)
{
	Endpoint plain;
	EXPECT_EQ(plain.dynamic_bitrate, false);
	EXPECT_EQ(plain.yield_first, false);
	EXPECT_EQ(Endpoint::make_default().dynamic_bitrate, false);
	EXPECT_EQ(Endpoint::make_default().yield_first, false);

	obs_data_t *data = obs_data_create();
	obs_data_set_string(data, "id", "abc");
	Endpoint ep = Endpoint::deserialize(data);
	obs_data_release(data);
	EXPECT_EQ(ep.dynamic_bitrate, false);
	EXPECT_EQ(ep.yield_first, false);

	/* Present false is kept, present true is read. */
	data = obs_data_create();
	obs_data_set_string(data, "id", "abc");
	obs_data_set_bool(data, "dynamic_bitrate", true);
	ep = Endpoint::deserialize(data);
	obs_data_release(data);
	EXPECT_EQ(ep.dynamic_bitrate, true);
	EXPECT_EQ(ep.yield_first, false);
}
