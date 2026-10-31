/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "VerticalSceneList.hpp"

#include "../core/ItemActions.hpp"
#include "../core/LockPolicy.hpp"
#include "../pipeline/Autosave.hpp"
#include "../pipeline/CanvasLookup.hpp"
#include "../pipeline/CanvasSceneNames.hpp"
#include "../pipeline/OwnedCanvas.hpp"
#include "../plugin-support.h"
#include "ImportScenesDialog.hpp"

#include <obs.h>

#include <QtCore/QMetaObject>
#include <QtCore/QStringList>
#include <QtGui/QFont>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QInputDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace smulti {

namespace {

constexpr const char *kSignals[] = {"source_add", "source_remove", "source_rename", "channel_change"};
constexpr const char *kNewSceneBase = "V Scene";

/* ---- create vertical from main scene: adapter between libobs items and item_actions::plan_scene_layout ---- */

/** Uuid of the main canvas ("" when libobs lists none). */
std::string main_canvas_uuid()
{
	for (const CanvasInfo &info : snapshot_canvases())
		if (info.is_main)
			return info.uuid;
	return {};
}

/** Scene names of the main canvas, sorted. Takes and releases its own canvas reference. */
std::vector<std::string> main_canvas_scene_names(const std::string &uuid)
{
	std::vector<std::string> names;
	if (obs_canvas_t *c = acquire_canvas(uuid)) {
		names = canvas_scene_names(c);
		obs_canvas_release(c);
	}
	std::sort(names.begin(), names.end());
	return names;
}

item_actions::BoundsType to_bounds_type(obs_bounds_type t)
{
	switch (t) {
	case OBS_BOUNDS_NONE:
		return item_actions::BoundsType::None;
	case OBS_BOUNDS_SCALE_OUTER:
		return item_actions::BoundsType::ScaleOuter;
	default: /* inner and the other bounded types: "has bounds"; the raw type is written back unchanged */
		return item_actions::BoundsType::ScaleInner;
	}
}

/* Coordinate source (why the layout input is the MAIN scene, not the copy): import_scene's copy_item already converts
 * the saved relative values with relative_to_absolute(rel, vertical_w, vertical_h), so the copy's offsets and scales are
 * main-relative values multiplied by about h_vert / h_main (nested scenes are not rescaled). plan_scene_layout expects
 * true main-canvas coordinates and applies the main->vertical scale itself; feeding it the copy would scale twice.
 * get_info2 of the main scene's items gives the true main coordinates. The main scene is only read. */
struct LayoutRead {
	std::vector<item_actions::SceneItemTransform> items; ///< enumeration order of the main scene
	std::vector<obs_bounds_type> raw_bounds;             ///< same index; the plan keeps the type: write the raw one
	std::vector<obs_source_t *> sources;                 ///< same index, no refs (owned by the items)
};

/** Reads one top-level item as it is (groups / nested scenes are single items, never entered). */
bool read_layout_item(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *out = static_cast<LayoutRead *>(param);
	obs_transform_info info = {};
	obs_sceneitem_get_info2(item, &info);
	obs_sceneitem_crop crop = {};
	obs_sceneitem_get_crop(item, &crop);

	item_actions::SceneItemTransform it;
	it.id = obs_sceneitem_get_id(item);
	it.t.pos = {info.pos.x, info.pos.y};
	it.t.rot = info.rot;
	it.t.scale = {info.scale.x, info.scale.y};
	it.t.alignment = info.alignment;
	it.t.bounds_type = to_bounds_type(info.bounds_type);
	it.t.bounds = {info.bounds.x, info.bounds.y};
	it.t.bounds_alignment = info.bounds_alignment;
	it.t.crop = {crop.left, crop.top, crop.right, crop.bottom};
	/* Uncropped base size; 0 (audio-only source, not ready yet) simply means "not trimmed". */
	obs_source_t *src = obs_sceneitem_get_source(item); // owned by the item, no ref taken
	if (src)
		it.source = {obs_source_get_base_width(src), obs_source_get_base_height(src)};
	out->items.push_back(it);
	out->raw_bounds.push_back(info.bounds_type);
	out->sources.push_back(src);
	return true;
}

/** Item refs of the copy in enumeration order (the import added them in the main scene's order). */
bool collect_copy_item(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	obs_sceneitem_addref(item);
	static_cast<std::vector<obs_sceneitem_t *> *>(param)->push_back(item);
	return true;
}

/** Same write as VerticalItemList::apply_transform (one deferred set_info2 + set_crop), behind the lock gate. */
bool write_layout_item(obs_sceneitem_t *item, const item_actions::Transform &t, obs_bounds_type raw_bounds)
{
	if (!lock_policy::may_write(obs_sceneitem_locked(item)))
		return false;
	obs_transform_info info = {};
	obs_sceneitem_get_info2(item, &info); // keeps crop_to_bounds
	vec2_set(&info.pos, t.pos.x, t.pos.y);
	info.rot = t.rot;
	vec2_set(&info.scale, t.scale.x, t.scale.y);
	info.alignment = t.alignment;
	info.bounds_type = raw_bounds;
	vec2_set(&info.bounds, t.bounds.x, t.bounds.y);
	info.bounds_alignment = t.bounds_alignment;
	obs_sceneitem_crop crop = {};
	crop.left = t.crop.left;
	crop.top = t.crop.top;
	crop.right = t.crop.right;
	crop.bottom = t.crop.bottom;

	obs_sceneitem_defer_update_begin(item);
	obs_sceneitem_set_info2(item, &info);
	obs_sceneitem_set_crop(item, &crop);
	obs_sceneitem_defer_update_end(item);
	return true;
}

struct LayoutResult {
	bool ok = false;
	bool mismatch = false; ///< item count or sources of main scene and copy differ: nothing was laid out
	size_t written = 0;
	size_t locked = 0;
	size_t trimmed = 0;
};

/**
 * Lays out the freshly imported scene `copy_name` of the owned canvas once (Fill / Crop are not idempotent), from the
 * transforms of the main scene it was copied from, matched by index. Any count or source mismatch lays out nothing.
 */
LayoutResult lay_out_new_scene(obs_canvas_t *dst, const std::string &copy_name, const std::string &main_uuid,
			       const std::string &main_scene, item_actions::SceneLayout mode)
{
	LayoutResult res;
	obs_video_info main_ovi = {};
	obs_video_info vert_ovi = {};
	if (!obs_get_video_info(&main_ovi) || !obs_canvas_get_video_info(dst, &vert_ovi))
		return res;

	LayoutRead read;
	obs_canvas_t *main_canvas = acquire_canvas(main_uuid);
	obs_scene_t *main = main_canvas ? obs_canvas_get_scene_by_name(main_canvas, main_scene.c_str()) : nullptr;
	if (main)
		obs_scene_enum_items(main, read_layout_item, &read); // read-only
	obs_scene_t *copy = obs_canvas_get_scene_by_name(dst, copy_name.c_str());   // owned canvas only
	std::vector<obs_sceneitem_t *> copy_items;
	if (copy)
		obs_scene_enum_items(copy, collect_copy_item, &copy_items);

	if (main && copy) {
		res.ok = true;
		bool same = copy_items.size() == read.items.size();
		for (size_t i = 0; same && i < copy_items.size(); ++i)
			same = obs_sceneitem_get_source(copy_items[i]) == read.sources[i];
		if (!same) {
			res.mismatch = true;
		} else {
			const std::vector<item_actions::ScenePlacement> plan = item_actions::plan_scene_layout(
				read.items, {main_ovi.base_width, main_ovi.base_height},
				{vert_ovi.base_width, vert_ovi.base_height}, mode);
			for (size_t i = 0; i < plan.size() && i < copy_items.size(); ++i) {
				if (write_layout_item(copy_items[i], plan[i].t, read.raw_bounds[i]))
					++res.written;
				else
					++res.locked;
				if (plan[i].trimmed)
					++res.trimmed;
			}
		}
	}
	for (obs_sceneitem_t *item : copy_items)
		obs_sceneitem_release(item);
	if (copy)
		obs_scene_release(copy);
	if (main)
		obs_scene_release(main);
	if (main_canvas)
		obs_canvas_release(main_canvas);
	return res;
}

} // namespace

VerticalSceneList::VerticalSceneList(OwnedCanvas &canvas, QWidget *parent) : QWidget(parent), m_canvas(canvas)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(4);

	m_list = new QListWidget(this);
	m_list->setSelectionMode(QAbstractItemView::SingleSelection);
	layout->addWidget(m_list, 1);

	auto *buttons = new QHBoxLayout();
	buttons->setSpacing(4);
	m_add_btn = new QPushButton(tr("Add"), this);
	m_rename_btn = new QPushButton(tr("Rename"), this);
	m_remove_btn = new QPushButton(tr("Remove"), this);
	m_active_btn = new QPushButton(tr("Set active"), this);
	for (QPushButton *b : {m_add_btn, m_rename_btn, m_remove_btn, m_active_btn})
		buttons->addWidget(b);
	layout->addLayout(buttons);

	m_import_btn = new QPushButton(tr("Import scenes from canvas..."), this);
	layout->addWidget(m_import_btn);

	m_create_btn = new QPushButton(tr("Create vertical from main scene..."), this);
	layout->addWidget(m_create_btn);

	m_status = new QLabel(this);
	m_status->setWordWrap(true);
	layout->addWidget(m_status);

	connect(m_add_btn, &QPushButton::clicked, this, &VerticalSceneList::on_add);
	connect(m_rename_btn, &QPushButton::clicked, this, &VerticalSceneList::on_rename);
	connect(m_remove_btn, &QPushButton::clicked, this, &VerticalSceneList::on_remove);
	connect(m_active_btn, &QPushButton::clicked, this, &VerticalSceneList::on_set_active);
	connect(m_import_btn, &QPushButton::clicked, this, &VerticalSceneList::on_import);
	connect(m_create_btn, &QPushButton::clicked, this, &VerticalSceneList::on_create_from_main);
	connect(m_list, &QListWidget::currentRowChanged, this, &VerticalSceneList::update_buttons);
	connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { on_set_active(); });

	refresh();
}

VerticalSceneList::~VerticalSceneList()
{
	shutdown();
}

/* ---- signals ---------------------------------------------------------- */

void VerticalSceneList::on_canvas_signal(void *param, calldata_t *)
{
	/* Any thread, possibly with libobs locks held: only queue a coalesced refresh, touch nothing else. */
	static_cast<VerticalSceneList *>(param)->queue_refresh();
}

void VerticalSceneList::queue_refresh()
{
	if (m_refresh_queued.exchange(true))
		return;
	QMetaObject::invokeMethod(
		this,
		[this] {
			m_refresh_queued = false;
			if (m_shutdown.load())
				return;
			refresh();
		},
		Qt::QueuedConnection);
}

void VerticalSceneList::connect_signals(obs_canvas_t *canvas)
{
	if (m_shutdown.load())
		return;
	const char *uuid_c = obs_canvas_get_uuid(canvas);
	const std::string uuid = uuid_c ? uuid_c : "";
	{
		std::lock_guard<std::mutex> lock(m_conn_mutex);
		if (m_conn_weak && m_conn_uuid == uuid)
			return; // already connected to this canvas
	}
	detach_signals(); // a different canvas than before

	signal_handler_t *handler = obs_canvas_get_signal_handler(canvas);
	if (!handler)
		return;
	std::lock_guard<std::mutex> lock(m_conn_mutex);
	if (m_shutdown.load())
		return;
	for (const char *sig : kSignals)
		signal_handler_connect(handler, sig, &VerticalSceneList::on_canvas_signal, this);
	m_conn_weak = obs_canvas_get_weak_canvas(canvas);
	m_conn_uuid = uuid;
}

void VerticalSceneList::shutdown()
{
	m_shutdown = true;
	detach_signals();
}

void VerticalSceneList::detach_signals()
{
	std::lock_guard<std::mutex> lock(m_conn_mutex);
	if (!m_conn_weak)
		return;
	/* Only touch the handler while the canvas is provably alive. When it is already gone, its handler
	 * (and our registrations with it) are gone too. When called from the canvas_remove signal the
	 * remover still holds its own ref, so the release below is never the last one. */
	obs_canvas_t *c = obs_weak_canvas_get_canvas(m_conn_weak);
	if (c) {
		signal_handler_t *handler = obs_canvas_get_signal_handler(c);
		if (handler) {
			for (const char *sig : kSignals)
				signal_handler_disconnect(handler, sig, &VerticalSceneList::on_canvas_signal, this);
		}
		obs_canvas_release(c);
	}
	obs_weak_canvas_release(m_conn_weak);
	m_conn_weak = nullptr;
	m_conn_uuid.clear();
}

/* ---- list ------------------------------------------------------------- */

void VerticalSceneList::refresh()
{
	if (m_shutdown.load())
		return; // unload may destroy the owned canvas before the dock is removed
	const QString previous = selected_scene();

	std::vector<std::string> scenes;
	std::string active;
	bool have_canvas = false;

	obs_canvas_t *canvas = m_canvas.get_ref();
	if (canvas) {
		have_canvas = true;
		connect_signals(canvas);
		scenes = canvas_scene_names(canvas);
		active = OwnedCanvas::active_scene_name(canvas); // destination while a transition runs
		obs_canvas_release(canvas);
	} else {
		detach_signals();
	}

	m_list->blockSignals(true);
	m_list->clear();
	int select_row = -1;
	for (const std::string &n : scenes) {
		const QString name = QString::fromStdString(n);
		const bool is_active = (n == active);
		auto *item = new QListWidgetItem(is_active ? tr("%1  (active)").arg(name) : name, m_list);
		item->setData(Qt::UserRole, name);
		if (is_active) {
			QFont f = item->font();
			f.setBold(true);
			item->setFont(f);
		}
		if (name == previous)
			select_row = m_list->count() - 1;
	}
	if (select_row >= 0)
		m_list->setCurrentRow(select_row);
	m_list->blockSignals(false);

	set_status(have_canvas ? QString() : tr("The vertical canvas is not available yet."));
	update_buttons();
}

QString VerticalSceneList::selected_scene() const
{
	const QListWidgetItem *item = m_list ? m_list->currentItem() : nullptr;
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void VerticalSceneList::set_status(const QString &text)
{
	m_status->setText(text);
	m_status->setVisible(!text.isEmpty());
}

void VerticalSceneList::update_buttons()
{
	const bool canvas_ok = !m_canvas.uuid().empty();
	const bool has_sel = !selected_scene().isEmpty();
	m_add_btn->setEnabled(canvas_ok);
	m_import_btn->setEnabled(canvas_ok);
	m_create_btn->setEnabled(canvas_ok);
	m_rename_btn->setEnabled(canvas_ok && has_sel);
	m_remove_btn->setEnabled(canvas_ok && has_sel);
	m_active_btn->setEnabled(canvas_ok && has_sel);
}

/* ---- actions ---------------------------------------------------------- */

void VerticalSceneList::on_add()
{
	if (m_shutdown.load())
		return;
	obs_canvas_t *canvas = m_canvas.get_ref();
	if (!canvas) {
		refresh();
		return;
	}

	const std::string name = item_actions::unique_name(
		kNewSceneBase, [&](const std::string &n) { return canvas_has_name(canvas, n); });
	obs_scene_t *scene = obs_canvas_scene_create(canvas, name.c_str());
	const bool created = scene != nullptr;
	if (scene) {
		/* The canvas keeps its own refs (SCENE_REF); a first scene becomes the active one. */
		obs_source_t *current = OwnedCanvas::active_scene_ref(canvas);
		if (current)
			obs_source_release(current);
		else
			m_canvas.switch_scene(canvas, obs_scene_get_source(scene), SceneSwitch::Instant);
		obs_scene_release(scene);
	}
	obs_canvas_release(canvas);

	refresh();
	if (!created)
		set_status(tr("Could not create a scene."));
	else
		request_autosave("create scene");
}

void VerticalSceneList::on_rename()
{
	if (m_shutdown.load())
		return;
	const QString old_name = selected_scene();
	if (old_name.isEmpty())
		return;

	/* The dialog runs an event loop: no libobs reference may be held across it. */
	bool ok = false;
	const QString entered =
		QInputDialog::getText(this, tr("Rename scene"), tr("Scene name:"), QLineEdit::Normal, old_name, &ok);
	if (m_shutdown.load() || !ok)
		return;
	const QString new_name = entered.trimmed();
	if (new_name.isEmpty()) {
		set_status(tr("The scene name must not be empty."));
		return;
	}
	if (new_name == old_name)
		return;

	obs_canvas_t *canvas = m_canvas.get_ref();
	if (!canvas) {
		refresh();
		return;
	}

	QString error;
	bool renamed = false;
	obs_scene_t *scene = obs_canvas_get_scene_by_name(canvas, old_name.toUtf8().constData());
	if (!scene) {
		error = tr("The scene no longer exists.");
	} else if (canvas_has_name(canvas, new_name.toStdString())) {
		error = tr("A scene or source named \"%1\" already exists.").arg(new_name);
	} else {
		obs_source_set_name(obs_scene_get_source(scene), new_name.toUtf8().constData());
		renamed = true;
	}
	if (scene)
		obs_scene_release(scene);
	obs_canvas_release(canvas);

	refresh();
	set_status(error);
	if (renamed)
		request_autosave("rename scene");
}

void VerticalSceneList::on_remove()
{
	if (m_shutdown.load())
		return;
	const QString name = selected_scene();
	if (name.isEmpty())
		return;

	/* Confirmation first (event loop): no libobs reference is held while it is open. */
	const auto answer = QMessageBox::question(this, tr("Remove scene"),
						  tr("Remove the scene \"%1\" from the vertical canvas?").arg(name),
						  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
	if (m_shutdown.load() || answer != QMessageBox::Yes)
		return;

	obs_canvas_t *canvas = m_canvas.get_ref();
	if (!canvas) {
		refresh();
		return;
	}

	QString error;
	obs_scene_t *scene = obs_canvas_get_scene_by_name(canvas, name.toUtf8().constData());
	bool removed = false;
	obs_source_t *source = scene ? obs_scene_get_source(scene) : nullptr;
	/* New strong ref to the canvas the scene belongs to (INV-6 guard). */
	obs_canvas_t *scene_canvas = source ? obs_source_get_canvas(source) : nullptr;
	const char *scene_canvas_uuid = scene_canvas ? obs_canvas_get_uuid(scene_canvas) : nullptr;

	if (!scene) {
		error = tr("The scene no longer exists.");
	} else if (!scene_canvas || scene_canvas != canvas || !scene_canvas_uuid ||
		   m_canvas.uuid() != scene_canvas_uuid) {
		/* Never remove a scene of another canvas (Aitum Vertical, main). */
		error = tr("The scene does not belong to the vertical canvas; nothing was removed.");
	} else {
		const std::vector<std::string> scenes = canvas_scene_names(canvas);
		if (scenes.size() <= 1) {
			error = tr("The last scene cannot be removed; add another scene first.");
		} else {
			const std::string removing = name.toStdString();
			if (OwnedCanvas::active_scene_name(canvas) == removing) {
				/* Hand over to another scene first (instantly) so the preview never loses its scene. */
				for (const std::string &other : scenes) {
					if (other == removing)
						continue;
					obs_scene_t *next = obs_canvas_get_scene_by_name(canvas, other.c_str());
					if (next) {
						m_canvas.switch_scene(canvas, obs_scene_get_source(next),
								      SceneSwitch::Instant);
						obs_scene_release(next);
						break;
					}
				}
			}
			obs_canvas_scene_remove(scene);
			obs_source_remove(source); // marks it removed and signals "remove" to its listeners
			removed = true;
		}
	}

	if (scene_canvas)
		obs_canvas_release(scene_canvas);
	if (scene)
		obs_scene_release(scene);
	obs_canvas_release(canvas);

	refresh();
	set_status(error);
	if (removed)
		request_autosave("remove scene");
}

void VerticalSceneList::on_set_active()
{
	if (m_shutdown.load())
		return;
	const QString name = selected_scene();
	if (name.isEmpty())
		return;

	obs_canvas_t *canvas = m_canvas.get_ref();
	if (!canvas) {
		refresh();
		return;
	}

	/* Same mechanism OwnedCanvas uses: the active scene is what OwnedCanvas::on_save_load stores in the
	 * collection and ensure() restores. Animated with the vertical transition setting (follow main: the
	 * current main transition and duration; cut: instant; custom: that transition). */
	QString error;
	obs_scene_t *scene = obs_canvas_get_scene_by_name(canvas, name.toUtf8().constData());
	if (scene) {
		m_canvas.switch_scene(canvas, obs_scene_get_source(scene), SceneSwitch::Manual);
		obs_scene_release(scene);
	} else {
		error = tr("The scene no longer exists.");
	}
	obs_canvas_release(canvas);

	refresh();
	set_status(error);
	if (error.isEmpty())
		request_autosave("set active scene");
}

void VerticalSceneList::on_import()
{
	if (m_shutdown.load())
		return;

	/* The dialog runs an event loop and keeps no libobs reference; import_scene() takes and releases
	 * its own references per scene. Only plain uuids and names cross the dialog. */
	ImportScenesDialog dialog(m_canvas, this);
	if (dialog.exec() != QDialog::Accepted || m_shutdown.load())
		return;
	const std::vector<ImportSelection> picked = dialog.selection();
	if (picked.empty())
		return;

	int imported = 0;
	QStringList problems;
	for (const ImportSelection &sel : picked) {
		if (m_shutdown.load())
			return;
		const ImportOutcome r = import_scene(m_canvas, sel);
		const QString scene = QString::fromStdString(sel.scene_name);
		if (r.ok)
			++imported;
		else
			problems << tr("\"%1\": %2").arg(scene, QString::fromStdString(r.message));
		if (!r.stranded.empty())
			problems << tr("A temporary copy \"%1\" stayed in the source canvas; remove it there manually.")
					    .arg(QString::fromStdString(r.stranded));
		if (r.source_changed)
			problems << tr("The scene list of the source canvas changed during the import of \"%1\".")
					    .arg(scene);
	}

	refresh();
	if (imported > 0)
		request_autosave("import scenes");
	QString status = tr("Imported %n scene(s).", nullptr, imported);
	if (!problems.isEmpty())
		status += QStringLiteral(" ") + problems.join(QStringLiteral(" "));
	set_status(status);
}

void VerticalSceneList::on_create_from_main()
{
	if (m_shutdown.load())
		return;

	const std::string main_uuid = main_canvas_uuid();
	const std::vector<std::string> mains = main_canvas_scene_names(main_uuid);
	if (main_uuid.empty() || mains.empty()) {
		set_status(tr("The main canvas has no scenes to copy."));
		return;
	}

	/* The dialog runs an event loop: no libobs reference is held while it is open, only names. */
	QDialog dialog(this);
	dialog.setWindowTitle(tr("Create vertical from main scene"));
	auto *form = new QFormLayout(&dialog);
	auto *scene_box = new QComboBox(&dialog);
	for (const std::string &n : mains)
		scene_box->addItem(QString::fromStdString(n));
	auto *layout_box = new QComboBox(&dialog);
	layout_box->addItem(tr("Fit"), static_cast<int>(item_actions::SceneLayout::Fit));
	layout_box->addItem(tr("Fill"), static_cast<int>(item_actions::SceneLayout::Fill));
	layout_box->addItem(tr("Crop"), static_cast<int>(item_actions::SceneLayout::Crop));
	layout_box->setCurrentIndex(0); // Fit
	form->addRow(tr("Main scene:"), scene_box);
	form->addRow(tr("Layout:"), layout_box);
	auto *hint = new QLabel(tr("Sources are shared with the main scene. Fit shows the whole picture, Fill covers the "
				   "canvas, Crop also trims the overflow from the source."),
				&dialog);
	hint->setWordWrap(true);
	form->addRow(hint);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	buttons->button(QDialogButtonBox::Ok)->setText(tr("Create"));
	connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	form->addRow(buttons);

	if (dialog.exec() != QDialog::Accepted || m_shutdown.load())
		return;
	const std::string main_scene = scene_box->currentText().toStdString();
	const auto mode = static_cast<item_actions::SceneLayout>(layout_box->currentData().toInt());
	if (main_scene.empty())
		return;

	obs_canvas_t *canvas = m_canvas.get_ref();
	if (!canvas) {
		refresh();
		return;
	}
	ImportSelection sel;
	sel.canvas_uuid = main_uuid;
	sel.scene_name = main_scene;
	sel.allow_main_source = true;
	sel.target_name = item_actions::unique_name("V " + main_scene,
						    [&](const std::string &n) { return canvas_has_name(canvas, n); });
	obs_canvas_release(canvas); // import_scene takes its own references

	const ImportOutcome r = import_scene(m_canvas, sel);
	QString status;
	if (!r.ok || r.source_changed) {
		/* Nothing is laid out. A copy that exists stays as imported (the owned canvas only). */
		const QString msg = !r.ok ? QString::fromStdString(r.message)
					  : tr("The scene list of the main canvas changed during the import; the copy was not "
					       "laid out.");
		obs_log(LOG_WARNING, "create-from-main: \"%s\": %s", main_scene.c_str(), msg.toUtf8().constData());
		status = tr("\"%1\": %2").arg(QString::fromStdString(main_scene), msg);
	} else {
		LayoutResult laid;
		if (obs_canvas_t *dst = m_canvas.get_ref()) {
			laid = lay_out_new_scene(dst, r.final_name, main_uuid, main_scene, mode);
			obs_canvas_release(dst);
		}
		if (laid.ok && laid.mismatch) {
			obs_log(LOG_WARNING, "create-from-main: \"%s\" -> \"%s\": item list differs from the main scene, not laid out",
				main_scene.c_str(), r.final_name.c_str());
			status = tr("Created \"%1\" as imported: its items differ from the main scene (some could not be "
				    "copied), so the layout was skipped.")
					 .arg(QString::fromStdString(r.final_name));
		} else if (laid.ok) {
			obs_log(LOG_INFO, "create-from-main: \"%s\" -> \"%s\": %zu item(s) laid out, %zu locked, %zu trimmed",
				main_scene.c_str(), r.final_name.c_str(), laid.written, laid.locked, laid.trimmed);
			status = tr("Created \"%1\".").arg(QString::fromStdString(r.final_name));
			if (laid.locked > 0)
				status += QStringLiteral(" ") + tr("%n locked item(s) were left as copied.", nullptr,
								   static_cast<int>(laid.locked));
		} else {
			obs_log(LOG_WARNING, "create-from-main: \"%s\" was imported but could not be laid out",
				r.final_name.c_str());
			status = tr("Created \"%1\" but could not lay it out.").arg(QString::fromStdString(r.final_name));
		}
	}

	refresh();
	if (r.ok)
		request_autosave("create vertical from main");
	set_status(status);
}

} // namespace smulti
