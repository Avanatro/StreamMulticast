/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "PreviewEdit.hpp"
#include "UndoStack.hpp"

#include <cstdint>
#include <string>
#include <vector>

/**
 * Pure multi-select rules of the vertical preview (OBS-free, Qt-free, stateless). The selection itself
 * (ids) lives in the dock's VerticalSelection and the transforms in libobs; everything here takes snapshots
 * and returns plans.
 */
namespace smulti::multi_select {

/** Ctrl+click: `id` appended when absent, removed when present; the order of the rest is kept. id 0 is ignored. */
std::vector<int64_t> toggle(const std::vector<int64_t> &selection, int64_t id);

/**
 * Rubber band: ids of the visible items whose axis-aligned corner extent intersects the rectangle spanned by
 * a and b (any corner order). Touching counts as intersecting (inclusive), so a zero-area rectangle inside an
 * item hits it. A rotated item is matched by the axis-aligned box of its four corners (preview_edit::corners):
 * a band in the empty corner of that box still selects it (over-selection at the corners is intended).
 * Locked items are included (they are selectable); hidden ones are not. Result in the order of `bottom_to_top`.
 */
std::vector<int64_t> in_rect(const std::vector<preview_edit::Item> &bottom_to_top, preview_edit::Vec2 a,
			     preview_edit::Vec2 b);

/** A group drag as a plan: the ids that move (selection order) and their moved copies, index-aligned. */
struct GroupMove {
	std::vector<int64_t> ids;
	std::vector<preview_edit::Item> moved;
};

/**
 * Every lock_policy::editable_ids member of `selection` moves by the same `delta` (canvas px); locked and
 * unknown ids are left out. The adapter derives delta from the grabbed item's snapped move
 * (preview_edit::move_position) minus its start position. The adapter must call move_position with `others`
 * that exclude every selected id; otherwise the grabbed item snaps to the start positions of its own moving
 * group members.
 */
GroupMove plan_group_move(const std::vector<preview_edit::Item> &start_items, const std::vector<int64_t> &selection,
			  preview_edit::Vec2 delta);

/**
 * THE overload for a drag: one undo step holding the before-states of exactly the items the plan moved
 * (gm.ids), so locked members of the raw selection can never be recorded.
 */
undo_stack::Step make_step(const std::string &scene_uuid, const GroupMove &gm,
			   const std::vector<undo_stack::ItemState> &states);

/**
 * One undo step holding the before-states of exactly `ids` (ids order, each once, ids without a state skipped).
 * Low-level form: `ids` must already be the editable ids. For drags use the GroupMove overload; passing the raw
 * selection here would record locked members.
 */
undo_stack::Step make_step(const std::string &scene_uuid, const std::vector<int64_t> &ids,
			   const std::vector<undo_stack::ItemState> &states);

} // namespace smulti::multi_select
