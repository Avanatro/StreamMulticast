/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "BitrateYieldDriver.hpp"

#include "../core/BitrateYield.hpp"
#include "../core/EndpointRegistry.hpp"
#include "OutputController.hpp"

#include <obs-frontend-api.h>
#include <obs.h>
#include <util/platform.h>

#include <memory>
#include <vector>

namespace smulti {

namespace {

constexpr int kTickMs = 500;

/* Congestion of the main stream output, 0 when OBS is not streaming. The frontend hands out a strong ref. */
float main_output_congestion()
{
	obs_output_t *main_output = obs_frontend_get_streaming_output();
	if (!main_output)
		return 0.0f;
	const float congestion = obs_output_active(main_output) ? obs_output_get_congestion(main_output) : 0.0f;
	obs_output_release(main_output);
	return congestion;
}

} // namespace

BitrateYieldDriver::BitrateYieldDriver(EndpointRegistry &registry, QObject *parent)
	: QObject(parent), m_registry(registry), m_timer(this)
{
	m_timer.setInterval(kTickMs);
	connect(&m_timer, &QTimer::timeout, this, [this] { on_tick(); });
}

BitrateYieldDriver::~BitrateYieldDriver()
{
	stop();
}

void BitrateYieldDriver::start()
{
	if (!m_timer.isActive())
		m_timer.start();
}

void BitrateYieldDriver::stop()
{
	m_timer.stop();
}

void BitrateYieldDriver::on_tick()
{
	std::vector<std::shared_ptr<OutputController>> controllers;
	for (const auto &ep : m_registry.all()) {
		if (!bitrate_yield::active(ep))
			continue;
		if (auto ctrl = m_registry.controller_for(ep.id))
			controllers.push_back(std::move(ctrl));
	}
	if (controllers.empty())
		return;

	/* Monotonic and never negative; the policy only compares differences. */
	const int64_t now_ms = static_cast<int64_t>(os_gettime_ns() / 1000000ULL);
	const float main_congestion = main_output_congestion();
	for (const auto &ctrl : controllers)
		ctrl->apply_congestion_sample(main_congestion, now_ms);
}

} // namespace smulti
