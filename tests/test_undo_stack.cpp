// Pure undo-stack core for the vertical editor. No OBS calls.
#include "TestRunner.hpp"
#include "core/UndoStack.hpp"

#include <vector>

using namespace smulti;
using preview_edit::Item;

static undo_stack::Step step_of(const char *scene, int64_t id, float x = 0)
{
	undo_stack::Step s;
	s.scene_uuid = scene;
	undo_stack::ItemState st;
	st.id = id;
	st.t.pos = {x, 0};
	s.before.push_back(st);
	return s;
}

static undo_stack::Stack ready_stack()
{
	undo_stack::Stack st;
	st.sync({"canvas-1", "scene-1"});
	return st;
}

SMULTI_TEST(undo_stack_push_pop_order)
{
	auto st = ready_stack();
	st.push(step_of("scene-1", 1));
	st.push(step_of("scene-1", 2));
	EXPECT_EQ(st.size(), size_t(2));
	auto b = st.pop();
	EXPECT_TRUE(b.has_value());
	EXPECT_EQ(b->before[0].id, int64_t(2));
	auto a = st.pop();
	EXPECT_TRUE(a.has_value());
	EXPECT_EQ(a->before[0].id, int64_t(1));
	EXPECT_TRUE(!st.pop().has_value());
	EXPECT_EQ(st.size(), size_t(0));
}

SMULTI_TEST(undo_stack_depth_cap)
{
	auto st = ready_stack();
	EXPECT_TRUE(undo_stack::kDepth >= 20);
	for (size_t i = 0; i < undo_stack::kDepth + 5; ++i)
		st.push(step_of("scene-1", int64_t(i + 1)));
	EXPECT_EQ(st.size(), undo_stack::kDepth);
	// newest first; the oldest five (ids 1..5) are gone
	int64_t last = 0;
	size_t n = 0;
	while (auto s = st.pop()) {
		last = s->before[0].id;
		++n;
	}
	EXPECT_EQ(n, undo_stack::kDepth);
	EXPECT_EQ(last, int64_t(6));
}

SMULTI_TEST(undo_stack_sync_clears_on_scene_change)
{
	auto st = ready_stack();
	st.push(step_of("scene-1", 1));
	st.sync({"canvas-1", "scene-1"}); // same context keeps the history
	EXPECT_EQ(st.size(), size_t(1));
	st.sync({"canvas-1", "scene-2"});
	EXPECT_EQ(st.size(), size_t(0));
	// the new scene is recorded: pushes for it work, pushes for the old one do not
	st.push(step_of("scene-1", 1));
	EXPECT_EQ(st.size(), size_t(0));
	st.push(step_of("scene-2", 1));
	EXPECT_EQ(st.size(), size_t(1));
}

SMULTI_TEST(undo_stack_sync_clears_on_canvas_change)
{
	auto st = ready_stack();
	st.push(step_of("scene-1", 1));
	st.sync({"canvas-2", "scene-1"}); // collection change: same scene uuid text, other canvas
	EXPECT_EQ(st.size(), size_t(0));
	st.push(step_of("scene-1", 1));
	EXPECT_EQ(st.size(), size_t(1));
	st.sync({"", ""}); // canvas removed
	EXPECT_EQ(st.size(), size_t(0));
	st.push(step_of("scene-1", 1));
	EXPECT_EQ(st.size(), size_t(0));
	st.sync({"", "scene-1"}); // empty canvas uuid still differs from canvas-2 / is recorded
	st.push(step_of("scene-1", 1));
	st.sync({"canvas-2", "scene-1"});
	EXPECT_EQ(st.size(), size_t(0));
}

SMULTI_TEST(undo_stack_ignores_empty_step)
{
	auto st = ready_stack();
	undo_stack::Step s;
	s.scene_uuid = "scene-1";
	st.push(s);
	EXPECT_EQ(st.size(), size_t(0));
	EXPECT_TRUE(!st.pop().has_value());
}

SMULTI_TEST(undo_stack_ignores_step_of_other_scene)
{
	auto st = ready_stack();
	st.push(step_of("scene-other", 1));
	EXPECT_EQ(st.size(), size_t(0));
	// a never-synced stack has no recorded scene: an empty-uuid step is the only match
	undo_stack::Stack fresh;
	fresh.push(step_of("scene-1", 1));
	EXPECT_EQ(fresh.size(), size_t(0));
}

SMULTI_TEST(undo_stack_clear_empties)
{
	auto st = ready_stack();
	st.push(step_of("scene-1", 1));
	st.clear();
	EXPECT_EQ(st.size(), size_t(0));
	st.push(step_of("scene-1", 2)); // context is kept by clear
	EXPECT_EQ(st.size(), size_t(1));
}

static Item item_of(int64_t id, bool locked)
{
	Item it;
	it.id = id;
	it.locked = locked;
	return it;
}

SMULTI_TEST(undo_stack_restore_skips_locked)
{
	undo_stack::Step s = step_of("scene-1", 1, 10);
	undo_stack::ItemState b;
	b.id = 2;
	b.t.pos = {20, 0};
	s.before.push_back(b);
	const auto r = undo_stack::plan_restore(s, {item_of(1, true), item_of(2, false)});
	EXPECT_EQ(r.size(), size_t(1));
	EXPECT_EQ(r[0].id, int64_t(2));
	EXPECT_TRUE(r[0].t.pos.x == 20.0f);
}

SMULTI_TEST(undo_stack_restore_skips_missing_item)
{
	undo_stack::Step s = step_of("scene-1", 1, 10);
	undo_stack::ItemState b;
	b.id = 9; // removed since the edit
	s.before.push_back(b);
	const auto r = undo_stack::plan_restore(s, {item_of(1, false)});
	EXPECT_EQ(r.size(), size_t(1));
	EXPECT_EQ(r[0].id, int64_t(1));
	EXPECT_TRUE(undo_stack::plan_restore(s, {}).empty());
}

SMULTI_TEST(undo_stack_restore_keeps_raw_bounds_type)
{
	undo_stack::Step s = step_of("scene-1", 1, 10);
	EXPECT_EQ(s.before[0].raw_bounds_type, -1); // default: not captured
	s.before[0].raw_bounds_type = 3;
	const auto r = undo_stack::plan_restore(s, {item_of(1, false)});
	EXPECT_EQ(r.size(), size_t(1));
	EXPECT_EQ(r[0].raw_bounds_type, 3);
}
