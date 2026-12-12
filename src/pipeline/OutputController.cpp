/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "OutputController.hpp"
#include "ControllerReaper.hpp"
#include "CanvasLookup.hpp"
#include "../core/CanvasResolve.hpp"
#include "../plugin-support.h"
#ifdef SMULTI_STREAMLABS_TIKTOK
#include "StreamlabsClient.hpp"
#include "StreamlabsTokenVault.hpp"
#endif

#include <obs.h>
#include <obs-output.h>
#include <obs-data.h>
#include <signal.h>
#include <util/threading.h>

#include <chrono>
#include <thread>
#include <cassert>

namespace smulti {

namespace {

/* -----------------------------------------------------------------------
 * Stop-code classification (verified against <obs-defs.h> in OBS 31.1.1):
 *   OBS_OUTPUT_SUCCESS        =  0  — intentional stop, no reconnect
 *   OBS_OUTPUT_BAD_PATH       = -1  — invalid server URL, hard fail
 *   OBS_OUTPUT_CONNECT_FAILED = -2  — reconnect-eligible
 *   OBS_OUTPUT_INVALID_STREAM = -3  — invalid/rejected stream key, hard fail
 *   OBS_OUTPUT_ERROR          = -4  — reconnect-eligible
 *   OBS_OUTPUT_DISCONNECTED   = -5  — reconnect-eligible
 *   OBS_OUTPUT_UNSUPPORTED    = -6  — hard fail
 *   OBS_OUTPUT_NO_SPACE       = -7  — hard fail
 *   OBS_OUTPUT_ENCODE_ERROR   = -8  — reconnect-eligible
 *   OBS_OUTPUT_HDR_DISABLED   = -9  — hard fail
 * ----------------------------------------------------------------------- */
static_assert(kStopCodeConnectFailed == OBS_OUTPUT_CONNECT_FAILED && kStopCodeError == OBS_OUTPUT_ERROR &&
		      kStopCodeDisconnected == OBS_OUTPUT_DISCONNECTED && kStopCodeEncodeError == OBS_OUTPUT_ENCODE_ERROR,
	      "core/EncoderRecovery stop codes must match obs-defs.h");

/* rtmp_output setting name (libobs plugins/obs-outputs/rtmp-stream.h OPT_DYN_BITRATE). */
constexpr const char *kOptDynBitrate = "dyn_bitrate";

constexpr const char *kEncoderFallbackError = "Encoder fallback: x264 veryfast";

/** Short backend name for the fallback warning ("NVENC" in the usual case). */
const char *backend_short_name(EncoderBackend backend)
{
	switch (backend) {
	case EncoderBackend::NVENC: return "NVENC";
	case EncoderBackend::QSV:   return "QSV";
	case EncoderBackend::AMF:   return "AMF";
	default:                    return "x264";
	}
}

/** obs_x264 is registered (cached enumeration, see EncoderFactory). Call outside m_mutex. */
bool x264_registered()
{
	return EncoderFactory::available_encoder_types().count(
		       EncoderFactory::encoder_type_id(EncoderBackend::X264)) != 0;
}

bool is_hard_fail_code(int code)
{
	return code == OBS_OUTPUT_INVALID_STREAM || code == OBS_OUTPUT_BAD_PATH ||
	       code == OBS_OUTPUT_UNSUPPORTED || code == OBS_OUTPUT_NO_SPACE ||
	       code == OBS_OUTPUT_HDR_DISABLED;
}

const char *hard_fail_message(int code)
{
	switch (code) {
	case OBS_OUTPUT_INVALID_STREAM: return "Invalid stream key (rejected by server)";
	case OBS_OUTPUT_BAD_PATH:       return "Invalid server URL";
	case OBS_OUTPUT_UNSUPPORTED:    return "Unsupported output configuration";
	case OBS_OUTPUT_NO_SPACE:       return "No space left for output data";
	case OBS_OUTPUT_HDR_DISABLED:   return "HDR is disabled for this output";
	default:                        return "Output failed";
	}
}

} // anonymous namespace

/* -----------------------------------------------------------------------
 * reconnect_delay_seconds — pure function (no libobs dependency, testable)
 *
 * Backoff sequence: 1s / 2s / 5s / 10s / 30s / 60s
 * Returns -1 if attempt >= max_attempts (caller → FailedHard).
 * ----------------------------------------------------------------------- */
int reconnect_delay_seconds(int attempt, int max_attempts)
{
	if (attempt >= max_attempts)
		return -1;

	static const int schedule[] = {1, 2, 5, 10, 30, 60};
	constexpr int schedule_len  = static_cast<int>(sizeof(schedule) / sizeof(schedule[0]));

	int idx = attempt < schedule_len ? attempt : (schedule_len - 1);
	return schedule[idx];
}

/* -----------------------------------------------------------------------
 * Constructor / Destructor
 * ----------------------------------------------------------------------- */
OutputController::OutputController(const Endpoint &ep, ControllerReaper &reaper)
	: m_endpoint(ep)
	, m_reaper(reaper)
{
}

OutputController::~OutputController()
{
	/* Idempotency safety net: normal teardown goes through
	 * shutdown_blocking() via the ControllerReaper (see EndpointRegistry and
	 * plugin-main.cpp).  This call is a no-op if that already happened.  It
	 * only does real (and potentially blocking) work for a controller that
	 * was destroyed without ever being handed to the reaper — e.g. a
	 * construction-failure path.  It still must not run on the Qt UI thread
	 * with a stuck output; callers are responsible for routing controllers
	 * through the reaper instead of destroying them directly on that thread. */
	shutdown_blocking();
}

/* -----------------------------------------------------------------------
 * State helpers
 * ----------------------------------------------------------------------- */
void OutputController::set_state(OutputState s)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_state = s;
}

OutputState OutputController::state() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_state;
}

std::string OutputController::bound_canvas_uuid() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_canvas ? m_canvas_uuid : std::string();
}

bool OutputController::is_running() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_state == OutputState::Live || m_state == OutputState::Starting;
}

bool OutputController::is_active() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_state == OutputState::Live || m_state == OutputState::Starting ||
	       m_state == OutputState::Reconnecting;
}

std::string OutputController::last_error() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_last_error;
}

OutputController::SampleData OutputController::sample() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	SampleData data;
	data.video_target_kbps = m_endpoint.video_bitrate_kbps;
	if (!m_output)
		return data; // active=false, zeroed — output already released or never created

	/* obs_output_active() is true while libobs retries the connection itself (active || reconnecting), but
	 * nothing is being sent then and the byte counter restarts with the new connection.  Report such an
	 * output as inactive so HealthSampler's inactive branch (M1) resets the bitrate window. */
	data.active = obs_output_active(m_output) && !obs_output_reconnecting(m_output);
	if (data.active) {
		data.total_bytes    = obs_output_get_total_bytes(m_output);
		data.frames_dropped = obs_output_get_frames_dropped(m_output);
		data.total_frames   = obs_output_get_total_frames(m_output);

		if (m_state == OutputState::Live) {
			if (bitrate_yield::active(m_endpoint)) {
				/* Yield-first lowers the bitrate on purpose (TASK-18); lock-free atomic. */
				data.video_target_kbps = effective_video_kbps();
			} else if (m_endpoint.dynamic_bitrate && m_video_enc &&
				   (obs_encoder_get_caps(m_video_enc) & OBS_ENCODER_CAP_DYN_BITRATE) != 0) {
				/* libobs dynamic bitrate writes its current value into the encoder settings
				 * (dbr_set_bitrate). m_video_enc cannot be released while m_mutex is held (every
				 * release takes it out of the field under this mutex first); the settings ref is
				 * ours and is released right here. */
				obs_data_t *settings = obs_encoder_get_settings(m_video_enc);
				if (settings) {
					const int live = static_cast<int>(obs_data_get_int(settings, "bitrate"));
					obs_data_release(settings);
					if (live > 0)
						data.video_target_kbps = live;
				}
			}
		}
	}
	return data;
}

std::chrono::steady_clock::time_point OutputController::connected_since() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_connected_since;
}

/* -----------------------------------------------------------------------
 * Yield-first runtime adapter (policy: core/BitrateYield, pure and tested)
 * ----------------------------------------------------------------------- */
void OutputController::reset_yield_locked()
{
	bitrate_yield::reset(m_yield, m_endpoint.video_bitrate_kbps);
	m_effective_kbps.store(0);
}

int OutputController::effective_video_kbps() const
{
	const int yielded = m_effective_kbps.load();
	return yielded > 0 ? yielded : m_endpoint.video_bitrate_kbps;
}

void OutputController::apply_congestion_sample(float main_congestion, int64_t now_ms)
{
	/* m_endpoint is a const-after-construction copy (an edit replaces the whole controller in
	 * EndpointRegistry::update), so this check needs no lock and keeps non-yield endpoints off m_mutex. */
	if (!bitrate_yield::active(m_endpoint))
		return;
	const int configured = m_endpoint.video_bitrate_kbps;

	int applied = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_state != OutputState::Live || !m_output || !m_video_enc) {
			m_effective_kbps.store(0);
			return;
		}
		/* Same capability rule as libobs DBR: an encoder that cannot change its bitrate while live is left alone. */
		if ((obs_encoder_get_caps(m_video_enc) & OBS_ENCODER_CAP_DYN_BITRATE) == 0)
			return;

		/* libobs already returns congestion in 0..1; bitrate_yield::on_sample reads a NaN as 0. */
		const float own = obs_output_get_congestion(m_output);
		const int before = m_yield.current_kbps;
		const int next = bitrate_yield::on_sample(m_yield, configured, main_congestion, own, now_ms);
		if (next <= 0) {
			/* Unusable configured value: nothing to apply. */
			m_effective_kbps.store(0);
			return;
		}
		m_effective_kbps.store(next);
		if (next == before)
			return;

		/* m_video_enc is this controller's OWN encoder. It cannot be released while m_mutex is held: every
		 * release of it (stop, shutdown_blocking, reconnect, start) first takes it out of m_video_enc under
		 * this mutex. obs_encoder_update takes no libobs lock and emits no signal (an active encoder only
		 * gets reconfigure_requested set), so none of our libobs callbacks, which lock m_mutex, can be
		 * waiting on something this call holds. */
		obs_data_t *settings = obs_data_create();
		obs_data_set_int(settings, "bitrate", next);
		obs_encoder_update(m_video_enc, settings);
		obs_data_release(settings);
		applied = next;
	}
	if (applied > 0)
		obs_log(LOG_INFO, "yield %s: %d", m_endpoint.name.c_str(), applied);
}

/* -----------------------------------------------------------------------
 * Canvas binding helpers
 * ----------------------------------------------------------------------- */
OutputController::ResolvedVideo OutputController::resolve_video() const
{
	ResolvedVideo r;

	const CanvasResolution res =
		resolve_canvas(m_endpoint.canvas_uuid, m_endpoint.canvas_name, snapshot_canvases());

	if (res.kind == CanvasResolution::Kind::Refused) {
		r.reason = res.reason;
		return r;
	}

	if (res.kind == CanvasResolution::Kind::Main) {
		r.video = obs_get_video();
		if (!r.video) {
			r.reason = "Main video pipeline is not available";
			return r;
		}
		r.ok = true;
		return r;
	}

	/* Canvas: take a strong ref now.  The snapshot is only a name/uuid
	 * list, the ref is what keeps the video_t alive. */
	obs_canvas_t *canvas = acquire_canvas(res.uuid);
	if (!canvas || obs_canvas_removed(canvas)) {
		if (canvas)
			obs_canvas_release(canvas);
		r.reason = "Canvas '" + res.name + "' is no longer available";
		return r;
	}

	video_t *video = obs_canvas_get_video(canvas);
	if (!video) {
		obs_canvas_release(canvas);
		r.reason = "Canvas '" + res.name + "' has no video output";
		return r;
	}

	r.ok     = true;
	r.video  = video;
	r.canvas = canvas;
	r.uuid   = res.uuid;
	r.name   = res.name;
	return r;
}

void OutputController::connect_canvas_signals(obs_canvas_t *canvas)
{
	if (!canvas)
		return;
	signal_handler_t *sh = obs_canvas_get_signal_handler(canvas);
	signal_handler_connect(sh, "remove",  on_canvas_gone, this);
	signal_handler_connect(sh, "destroy", on_canvas_gone, this);
}

void OutputController::disconnect_canvas_signals(obs_canvas_t *canvas)
{
	if (!canvas)
		return;
	/* Outside m_mutex, same AB-BA reasoning as the output signals in stop():
	 * libobs holds the signal's mutex across the whole callback loop and
	 * on_canvas_gone() ends up in stop(), which locks m_mutex. */
	signal_handler_t *sh = obs_canvas_get_signal_handler(canvas);
	signal_handler_disconnect(sh, "remove",  on_canvas_gone, this);
	signal_handler_disconnect(sh, "destroy", on_canvas_gone, this);
}

obs_canvas_t *OutputController::swap_canvas_locked(ResolvedVideo &rv)
{
	obs_canvas_t *old = m_canvas;
	m_canvas      = rv.canvas;
	m_canvas_uuid = rv.uuid;
	m_canvas_name = rv.name;
	rv.canvas = nullptr; // ownership moved to m_canvas
	return old;
}

void OutputController::release_replaced_canvas(obs_canvas_t *old, obs_canvas_t *adopted)
{
	if (!old)
		return;
	if (old != adopted)
		disconnect_canvas_signals(old); // the new canvas keeps its own connection
	obs_canvas_release(old);
}

void OutputController::discard_canvas_candidate(ResolvedVideo &rv)
{
	if (!rv.canvas)
		return;
	obs_canvas_t *current;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		current = m_canvas;
	}
	if (rv.canvas != current)
		disconnect_canvas_signals(rv.canvas);
	obs_canvas_release(rv.canvas);
	rv.canvas = nullptr;
}

void OutputController::on_canvas_gone(void *data, calldata_t * /*cd*/)
{
	auto *self = static_cast<OutputController *>(data);

	/* Assumption: obs_canvas_remove callers (frontend, Aitum) run on the UI
	 * thread, the same thread that calls start()/stop().  That is why this
	 * callback needs no extra serialization against start(); everything else
	 * it touches goes through m_mutex or the idempotent stop(). */
	std::string canvas_name;
	{
		std::lock_guard<std::mutex> lock(self->m_mutex);
		canvas_name        = self->m_canvas_name;
		self->m_last_error = "Canvas '" + canvas_name + "' was removed";
	}
	obs_log(LOG_WARNING, "OutputController [%s]: canvas '%s' removed, stopping endpoint",
	        self->m_endpoint.name.c_str(), canvas_name.c_str());

	/* Same non-blocking path as a user stop; stop() flags m_stop_reconnect,
	 * so a reconnect loop in flight never retries into the dead canvas. */
	self->stop();
}

/* -----------------------------------------------------------------------
 * do_create_output — creates the obs_output_t with RTMP service settings.
 * ----------------------------------------------------------------------- */
void OutputController::do_create_output()
{
	assert(!m_output);

	/* Service settings (RTMP URL + stream key) */
	std::string server = m_endpoint.server_url;
	std::string key    = m_endpoint.stream_key;
#ifdef SMULTI_STREAMLABS_TIKTOK
	{
		/* Provider endpoints stream to the target fetched for this session only. */
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_provider_session) {
			server = m_session_server;
			key    = m_session_key;
		}
	}
#endif
	obs_data_t *service_settings = obs_data_create();
	obs_data_set_string(service_settings, "server", server.c_str());
	obs_data_set_string(service_settings, "key",    key.c_str());
#ifdef SMULTI_STREAMLABS_TIKTOK
	streamlabs_vault::wipe(key);
#endif

	std::string service_name = "smulti_service_" + m_endpoint.id;
	obs_service_t *service = obs_service_create(
		"rtmp_custom",
		service_name.c_str(),
		service_settings,
		nullptr /* hotkey_data */
	);
	obs_data_release(service_settings);

	if (!service) {
		obs_log(LOG_ERROR, "OutputController [%s]: obs_service_create failed",
		        m_endpoint.name.c_str());
		return;
	}

	/* Output settings */
	obs_data_t *output_settings = obs_data_create();
	/* libobs rtmp-stream reads this at start; it is ignored when the encoder lacks
	 * OBS_ENCODER_CAP_DYN_BITRATE or a stream delay is set. */
	obs_data_set_bool(output_settings, kOptDynBitrate, m_endpoint.dynamic_bitrate);
	obs_log(LOG_INFO, "OutputController [%s]: dynamic bitrate %s",
	        m_endpoint.name.c_str(), m_endpoint.dynamic_bitrate ? "on" : "off");

	std::string output_name = "smulti_output_" + m_endpoint.id;
	obs_output_t *new_output = obs_output_create(
		"rtmp_output",
		output_name.c_str(),
		output_settings,
		nullptr /* hotkey_data */
	);
	obs_data_release(output_settings);

	if (!new_output) {
		obs_log(LOG_ERROR, "OutputController [%s]: obs_output_create failed",
		        m_endpoint.name.c_str());
		obs_service_release(service);
		return;
	}

	/* obs_output_set_service stores the pointer without an addref (libobs
	 * obs-output.c): our ref is the only one, so it lives in m_service until the
	 * output is released.  Releasing it here destroyed the service at once and
	 * actually_destroy_service() nulled output->service, so every
	 * obs_output_start() refused silently ("(no error)"). */
	obs_output_set_service(new_output, service);

	/* Register start/stop and libobs-reconnect signal handlers.  Every path that disconnects start/stop
	 * (stop(), shutdown_blocking()) must disconnect the two reconnect signals the same way. */
	signal_handler_t *sh = obs_output_get_signal_handler(new_output);
	signal_handler_connect(sh, "start", on_start_signal, this);
	signal_handler_connect(sh, "stop",  on_stop_signal,  this);
	signal_handler_connect(sh, "reconnect",         on_reconnect_signal,         this);
	signal_handler_connect(sh, "reconnect_success", on_reconnect_success_signal, this);

	std::lock_guard<std::mutex> lock(m_mutex);
	m_output  = new_output;
	m_service = service;
}

/* -----------------------------------------------------------------------
 * start()
 * ----------------------------------------------------------------------- */
bool OutputController::start()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_state == OutputState::Live || m_state == OutputState::Starting)
			return true; // already running
		/* libobs is retrying this output's connection itself: it is still running, and a second
		 * obs_output_start()/encoder swap would only fight the retry (and fail it as "already active"). */
		if (m_state == OutputState::Reconnecting && m_libobs_reconnecting)
			return true;
		m_state = OutputState::Starting;
		m_libobs_reconnecting = false;
		m_last_error.clear();
		m_reconnect_attempt = 0;
		m_recovery = EncoderRecoveryState{}; // the encoder fallback lives for one session only
	}

	obs_log(LOG_INFO, "OutputController [%s]: starting", m_endpoint.name.c_str());

#ifdef SMULTI_STREAMLABS_TIKTOK
	if (m_endpoint.key_provider == kKeyProviderStreamlabsTikTok)
		return request_provider_target();
#endif
	return start_output();
}

bool OutputController::start_output()
{
	/* Lazy-join: pick up after a previous stop() or a just-finished reconnect
	 * attempt.  stop() never joins m_reconnect_thread itself (see class doc);
	 * start() pays that cost here instead, right before it needs sole
	 * ownership of m_video_enc/m_audio_enc/m_output anyway.  Flagging
	 * m_stop_reconnect first guarantees the thread (if any) exits its poll
	 * loop quickly rather than us joining an unbounded reconnect wait. */
	m_stop_reconnect.store(true);
	std::thread stale_reconnect_thread;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_reconnect_thread.joinable())
			stale_reconnect_thread = std::move(m_reconnect_thread);
	}
	if (stale_reconnect_thread.joinable())
		stale_reconnect_thread.join();
	m_stop_reconnect.store(false);

	/* Resolve the canvas first: a refused endpoint must not create an output
	 * or encoders at all. */
	ResolvedVideo rv = resolve_video();
	if (!rv.ok) {
		obs_log(LOG_WARNING, "OutputController [%s]: not starting — %s",
		        m_endpoint.name.c_str(), rv.reason.c_str());
		std::lock_guard<std::mutex> lock(m_mutex);
		m_state      = OutputState::FailedHard;
		m_last_error = rv.reason;
		return false;
	}

	obs_output_t *output;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		output = m_output;
	}

	/* Create output if not yet created */
	if (!output) {
		do_create_output();
		std::lock_guard<std::mutex> lock(m_mutex);
		output = m_output;
	}

	if (!output) {
		discard_canvas_candidate(rv);
		set_state(OutputState::FailedHard);
		return false;
	}

	/* Create and attach encoders (a video encoder the configured backend cannot
	 * create is retried once with x264, see create_start_encoders). */
	const bool x264 = x264_registered();
	video_t *video = rv.video; // stays valid: the canvas ref moves into m_canvas below
	obs_encoder_t *video_enc = nullptr;
	obs_encoder_t *audio_enc = nullptr;

	if (!create_start_encoders(video, x264, video_enc, audio_enc)) {
		discard_canvas_candidate(rv);
		std::lock_guard<std::mutex> lock(m_mutex);
		m_state      = OutputState::FailedHard;
		m_last_error = "Encoder unavailable — check backend settings";
		return false;
	}

	/* Watch the canvas BEFORE publishing the ref: signals are connected
	 * outside m_mutex.  A removal that landed before the connect would have
	 * been missed, so re-check the flag afterwards. */
	connect_canvas_signals(rv.canvas);
	if (rv.canvas && obs_canvas_removed(rv.canvas)) {
		obs_log(LOG_WARNING, "OutputController [%s]: canvas '%s' removed during start",
		        m_endpoint.name.c_str(), rv.name.c_str());
		obs_encoder_release(video_enc);
		obs_encoder_release(audio_enc);
		const std::string removed_name = rv.name;
		discard_canvas_candidate(rv);
		std::lock_guard<std::mutex> lock(m_mutex);
		m_state      = OutputState::FailedHard;
		m_last_error = "Canvas '" + removed_name + "' was removed";
		return false;
	}

	obs_canvas_t *adopted = rv.canvas;
	obs_canvas_t *replaced;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		/* A previously hard-stopped session may still own encoders. */
		do_release_encoders_locked();
		m_video_enc = video_enc;
		m_audio_enc = audio_enc;
		reset_yield_locked(); // a new encoder starts at the configured bitrate
		replaced    = swap_canvas_locked(rv);
	}
	release_replaced_canvas(replaced, adopted);

	for (;;) {
		obs_output_set_video_encoder(output, video_enc);
		obs_output_set_audio_encoder(output, audio_enc, 0 /* track index */);

		if (obs_output_start(output))
			return true; // state transitions to Live via on_start_signal callback

		/* A synchronous refusal never comes from the network (rtmp_output connects
		 * on its own thread and reports -2/-3 as a stop code): after the service
		 * check an already active output or the encoder initialization (video or
		 * audio) refuses.  Read the facts before the encoders are released. */
		const char *raw_err  = obs_output_get_last_error(output);
		const char *raw_venc = obs_encoder_get_last_error(video_enc);
		const std::string err      = raw_err ? raw_err : "";
		const std::string venc_err = raw_venc ? raw_venc : "";
		obs_service_t *attached = obs_output_get_service(output);
		StartFailure failure{StartFailureKind::StartRefused};
		failure.video_encoder_error = !venc_err.empty();
		failure.service_attached    = attached != nullptr;
		failure.output_active       = obs_output_active(output);
		/* An output still active (a reconnect attempt connecting) is refused by
		 * can_begin_data_capture: not the encoder's, no x264 retry. */
		failure.service_ready       = !failure.output_active && obs_service_can_try_to_connect(attached);
		const bool encoder_refused  = is_encoder_start_failure(failure);
		const char *reason          = start_refusal_reason(failure);
		obs_log(LOG_ERROR, "OutputController [%s]: obs_output_start failed: %s (%s)",
		        m_endpoint.name.c_str(), err.empty() ? "(no error)" : err.c_str(), reason);

		bool retry;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			do_release_encoders_locked();
			retry = first_start_fallback_locked(failure, x264);
			if (!retry) {
				m_state = OutputState::FailedHard;
				if (encoder_refused)
					m_last_error = "Encoder failed to start" +
						       (!venc_err.empty() ? ": " + venc_err : !err.empty() ? ": " + err : std::string());
				else
					m_last_error = !err.empty() ? err : std::string("Output failed to start: ") + reason;
			}
		}
		if (!retry)
			return false;
		announce_first_start_fallback(venc_err.empty() ? err.c_str() : venc_err.c_str());

		if (!create_start_encoders(video, x264, video_enc, audio_enc)) {
			std::lock_guard<std::mutex> lock(m_mutex);
			m_state      = OutputState::FailedHard;
			m_last_error = "Encoder unavailable — check backend settings";
			return false;
		}
		std::lock_guard<std::mutex> lock(m_mutex);
		m_video_enc = video_enc;
		m_audio_enc = audio_enc;
		reset_yield_locked(); // x264 fallback encoder: configured bitrate again
	}
}

bool OutputController::create_start_encoders(video_t *video, bool x264, obs_encoder_t *&video_enc,
					     obs_encoder_t *&audio_enc)
{
	for (;;) {
		EncoderBackend backend;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			backend = effective_backend_locked(x264);
		}
		video_enc = m_factory.create_video_encoder(m_endpoint, "smulti", video, backend);
		audio_enc = m_factory.create_audio_encoder(m_endpoint, "smulti");
		if (video_enc && audio_enc)
			return true;

		obs_log(LOG_ERROR, "OutputController [%s]: encoder creation failed",
		        m_endpoint.name.c_str());
		const bool video_failed = !video_enc;
		if (video_enc)
			obs_encoder_release(video_enc);
		if (audio_enc)
			obs_encoder_release(audio_enc);
		video_enc = nullptr;
		audio_enc = nullptr;

		bool retry = false;
		if (video_failed) {
			std::lock_guard<std::mutex> lock(m_mutex);
			retry = first_start_fallback_locked(StartFailure{StartFailureKind::EncoderCreate}, x264);
		}
		if (!retry)
			return false;
		announce_first_start_fallback("the video encoder could not be created");
	}
}

/* -----------------------------------------------------------------------
 * stop()
 *
 * Non-blocking by design (Qt UI thread).  See the class doc comment's
 * "Detach-and-reaper rule" in OutputController.hpp (fix-round 1,
 * 2026-07-07) — this method must never join m_reconnect_thread and must
 * never call a blocking libobs function itself; both are handed to the
 * ControllerReaper as one job.
 * ----------------------------------------------------------------------- */
void OutputController::stop()
{
	/* Flag any in-flight reconnect to abort — checked by
	 * reconnect_thread_func()'s poll loop and its session-validity guards. */
	m_stop_reconnect.store(true);

#ifdef SMULTI_STREAMLABS_TIKTOK
	/* Abort a pending key fetch and end an open provider session (at most once). */
	end_provider_session();
#endif

	obs_output_t *output_for_signals;
	obs_canvas_t *canvas_for_signals;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_state == OutputState::Idle && !m_output && !m_canvas)
			return; // nothing to do (idempotent)
		output_for_signals = m_output;
		canvas_for_signals = m_canvas;
	}

	/* Same lock-order rule for the canvas "remove"/"destroy" signals.  The
	 * canvas is still pinned by m_canvas, so its handler is valid here. */
	disconnect_canvas_signals(canvas_for_signals);

	/* Disconnect the output's "start"/"stop"/"reconnect"/"reconnect_success" signal handlers BEFORE
	 * re-taking m_mutex below, and deliberately OUTSIDE any lock on it.
	 *
	 * Why outside the lock: signal_handler_disconnect() locks libobs's own
	 * per-signal mutex (see obs-studio-31.1.1/libobs/callback/signal.c,
	 * signal_handler_disconnect()/signal_handler_signal()) — and that same
	 * mutex is held by signal_handler_signal() for the *entire* callback
	 * loop of an emission, i.e. for the whole duration of on_start_signal()/
	 * on_stop_signal(), which themselves lock our m_mutex.  Calling
	 * disconnect() while WE hold m_mutex would be a textbook AB-BA lock-order
	 * inversion against the OBS signal thread (us: m_mutex -> libobs signal
	 * mutex; signal thread: libobs signal mutex -> m_mutex) — a real
	 * deadlock, verified against the vendored libobs source, not a
	 * hypothetical one.
	 *
	 * Once signal_handler_disconnect() returns here, no on_start_signal/
	 * on_stop_signal/on_reconnect_signal/on_reconnect_success_signal invocation for this output is
	 * either in flight or will ever fire again (per the same source: a disconnect during an active
	 * emission marks the callback for removal, and that removal completes,
	 * still under the signal's own lock, before the emitting thread releases
	 * it — so disconnect() blocks until any such removal is done). */
	if (output_for_signals) {
		signal_handler_t *sh = obs_output_get_signal_handler(output_for_signals);
		signal_handler_disconnect(sh, "start", on_start_signal, this);
		signal_handler_disconnect(sh, "stop",  on_stop_signal,  this);
		signal_handler_disconnect(sh, "reconnect",         on_reconnect_signal,         this);
		signal_handler_disconnect(sh, "reconnect_success", on_reconnect_success_signal, this);
	}

	obs_output_t  *output_to_release;
	obs_service_t *service_to_release;
	obs_encoder_t *video_to_release;
	obs_encoder_t *audio_to_release;
	obs_canvas_t  *canvas_to_release;
	std::thread    reconnect_to_join;

	{
		std::lock_guard<std::mutex> lock(m_mutex);

		/* Re-check under the lock: another stop() call, or handle_stop()'s
		 * hard-fail path, may have already detached/idled the session while
		 * we were disconnecting signals above. */
		if (m_state == OutputState::Idle && !m_output && !m_canvas)
			return;

		obs_log(LOG_INFO, "OutputController [%s]: stopping", m_endpoint.name.c_str());

		/* Detach: extract everything into locals and clear our own fields.
		 * From the caller's point of view the controller is Idle again
		 * immediately — the actual (potentially blocking) teardown happens
		 * on the reaper thread below. */
		output_to_release  = m_output;
		service_to_release = m_service;
		video_to_release  = m_video_enc;
		audio_to_release  = m_audio_enc;
		canvas_to_release = m_canvas;
		reconnect_to_join = std::move(m_reconnect_thread);

		m_output          = nullptr;
		m_service         = nullptr;
		m_video_enc       = nullptr;
		m_audio_enc       = nullptr;
		m_canvas          = nullptr;
		m_canvas_uuid.clear();
		m_canvas_name.clear();
		m_state           = OutputState::Idle;
		m_libobs_reconnecting = false;
		m_connected_since = std::chrono::steady_clock::time_point{};
		m_effective_kbps.store(0); // no session: effective_video_kbps() reports the configured bitrate
	}

	/* Defensive: if a different canvas was adopted between the disconnect above
	 * and the detach (reconnect re-resolve), drop its connection too, so no
	 * callback can outlive this session. */
	if (canvas_to_release && canvas_to_release != canvas_for_signals)
		disconnect_canvas_signals(canvas_to_release);

	/* Hand the detached session to the ControllerReaper as one job.  `self`
	 * pins this controller alive until the job runs: reconnect_thread_func()
	 * — if it is still unwinding after observing m_stop_reconnect / the
	 * session-validity guard — keeps touching this-members
	 * (m_reconnect_attempt, m_factory, ...) until it returns, and the job
	 * below joins it before touching anything else.
	 *
	 * std::thread is move-only, but std::function<void()> requires a
	 * copy-constructible target — wrap it in a shared_ptr so the lambda
	 * stays copyable (the reaper's queue only needs to move std::function
	 * itself, but std::function's own type-erased storage still requires
	 * this). */
	auto self               = shared_from_this();
	auto reconnect_to_join_p = std::make_shared<std::thread>(std::move(reconnect_to_join));
	m_reaper.enqueue([self, output_to_release, service_to_release, video_to_release, audio_to_release,
	                  canvas_to_release, reconnect = std::move(reconnect_to_join_p)]() {
		if (reconnect->joinable())
			reconnect->join();

		/* Unconditional — no obs_output_active() gate.  obs_output_force_stop()
		 * itself only checks its own "stopping" dedup flag (see
		 * obs-output.c), not active(); the rtmp_output module's stop path
		 * joins its own connect thread even mid-connection-attempt, which is
		 * exactly what closes the "stop() during the very first connect
		 * attempt used to no-op" bug (obs_output_active() is false during
		 * that window, so the old gate skipped force_stop entirely). */
		if (output_to_release)
			obs_output_force_stop(output_to_release);

		if (video_to_release)
			obs_encoder_release(video_to_release);
		if (audio_to_release)
			obs_encoder_release(audio_to_release);

		if (output_to_release)
			obs_output_release(output_to_release);
		/* After the output: its destroy clears service->output. */
		if (service_to_release)
			obs_service_release(service_to_release);

		/* Last: the canvas ref is what keeps the encoders' video_t valid. */
		if (canvas_to_release)
			obs_canvas_release(canvas_to_release);
	});
}

/* -----------------------------------------------------------------------
 * shutdown_blocking() — see full doc comment in OutputController.hpp.
 * ----------------------------------------------------------------------- */
void OutputController::shutdown_blocking()
{
	bool expected = false;
	if (!m_shutdown_done.compare_exchange_strong(expected, true))
		return; // already torn down (or another caller is doing it)

	m_stop_reconnect.store(true);

	/* Detach the session up front, mirroring stop()'s ordering (fix-round 2,
	 * 2026-07-07): disconnect the output's signal handlers, null m_output (and
	 * the other owned session fields) under m_mutex, join the reconnect thread,
	 * and only THEN force_stop + release the local copies.
	 *
	 * Why this ordering, even though this path only runs on the reaper/unload
	 * thread: a direct caller that skips stop() (e.g. the destructor safety net,
	 * or a future caller) must not defeat reconnect_thread_func()'s identity
	 * guard.  That guard re-checks `m_output == captured_output` under m_mutex
	 * before obs_output_start().  If we force_stop()ed before nulling m_output
	 * and joining, the reconnect thread could still observe m_output ==
	 * captured and race obs_output_start() against our obs_output_force_stop()
	 * on the same obs_output_t (UB).  By nulling m_output before force_stop, the
	 * guard is guaranteed to observe the detach and bail out. */
	obs_output_t *output_for_signals;
	obs_canvas_t *canvas_for_signals;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		output_for_signals = m_output;
		canvas_for_signals = m_canvas;
	}

	/* Canvas signals first, also outside m_mutex (see stop()). */
	disconnect_canvas_signals(canvas_for_signals);

	/* Disconnect the "start"/"stop"/"reconnect"/"reconnect_success" signal handlers OUTSIDE m_mutex — same
	 * AB-BA lock-order rationale documented in stop() above (libobs holds its
	 * per-signal mutex across the whole callback loop, and our callbacks lock
	 * m_mutex; disconnecting under m_mutex would invert that order). */
	if (output_for_signals) {
		signal_handler_t *sh = obs_output_get_signal_handler(output_for_signals);
		signal_handler_disconnect(sh, "start", on_start_signal, this);
		signal_handler_disconnect(sh, "stop",  on_stop_signal,  this);
		signal_handler_disconnect(sh, "reconnect",         on_reconnect_signal,         this);
		signal_handler_disconnect(sh, "reconnect_success", on_reconnect_success_signal, this);
	}

	/* Extract the session into locals and null our own fields under m_mutex.
	 * From here on reconnect_thread_func()'s identity guard sees m_output ==
	 * nullptr and bails before touching the captured output. */
	obs_output_t  *output_to_release;
	obs_service_t *service_to_release;
	obs_encoder_t *video_to_release;
	obs_encoder_t *audio_to_release;
	obs_canvas_t  *canvas_to_release;
	std::thread    reconnect_to_join;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		output_to_release  = m_output;
		service_to_release = m_service;
		video_to_release  = m_video_enc;
		audio_to_release  = m_audio_enc;
		canvas_to_release = m_canvas;
		reconnect_to_join = std::move(m_reconnect_thread);

		/* Null m_output BEFORE the (potentially long) blocking release call
		 * below, while still holding the lock.  HealthSampler::sample() also
		 * locks m_mutex, so it can only ever observe m_output as either the
		 * still-valid pointer (fully before this point) or nullptr (fully
		 * after) — never a pointer to an obs_output_t mid-teardown. */
		m_output    = nullptr;
		m_service   = nullptr;
		m_video_enc = nullptr;
		m_audio_enc = nullptr;
		m_canvas    = nullptr;
		m_canvas_uuid.clear();
		m_canvas_name.clear();
		m_state     = OutputState::Idle;
		m_libobs_reconnecting = false;
	}

	if (canvas_to_release && canvas_to_release != canvas_for_signals)
		disconnect_canvas_signals(canvas_to_release); // see stop()

	/* Join the reconnect thread — this is the one place that is allowed to
	 * block on it unconditionally, because shutdown_blocking() only ever
	 * runs on the ControllerReaper's worker thread (or, as a safety net, in
	 * the destructor of a controller that was never handed to the reaper).
	 * The thread has already observed the nulled m_output (or m_stop_reconnect)
	 * and is unwinding without touching the output further. */
	if (reconnect_to_join.joinable())
		reconnect_to_join.join();

	/* Unconditional — no obs_output_active() gate.  Same "connecting window"
	 * argument as stop() (see its doc comment above): obs_output_force_stop()
	 * itself doesn't require active() to be true, and this path only ever
	 * runs on the reaper/unload thread anyway, so there's no UI-blocking
	 * concern to trade off against by calling it unconditionally. */
	if (output_to_release)
		obs_output_force_stop(output_to_release);

	if (video_to_release)
		obs_encoder_release(video_to_release);
	if (audio_to_release)
		obs_encoder_release(audio_to_release);

	if (output_to_release) {
		/* The actual, potentially indefinite synchronous point:
		 * obs_output_release() -> obs_output_destroy() ->
		 * os_event_wait(output->stopping_event), which blocks until the
		 * output's internal send thread has fully exited.  Must never run
		 * on the Qt UI thread — that is the entire reason ControllerReaper
		 * exists. */
		obs_output_release(output_to_release);
	}
	/* After the output: its destroy clears service->output. */
	if (service_to_release)
		obs_service_release(service_to_release);

	/* Last: the canvas ref is what keeps the encoders' video_t valid. */
	if (canvas_to_release)
		obs_canvas_release(canvas_to_release);
}

/* -----------------------------------------------------------------------
 * do_release_encoders_locked — assumes m_mutex is already held by the caller.
 * ----------------------------------------------------------------------- */
void OutputController::do_release_encoders_locked()
{
	if (m_video_enc) {
		obs_encoder_release(m_video_enc);
		m_video_enc = nullptr;
	}
	if (m_audio_enc) {
		obs_encoder_release(m_audio_enc);
		m_audio_enc = nullptr;
	}
}

/* -----------------------------------------------------------------------
 * Runtime encoder fallback helpers (see the class doc comment).
 * ----------------------------------------------------------------------- */
EncoderBackend OutputController::effective_backend_locked(bool x264) const
{
	return effective_backend(m_endpoint.encoder_backend, m_recovery, x264);
}

bool OutputController::encoder_fallback_switched_locked(bool switched, bool x264)
{
	if (!switched || effective_backend_locked(x264) == m_endpoint.encoder_backend)
		return false; // not switched by this failure, or no x264 to fall back to
	m_last_error = kEncoderFallbackError;
	return true;
}

bool OutputController::first_start_fallback_locked(const StartFailure &failure, bool x264)
{
	if (!on_first_start_failure(m_recovery, failure, m_endpoint.encoder_backend, x264))
		return false;
	m_last_error = kEncoderFallbackError;
	return true;
}

void OutputController::announce_first_start_fallback(const char *what) const
{
	obs_log(LOG_WARNING, "OutputController [%s]: %s refused the first start (%s), retrying once with x264 veryfast "
	                     "for this session",
	        m_endpoint.name.c_str(), backend_short_name(m_endpoint.encoder_backend),
	        what && *what ? what : "no error text");
}

void OutputController::announce_encoder_fallback() const
{
	obs_log(LOG_WARNING, "OutputController [%s]: %s failed %d times, falling back to x264 veryfast for this session",
	        m_endpoint.name.c_str(), backend_short_name(m_endpoint.encoder_backend),
	        kEncoderFallbackAfterFailures);
}

/* -----------------------------------------------------------------------
 * Signal callbacks — called on OBS's internal signal thread
 * ----------------------------------------------------------------------- */
void OutputController::on_start_signal(void *data, calldata_t * /*cd*/)
{
	auto *self = static_cast<OutputController *>(data);
	bool after_retry;
	{
		std::lock_guard<std::mutex> lock(self->m_mutex);
		/* libobs reports its own reconnect with "reconnect_success", never "start": a start that arrives
		 * while the state is Reconnecting is the connection the plugin's own backoff attempt asked for. */
		after_retry                = self->m_state == OutputState::Reconnecting;
		self->m_state              = OutputState::Live;
		self->m_libobs_reconnecting = false;
		self->m_connected_since    = std::chrono::steady_clock::now();
		/* m_reconnect_attempt is NOT reset here: a connection that comes up and drops again at once would
		 * otherwise restart the backoff at 1 s forever. handle_stop() resets it after a minute of Live. */
	}
	if (after_retry)
		obs_log(LOG_INFO, "OutputController [%s]: reconnected", self->m_endpoint.name.c_str());
	else
		obs_log(LOG_INFO, "OutputController [%s]: stream started (Live)",
		        self->m_endpoint.name.c_str());
}

/* libobs lost the connection and is retrying it by itself.  It fires once per retry, so only the first one
 * (state change) is logged.  m_connected_since stays: the stop that follows when libobs gives up still has to
 * credit the healthy session (see handle_stop). */
void OutputController::on_reconnect_signal(void *data, calldata_t * /*cd*/)
{
	auto *self = static_cast<OutputController *>(data);
	bool entered = false;
	{
		std::lock_guard<std::mutex> lock(self->m_mutex);
		/* Idle/FailedHard are teardown or terminal states: a connection cannot be "lost" there. */
		if (self->m_state == OutputState::Live || self->m_state == OutputState::Starting ||
		    self->m_state == OutputState::Reconnecting) {
			entered                     = !self->m_libobs_reconnecting;
			self->m_state               = OutputState::Reconnecting;
			self->m_libobs_reconnecting = true;
		}
	}
	if (entered)
		obs_log(LOG_WARNING, "OutputController [%s]: connection lost — libobs reconnecting",
		        self->m_endpoint.name.c_str());
}

/* A libobs retry connected (libobs emits this INSTEAD of "start"). */
void OutputController::on_reconnect_success_signal(void *data, calldata_t * /*cd*/)
{
	auto *self = static_cast<OutputController *>(data);
	bool recovered = false;
	{
		std::lock_guard<std::mutex> lock(self->m_mutex);
		if (self->m_state == OutputState::Reconnecting && self->m_libobs_reconnecting) {
			self->m_state               = OutputState::Live;
			self->m_libobs_reconnecting = false;
			/* New connection: uptime restarts, like after the plugin's own retry ("start"). */
			self->m_connected_since     = std::chrono::steady_clock::now();
			recovered = true;
		}
	}
	if (recovered)
		obs_log(LOG_INFO, "OutputController [%s]: reconnected", self->m_endpoint.name.c_str());
}

void OutputController::on_stop_signal(void *data, calldata_t *cd)
{
	auto *self = static_cast<OutputController *>(data);
	int code = static_cast<int>(calldata_int(cd, "code"));
	self->handle_stop(code);
}

/* -----------------------------------------------------------------------
 * handle_stop — called from on_stop_signal (OBS signal thread)
 *
 * Decides whether to reconnect or go FailedHard based on the error code.
 * See the classification table at the top of this file (verified against
 * <obs-defs.h> for OBS 31.1.1).
 * ----------------------------------------------------------------------- */
void OutputController::handle_stop(int code)
{
	/* "stop" ends whatever libobs was doing, including its own reconnect (it only fires when libobs gave up
	 * or the stop was final).  Remember that for the Live credit below.  m_libobs_reconnecting is NOT
	 * cleared here: start() treats "Reconnecting && m_libobs_reconnecting" as "libobs is still retrying,
	 * nothing to do", and clearing the flag ahead of the state write would let a linked start slip in
	 * between and fight this handler.  Every branch below clears it in the same critical section that
	 * writes its final state. */
	bool stop_ends_libobs_reconnect;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		stop_ends_libobs_reconnect = m_state == OutputState::Reconnecting && m_libobs_reconnecting;
	}

	if (code == OBS_OUTPUT_SUCCESS) {
		std::lock_guard<std::mutex> lock(m_mutex);
		m_state               = OutputState::Idle;
		m_libobs_reconnecting = false;
		return;
	}

	if (is_hard_fail_code(code)) {
		obs_output_t *output;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			output = m_output;
		}
		const char *err = output ? obs_output_get_last_error(output) : nullptr;

		std::lock_guard<std::mutex> lock(m_mutex);
		m_last_error = (err && *err) ? err : hard_fail_message(code);
		m_state      = OutputState::FailedHard;
		m_libobs_reconnecting = false;
		obs_log(LOG_ERROR, "OutputController [%s]: hard failure (code=%d) — %s",
		        m_endpoint.name.c_str(), code, m_last_error.c_str());
		return;
	}

	/* CONNECT_FAILED / ERROR / DISCONNECTED / ENCODE_ERROR — reconnect-eligible. */
	if (m_shutdown_done.load()) {
		/* shutdown_blocking() has already claimed this controller — do not
		 * spawn new work that shutdown_blocking() would then have to race
		 * to join. */
		std::lock_guard<std::mutex> lock(m_mutex);
		m_state               = OutputState::Idle;
		m_libobs_reconnecting = false;
		return;
	}

	obs_log(LOG_WARNING, "OutputController [%s]: disconnected (code=%d) — reconnecting",
	        m_endpoint.name.c_str(), code);

	/* Join a stale reconnect thread (if any) before spawning a new one — this
	 * mirrors the lazy-join pattern; a stale thread here only happens if a
	 * previous reconnect attempt just returned (success or exhausted) right
	 * as a fresh disconnect signal arrived. */
	const bool x264 = x264_registered();
	std::thread stale_thread;
	bool fallback_switched;
	bool first_start_fallback = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		/* Still Starting (never Live this session): an encode error is a refused
		 * first start, the reconnect below already uses x264. */
		if (m_state == OutputState::Starting) {
			StartFailure failure{StartFailureKind::StopBeforeLive};
			failure.stop_code   = code;
			first_start_fallback = first_start_fallback_locked(failure, x264);
		}
		/* A minute of Live before this stop resets the encoder failure count and the attempt count of the
		 * plugin's own backoff (so a stream that was healthy for a minute gets the full 10 attempts again,
		 * while one that connects and drops at once keeps counting towards the limit).  A stop that ends a
		 * libobs reconnect counts too (the state is Reconnecting, m_connected_since is still the healthy
		 * session's); the plugin's own backoff state never does. */
		if ((m_state == OutputState::Live || stop_ends_libobs_reconnect) &&
		    m_connected_since != std::chrono::steady_clock::time_point{}) {
			const auto live = std::chrono::steady_clock::now() - m_connected_since;
			const int64_t live_ms = std::chrono::duration_cast<std::chrono::milliseconds>(live).count();
			on_live_for(m_recovery, live_ms);
			if (live_was_stable(live_ms))
				m_reconnect_attempt = 0;
		}
		fallback_switched = encoder_fallback_switched_locked(
			on_stop_code(m_recovery, code, m_endpoint.encoder_backend), x264);
		m_state               = OutputState::Reconnecting;
		m_libobs_reconnecting = false; // from here on the plugin's own backoff is the one reconnecting
		if (m_reconnect_thread.joinable())
			stale_thread = std::move(m_reconnect_thread);
	}
	if (first_start_fallback)
		announce_first_start_fallback("encode error before going live");
	else if (fallback_switched)
		announce_encoder_fallback();
	if (stale_thread.joinable())
		stale_thread.join();

	m_stop_reconnect.store(false);

	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_shutdown_done.load()) {
		/* shutdown_blocking() started while we were joining the stale
		 * thread above — abort, do not spawn a thread it would have to
		 * race to join. */
		m_state = OutputState::Idle;
		return;
	}
	m_reconnect_thread = std::thread(&OutputController::reconnect_thread_func, this);
}

/* -----------------------------------------------------------------------
 * reconnect_thread_func — exponential backoff reconnect loop.
 * See the session-validity guard doc comment on the declaration in
 * OutputController.hpp for the full rationale (fix-round 1, 2026-07-07).
 * ----------------------------------------------------------------------- */
void OutputController::reconnect_thread_func()
{
	obs_output_t *captured_output;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		captured_output = m_output;
	}
	if (!captured_output)
		return; // session already detached before this thread got to run

	/* Session-change probe used by the wait loops below (fix-round 2,
	 * 2026-07-07): returns true once stop()/shutdown_blocking() has nulled or
	 * replaced m_output.  The loops previously polled only m_stop_reconnect;
	 * if a real disconnect's handle_stop() had reset that flag back to false,
	 * a concurrent detach would go unnoticed until the identity check after the
	 * next FULL backoff (~1s), stalling a ControllerReaper job's join for that
	 * long.  Checking m_output != captured_output each 100ms poll iteration
	 * (under a short lock) closes that stall. */
	auto session_changed = [this, captured_output]() {
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_output != captured_output;
	};

	while (!m_stop_reconnect.load()) {
		/* m_reconnect_attempt is guarded by m_mutex: handle_stop() resets it after a minute of Live. */
		int attempt;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			attempt = m_reconnect_attempt;
		}
		int delay = reconnect_delay_seconds(attempt);
		if (delay < 0) {
			obs_log(LOG_ERROR, "OutputController [%s]: max reconnect attempts reached — FailedHard",
			        m_endpoint.name.c_str());
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_output == captured_output) {
				m_state      = OutputState::FailedHard;
				m_last_error = "Max reconnect attempts reached";
			}
			return;
		}

		obs_log(LOG_INFO, "OutputController [%s]: reconnect attempt %d in %ds",
		        m_endpoint.name.c_str(), attempt + 1, delay);

		/* Wait for delay, checking stop flag AND session validity every 100 ms */
		for (int elapsed = 0;
		     elapsed < delay * 10 && !m_stop_reconnect.load() && !session_changed();
		     ++elapsed)
			std::this_thread::sleep_for(std::chrono::milliseconds(100));

		if (m_stop_reconnect.load() || session_changed())
			break;

		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_stop_reconnect.load() || m_output != captured_output)
				return; // stop() (or a fresh start()) already detached this session
			attempt = ++m_reconnect_attempt;
			do_release_encoders_locked(); // release stale encoders before restarting
		}

		/* Re-attach guard: signal_stop() fires before the output's internal
		 * "active" flag actually clears.  Attaching encoders while the
		 * output still reports active() == true silently no-ops in libobs
		 * (see obs_output_set_video_encoder2 in obs-output.c), which would
		 * make obs_output_start() "succeed" with no encoders attached.  Wait
		 * for the output to report inactive first; if it never does within
		 * the timeout, skip this attempt rather than starting broken. */
		bool became_inactive = false;
		for (int waited_ms = 0; waited_ms < REATTACH_WAIT_TIMEOUT_MS; waited_ms += REATTACH_POLL_MS) {
			if (m_stop_reconnect.load() || session_changed())
				break;
			if (!obs_output_active(captured_output)) {
				became_inactive = true;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(REATTACH_POLL_MS));
		}

		if (m_stop_reconnect.load() || session_changed())
			break;

		if (!became_inactive) {
			obs_log(LOG_WARNING,
			        "OutputController [%s]: output still active %dms after stop — "
			        "skipping reconnect attempt %d to avoid a broken re-attach",
			        m_endpoint.name.c_str(), REATTACH_WAIT_TIMEOUT_MS, attempt);
			continue;
		}

		/* Session-validity guard #1 — before creating encoders.  If stop()
		 * detached this session (or start() reclaimed it) while we were
		 * waiting above, bail out now rather than creating encoders for a
		 * session nobody owns any more. */
		const bool x264 = x264_registered();
		EncoderBackend backend;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_stop_reconnect.load() || m_output != captured_output)
				return;
			backend = effective_backend_locked(x264); // x264 once the encoder fallback is on
		}

		/* Re-resolve the canvas on EVERY attempt: it may have been removed or
		 * lost its video since the last one.  A refusal ends the loop — never
		 * reconnect into a dead canvas. */
		ResolvedVideo rv = resolve_video();
		if (!rv.ok) {
			obs_log(LOG_WARNING,
			        "OutputController [%s]: reconnect aborted — %s",
			        m_endpoint.name.c_str(), rv.reason.c_str());
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_output == captured_output) {
				m_state      = OutputState::FailedHard;
				m_last_error = rv.reason;
			}
			return;
		}

		obs_encoder_t *video_enc = m_factory.create_video_encoder(m_endpoint, "smulti", rv.video, backend);
		obs_encoder_t *audio_enc = m_factory.create_audio_encoder(m_endpoint, "smulti");

		if (!video_enc || !audio_enc) {
			obs_log(LOG_ERROR, "OutputController [%s]: encoder creation failed during reconnect",
			        m_endpoint.name.c_str());
			if (video_enc)
				obs_encoder_release(video_enc);
			if (audio_enc)
				obs_encoder_release(audio_enc);
			discard_canvas_candidate(rv);
			bool fallback_switched = false;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				if (m_output == captured_output)
					fallback_switched = encoder_fallback_switched_locked(
						on_restart_failure(m_recovery, m_endpoint.encoder_backend), x264);
			}
			if (fallback_switched)
				announce_encoder_fallback();
			continue;
		}

		/* Watch the (possibly new) canvas before publishing, outside m_mutex. */
		connect_canvas_signals(rv.canvas);

		/* A removal between resolve and connect would have been missed by the
		 * signal: treat it as a refusal (never reconnect into a dead canvas). */
		if (rv.canvas && obs_canvas_removed(rv.canvas)) {
			obs_log(LOG_WARNING,
			        "OutputController [%s]: reconnect aborted — canvas '%s' removed",
			        m_endpoint.name.c_str(), rv.name.c_str());
			obs_encoder_release(video_enc);
			obs_encoder_release(audio_enc);
			const std::string removed_name = rv.name;
			discard_canvas_candidate(rv);
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_output == captured_output) {
				m_state      = OutputState::FailedHard;
				m_last_error = "Canvas '" + removed_name + "' was removed";
			}
			return;
		}

		/* Session-validity guard #2 — immediately before obs_output_start().
		 * This is the exact race Finding A.2 described: without this check,
		 * a stop() that ran during encoder creation above could otherwise be
		 * raced by obs_output_start() below on an output stop() has already
		 * handed to the ControllerReaper.  If invalid, release the
		 * just-created, not-yet-attached encoders and exit without touching
		 * shared state further — the reaper owns the captured output now. */
		bool session_valid;
		obs_canvas_t *adopted = rv.canvas;
		obs_canvas_t *replaced = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			session_valid = !m_stop_reconnect.load() && m_output == captured_output;
			if (session_valid) {
				m_video_enc = video_enc;
				m_audio_enc = audio_enc;
				reset_yield_locked(); // every reconnect attempt builds a new encoder
				/* Same critical section as the validity check: a stop()
				 * can no longer detach in between and be followed by a
				 * late canvas publish. */
				replaced = swap_canvas_locked(rv);
			}
		}
		if (!session_valid) {
			obs_encoder_release(video_enc);
			obs_encoder_release(audio_enc);
			discard_canvas_candidate(rv);
			return;
		}
		release_replaced_canvas(replaced, adopted);

		obs_output_set_video_encoder(captured_output, video_enc);
		obs_output_set_audio_encoder(captured_output, audio_enc, 0);

		bool ok = obs_output_start(captured_output);
		if (ok) {
			/* A retry that merely started is not a recovery: on_start_signal sets the state to Live and
			 * logs "reconnected" once the connection is up; a failure arrives as a stop signal. */
			obs_log(LOG_INFO, "OutputController [%s]: reconnect attempt %d started",
			        m_endpoint.name.c_str(), attempt);
			return;
		}

		/* Re-check once more after obs_output_start() returns: if stop() ran
		 * while obs_output_start() was in flight, do nothing further — the
		 * output's signal handlers are already disconnected, and the reaper
		 * owns cleanup of the now-detached captured_output. */
		bool fallback_switched;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_output != captured_output)
				return;
			fallback_switched = encoder_fallback_switched_locked(
				on_restart_failure(m_recovery, m_endpoint.encoder_backend), x264);
		}
		if (fallback_switched)
			announce_encoder_fallback();

		const char *err = obs_output_get_last_error(captured_output);
		obs_log(LOG_WARNING, "OutputController [%s]: reconnect attempt %d failed: %s",
		        m_endpoint.name.c_str(), attempt,
		        err ? err : "(unknown)");
	}
}

/* -----------------------------------------------------------------------
 * Key provider (Streamlabs TikTok, optional build flag)
 * ----------------------------------------------------------------------- */
bool OutputController::has_provider_work() const
{
#ifdef SMULTI_STREAMLABS_TIKTOK
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_key_fetch_pending || m_provider_session;
#else
	return false;
#endif
}

#ifdef SMULTI_STREAMLABS_TIKTOK
bool OutputController::request_provider_target()
{
	StreamlabsClient *client = streamlabs_client();
	if (!client) {
		std::lock_guard<std::mutex> lock(m_mutex);
		m_state      = OutputState::FailedHard;
		m_last_error = "Streamlabs TikTok is not available";
		return false;
	}

	uint64_t gen;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		gen = ++m_key_fetch_gen;
		m_key_fetch_pending = true;
	}
	obs_log(LOG_INFO, "OutputController [%s]: fetching the stream target from Streamlabs",
	        m_endpoint.name.c_str());

	const std::string title =
		m_endpoint.streamlabs_title.empty() ? m_endpoint.name : m_endpoint.streamlabs_title;
	std::weak_ptr<OutputController> weak = weak_from_this();
	client->start_session(m_endpoint.id, m_endpoint.name, title, m_endpoint.streamlabs_category_id,
	                      [weak, gen](const StreamlabsResult &r) {
		                      auto self = weak.lock();
		                      return self ? self->on_provider_target(gen, r) : false;
	                      });
	return true; // Starting; the output starts from on_provider_target()
}

bool OutputController::on_provider_target(uint64_t gen, const StreamlabsResult &r)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		/* Stopped (or restarted) meanwhile: not ours anymore, the client ends it. */
		if (!m_key_fetch_pending || gen != m_key_fetch_gen || m_state != OutputState::Starting)
			return false;
		m_key_fetch_pending = false;
		if (!r.ok) {
			m_state      = OutputState::FailedHard;
			m_last_error = "Streamlabs TikTok: " + r.error_message;
			return false;
		}
		m_provider_session = true;
		m_session_server   = r.rtmp;
		m_session_key      = r.key;
	}

	if (!start_output()) {
		/* Keep the FailedHard state and error from start_output(); release the session. */
		end_provider_session();
	}
	return true;
}

void OutputController::end_provider_session()
{
	bool end = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_key_fetch_pending) {
			m_key_fetch_pending = false;
			++m_key_fetch_gen; // a late fetch result is no longer adopted
		}
		end                = m_provider_session;
		m_provider_session = false;
		streamlabs_vault::wipe(m_session_key);
		m_session_server.clear();
	}
	if (end) {
		if (StreamlabsClient *client = streamlabs_client())
			client->end_session(m_endpoint.id);
	}
}
#endif

} // namespace smulti
