/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "../core/ItemActions.hpp"
#include "../core/MultiSelect.hpp"
#include "../core/PreviewEdit.hpp"
#include "../core/SafeZone.hpp"
#include "../core/UndoStack.hpp"

#include <QtCore/QElapsedTimer>
#include <QtWidgets/QWidget>

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

// libobs forward declarations
struct obs_display;
typedef struct obs_display obs_display_t;
struct obs_scene;
typedef struct obs_scene obs_scene_t;
struct obs_scene_item;
typedef struct obs_scene_item obs_sceneitem_t;
class QContextMenuEvent;

namespace smulti {

class OwnedCanvas;
class VerticalSelection;

/** Reads a scene item into the pure editor model (UI thread, item must be held by the caller). */
preview_edit::Item read_preview_item(obs_sceneitem_t *item);

/**
 * Undo snapshot of a scene item: id, full transform (position, rotation, scale, alignment, bounds, crop) and the RAW
 * obs_bounds_type (the Transform can only name none/inner/outer). UI thread, item held by the caller.
 */
undo_stack::ItemState read_item_state(obs_sceneitem_t *item);

/**
 * Writes a snapshot in one deferred update, behind lock_policy::may_write (false = locked, nothing written). The raw
 * bounds type is restored verbatim (stretch, width, height, max stay what they were); crop_to_bounds is kept.
 * UI thread, item held by the caller.
 */
bool write_item_state(obs_sceneitem_t *item, const undo_stack::ItemState &state);

/**
 * Records one undo step for an edit of one item: syncs the stack to {canvas_uuid, scene_uuid}, then pushes `before`
 * unless `after` is the same state (an edit that changed nothing is no step). True when a step was pushed.
 */
bool record_undo_step(undo_stack::Stack &stack, const std::string &canvas_uuid, const std::string &scene_uuid,
		      const undo_stack::ItemState &before, const undo_stack::ItemState &after);

/**
 * Records ONE undo step for a group edit (group drag, group nudge): syncs the stack to {canvas_uuid, scene_uuid}, then
 * pushes multi_select::make_step(scene_uuid, gm, changed) where `changed` are the `befores` whose item really differs
 * in `afters` (matched by id). Members that did not change, locked members (not in gm.ids) and ids missing from
 * `afters` are not recorded; no changed member means no step. True when a step was pushed.
 */
bool record_undo_step(undo_stack::Stack &stack, const std::string &canvas_uuid, const std::string &scene_uuid,
		      const multi_select::GroupMove &gm, const std::vector<undo_stack::ItemState> &befores,
		      const std::vector<undo_stack::ItemState> &afters);

enum class RestoreResult { NothingToUndo, Restored, ConsumedNothingWritten };

/**
 * Pops the newest step of `stack` (after syncing it to {canvas_uuid, scene_uuid}) and writes
 * undo_stack::plan_restore(step, current items of `scene`) through write_item_state. An empty plan consumes the
 * step. `scene` must be the owned canvas' active scene with uuid `scene_uuid`, held by the caller. UI thread.
 */
RestoreResult restore_last_step(undo_stack::Stack &stack, const std::string &canvas_uuid, obs_scene_t *scene,
				const std::string &scene_uuid);

/**
 * Runs fn(scene, scene_uuid) with the owned canvas' active scene on the UI thread (all references are
 * taken and released inside the call; INV-6 checked there). False when there is no scene.
 */
using PreviewSceneAccess =
	std::function<bool(const std::function<void(obs_scene_t *, const std::string &scene_uuid)> &fn)>;

/**
 * Live preview of the plugin-owned vertical canvas, with OBS-style click-and-drag editing.
 *
 * Render: a native child window carries an obs_display; its draw callback (graphics thread) takes a
 * strong canvas reference from OwnedCanvas::get_ref() every frame, renders the canvas letterboxed into
 * the widget, draws the selection overlay and releases the reference again. It renders nothing while
 * the canvas is absent or removed, so a collection switch or video reset needs no explicit handling.
 *
 * Editing (UI thread): click selects the topmost visible, unlocked item (handles of the selected item
 * first), drag moves (snapping; Ctrl = none) or resizes (corner keeps aspect, Shift = free), arrow keys
 * nudge 1 px (Shift 10), Escape cancels a drag, Delete does nothing. The selection lives in the dock's
 * VerticalSelection (shared with the Sources list); this widget keeps no copy of it.
 *
 * Multi-select: Ctrl+click toggles an item (locked ones too); a left drag that starts on empty canvas draws a
 * rubber band and selects multi_select::in_rect on release (Ctrl held at the press = additive, toggle semantics per
 * hit). A drag on a selected unlocked item moves every editable selected item by the grabbed item's snapped move
 * (multi_select::plan_group_move; locked members stay) and pushes ONE undo step on release; arrow nudges move all
 * editable selected items (lock_policy::plan_nudge), one step per burst. Handles exist only for exactly one selected
 * item. The primary item is the last selected one (VerticalSelection).
 *
 * Undo (OBS's own undo stack only covers the main canvas): ONE undo_stack::Stack (depth kDepth) is owned by
 * VerticalCanvasDock and passed by reference to this widget, the TransformEditor and the VerticalItemList; there
 * is no other history. Every edit pushes the full transform read from libobs BEFORE it: a drag at release (read
 * once at press; moves and resizes alike), the first nudge of a burst, the panel's Apply/Fit/Fill and the Sources
 * presets (Fit, Fill, Reset, Center H/V). The stack is synced to {owned canvas uuid, active scene uuid} before
 * every push and every pop (record_undo_step / restore_last_step), so a scene, collection or canvas change drops
 * the history; a step is pushed only when the transform really changed. Ctrl+Z pops in the dock
 * (VerticalCanvasDock::undo_last): the step goes through undo_stack::plan_restore against the current items and is
 * written by the lock-aware write_item_state, never straight from the step. The key reaches the dock through
 * this widget's key handler (it claims Ctrl+Z via ShortcutOverride, so the dock's QShortcut cannot fire for the
 * same press) or, while another dock child has focus, through that QShortcut (WidgetWithChildrenShortcut). clear()
 * runs in shutdown() and in the dock's collection/canvas teardown.
 *
 * Threads: the graphics thread only reads cached overlay corners (canvas px) under m_overlay_mutex; it
 * never sees a scene or item pointer. Every scene/item reference is taken and released inside one UI
 * thread call through the scene access (VerticalItemList::with_active_scene); items are identified by
 * scene uuid + id between events.
 *
 * Lifetime rule: the display is destroyed (which waits for a running draw callback) before the widget is
 * destroyed and before the OwnedCanvas goes away. shutdown() does that early (OBS exit, module unload) and
 * stops all editing; the destructor repeats it.
 */
class CanvasPreview : public QWidget {
	Q_OBJECT

public:
	CanvasPreview(OwnedCanvas &canvas, VerticalSelection &selection, undo_stack::Stack &history,
		      QWidget *parent = nullptr);
	~CanvasPreview() override;

	/** Scene access used for hit tests and writes (UI thread). Without it the preview is view-only. */
	void set_scene_access(PreviewSceneAccess access) { m_access = std::move(access); }

	/** Right click on an item (already selected): fn(global position, item id, scene uuid). UI thread. */
	void set_context_menu_handler(std::function<void(const QPoint &, int64_t, const std::string &)> handler)
	{
		m_context_handler = std::move(handler);
	}

	/** Called on the UI thread when an edit finished (drag release, Escape, nudge). */
	void set_edit_listener(std::function<void()> listener) { m_edit_listener = std::move(listener); }

	/** Ctrl+Z pressed while this widget has focus and no drag runs: the dock pops the shared stack. UI thread. */
	void set_undo_handler(std::function<void()> handler) { m_on_undo = std::move(handler); }

	/** True while a drag runs (no undo then). */
	bool dragging() const { return m_drag.mode != DragMode::None; }

	/** The next nudge starts a new undo step (called after an undo wrote transforms). UI thread. */
	void end_nudge_burst() { preview_edit::end_nudge_burst(m_nudge_burst); }

	/**
	 * Safe-zone overlay (preview only, drawn in draw_overlay, never rendered into the canvas) and its
	 * drag snapping. UI thread. Off by default.
	 */
	void set_safe_zone(safe_zone::Profile profile);
	safe_zone::Profile safe_zone() const { return m_safe_profile; }

	/** Re-read the selected/hovered item geometry for the overlay. UI thread. */
	void refresh_overlay();

	/** Destroy the display now and never create it again; stops editing. UI thread; idempotent. */
	void shutdown();

	/**
	 * Barrier: wait until no draw callback is running. Remove/re-add of the
	 * callback takes the same lock the display holds while drawing, so on
	 * return every canvas ref the draw took has been released. Call it after
	 * dropping OwnedCanvas's reference and before the frontend releases its own,
	 * so the final canvas release never happens on the graphics thread.
	 */
	void flush();

	QPaintEngine *paintEngine() const override { return nullptr; }

protected:
	bool event(QEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;
	void leaveEvent(QEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;

private:
	using Corners = std::array<preview_edit::Vec2, 4>;

	/** Items of the active scene, libobs order (bottom first). */
	struct Snapshot {
		std::string scene_uuid;
		std::vector<preview_edit::Item> items;
		const preview_edit::Item *find(int64_t id) const;
	};

	enum class DragMode { None, Move, Resize, Group, Band };
	struct Drag {
		DragMode mode = DragMode::None;
		std::string scene_uuid;
		int64_t id = 0; ///< the grabbed item (Move, Resize, Group)
		preview_edit::Item start;
		preview_edit::Handle handle = preview_edit::Handle::None;
		preview_edit::Vec2 press_canvas;
		preview_edit::Vec2 handle_start; ///< canvas position of the grabbed handle at press
		std::vector<preview_edit::Item> others; ///< snap targets: everything not selected, plus the safe rect
		float snap_canvas = 0;
		bool changed = false;
		/** Full states read from libobs at press, one per editable dragged item (the undo snapshots). */
		std::vector<undo_stack::ItemState> befores;
		std::vector<int64_t> selection;             ///< the selection the drag belongs to (ids, selection order)
		std::vector<preview_edit::Item> members;    ///< Group: start items of every selected item (locked too)
		multi_select::GroupMove plan;               ///< Group: the last planned move (ids = editable members)
		preview_edit::Vec2 press_widget;            ///< Band: press position (device px)
		preview_edit::Vec2 band_end;                ///< Band: current corner (canvas px)
		bool additive = false;                      ///< Band: Ctrl at press, hits toggle the selection of the press
	};

	/** One selected item's outline for the graphics thread. */
	struct Outline {
		Corners corners{};
		bool locked = false;
	};

	/** What the graphics thread draws: geometry only, canvas px. */
	struct Overlay {
		std::vector<Outline> selected;
		bool show_handles = false; ///< exactly one selected item, and it is editable
		bool band = false;         ///< rubber band rectangle between band_a and band_b
		preview_edit::Vec2 band_a;
		preview_edit::Vec2 band_b;
		bool hovered = false;
		Corners hovered_corners{};
		float dpr = 1.0f; ///< device px per logical px, so line/handle sizes match the hit radius
		safe_zone::Profile safe_profile = safe_zone::Profile::Off;
	};

	void create_display();
	void destroy_display();
	static void draw(void *param, uint32_t cx, uint32_t cy);
	static void draw_overlay(const Overlay &ov, layout::Size canvas, float canvas_per_px);

	bool editing_allowed() const;
	bool take_snapshot(Snapshot &out) const;
	bool write_item(const std::string &scene_uuid, const preview_edit::Item &next) const;
	layout::Size canvas_size() const;
	preview_edit::View current_view() const;
	preview_edit::Vec2 event_pos(const QMouseEvent *event) const; ///< device px, like the display
	void finish_drag(bool restore);
	void nudge_selected(int dx, int dy, bool shift);
	bool read_transform(const std::string &scene_uuid, int64_t id, undo_stack::ItemState &out) const;
	/** Reads the states of `ids` in one scene access (order of ids; ids not found are skipped). False when none. */
	bool read_transforms(const std::string &scene_uuid, const std::vector<int64_t> &ids,
			     std::vector<undo_stack::ItemState> &out) const;
	/** The shared selection restricted to items that exist in `snap` (a stale id is pruned from the store). */
	std::vector<int64_t> valid_selection(const Snapshot &snap);
	void update_hover(const preview_edit::Vec2 &widget_px);
	void set_selected_overlay(const std::vector<preview_edit::Item> &items);
	void set_band_overlay(bool on, preview_edit::Vec2 a = {}, preview_edit::Vec2 b = {});
	static void fill_selected(Overlay &ov, const std::vector<preview_edit::Item> &items);
	void notify_edit();

	OwnedCanvas &m_canvas;
	VerticalSelection &m_selection;
	undo_stack::Stack &m_history; ///< the dock's one undo stack
	PreviewSceneAccess m_access;
	std::function<void()> m_edit_listener;
	std::function<void()> m_on_undo;
	std::function<void(const QPoint &, int64_t, const std::string &)> m_context_handler;

	std::mutex m_display_mutex; ///< guards m_display (flush may come from a libobs signal thread)
	obs_display_t *m_display = nullptr;
	bool m_screen_connected = false;
	bool m_shutdown = false;

	/* UI thread only */
	Drag m_drag;
	preview_edit::NudgeBurst m_nudge_burst; ///< consecutive arrow nudges share one undo step
	QElapsedTimer m_clock;                  ///< monotonic ms for the nudge burst
	int64_t m_hover_id = 0;
	safe_zone::Profile m_safe_profile = safe_zone::Profile::Off;

	std::mutex m_overlay_mutex; ///< guards m_overlay (UI writes, graphics thread copies)
	Overlay m_overlay;
};

} // namespace smulti
