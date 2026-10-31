/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "PreviewEdit.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/**
 * Pure helpers for the item actions of the vertical dock (OBS-free, Qt-free): the "Transform" presets
 * and unique source names. Geometry types are shared with PreviewEdit / LayoutMath.
 */
namespace smulti::item_actions {

enum class BoundsType { None, ScaleInner, ScaleOuter };

/** What a preset writes (all in canvas px). The adapter maps it onto obs_transform_info + crop. */
struct Transform {
	preview_edit::Vec2 pos;
	float rot = 0;
	preview_edit::Vec2 scale{1, 1};
	uint32_t alignment = preview_edit::AlignLeft | preview_edit::AlignTop;
	BoundsType bounds_type = BoundsType::None;
	preview_edit::Vec2 bounds;
	uint32_t bounds_alignment = 0; ///< 0 = centre, so the source is centred inside the bounds
	layout::Crop crop;
};

/** Bounds SCALE_INNER of the canvas size at (0,0), centred inside; rotation 0, crop and scale kept. */
Transform fit_canvas(const preview_edit::Item &item, layout::Size canvas);

/** Bounds SCALE_OUTER of the canvas size at (0,0), centred inside; rotation 0, crop and scale kept. */
Transform fill_canvas(const preview_edit::Item &item, layout::Size canvas);

/** Scale 1, position 0, no bounds, no crop, rotation 0, alignment top-left. */
Transform reset_transform();

/** New position: the item's axis-aligned extent is centred on the canvas, the vertical position is kept. */
preview_edit::Vec2 center_horizontally(const preview_edit::Item &item, layout::Size canvas);

/** New position: the item's axis-aligned extent is centred on the canvas, the horizontal position is kept. */
preview_edit::Vec2 center_vertically(const preview_edit::Item &item, layout::Size canvas);

/**
 * `base` if `taken(base)` is false, else `base<open>2<close>`, `base<open>3<close>` ... up to 9999, then
 * `base<open>new<close>`. The OBS naming style by default ("Webcam 2"); import copies use " (" and ")".
 * The caller decides what "taken" means (exact comparison against a name list, a canvas lookup, ...).
 */
std::string unique_name(const std::string &base, const std::function<bool(const std::string &)> &taken,
			const char *open = " ", const char *close = "");

/** One item of a candidate scene (adapter output): which scene, which item, which source, locked or not. */
struct SceneItemRef {
	std::string scene_uuid;
	std::string scene_name;
	int64_t item_id = 0;
	std::string source_uuid;
	bool locked = false;
};

struct CopyTarget {
	std::string scene_uuid;
	int64_t item_id = 0;
};

struct CopySkip {
	std::string scene_name;
	std::string reason;
	bool locked = false; ///< skipped because the item is locked (counted by skipped_locked_count)
};

struct CopyPlan {
	std::vector<CopyTarget> targets; ///< ordered by scene name
	std::vector<CopySkip> skipped;   ///< ordered by scene name
};

/**
 * Scenes that get the origin item's transform: every scene other than the origin that holds source_uuid
 * exactly once and unlocked. A scene with the source 2+ times is skipped ("source appears N times", never
 * guessed), a locked one is skipped ("locked"). Scenes without the source are neither. Sources match by
 * uuid only; an empty source_uuid matches nothing.
 */
CopyPlan plan_copy_transform(const std::string &source_uuid, const std::string &origin_scene_uuid,
			     const std::vector<SceneItemRef> &candidates);

/** How many scenes plan_copy_transform skipped because the item is locked. */
size_t skipped_locked_count(const CopyPlan &plan);

/** How the main composition is mapped onto the vertical canvas (one uniform scale for the whole scene). */
enum class SceneLayout { Fit, Fill, Crop };

/** One item of the scene copy (adapter output): its current transform and the size of its source in px. */
struct SceneItemTransform {
	int64_t id = 0;
	Transform t;
	layout::Size source;
};

struct ScenePlacement {
	int64_t id = 0;
	Transform t;
	bool trimmed = false; ///< Crop mode only: the item's source crop was grown to end at the canvas edges
};

/**
 * Lays the whole main composition onto the vertical canvas with ONE uniform scale s and offset o, so the
 * relative positions of all items survive: Fit uses layout::fit (letterbox), Fill and Crop use the
 * layout::fill scale centred on the canvas. Per item pos' = pos*s + o, scale' = scale*s, bounds' = bounds*s;
 * rotation, alignment, bounds type, bounds alignment and crop are kept. Crop additionally trims the items it
 * can do exactly (rotation 0, no bounds, top-left alignment, positive scale): the source crop grows
 * (layout::clamp_crop) so the visible part ends at the canvas edges and pos moves by the cropped amount.
 * Other items are placed like Fill (trimmed = false). A zero-sized canvas returns the items unchanged.
 */
std::vector<ScenePlacement> plan_scene_layout(const std::vector<SceneItemTransform> &items, layout::Size main_canvas,
					      layout::Size vertical_canvas, SceneLayout mode);

} // namespace smulti::item_actions
