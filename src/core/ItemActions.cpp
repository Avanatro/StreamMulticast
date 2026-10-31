/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "ItemActions.hpp"

#include <algorithm>
#include <string>

namespace smulti::item_actions {

namespace {

Transform bounded(const preview_edit::Item &item, layout::Size canvas, BoundsType type)
{
	Transform t = reset_transform();
	t.crop = item.crop;
	t.scale = item.scale; // unused while bounds apply, kept so removing the bounds later is lossless
	if (canvas.w == 0 || canvas.h == 0)
		return t; // nothing sensible to fit into: position 0, no bounds
	t.bounds_type = type;
	t.bounds = {static_cast<float>(canvas.w), static_cast<float>(canvas.h)};
	return t;
}

struct Extent {
	float min_x, max_x, min_y, max_y;
};

Extent extent(const preview_edit::Item &item)
{
	const auto c = preview_edit::corners(item);
	Extent e{c[0].x, c[0].x, c[0].y, c[0].y};
	for (const auto &p : c) {
		e.min_x = std::min(e.min_x, p.x);
		e.max_x = std::max(e.max_x, p.x);
		e.min_y = std::min(e.min_y, p.y);
		e.max_y = std::max(e.max_y, p.y);
	}
	return e;
}

} // namespace

Transform fit_canvas(const preview_edit::Item &item, layout::Size canvas)
{
	return bounded(item, canvas, BoundsType::ScaleInner);
}

Transform fill_canvas(const preview_edit::Item &item, layout::Size canvas)
{
	return bounded(item, canvas, BoundsType::ScaleOuter);
}

Transform reset_transform()
{
	return Transform{};
}

preview_edit::Vec2 center_horizontally(const preview_edit::Item &item, layout::Size canvas)
{
	const Extent e = extent(item);
	const float dx = static_cast<float>(canvas.w) / 2.0f - (e.min_x + e.max_x) / 2.0f;
	return {item.pos.x + dx, item.pos.y};
}

preview_edit::Vec2 center_vertically(const preview_edit::Item &item, layout::Size canvas)
{
	const Extent e = extent(item);
	const float dy = static_cast<float>(canvas.h) / 2.0f - (e.min_y + e.max_y) / 2.0f;
	return {item.pos.x, item.pos.y + dy};
}

std::string unique_name(const std::string &base, const std::function<bool(const std::string &)> &taken,
			const char *open, const char *close)
{
	if (!taken(base))
		return base;
	for (int i = 2; i < 10000; ++i) {
		std::string candidate = base + open + std::to_string(i) + close;
		if (!taken(candidate))
			return candidate;
	}
	return base + open + "new" + close;
}

CopyPlan plan_copy_transform(const std::string &source_uuid, const std::string &origin_scene_uuid,
			     const std::vector<SceneItemRef> &candidates)
{
	CopyPlan plan;
	if (source_uuid.empty())
		return plan;

	struct SceneHits {
		std::string uuid;
		std::string name;
		std::vector<const SceneItemRef *> items;
	};
	std::vector<SceneHits> scenes;
	for (const SceneItemRef &c : candidates) {
		if (c.source_uuid != source_uuid || c.scene_uuid == origin_scene_uuid)
			continue;
		auto it = std::find_if(scenes.begin(), scenes.end(),
				       [&](const SceneHits &s) { return s.uuid == c.scene_uuid; });
		if (it == scenes.end()) {
			scenes.push_back({c.scene_uuid, c.scene_name, {}});
			it = scenes.end() - 1;
		}
		it->items.push_back(&c);
	}
	std::stable_sort(scenes.begin(), scenes.end(), [](const SceneHits &a, const SceneHits &b) {
		return a.name != b.name ? a.name < b.name : a.uuid < b.uuid;
	});

	for (const SceneHits &s : scenes) {
		if (s.items.size() > 1)
			plan.skipped.push_back({s.name, "source appears " + std::to_string(s.items.size()) + " times"});
		else if (s.items[0]->locked)
			plan.skipped.push_back({s.name, "locked", true});
		else
			plan.targets.push_back({s.uuid, s.items[0]->item_id});
	}
	return plan;
}

size_t skipped_locked_count(const CopyPlan &plan)
{
	return static_cast<size_t>(std::count_if(plan.skipped.begin(), plan.skipped.end(),
						 [](const CopySkip &s) { return s.locked; }));
}

namespace {

bool trimmable(const SceneItemTransform &it)
{
	const Transform &t = it.t;
	return t.rot == 0.0f && t.bounds_type == BoundsType::None &&
	       t.alignment == (preview_edit::AlignLeft | preview_edit::AlignTop) && t.scale.x > 0 && t.scale.y > 0 &&
	       it.source.w > 0 && it.source.h > 0;
}

/// Grows the crop of an already placed (scaled + offset) item so its visible part stays inside the canvas.
/// Returns whether the crop changed. Whole source pixels only (truncated), so at most one source pixel of
/// overflow can remain.
bool trim_to_canvas(Transform &t, layout::Size source, layout::Size canvas)
{
	const float vis_w = static_cast<float>(source.w) - static_cast<float>(t.crop.left + t.crop.right);
	const float vis_h = static_cast<float>(source.h) - static_cast<float>(t.crop.top + t.crop.bottom);
	const float right = t.pos.x + vis_w * t.scale.x;
	const float bottom = t.pos.y + vis_h * t.scale.y;
	// Total for any float input: clamp to [0, axis size] before the cast (a huge or non-finite value would be UB).
	auto px = [](float overflow, float scale, uint32_t axis) {
		if (!(overflow > 0))
			return 0;
		const float limit = static_cast<float>(std::min<uint32_t>(axis, 0x40000000u));
		return static_cast<int>(std::min(overflow / scale, limit));
	};

	const layout::Crop before = t.crop;
	layout::Crop grown = before;
	grown.left += px(-t.pos.x, t.scale.x, source.w);
	grown.top += px(-t.pos.y, t.scale.y, source.h);
	grown.right += px(right - static_cast<float>(canvas.w), t.scale.x, source.w);
	grown.bottom += px(bottom - static_cast<float>(canvas.h), t.scale.y, source.h);
	grown = layout::clamp_crop(grown, source);

	t.pos.x += static_cast<float>(grown.left - before.left) * t.scale.x;
	t.pos.y += static_cast<float>(grown.top - before.top) * t.scale.y;
	const bool changed = grown.left != before.left || grown.top != before.top || grown.right != before.right ||
			     grown.bottom != before.bottom;
	t.crop = grown;
	return changed;
}

} // namespace

std::vector<ScenePlacement> plan_scene_layout(const std::vector<SceneItemTransform> &items, layout::Size main_canvas,
					      layout::Size vertical_canvas, SceneLayout mode)
{
	std::vector<ScenePlacement> out;
	out.reserve(items.size());
	if (main_canvas.w == 0 || main_canvas.h == 0 || vertical_canvas.w == 0 || vertical_canvas.h == 0) {
		for (const auto &it : items)
			out.push_back({it.id, it.t, false});
		return out;
	}

	float s, ox, oy;
	if (mode == SceneLayout::Fit) {
		const layout::ItemTransform f = layout::fit(main_canvas, vertical_canvas);
		s = f.scale_x;
		ox = f.pos_x;
		oy = f.pos_y;
	} else {
		s = layout::fill(main_canvas, vertical_canvas).scale_x;
		ox = (static_cast<float>(vertical_canvas.w) - static_cast<float>(main_canvas.w) * s) / 2.0f;
		oy = (static_cast<float>(vertical_canvas.h) - static_cast<float>(main_canvas.h) * s) / 2.0f;
	}

	for (const auto &it : items) {
		ScenePlacement p{it.id, it.t, false};
		p.t.pos = {it.t.pos.x * s + ox, it.t.pos.y * s + oy};
		p.t.scale = {it.t.scale.x * s, it.t.scale.y * s};
		p.t.bounds = {it.t.bounds.x * s, it.t.bounds.y * s};
		if (mode == SceneLayout::Crop && trimmable(it))
			p.trimmed = trim_to_canvas(p.t, it.source, vertical_canvas);
		out.push_back(p);
	}
	return out;
}

} // namespace smulti::item_actions
