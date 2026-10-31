/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "UndoStack.hpp"

#include "LockPolicy.hpp"

#include <utility>

namespace smulti::undo_stack {

void Stack::sync(const Context &ctx)
{
	if (ctx.canvas_uuid != ctx_.canvas_uuid || ctx.scene_uuid != ctx_.scene_uuid)
		steps_.clear();
	ctx_ = ctx;
}

void Stack::push(Step step)
{
	if (step.before.empty() || step.scene_uuid != ctx_.scene_uuid)
		return;
	steps_.push_back(std::move(step));
	if (steps_.size() > kDepth)
		steps_.erase(steps_.begin(), steps_.begin() + (steps_.size() - kDepth));
}

std::optional<Step> Stack::pop()
{
	if (steps_.empty())
		return std::nullopt;
	Step s = std::move(steps_.back());
	steps_.pop_back();
	return s;
}

void Stack::clear()
{
	steps_.clear();
}

std::vector<ItemState> plan_restore(const Step &step, const std::vector<preview_edit::Item> &current)
{
	std::vector<ItemState> out;
	for (const auto &st : step.before) {
		for (const auto &it : current) {
			if (it.id != st.id)
				continue;
			if (lock_policy::may_write(it.locked))
				out.push_back(st);
			break;
		}
	}
	return out;
}

} // namespace smulti::undo_stack
