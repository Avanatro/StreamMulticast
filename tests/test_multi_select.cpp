// Pure multi-select core for the vertical preview. No OBS calls.
#include "TestRunner.hpp"
#include "core/MultiSelect.hpp"
#include "core/LockPolicy.hpp"
#include "core/UndoStack.hpp"

#include <cmath>
#include <vector>

using namespace smulti;
using preview_edit::Item;
using preview_edit::Vec2;

static Item box(int64_t id, float x, float y, bool visible = true, bool locked = false)
{
	Item it;
	it.id = id;
	it.visible = visible;
	it.locked = locked;
	it.pos = {x, y};
	it.source = {100, 100};
	return it;
}

static item_actions::Transform transform_of(const Item &it)
{
	item_actions::Transform t;
	t.pos = it.pos;
	t.rot = it.rot;
	t.scale = it.scale;
	t.alignment = it.alignment;
	return t;
}

static bool near(float a, float b)
{
	return std::fabs(a - b) < 1e-4f;
}

SMULTI_TEST(multi_select_toggle_adds_and_removes)
{
	std::vector<int64_t> sel = {3, 5};
	sel = multi_select::toggle(sel, 9); // added at the end
	EXPECT_EQ(sel.size(), size_t(3));
	EXPECT_EQ(sel[2], int64_t(9));
	sel = multi_select::toggle(sel, 3); // removed, order of the rest kept
	EXPECT_EQ(sel.size(), size_t(2));
	EXPECT_EQ(sel[0], int64_t(5));
	EXPECT_EQ(sel[1], int64_t(9));
	// the input is not modified
	const std::vector<int64_t> before = {1, 2};
	(void)multi_select::toggle(before, 2);
	EXPECT_EQ(before.size(), size_t(2));
}

SMULTI_TEST(multi_select_toggle_ignores_id_zero)
{
	const std::vector<int64_t> sel = {4};
	const auto out = multi_select::toggle(sel, 0);
	EXPECT_EQ(out.size(), size_t(1));
	EXPECT_EQ(out[0], int64_t(4));
	EXPECT_TRUE(multi_select::toggle({}, 0).empty());
}

SMULTI_TEST(multi_select_rubber_band_hits_intersecting_visible)
{
	const std::vector<Item> items = {
		box(1, 0, 0),               // 0..100
		box(2, 150, 0),             // 150..250, outside the band
		box(3, 60, 60),             // 60..160 overlaps the band corner
		box(4, 20, 20, false),      // hidden: excluded
		box(5, 10, 10, true, true), // locked: selectable, included
	};
	const auto hit = multi_select::in_rect(items, {50, 50}, {140, 140});
	EXPECT_EQ(hit.size(), size_t(3));
	EXPECT_EQ(hit[0], int64_t(1)); // bottom-to-top order
	EXPECT_EQ(hit[1], int64_t(3));
	EXPECT_EQ(hit[2], int64_t(5));
}

SMULTI_TEST(multi_select_rubber_band_any_corner_order)
{
	const std::vector<Item> items = {box(1, 0, 0), box(2, 300, 300)};
	const auto fwd = multi_select::in_rect(items, {-10, -10}, {50, 50});
	const auto rev = multi_select::in_rect(items, {50, 50}, {-10, -10});
	const auto mixed = multi_select::in_rect(items, {50, -10}, {-10, 50});
	EXPECT_EQ(fwd.size(), size_t(1));
	EXPECT_EQ(fwd[0], int64_t(1));
	EXPECT_TRUE(rev == fwd);
	EXPECT_TRUE(mixed == fwd);
}

SMULTI_TEST(multi_select_rubber_band_empty_when_nothing_hit)
{
	const std::vector<Item> items = {box(1, 0, 0)};
	EXPECT_TRUE(multi_select::in_rect(items, {500, 500}, {600, 600}).empty());
	EXPECT_TRUE(multi_select::in_rect({}, {0, 0}, {10, 10}).empty());
}

SMULTI_TEST(multi_select_group_move_keeps_relative_offsets)
{
	const std::vector<Item> items = {box(1, 100, 100), box(2, 140, 100)};
	const auto gm = multi_select::plan_group_move(items, {1, 2}, {15, -7});
	EXPECT_EQ(gm.ids.size(), size_t(2));
	EXPECT_EQ(gm.moved.size(), size_t(2));
	EXPECT_TRUE(near(gm.moved[0].pos.x, 115));
	EXPECT_TRUE(near(gm.moved[0].pos.y, 93));
	EXPECT_TRUE(near(gm.moved[1].pos.x, 155));
	EXPECT_TRUE(near(gm.moved[1].pos.y, 93));
	EXPECT_TRUE(near(gm.moved[1].pos.x - gm.moved[0].pos.x, 40)); // still 40 px apart
}

SMULTI_TEST(multi_select_group_move_delta_applies_to_every_member)
{
	const std::vector<Item> items = {box(1, 0, 0), box(2, 10, 50), box(3, -20, 5)};
	const Vec2 d{12.5f, -3.25f};
	const auto gm = multi_select::plan_group_move(items, {3, 1, 2}, d);
	EXPECT_EQ(gm.ids.size(), size_t(3));
	EXPECT_EQ(gm.ids[0], int64_t(3)); // selection order kept
	for (size_t i = 0; i < gm.ids.size(); ++i) {
		EXPECT_EQ(gm.moved[i].id, gm.ids[i]);
		const Item *src = nullptr;
		for (const auto &it : items)
			if (it.id == gm.ids[i])
				src = &it;
		EXPECT_TRUE(src != nullptr);
		EXPECT_TRUE(near(gm.moved[i].pos.x - src->pos.x, d.x));
		EXPECT_TRUE(near(gm.moved[i].pos.y - src->pos.y, d.y));
	}
}

SMULTI_TEST(multi_select_group_move_skips_locked)
{
	const std::vector<Item> items = {box(1, 0, 0, true, true), box(2, 50, 0)};
	const auto gm = multi_select::plan_group_move(items, {1, 2}, {10, 10});
	EXPECT_EQ(gm.ids.size(), size_t(1));
	EXPECT_EQ(gm.ids[0], int64_t(2));
	EXPECT_EQ(gm.moved.size(), size_t(1));
	EXPECT_TRUE(near(gm.moved[0].pos.x, 60));
	// only locked selected: nothing moves
	EXPECT_TRUE(multi_select::plan_group_move(items, {1}, {10, 10}).ids.empty());
}

SMULTI_TEST(multi_select_group_move_empty_or_unknown_selection)
{
	const std::vector<Item> items = {box(1, 0, 0)};
	const auto none = multi_select::plan_group_move(items, {}, {5, 5});
	EXPECT_TRUE(none.ids.empty());
	EXPECT_TRUE(none.moved.empty());
	const auto unknown = multi_select::plan_group_move(items, {42, 43}, {5, 5});
	EXPECT_TRUE(unknown.ids.empty());
	EXPECT_TRUE(unknown.moved.empty());
}

SMULTI_TEST(multi_select_group_move_is_one_undo_step)
{
	const std::vector<Item> items = {box(1, 100, 100), box(2, 140, 100), box(3, 0, 0, true, true)};
	const auto gm = multi_select::plan_group_move(items, {1, 2, 3}, {15, -7});
	std::vector<undo_stack::ItemState> states;
	for (const auto &it : items)
		states.push_back({it.id, transform_of(it)});
	const undo_stack::Step step = multi_select::make_step("scene-1", gm.ids, states);
	EXPECT_EQ(step.scene_uuid, std::string("scene-1"));
	EXPECT_EQ(step.before.size(), size_t(2)); // exactly the moved ids, not the locked one
	EXPECT_EQ(step.before[0].id, int64_t(1));
	EXPECT_EQ(step.before[1].id, int64_t(2));

	undo_stack::Stack st;
	st.sync({"canvas-1", "scene-1"});
	st.push(step);
	EXPECT_EQ(st.size(), size_t(1));
	const auto popped = st.pop();
	EXPECT_TRUE(popped.has_value());
	const auto restore = undo_stack::plan_restore(*popped, gm.moved); // current = moved state
	EXPECT_EQ(restore.size(), size_t(2));
	EXPECT_TRUE(near(restore[0].t.pos.x, 100));
	EXPECT_TRUE(near(restore[0].t.pos.y, 100));
	EXPECT_TRUE(near(restore[1].t.pos.x, 140));
	EXPECT_TRUE(near(restore[1].t.pos.y, 100));
	EXPECT_EQ(st.size(), size_t(0));
	EXPECT_TRUE(!st.pop().has_value());
}

SMULTI_TEST(multi_select_make_step_only_listed_ids)
{
	std::vector<undo_stack::ItemState> states;
	for (int64_t id : {1, 2, 3}) {
		undo_stack::ItemState s;
		s.id = id;
		states.push_back(s);
	}
	const auto step = multi_select::make_step("s", {3, 99, 1, 3}, states);
	EXPECT_EQ(step.before.size(), size_t(2)); // unknown 99 and the duplicate 3 add nothing
	EXPECT_EQ(step.before[0].id, int64_t(3));
	EXPECT_EQ(step.before[1].id, int64_t(1));
	EXPECT_TRUE(multi_select::make_step("s", std::vector<int64_t>{}, states).before.empty());
}

SMULTI_TEST(multi_select_make_step_group_move_overload_skips_locked)
{
	const std::vector<Item> items = {box(1, 100, 100), box(2, 140, 100, true, true)};
	// the raw selection contains the locked item; only the plan's ids may land in the step
	const auto gm = multi_select::plan_group_move(items, {1, 2}, {5, 5});
	std::vector<undo_stack::ItemState> states;
	for (const auto &it : items)
		states.push_back({it.id, transform_of(it)});
	const auto step = multi_select::make_step("scene-1", gm, states);
	EXPECT_EQ(step.scene_uuid, std::string("scene-1"));
	EXPECT_EQ(step.before.size(), size_t(1));
	EXPECT_EQ(step.before[0].id, int64_t(1));
	// an empty plan gives an empty step
	EXPECT_TRUE(multi_select::make_step("scene-1", multi_select::GroupMove{}, states).before.empty());
}

SMULTI_TEST(multi_select_rubber_band_zero_area_inside_item_hits)
{
	const std::vector<Item> items = {box(1, 0, 0)};
	const auto hit = multi_select::in_rect(items, {50, 50}, {50, 50});
	EXPECT_EQ(hit.size(), size_t(1));
	EXPECT_EQ(hit[0], int64_t(1));
	EXPECT_TRUE(multi_select::in_rect(items, {150, 50}, {150, 50}).empty());
}

SMULTI_TEST(multi_select_rubber_band_touching_edge_hits_inclusive)
{
	const std::vector<Item> items = {box(1, 0, 0)}; // extent 0..100
	EXPECT_EQ(multi_select::in_rect(items, {100, 50}, {150, 60}).size(), size_t(1)); // touches the right edge
	EXPECT_EQ(multi_select::in_rect(items, {-50, 50}, {0, 60}).size(), size_t(1));   // touches the left edge
	EXPECT_EQ(multi_select::in_rect(items, {50, 100}, {60, 150}).size(), size_t(1)); // touches the bottom edge
	EXPECT_TRUE(multi_select::in_rect(items, {101, 50}, {150, 60}).empty());          // misses by 1 px
	EXPECT_TRUE(multi_select::in_rect(items, {50, 101}, {60, 150}).empty());
	EXPECT_TRUE(multi_select::in_rect(items, {-50, 50}, {-1, 60}).empty());
}

SMULTI_TEST(multi_select_rubber_band_rotated_item_matches_aabb)
{
	Item it = box(1, 100, 100);
	it.rot = 45; // diamond: top (100,100), right (170.7,170.7), bottom (100,241.4), left (29.3,170.7)
	const std::vector<Item> items = {it};
	// the band sits in the AABB corner (x 150..165, y 110..120) but outside the diamond body:
	// selected on purpose, the AABB of the four corners is the rule (over-selection at the corners)
	const auto hit = multi_select::in_rect(items, {150, 110}, {165, 120});
	EXPECT_EQ(hit.size(), size_t(1));
	EXPECT_EQ(hit[0], int64_t(1));
	// outside the AABB it is not selected
	EXPECT_TRUE(multi_select::in_rect(items, {175, 110}, {190, 120}).empty());
}

SMULTI_TEST(multi_select_rubber_band_flipped_item_selected_correctly)
{
	Item it = box(1, 200, 0);
	it.scale = {-1, 1}; // negative scale flips: the item covers x 100..200
	const std::vector<Item> items = {it};
	EXPECT_EQ(multi_select::in_rect(items, {110, 10}, {120, 20}).size(), size_t(1));
	EXPECT_TRUE(multi_select::in_rect(items, {210, 10}, {220, 20}).empty());
	EXPECT_TRUE(multi_select::in_rect(items, {20, 10}, {90, 20}).empty());
}
