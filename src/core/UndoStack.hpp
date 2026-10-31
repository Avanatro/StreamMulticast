/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "ItemActions.hpp"
#include "PreviewEdit.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/**
 * Plugin-local undo stack for the vertical editor (OBS-free, Qt-free). It holds only pre-edit transform
 * snapshots of the active scene's items, never the live state: the live transforms and the lock flags stay in
 * libobs. The stack is cleared whenever the canvas or the scene it belongs to changes.
 */
namespace smulti::undo_stack {

/** How many steps are kept; the oldest is dropped beyond it. */
inline constexpr size_t kDepth = 50;

/** One item's transform before an edit. Scene item ids are per scene, so a step carries its scene uuid. */
struct ItemState {
	int64_t id = 0;
	item_actions::Transform t;
	int raw_bounds_type = -1; ///< raw obs_bounds_type of the item when captured (restored verbatim); -1 = not captured
};

/** One undoable edit: the states of every item it touched, before the edit. */
struct Step {
	std::string scene_uuid;
	std::vector<ItemState> before;
};

/** Which canvas and scene the stack belongs to (uuids; an empty canvas uuid = no owned canvas). */
struct Context {
	std::string canvas_uuid;
	std::string scene_uuid;
};

class Stack {
public:
	/** Records `ctx`; clears the stack when it differs from the recorded context (scene switch, collection
	 * change, canvas removal). */
	void sync(const Context &ctx);

	/** Ignored when `step.before` is empty or `step.scene_uuid` differs from the recorded scene. Drops the oldest
	 * step beyond kDepth. */
	void push(Step step);

	/** The newest step, removed; nullopt when empty. */
	std::optional<Step> pop();

	void clear();
	size_t size() const { return steps_.size(); }

private:
	Context ctx_;
	std::vector<Step> steps_; ///< oldest first
};

/** The before-states whose item still exists in `current` and may be written (lock_policy::may_write). */
std::vector<ItemState> plan_restore(const Step &step, const std::vector<preview_edit::Item> &current);

} // namespace smulti::undo_stack
