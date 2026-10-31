// Pure item-action math for the vertical dock. No OBS calls.
#include "TestRunner.hpp"
#include "core/ItemActions.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace smulti;
using item_actions::BoundsType;
using preview_edit::Item;

static bool near(float a, float b, float tol = 0.01f) { return std::fabs(a - b) <= tol; }

static Item webcam()
{
	Item it;
	it.id = 7;
	it.pos = {100, 200};
	it.rot = 30;
	it.scale = {0.5f, 0.5f};
	it.source = {1280, 720};
	it.crop = {10, 20, 30, 40};
	return it;
}

SMULTI_TEST(item_actions_fit_canvas)
{
	const auto t = item_actions::fit_canvas(webcam(), {1080, 1920});
	EXPECT_TRUE(t.bounds_type == BoundsType::ScaleInner);
	EXPECT_TRUE(near(t.bounds.x, 1080) && near(t.bounds.y, 1920));
	EXPECT_TRUE(near(t.pos.x, 0) && near(t.pos.y, 0));
	EXPECT_TRUE(t.bounds_alignment == 0); // centred inside the bounds
	EXPECT_TRUE(near(t.rot, 0));
	EXPECT_EQ(t.crop.left, 10); // crop is kept, the bounds fit the cropped source
	EXPECT_EQ(t.crop.bottom, 40);
	// zero canvas: no bounds, nothing to fit into
	EXPECT_TRUE(item_actions::fit_canvas(webcam(), {0, 1920}).bounds_type == BoundsType::None);
}

SMULTI_TEST(item_actions_fill_canvas)
{
	const auto t = item_actions::fill_canvas(webcam(), {1080, 1920});
	EXPECT_TRUE(t.bounds_type == BoundsType::ScaleOuter);
	EXPECT_TRUE(near(t.bounds.x, 1080) && near(t.bounds.y, 1920));
	EXPECT_TRUE(near(t.pos.x, 0) && near(t.pos.y, 0));
	EXPECT_TRUE(t.bounds_alignment == 0);
	EXPECT_TRUE(near(t.rot, 0));
	EXPECT_EQ(t.crop.top, 20);
	EXPECT_TRUE(item_actions::fill_canvas(webcam(), {1080, 0}).bounds_type == BoundsType::None);
}

SMULTI_TEST(item_actions_reset)
{
	const auto t = item_actions::reset_transform();
	EXPECT_TRUE(near(t.scale.x, 1) && near(t.scale.y, 1));
	EXPECT_TRUE(near(t.pos.x, 0) && near(t.pos.y, 0));
	EXPECT_TRUE(t.bounds_type == BoundsType::None);
	EXPECT_TRUE(near(t.rot, 0));
	EXPECT_TRUE(t.crop.left == 0 && t.crop.top == 0 && t.crop.right == 0 && t.crop.bottom == 0);
	EXPECT_TRUE(t.alignment == (preview_edit::AlignLeft | preview_edit::AlignTop));
}

SMULTI_TEST(item_actions_center_h)
{
	Item it;
	it.pos = {0, 300};
	it.source = {400, 200};
	it.scale = {1, 1}; // box x 0..400
	auto p = item_actions::center_horizontally(it, {1080, 1920});
	EXPECT_TRUE(near(p.x, 340)); // 340..740, centre 540
	EXPECT_TRUE(near(p.y, 300)); // vertical untouched

	// bounds item, centre alignment: the pos is the box centre, so it moves to 540
	Item b;
	b.pos = {100, 50};
	b.alignment = 0;
	b.has_bounds = true;
	b.bounds = {200, 100};
	b.source = {10, 10};
	p = item_actions::center_horizontally(b, {1080, 1920});
	EXPECT_TRUE(near(p.x, 540) && near(p.y, 50));
}

SMULTI_TEST(item_actions_center_v)
{
	Item it;
	it.pos = {123, 0};
	it.source = {400, 200};
	it.scale = {1, 1}; // box y 0..200
	const auto p = item_actions::center_vertically(it, {1080, 1920});
	EXPECT_TRUE(near(p.y, 860)); // 860..1060, centre 960
	EXPECT_TRUE(near(p.x, 123));

	// rotated 90 degrees about the top-left: the extent is used, not the unrotated box
	Item r = it;
	r.rot = 90;
	r.pos = {500, 0}; // covers x 300..500, y 0..400
	const auto q = item_actions::center_vertically(r, {1080, 1920});
	EXPECT_TRUE(near(q.y, 760)); // 760..1160, centre 960
}

SMULTI_TEST(item_actions_unique_name)
{
	auto in = [](std::vector<std::string> existing) {
		return [existing](const std::string &n) {
			return std::find(existing.begin(), existing.end(), n) != existing.end();
		};
	};
	EXPECT_EQ(item_actions::unique_name("Webcam", in({})), std::string("Webcam"));
	EXPECT_EQ(item_actions::unique_name("Webcam", in({"Webcam"})), std::string("Webcam 2"));
	EXPECT_EQ(item_actions::unique_name("Webcam", in({"Webcam", "Webcam 2", "Webcam 4"})), std::string("Webcam 3"));
	EXPECT_EQ(item_actions::unique_name("Webcam", in({"webcam"})), std::string("Webcam")); // exact comparison
}

SMULTI_TEST(item_actions_unique_name_paren_suffix)
{
	const std::vector<std::string> existing{"Game", "Game (2)"};
	auto taken = [&](const std::string &n) { return std::find(existing.begin(), existing.end(), n) != existing.end(); };
	EXPECT_EQ(item_actions::unique_name("Game", taken, " (", ")"), std::string("Game (3)"));
	EXPECT_EQ(item_actions::unique_name("Other", taken, " (", ")"), std::string("Other"));
}

SMULTI_TEST(item_actions_unique_name_predicate_form)
{
	const std::vector<std::string> existing{"Scene", "Scene 2"};
	auto taken = [&](const std::string &n) { return std::find(existing.begin(), existing.end(), n) != existing.end(); };
	EXPECT_EQ(item_actions::unique_name("Scene", taken), std::string("Scene 3"));
	EXPECT_EQ(item_actions::unique_name("Free", taken), std::string("Free"));
	// Cap: everything taken -> the "new" fallback after the 9999 cap.
	auto all = [](const std::string &) { return true; };
	EXPECT_EQ(item_actions::unique_name("X", all), std::string("X new"));
	EXPECT_EQ(item_actions::unique_name("X", all, " (", ")"), std::string("X (new)"));
}

// ---- copy transform to the same source in other scenes ----

using item_actions::SceneItemRef;

static SceneItemRef ref(const char *scene_uuid, const char *scene_name, int64_t item, const char *source, bool locked = false)
{
	return SceneItemRef{scene_uuid, scene_name, item, source, locked};
}

SMULTI_TEST(item_actions_copy_transform_targets_other_scenes_with_source)
{
	const std::vector<SceneItemRef> c = {
		ref("u-gaming", "V Gaming", 1, "cam"),   ref("u-chat", "V Just Chatting", 4, "cam"),
		ref("u-dev", "V Dev/Coding", 9, "cam"),  ref("u-dev", "V Dev/Coding", 10, "other"),
		ref("u-brb", "V BRB", 2, "other"),
	};
	const auto plan = item_actions::plan_copy_transform("cam", "u-gaming", c);
	EXPECT_EQ(plan.targets.size(), size_t(2));
	// deterministic: by scene name
	EXPECT_EQ(plan.targets[0].scene_uuid, std::string("u-dev"));
	EXPECT_EQ(plan.targets[0].item_id, int64_t(9));
	EXPECT_EQ(plan.targets[1].scene_uuid, std::string("u-chat"));
	EXPECT_EQ(plan.targets[1].item_id, int64_t(4));
	EXPECT_TRUE(plan.skipped.empty()); // a scene without the source is neither target nor skipped
}

SMULTI_TEST(item_actions_copy_transform_skips_origin_scene)
{
	// the origin holds the source twice: still never a target and not reported either
	const std::vector<SceneItemRef> c = {ref("u-a", "A", 1, "cam"), ref("u-a", "A", 2, "cam")};
	const auto plan = item_actions::plan_copy_transform("cam", "u-a", c);
	EXPECT_TRUE(plan.targets.empty());
	EXPECT_TRUE(plan.skipped.empty());
}

SMULTI_TEST(item_actions_copy_transform_skips_duplicate_instances)
{
	const std::vector<SceneItemRef> c = {ref("u-a", "A", 1, "cam"), ref("u-b", "B", 5, "cam"),
					     ref("u-b", "B", 6, "cam"), ref("u-c", "C", 7, "cam")};
	const auto plan = item_actions::plan_copy_transform("cam", "u-a", c);
	EXPECT_EQ(plan.targets.size(), size_t(1));
	EXPECT_EQ(plan.targets[0].scene_uuid, std::string("u-c"));
	EXPECT_EQ(plan.skipped.size(), size_t(1));
	EXPECT_EQ(plan.skipped[0].scene_name, std::string("B"));
	EXPECT_EQ(plan.skipped[0].reason, std::string("source appears 2 times"));
}

SMULTI_TEST(item_actions_copy_transform_skips_locked)
{
	const std::vector<SceneItemRef> c = {ref("u-a", "A", 1, "cam"), ref("u-b", "V BRB", 5, "cam", true),
					     ref("u-c", "C", 7, "cam")};
	const auto plan = item_actions::plan_copy_transform("cam", "u-a", c);
	EXPECT_EQ(plan.targets.size(), size_t(1));
	EXPECT_EQ(plan.targets[0].scene_uuid, std::string("u-c"));
	EXPECT_EQ(plan.skipped.size(), size_t(1));
	EXPECT_EQ(plan.skipped[0].scene_name, std::string("V BRB"));
	EXPECT_EQ(plan.skipped[0].reason, std::string("locked"));
}

SMULTI_TEST(item_actions_copy_transform_matches_by_uuid_not_name)
{
	// same display name, different source: not a target; the real one has another name
	const std::vector<SceneItemRef> c = {ref("u-a", "A", 1, "cam-uuid"), ref("u-b", "B", 5, "other-uuid"),
					     ref("u-c", "C", 7, "cam-uuid")};
	const auto plan = item_actions::plan_copy_transform("cam-uuid", "u-a", c);
	EXPECT_EQ(plan.targets.size(), size_t(1));
	EXPECT_EQ(plan.targets[0].scene_uuid, std::string("u-c"));
	EXPECT_TRUE(item_actions::plan_copy_transform("", "u-a", c).targets.empty()); // empty uuid matches nothing
}

SMULTI_TEST(item_actions_copy_transform_no_targets_when_unique)
{
	const std::vector<SceneItemRef> c = {ref("u-a", "A", 1, "cam"), ref("u-b", "B", 5, "mic")};
	const auto plan = item_actions::plan_copy_transform("cam", "u-a", c);
	EXPECT_TRUE(plan.targets.empty());
	EXPECT_TRUE(plan.skipped.empty());
}

// --- plan_scene_layout (main 1920x1080 -> vertical 1080x1920) ---

namespace {
item_actions::SceneItemTransform full_screen_item(int64_t id = 1)
{
	item_actions::SceneItemTransform it;
	it.id = id;
	it.source = {1920, 1080};
	return it; // pos 0,0, scale 1, top-left alignment, no bounds, rot 0
}
const layout::Size kMain{1920, 1080};
const layout::Size kVert{1080, 1920};
} // namespace

SMULTI_TEST(item_actions_scene_layout_fit_letterboxes)
{
	const auto r = item_actions::plan_scene_layout({full_screen_item()}, kMain, kVert, item_actions::SceneLayout::Fit);
	EXPECT_EQ(r.size(), size_t(1));
	EXPECT_TRUE(near(r[0].t.scale.x, 0.5625f) && near(r[0].t.scale.y, 0.5625f));
	EXPECT_TRUE(near(r[0].t.pos.x, 0) && near(r[0].t.pos.y, 656.25f));
	EXPECT_TRUE(!r[0].trimmed);
}

SMULTI_TEST(item_actions_scene_layout_fill_covers)
{
	auto it = full_screen_item();
	it.t.crop = {3, 4, 5, 6};
	const auto r = item_actions::plan_scene_layout({it}, kMain, kVert, item_actions::SceneLayout::Fill);
	EXPECT_TRUE(near(r[0].t.scale.x, 1.7778f, 0.001f));
	EXPECT_TRUE(near(r[0].t.pos.x, -1166.67f) && near(r[0].t.pos.y, 0));
	EXPECT_EQ(r[0].t.crop.left, 3); // Fill never touches the crop
	EXPECT_EQ(r[0].t.crop.bottom, 6);
	EXPECT_TRUE(!r[0].trimmed);
}

SMULTI_TEST(item_actions_scene_layout_crop_trims_overflow)
{
	const auto r = item_actions::plan_scene_layout({full_screen_item()}, kMain, kVert, item_actions::SceneLayout::Crop);
	EXPECT_EQ(r[0].t.crop.left, 656);
	EXPECT_EQ(r[0].t.crop.right, 656);
	EXPECT_EQ(r[0].t.crop.top, 0);
	EXPECT_TRUE(near(r[0].t.pos.x, 0, 1.0f)); // within one source pixel of the canvas edge
	EXPECT_TRUE(near(r[0].t.scale.x, 1.7778f, 0.001f));
	const float right = r[0].t.pos.x + static_cast<float>(1920 - r[0].t.crop.left - r[0].t.crop.right) * r[0].t.scale.x;
	EXPECT_TRUE(near(right, 1080, 1.0f)); // right edge lands on the canvas edge as well
	EXPECT_TRUE(r[0].trimmed);
}

SMULTI_TEST(item_actions_scene_layout_keeps_relative_positions)
{
	auto a = full_screen_item(1);
	auto b = full_screen_item(2);
	a.t.pos = {200, 300};
	b.t.pos = {300, 300};
	for (auto mode : {item_actions::SceneLayout::Fit, item_actions::SceneLayout::Fill}) {
		const auto r = item_actions::plan_scene_layout({a, b}, kMain, kVert, mode);
		const float s = r[0].t.scale.x;
		EXPECT_TRUE(near(r[1].t.pos.x - r[0].t.pos.x, 100 * s));
		EXPECT_TRUE(near(r[1].t.pos.y - r[0].t.pos.y, 0));
	}
}

SMULTI_TEST(item_actions_scene_layout_crop_skips_rotated_and_bounds)
{
	auto rotated = full_screen_item(1);
	rotated.t.rot = 90;
	auto bounded = full_screen_item(2);
	bounded.t.bounds_type = item_actions::BoundsType::ScaleInner;
	bounded.t.bounds = {1920, 1080};
	bounded.t.bounds_alignment = 5;
	auto centred = full_screen_item(3);
	centred.t.alignment = 0; // centre alignment is not trimmed either
	const auto r =
		item_actions::plan_scene_layout({rotated, bounded, centred}, kMain, kVert, item_actions::SceneLayout::Crop);
	for (const auto &p : r) {
		EXPECT_TRUE(!p.trimmed);
		EXPECT_EQ(p.t.crop.left, 0);
		EXPECT_TRUE(near(p.t.scale.x, 1.7778f, 0.001f)); // placed like Fill
	}
	EXPECT_TRUE(near(r[0].t.rot, 90)); // rotation kept
	EXPECT_TRUE(near(r[1].t.bounds.x, 1920 * 1.77778f, 0.05f)); // bounds scaled with s
	EXPECT_TRUE(r[1].t.bounds_type == item_actions::BoundsType::ScaleInner);
	EXPECT_EQ(r[1].t.bounds_alignment, uint32_t(5));
	EXPECT_EQ(r[2].t.alignment, uint32_t(0));
}

SMULTI_TEST(item_actions_scene_layout_crop_keeps_inside_items)
{
	auto small = full_screen_item(1);
	small.source = {200, 100};
	small.t.pos = {960, 540}; // main centre; after Fill + offset it stays inside the vertical canvas
	const auto r = item_actions::plan_scene_layout({small}, kMain, kVert, item_actions::SceneLayout::Crop);
	EXPECT_TRUE(!r[0].trimmed);
	EXPECT_EQ(r[0].t.crop.left, 0);
	EXPECT_EQ(r[0].t.crop.right, 0);
}

SMULTI_TEST(item_actions_scene_layout_crop_grows_existing_crop)
{
	auto it = full_screen_item();
	it.t.crop = {100, 0, 0, 0};
	it.t.pos = {100, 0}; // item starts 100 px in, visible width 1820
	const auto r = item_actions::plan_scene_layout({it}, kMain, kVert, item_actions::SceneLayout::Crop);
	EXPECT_TRUE(r[0].trimmed);
	EXPECT_EQ(r[0].t.crop.left, 656); // 100 existing + 556 from the 988.9 px left overflow
	EXPECT_EQ(r[0].t.crop.right, 656);
	EXPECT_EQ(r[0].t.crop.top, 0);
	EXPECT_EQ(r[0].t.crop.bottom, 0);
	EXPECT_TRUE(near(r[0].t.pos.x, 0, 1.0f));
	const float right = r[0].t.pos.x + static_cast<float>(1920 - r[0].t.crop.left - r[0].t.crop.right) * r[0].t.scale.x;
	EXPECT_TRUE(near(right, 1080, 1.0f));
}

SMULTI_TEST(item_actions_scene_layout_crop_trims_vertical_overflow)
{
	// Portrait main composition into a landscape canvas: the VERTICAL axis overflows.
	auto it = full_screen_item();
	it.source = {1080, 1920};
	const layout::Size portrait{1080, 1920};
	const layout::Size landscape{1920, 1080};
	const auto r = item_actions::plan_scene_layout({it}, portrait, landscape, item_actions::SceneLayout::Crop);
	EXPECT_TRUE(r[0].trimmed);
	EXPECT_EQ(r[0].t.crop.top, 656);
	EXPECT_EQ(r[0].t.crop.bottom, 656);
	EXPECT_EQ(r[0].t.crop.left, 0);
	EXPECT_EQ(r[0].t.crop.right, 0);
	EXPECT_TRUE(near(r[0].t.pos.y, 0, 1.0f));
	EXPECT_TRUE(near(r[0].t.pos.x, 0));
	const float bottom = r[0].t.pos.y + static_cast<float>(1920 - r[0].t.crop.top - r[0].t.crop.bottom) * r[0].t.scale.y;
	EXPECT_TRUE(near(bottom, 1080, 1.0f));
}

SMULTI_TEST(item_actions_scene_layout_crop_skips_flipped)
{
	auto it = full_screen_item();
	it.t.scale = {-1, 1}; // mirrored: a negative scale is never trimmed
	const auto r = item_actions::plan_scene_layout({it}, kMain, kVert, item_actions::SceneLayout::Crop);
	EXPECT_TRUE(!r[0].trimmed);
	EXPECT_EQ(r[0].t.crop.left, 0);
	EXPECT_EQ(r[0].t.crop.right, 0);
	EXPECT_TRUE(near(r[0].t.scale.x, -1.7778f, 0.001f)); // placed like Fill
	EXPECT_TRUE(near(r[0].t.scale.y, 1.7778f, 0.001f));
}

SMULTI_TEST(item_actions_scene_layout_crop_item_outside_canvas_keeps_a_pixel)
{
	for (float x : {5000.0f, -5000.0f}) {
		auto it = full_screen_item();
		it.t.pos = {x, 0};
		const auto r = item_actions::plan_scene_layout({it}, kMain, kVert, item_actions::SceneLayout::Crop);
		EXPECT_TRUE(r[0].trimmed);
		EXPECT_TRUE(r[0].t.crop.left + r[0].t.crop.right <= 1919); // at least one source px stays
		EXPECT_TRUE(r[0].t.crop.left >= 0 && r[0].t.crop.right >= 0);
	}
}

SMULTI_TEST(item_actions_scene_layout_crop_extreme_position_is_total)
{
	for (float x : {1e10f, -1e10f, 1e30f, -1e30f}) {
		auto it = full_screen_item();
		it.t.pos = {x, x};
		const auto r = item_actions::plan_scene_layout({it}, kMain, kVert, item_actions::SceneLayout::Crop);
		EXPECT_TRUE(r[0].t.crop.left >= 0 && r[0].t.crop.right >= 0);
		EXPECT_TRUE(r[0].t.crop.top >= 0 && r[0].t.crop.bottom >= 0);
		EXPECT_TRUE(r[0].t.crop.left + r[0].t.crop.right <= 1919);
		EXPECT_TRUE(r[0].t.crop.top + r[0].t.crop.bottom <= 1079);
	}
}

SMULTI_TEST(item_actions_scene_layout_zero_canvas_identity)
{
	auto it = full_screen_item();
	it.t.pos = {12, 34};
	it.t.scale = {2, 3};
	for (auto mode : {item_actions::SceneLayout::Fit, item_actions::SceneLayout::Fill, item_actions::SceneLayout::Crop}) {
		for (const auto &sizes : {std::pair<layout::Size, layout::Size>{{0, 1080}, kVert},
					  std::pair<layout::Size, layout::Size>{kMain, {1080, 0}}}) {
			const auto r = item_actions::plan_scene_layout({it}, sizes.first, sizes.second, mode);
			EXPECT_EQ(r.size(), size_t(1));
			EXPECT_TRUE(near(r[0].t.pos.x, 12) && near(r[0].t.pos.y, 34));
			EXPECT_TRUE(near(r[0].t.scale.x, 2) && near(r[0].t.scale.y, 3));
			EXPECT_TRUE(!r[0].trimmed);
		}
	}
}
