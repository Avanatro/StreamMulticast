/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "../core/EndpointRegistry.hpp"

#include <QtWidgets/QWidget>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QCheckBox>

class QTimer;

namespace smulti {

/**
 * EndpointCard — compact widget representing one endpoint in the ConfigTab.
 *
 * Shows: name, status LED (colour square), enabled toggle, Start/Stop button,
 * Edit button, Delete button.
 * Emits editRequested(id) when user clicks Edit.
 * Emits enableToggled(id, enabled) when toggle changes.
 * Emits startRequested(id) / stopRequested(id) when the Start / Stop button is clicked.
 * The Start/Stop label follows set_active(), which ConfigTab refreshes once a second.
 */
class EndpointCard : public QWidget {
	Q_OBJECT

public:
	explicit EndpointCard(const Endpoint &ep, QWidget *parent = nullptr);

	void update_state(const Endpoint &ep);
	/** The endpoint's output is live, starting or reconnecting: the button reads "Stop", else "Start". */
	void set_active(bool active);
	const std::string &endpoint_id() const { return m_id; }

signals:
	void editRequested(const std::string &id);
	void enableToggled(const std::string &id, bool enabled);
	void deleteRequested(const std::string &id);
	void startRequested(const std::string &id);
	void stopRequested(const std::string &id);

private:
	void setup_ui();
	void refresh_run_button();

	std::string  m_id;
	Endpoint     m_ep;
	bool         m_active {false};

	QLabel      *m_name_label   {nullptr};
	QLabel      *m_status_led   {nullptr};
	QCheckBox   *m_enabled_cb   {nullptr};
	QPushButton *m_run_btn      {nullptr};
	QPushButton *m_edit_btn     {nullptr};
	QPushButton *m_delete_btn   {nullptr};
};

/**
 * ConfigTab — Tab 2 of the MultistreamDock.
 *
 * Displays a vertical list of EndpointCard widgets in a QScrollArea.
 * A QListWidget wrapper handles drag-to-reorder (drops are mapped to
 * EndpointRegistry::reorder() calls).
 *
 * "Add Endpoint" button at the bottom opens EndpointDialog with a fresh endpoint.
 *
 * Subscribes to EndpointRegistry observer notifications for live updates.
 *
 * AVANATRO-VERIFY: Drag-to-reorder via QListWidget — we use a QListWidget
 * whose items are mapped to EndpointCard widgets via QListWidgetItem::setSizeHint
 * + setItemWidget.  This pattern works but prevents custom drag visuals.
 * An alternative is QAbstractItemModel with DragDropMode.  Current impl is
 * functional but basic — upgrade noted for v1.1.
 */
class ConfigTab : public QWidget {
	Q_OBJECT

public:
	explicit ConfigTab(EndpointRegistry &registry, QWidget *parent = nullptr);
	~ConfigTab() override;

private slots:
	void on_add_endpoint();
	void on_edit_endpoint(const std::string &id);
	void on_toggle_endpoint(const std::string &id, bool enabled);
	void on_delete_endpoint(const std::string &id);
	void on_start_endpoint(const std::string &id);
	void on_stop_endpoint(const std::string &id);
	void on_list_reorder();
	void refresh_run_state();

private:
	void setup_ui();
	void rebuild_list();
	/**
	 * Start one endpoint after the duplicate check (a running endpoint or the live OBS main stream with the
	 * same server+key refuses it with a warning). Starting never needs the main stream. UI thread.
	 * Returns true when start() was called.
	 */
	bool start_endpoint_checked(const Endpoint &ep);
	void on_registry_changed(ChangeKind kind, const Endpoint &ep);

	EndpointRegistry &m_registry;

	QListWidget  *m_list       {nullptr};
	QPushButton  *m_add_btn    {nullptr};
	QTimer       *m_refresh_timer {nullptr}; ///< 1 Hz: Start/Stop labels follow the controllers

	int m_observer_token = -1;
};

} // namespace smulti
