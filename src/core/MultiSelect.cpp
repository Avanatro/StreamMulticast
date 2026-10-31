/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "MultiSelect.hpp"

#include "LockPolicy.hpp"

#include <algorithm>

namespace smulti::multi_select {

std::vector<int64_t> toggle(const std::vector<int64_t> &selection, int64_t id)
{
	std::vector<int64_t> out = selection;
	if (id == 0)
		return out;
	const auto it = std::find(out.begin(), out.end(), id);
	if (it != out.end())
		out.erase(it);
	else
		out.push_back(id);
	return out;
}

std::vector<int64_t> in_rect(const std::vector<preview_edit::Item> &bottom_to_top, preview_edit::Vec2 a,
			     preview_edit::Vec2 b)
{
	const float rx0 = std::min(a.x, b.x), rx1 = std::max(a.x, b.x);
	const float ry0 = std::min(a.y, b.y), ry1 = std::max(a.y, b.y);
	std::vector<int64_t> out;
	for (const auto &item : bottom_to_top) {
		if (!item.visible)
			continue;
		// corners() is the public geometry of PreviewEdit; its axis-aligned extent is the min/max of them
		const auto c = preview_edit::corners(item);
		float x0 = c[0].x, x1 = c[0].x, y0 = c[0].y, y1 = c[0].y;
		for (const auto &p : c) {
			x0 = std::min(x0, p.x);
			x1 = std::max(x1, p.x);
			y0 = std::min(y0, p.y);
			y1 = std::max(y1, p.y);
		}
		if (x1 >= rx0 && x0 <= rx1 && y1 >= ry0 && y0 <= ry1)
			out.push_back(item.id);
	}
	return out;
}

GroupMove plan_group_move(const std::vector<preview_edit::Item> &start_items, const std::vector<int64_t> &selection,
			  preview_edit::Vec2 delta)
{
	GroupMove gm;
	gm.ids = lock_policy::editable_ids(start_items, selection);
	for (int64_t id : gm.ids) {
		for (const auto &it : start_items) {
			if (it.id != id)
				continue;
			preview_edit::Item next = it;
			next.pos = it.pos + delta;
			gm.moved.push_back(next);
			break;
		}
	}
	return gm;
}

undo_stack::Step make_step(const std::string &scene_uuid, const std::vector<int64_t> &ids,
			   const std::vector<undo_stack::ItemState> &states)
{
	undo_stack::Step step;
	step.scene_uuid = scene_uuid;
	std::vector<int64_t> taken;
	for (int64_t id : ids) {
		if (std::find(taken.begin(), taken.end(), id) != taken.end())
			continue;
		const auto it = std::find_if(states.begin(), states.end(),
					     [id](const undo_stack::ItemState &s) { return s.id == id; });
		if (it == states.end())
			continue;
		taken.push_back(id);
		step.before.push_back(*it);
	}
	return step;
}

undo_stack::Step make_step(const std::string &scene_uuid, const GroupMove &gm,
			   const std::vector<undo_stack::ItemState> &states)
{
	return make_step(scene_uuid, gm.ids, states);
}

} // namespace smulti::multi_select
