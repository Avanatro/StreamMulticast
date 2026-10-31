/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "../core/MultiSelect.hpp"
#include "../core/UndoStack.hpp"

#include <QtCore/QObject>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace smulti {

class CanvasPreview;
class OwnedCanvas;
class VerticalItemList;
class VerticalSceneLink;
class VerticalSceneList;
class VerticalRecorder;
class VerticalReplayBuffer;

/**
 * The selection of the vertical dock (G2: single source of truth). The Sources list and the preview both read and
 * write it; neither keeps its own copy. Item ids are unique per scene only, so the selection always carries the uuid
 * of the scene the ids belong to. UI thread only; holds no libobs reference. changed() fires only when the value
 * really changes.
 *
 * Multi-select: the ids are kept in selection order and the PRIMARY item is the last element (the one clicked last;
 * after a toggle-off the new last element is primary). item_id() / item_in() return the primary, so the Sources list,
 * the transform panel and the context menu keep working on one item. set() is the single-select entry used by the
 * list; the multi-select writers are set_many() and toggle().
 */
class VerticalSelection : public QObject {
	Q_OBJECT

public:
	explicit VerticalSelection(QObject *parent = nullptr) : QObject(parent) {}

	/**
	 * Single select: ids = {item_id}, primary = item_id. Setting the item that already is the primary is a no-op:
	 * the Sources list mirrors the primary into set() on every refresh and must not collapse a multi-selection.
	 * (The preview collapses with set_many(scene, {id}, id), which always applies.)
	 */
	void set(const std::string &scene_uuid, int64_t item_id)
	{
		if (item_id == 0 || scene_uuid.empty()) {
			clear();
			return;
		}
		if (scene_uuid == m_scene_uuid && !m_ids.empty() && m_ids.back() == item_id)
			return;
		assign(scene_uuid, {item_id});
	}
	/** ids in order (duplicates and 0 dropped); `primary` moves to the end when it is listed. Empty = clear. */
	void set_many(const std::string &scene_uuid, const std::vector<int64_t> &ids, int64_t primary)
	{
		std::vector<int64_t> next;
		for (int64_t id : ids)
			if (id != 0 && id != primary && std::find(next.begin(), next.end(), id) == next.end())
				next.push_back(id);
		if (primary != 0 && std::find(ids.begin(), ids.end(), primary) != ids.end())
			next.push_back(primary);
		if (next.empty() || scene_uuid.empty()) {
			clear();
			return;
		}
		assign(scene_uuid, std::move(next));
	}
	/** Ctrl+click: multi_select::toggle on the ids of `scene_uuid` (another scene starts from empty). */
	void toggle(const std::string &scene_uuid, int64_t item_id)
	{
		if (item_id == 0 || scene_uuid.empty())
			return;
		const std::vector<int64_t> base = scene_uuid == m_scene_uuid ? m_ids : std::vector<int64_t>{};
		const std::vector<int64_t> next = multi_select::toggle(base, item_id);
		if (next.empty())
			clear();
		else
			assign(scene_uuid, next);
	}
	void clear()
	{
		if (m_ids.empty() && m_scene_uuid.empty())
			return;
		m_scene_uuid.clear();
		m_ids.clear();
		emit changed();
	}
	const std::string &scene_uuid() const { return m_scene_uuid; }
	/** The primary id (last of ids()), 0 when nothing is selected. */
	int64_t item_id() const { return m_ids.empty() ? 0 : m_ids.back(); }
	/** The primary id if it belongs to scene_uuid, else 0. */
	int64_t item_in(const std::string &scene_uuid) const
	{
		return !scene_uuid.empty() && scene_uuid == m_scene_uuid ? item_id() : 0;
	}
	/** Every selected id in selection order. */
	const std::vector<int64_t> &ids() const { return m_ids; }
	/** The selected ids if they belong to scene_uuid, else empty. */
	std::vector<int64_t> ids_in(const std::string &scene_uuid) const
	{
		return !scene_uuid.empty() && scene_uuid == m_scene_uuid ? m_ids : std::vector<int64_t>{};
	}

signals:
	void changed();

private:
	void assign(const std::string &scene_uuid, std::vector<int64_t> ids)
	{
		if (scene_uuid == m_scene_uuid && ids == m_ids)
			return;
		m_scene_uuid = scene_uuid;
		m_ids = std::move(ids);
		emit changed();
	}

	std::string m_scene_uuid;
	std::vector<int64_t> m_ids; ///< selection order; the last one is the primary
};

/**
 * Second dock ("StreamMulticast Vertical", id avanatro_streammulticast_vertical):
 * live preview of the owned vertical canvas on top, the "Record vertical" button,
 * and tabs for scenes, sources, links and the vertical recording + replay buffer settings.
 */
class VerticalCanvasDock : public QWidget {
	Q_OBJECT

public:
	VerticalCanvasDock(OwnedCanvas &canvas, VerticalRecorder &recorder, VerticalReplayBuffer &replay,
			   QWidget *parent = nullptr);
	~VerticalCanvasDock() override = default;

	/** Tear the preview display down before the canvas or the dock go away. */
	void shutdown_preview();

	/** Barrier against an in-flight preview draw (see CanvasPreview::flush). */
	void flush_preview();

	/** Rebuild the scene list (UI thread). Call after OwnedCanvas::ensure(). */
	void refresh_scenes();

	/** Rebuild the Links tab (main scene list changed). UI thread. */
	void refresh_links();

	/** Disconnect the scene list from the canvas signals; any thread. Call before the canvas is released.
	 * Also empties the undo stack (collection change / canvas removal start from no history). */
	void detach_scene_signals();

	/** Ctrl+Z: pops the newest step of the undo stack and writes it back (lock-aware). UI thread. */
	void undo_last();

private:
	QWidget *build_record_tab();
	void update_record_ui(); ///< UI thread: button state from the recorder
	void on_record_settings_changed();
	QWidget *build_replay_group(QWidget *parent);
	void update_replay_ui(); ///< UI thread: Start/Stop button, status line and memory note from the buffer
	void on_replay_settings_changed();
	void sync_history(); ///< UI thread: key the undo stack to the owned canvas and its active scene

	OwnedCanvas &m_canvas;
	VerticalRecorder &m_recorder;
	bool m_shut_down = false; ///< shutdown_preview() ran: no more refreshes
	/** The one undo history of the vertical editor (G2), passed by reference to the preview, the Sources list and
	 * the transform panel. Dies before the child widgets (deleted in ~QObject), so no child destructor may use it
	 * (today safe: ~CanvasPreview only destroys the display, and shutdown_preview() zeroed the drag first). */
	undo_stack::Stack m_history;
	VerticalSelection *m_selection = nullptr; ///< child; re-parented last so it is deleted after the widgets
	QPushButton *m_record = nullptr;
	QCheckBox *m_record_with_main = nullptr;
	QLineEdit *m_record_folder = nullptr;
	QLabel *m_record_target = nullptr;
	VerticalReplayBuffer &m_replay;
	QCheckBox *m_replay_with_main = nullptr;
	QSpinBox *m_replay_seconds = nullptr;
	QSpinBox *m_replay_max_mb = nullptr;
	QLineEdit *m_replay_folder = nullptr;
	QPushButton *m_replay_toggle = nullptr;
	QLabel *m_replay_status = nullptr;
	QLabel *m_replay_memory = nullptr;
	CanvasPreview *m_preview = nullptr;
	QComboBox *m_safe_zone = nullptr; ///< Off / TikTok / Shorts overlay profile (preview only)
	VerticalSceneList *m_scenes = nullptr;
	VerticalItemList *m_items = nullptr;
	VerticalSceneLink *m_links = nullptr;
	QTabWidget *m_tabs = nullptr;
};

} // namespace smulti
