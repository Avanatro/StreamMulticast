/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include <QtCore/QObject>
#include <QtCore/QTimer>

namespace smulti {

class EndpointRegistry;

/**
 * BitrateYieldDriver — UI-thread clock for the yield-first bitrate (core/BitrateYield).
 *
 * Every 500 ms it reads the main stream's congestion (obs_frontend_get_streaming_output(), released at
 * once; 0 when OBS is not streaming) and calls OutputController::apply_congestion_sample() on the
 * controller of every endpoint that has yield-first active. Endpoints without it are not touched.
 *
 * Threading: construct, start() and stop() on the UI thread only; the timer fires on the UI thread.
 * The registry lock is never held across a controller call (all() returns a copy, controller_for()
 * returns a shared_ptr that keeps the controller alive for the call).
 * Unload: stop() / destroy it before the controllers are stopped and before the registry and the
 * reaper go; after stop() on the UI thread no tick can run any more.
 */
class BitrateYieldDriver : public QObject {
	Q_OBJECT

public:
	explicit BitrateYieldDriver(EndpointRegistry &registry, QObject *parent = nullptr);
	~BitrateYieldDriver() override;

	void start();
	void stop();

private:
	void on_tick();

	EndpointRegistry &m_registry;
	QTimer            m_timer;
};

} // namespace smulti
