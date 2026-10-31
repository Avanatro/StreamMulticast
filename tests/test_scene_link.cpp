// Linked scene switching: main program scene -> vertical canvas scene (pure resolution).
#include "TestRunner.hpp"
#include "core/SceneLink.hpp"

#include <obs-data.h>

using smulti::SceneLinkSettings;

static bool is_keep(const std::optional<std::string> &r)
{
	return !r.has_value();
}

SMULTI_TEST(scene_link_default_prefers_v_prefix)
{
	SceneLinkSettings s;
	auto r = smulti::resolve_linked_scene("Gaming", s, {"V Gaming", "Gaming"});
	EXPECT_TRUE(r.has_value());
	EXPECT_EQ(r.value_or(""), "V Gaming");
}

SMULTI_TEST(scene_link_default_exact_name_fallback)
{
	SceneLinkSettings s;
	auto r = smulti::resolve_linked_scene("Gaming", s, {"Gaming"});
	EXPECT_EQ(r.value_or("<keep>"), "Gaming");
}

SMULTI_TEST(scene_link_no_match_keeps_current)
{
	SceneLinkSettings s;
	EXPECT_TRUE(is_keep(smulti::resolve_linked_scene("Starting Soon", s, {"V Gaming"})));
}

SMULTI_TEST(scene_link_explicit_overrides_default)
{
	SceneLinkSettings s;
	s.explicit_map["Gaming"] = "V BRB";
	auto r = smulti::resolve_linked_scene("Gaming", s, {"V Gaming", "V BRB"});
	EXPECT_EQ(r.value_or("<keep>"), "V BRB");
}

SMULTI_TEST(scene_link_explicit_keep)
{
	SceneLinkSettings s;
	s.explicit_map["Gaming"] = "";
	EXPECT_TRUE(is_keep(smulti::resolve_linked_scene("Gaming", s, {"V Gaming"})));
}

SMULTI_TEST(scene_link_explicit_missing_falls_back)
{
	SceneLinkSettings s;
	s.explicit_map["Gaming"] = "V Deleted";
	auto r = smulti::resolve_linked_scene("Gaming", s, {"V Gaming"});
	EXPECT_EQ(r.value_or("<keep>"), "V Gaming");
}

SMULTI_TEST(scene_link_disabled_never_switches)
{
	SceneLinkSettings s;
	s.enabled = false;
	s.explicit_map["Gaming"] = "V BRB";
	EXPECT_TRUE(is_keep(smulti::resolve_linked_scene("Gaming", s, {"V Gaming", "V BRB"})));
	EXPECT_TRUE(is_keep(smulti::resolve_linked_scene("Other", s, {"V Other"})));
}

SMULTI_TEST(scene_link_rename_migrates_key_and_value)
{
	SceneLinkSettings s;
	s.explicit_map["Gaming"] = "V BRB";
	s.explicit_map["Chat"] = "V Gaming";
	EXPECT_TRUE(smulti::rename_scene_in_links(s, "Gaming", "Games"));
	EXPECT_EQ(s.explicit_map.count("Gaming"), static_cast<size_t>(0));
	EXPECT_EQ(s.explicit_map["Games"], "V BRB");
	EXPECT_TRUE(smulti::rename_scene_in_links(s, "V BRB", "V Break"));
	EXPECT_EQ(s.explicit_map["Games"], "V Break");
	EXPECT_TRUE(!smulti::rename_scene_in_links(s, "Nothing", "Else"));
}

SMULTI_TEST(scene_link_save_load_roundtrip)
{
	SceneLinkSettings s;
	s.enabled = false;
	s.explicit_map["Gaming"] = "V BRB";
	s.explicit_map["BRB"] = "";

	obs_data_t *data = obs_data_create();
	smulti::scene_link_save(data, s);
	SceneLinkSettings back = smulti::scene_link_load(data);
	obs_data_release(data);

	EXPECT_EQ(back.enabled, false);
	EXPECT_TRUE(back.explicit_map == s.explicit_map);
}

SMULTI_TEST(scene_link_load_defaults_when_keys_missing)
{
	obs_data_t *data = obs_data_create();
	SceneLinkSettings back = smulti::scene_link_load(data);
	obs_data_release(data);
	EXPECT_EQ(back.enabled, true);
	EXPECT_TRUE(back.explicit_map.empty());
}

SMULTI_TEST(scene_link_ignores_removed_wait_stinger_key)
{
	/* The "wait for stinger transition point" option is gone (TASK-31): a saved key is ignored and not
	 * written back. */
	obs_data_t *data = obs_data_create();
	obs_data_set_bool(data, "streammulticast_vertical_link_wait_stinger", true);
	obs_data_set_bool(data, smulti::kSceneLinkEnabledKey, false);
	SceneLinkSettings back = smulti::scene_link_load(data);
	obs_data_release(data);
	EXPECT_EQ(back.enabled, false);

	obs_data_t *out = obs_data_create();
	smulti::scene_link_save(out, back);
	EXPECT_EQ(obs_data_has_user_value(out, "streammulticast_vertical_link_wait_stinger"), false);
	obs_data_release(out);
}

SMULTI_TEST(scene_link_catch_up_skips_started_transition)
{
	/* SCENE_CHANGED arrives at the END of the main transition. When the vertical transition already started
	 * towards the linked scene at transition_start (its destination counts as active), the catch-up must not
	 * switch again (TASK-31 fix round 3: the start hook never fired, only this fallback did). */
	EXPECT_EQ(smulti::scene_changed_needs_catch_up(std::string("V Just Chatting"), "V Just Chatting"), false);
	EXPECT_EQ(smulti::scene_changed_needs_catch_up(std::string("V Just Chatting"), "V Gaming"), true);
	EXPECT_EQ(smulti::scene_changed_needs_catch_up(std::string("V Gaming"), ""), true);
	EXPECT_EQ(smulti::scene_changed_needs_catch_up(std::nullopt, "V Gaming"), false);
}

// ---- link gaps (main scenes without a usable vertical partner) ----

using smulti::LinkGap;

SMULTI_TEST(scene_link_gap_auto_hit_not_flagged)
{
	SceneLinkSettings s;
	const auto rows = smulti::find_link_gaps({"Game"}, s, {"V Game"});
	EXPECT_EQ(rows.size(), static_cast<size_t>(1));
	EXPECT_EQ(rows[0].main_scene, "Game");
	EXPECT_TRUE(rows[0].gap == LinkGap::None);
}

SMULTI_TEST(scene_link_gap_auto_miss_flagged)
{
	SceneLinkSettings s;
	const auto rows = smulti::find_link_gaps({"Game", "Chat"}, s, {"V Game"});
	EXPECT_EQ(rows.size(), static_cast<size_t>(2));
	EXPECT_EQ(rows[0].main_scene, "Game"); // input order kept
	EXPECT_TRUE(rows[0].gap == LinkGap::None);
	EXPECT_EQ(rows[1].main_scene, "Chat");
	EXPECT_TRUE(rows[1].gap == LinkGap::AutoMiss);
}

SMULTI_TEST(scene_link_gap_explicit_keep_not_flagged)
{
	SceneLinkSettings s;
	s.explicit_map["Chat"] = "";
	const auto rows = smulti::find_link_gaps({"Chat"}, s, {});
	EXPECT_EQ(rows.size(), static_cast<size_t>(1));
	EXPECT_TRUE(rows[0].gap == LinkGap::None);
}

SMULTI_TEST(scene_link_gap_missing_target_flagged)
{
	SceneLinkSettings s;
	s.explicit_map["Game"] = "V Old";
	const auto rows = smulti::find_link_gaps({"Game"}, s, {"V Other"});
	EXPECT_EQ(rows.size(), static_cast<size_t>(1));
	EXPECT_TRUE(rows[0].gap == LinkGap::MissingTarget);
}

SMULTI_TEST(scene_link_gap_missing_target_with_auto_partner_still_flagged)
{
	SceneLinkSettings s;
	s.explicit_map["Game"] = "V Old";
	const auto rows = smulti::find_link_gaps({"Game"}, s, {"V Game"}); // default rule would find "V Game"
	EXPECT_EQ(rows.size(), static_cast<size_t>(1));
	EXPECT_TRUE(rows[0].gap == LinkGap::MissingTarget);
}

SMULTI_TEST(scene_link_gap_explicit_existing_target_not_flagged)
{
	SceneLinkSettings s;
	s.explicit_map["Game"] = "V BRB";
	const auto rows = smulti::find_link_gaps({"Game"}, s, {"V BRB"});
	EXPECT_EQ(rows.size(), static_cast<size_t>(1));
	EXPECT_TRUE(rows[0].gap == LinkGap::None);
}

SMULTI_TEST(scene_link_gap_disabled_flags_nothing)
{
	SceneLinkSettings s;
	s.enabled = false;
	s.explicit_map["Game"] = "V Old";
	const auto rows = smulti::find_link_gaps({"Game", "Chat"}, s, {});
	EXPECT_EQ(rows.size(), static_cast<size_t>(2));
	EXPECT_TRUE(rows[0].gap == LinkGap::None);
	EXPECT_TRUE(rows[1].gap == LinkGap::None);
}
