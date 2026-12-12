/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "../core/BitrateYield.hpp"
#include "../core/Endpoint.hpp"
#include "../core/EncoderRecovery.hpp"
#include "../core/OutputState.hpp"
#include "EncoderFactory.hpp"
#ifdef SMULTI_STREAMLABS_TIKTOK
#include "../core/StreamlabsTikTok.hpp"
#endif

#include <string>
#include <atomic>
#include <thread>
#include <mutex>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>
#include <cstdint>

// libobs forward declarations
struct obs_output;
typedef struct obs_output obs_output_t;
struct obs_encoder;
typedef struct obs_encoder obs_encoder_t;
struct obs_service;
typedef struct obs_service obs_service_t;
struct calldata;
typedef struct calldata calldata_t;
struct obs_canvas;
typedef struct obs_canvas obs_canvas_t;

namespace smulti {

class ControllerReaper;

/**
 * ReconnectSchedule — pure function, testable without libobs.
 *
 * Given an attempt number (0-based), returns the delay in seconds.
 * Backoff sequence: 1 / 2 / 5 / 10 / 30 / 60 (capped at 60).
 * After max_attempts, returns -1 (caller should go FailedHard).
 */
int reconnect_delay_seconds(int attempt, int max_attempts = 10);

/**
 * OutputController — manages one obs_output_t (rtmp_output) for one Endpoint.
 *
 * Threading model:
 *   - start() / stop() are called from the Qt UI thread (via EndpointRegistry).
 *   - Reconnect logic runs on a dedicated m_reconnect_thread.
 *   - HealthSampler polls stats concurrently, holding a shared_ptr obtained
 *     from EndpointRegistry::controller_for().
 *   - m_state, m_last_error, m_reconnect_attempt, m_output, m_video_enc,
 *     m_audio_enc, m_reconnect_thread, m_connected_since, m_libobs_reconnecting
 *     and m_recovery are ALL
 *     accessed from more than one of the threads above and are guarded by m_mutex.
 *     There is no field that is mutated from two threads without the lock.
 *
 * Two reconnect layers: libobs retries a dropped connection by itself first
 * (default 20 retries, its own backoff) and reports it with "reconnect" /
 * "reconnect_success" — never "start"/"stop" — while obs_output_active() stays
 * true.  The controller mirrors that as state Reconnecting (m_libobs_reconnecting).
 * Only when libobs gives up does "stop" fire, and handle_stop() starts the
 * plugin's own backoff (reconnect_thread_func).
 *
 * Detach-and-reaper rule (fix-round 1, 2026-07-07 — load-bearing, do not
 * "simplify" this away): stop() never blocks and never joins
 * m_reconnect_thread itself.  Instead it disconnects the output's "start"/
 * "stop"/"reconnect"/"reconnect_success" signal handlers (so no late signal
 * can ever touch this controller again), then — under m_mutex — extracts m_output, m_video_enc, m_audio_enc
 * and m_reconnect_thread into locals and clears its own fields (state goes
 * to Idle immediately, from the caller's point of view).  It then hands those
 * extracted resources, plus a shared_from_this() pin, to the
 * ControllerReaper as one job that joins the reconnect thread, force-stops
 * the output, and releases everything — off the Qt UI thread.  This replaces
 * the earlier "lazy-join" design, which left a window where
 * reconnect_thread_func() could call obs_output_start() after a user-issued
 * stop() had already run (see reconnect_thread_func()'s session-validity
 * guard below for the other half of that fix).
 *
 * Canvas binding: start() and every reconnect attempt snapshot the canvases,
 * run the pure resolve_canvas() and either encode from the resolved canvas's
 * own video_t (strong canvas ref held in m_canvas while the session lives) or
 * refuse with a reason (FailedHard, no encoders, no further reconnects).  The
 * ref is the only thing that keeps the canvas's video_t valid, so it is
 * released LAST (after the encoders and the output).  "remove"/"destroy" on the
 * canvas stop the endpoint through the normal non-blocking stop() path.
 * Per-output scaling requests are NOT used: libobs ignores them for encoded
 * outputs, so the canvas itself decides the encoded size.
 *
 * Lifecycle of encoders vs output:
 *   start()             → resolve canvas → create encoders → attach → obs_output_start
 *   stop()               → disconnect signals → detach session under
 *                           m_mutex → enqueue {join reconnect thread →
 *                           obs_output_force_stop → release encoders →
 *                           obs_output_release} on the ControllerReaper
 *   shutdown_blocking()  → force_stop → join reconnect thread → release
 *             encoders → obs_output_release (the actual, indefinitely
 *             blocking sync point — see shutdown_blocking() doc below)
 *
 * Runtime encoder fallback (core/EncoderRecovery): m_recovery counts encoder
 * failures of the current session — stops with OBS_OUTPUT_ENCODE_ERROR
 * (handle_stop) and encoder-create / obs_output_start failures of a reconnect
 * that follows one (reconnect_thread_func).  At the third failure in a row a
 * non-x264 endpoint is re-created with x264 veryfast for the rest of the
 * session (one warning, m_last_error "Encoder fallback: x264 veryfast");
 * start() resets it, m_endpoint is never changed.  Backoff is unchanged.
 * First start (before the session was ever Live): an encoder refusal
 * (create failure, obs_output_start refused by the encoder, or a stop with
 * OBS_OUTPUT_ENCODE_ERROR while Starting; on_first_start_failure) switches
 * the same session fallback on at once: start_output() retries once with x264
 * right away, a pre-Live encode error reconnects with x264.  One warning;
 * network and key codes never fall back.
 *
 * Encoder ownership: obs_output_set_video/audio_encoder() takes its OWN
 * reference via obs_encoder_get_ref() (see libobs obs-output.c).  Our
 * obs_encoder_release() calls are therefore safe purely because of
 * refcounting — each side (OutputController and the obs_output_t) holds an
 * independent ref and releases its own, not because of any synchronization
 * with the output's internal state.
 */
class OutputController : public std::enable_shared_from_this<OutputController> {
public:
	/**
	 * `reaper` must outlive this controller (EndpointRegistry, which owns
	 * both, guarantees this — see EndpointRegistry's constructor).  stop()
	 * hands detached-session teardown jobs to it instead of blocking the
	 * calling thread.
	 */
	OutputController(const Endpoint &ep, ControllerReaper &reaper);
	~OutputController();

	/* Non-copyable, non-movable */
	OutputController(const OutputController &) = delete;
	OutputController &operator=(const OutputController &) = delete;

	/**
	 * Start the RTMP output for this endpoint.
	 * No-op if already Live or Starting, or while libobs is reconnecting the output itself.
	 * Creates encoders, creates output, starts streaming.
	 * Returns false immediately if encoder creation fails.
	 *
	 * Joins a previous reconnect thread first if one is still around (this
	 * only happens when start() reclaims a controller that is currently
	 * Reconnecting without having gone through stop() first) — this can
	 * block the calling (Qt UI) thread briefly, but only for the bounded
	 * reconnect stop-flag poll, never indefinitely.
	 */
	bool start();

	/**
	 * Request the RTMP output to stop.
	 *
	 * Non-blocking and race-free by construction: detaches the session
	 * (disconnects the output's signal handlers, then extracts m_output,
	 * m_video_enc, m_audio_enc and m_reconnect_thread under m_mutex) and
	 * hands teardown off as one job to the ControllerReaper.  It never
	 * blocks and never joins on the calling thread — see the class doc
	 * comment's "Detach-and-reaper rule".
	 *
	 * Idempotent: a second call (or a call on an Idle controller) is a no-op.
	 * Also invoked from the bound canvas's "remove"/"destroy" signal.
	 */
	void stop();

	/** Is the output currently live (OutputState::Live)? */
	bool is_running() const;

	/** Like is_running(), but also true while Reconnecting (libobs' own reconnect or the plugin's backoff). */
	bool is_active() const;

	/** Current state */
	OutputState state() const;

	/** Last error string (empty if no error) */
	std::string last_error() const;

	/**
	 * True while a key provider is involved: a pre-start key fetch is pending
	 * or a provider session (Streamlabs TikTok) is open.  Such a controller is
	 * stopped together with the main stream even when it is not Live, so the
	 * fetch is aborted or the session is ended.  Always false in builds without
	 * SMULTI_STREAMLABS_TIKTOK.
	 */
	bool has_provider_work() const;

	/** Endpoint ID this controller manages */
	const std::string &endpoint_id() const { return m_endpoint.id; }

	/**
	 * Uuid of the canvas this controller currently holds a strong ref on, or
	 * empty when it encodes from the main canvas or has no live session.
	 */
	std::string bound_canvas_uuid() const;

	/**
	 * SampleData — the small set of stat fields HealthSampler needs, read
	 * under a single short m_mutex lock so the sampler never dereferences
	 * m_output while shutdown_blocking() is concurrently tearing it down.
	 */
	struct SampleData {
		bool     active         {false};
		uint64_t total_bytes    {0};
		int      frames_dropped {0};
		int      total_frames   {0};  ///< obs_output_get_total_frames: frames handed to the output this session
		/** Video bitrate (kbps) the output is currently asked to encode at: the yielded value (yield-first) or
		 *  the libobs dynamic-bitrate value while Live, else the configured one. Always > 0 unless the
		 *  configured value itself is. */
		int      video_target_kbps {0};
	};

	/**
	 * Encapsulated health-sample getter.  Replaces the old raw_output()
	 * accessor — obs_output_get_total_bytes/get_frames_dropped/active are
	 * cheap calls, so doing all three under one short lock window is safe
	 * and closes the use-after-free window where the sampler could otherwise
	 * read a raw obs_output_t* the reaper is concurrently releasing.
	 */
	SampleData sample() const;

	/**
	 * steady_clock timestamp of the most recent "start" signal, or the
	 * epoch (default-constructed time_point) if the output has never gone
	 * Live.  Used to compute uptime — see HealthSampler; do NOT use
	 * obs_output_get_connect_time_ms() for this, it returns the one-time
	 * RTMP handshake duration (see librtmp rtmp.c), not time-since-connect.
	 */
	std::chrono::steady_clock::time_point connected_since() const;

	/**
	 * Yield-first runtime adapter (core/BitrateYield policy). UI thread (BitrateYieldDriver), every 500 ms.
	 * `main_congestion` is the main output's congestion (0..1, 0 when it is not streaming).
	 * Does nothing unless bitrate_yield::active(endpoint) (yield_first on, libobs dynamic bitrate off), the
	 * state is Live and the video encoder can change its bitrate while live (OBS_ENCODER_CAP_DYN_BITRATE).
	 * Otherwise it reads this output's own congestion, feeds the policy with the configured
	 * video_bitrate_kbps and, only when the result changed, calls obs_encoder_update on this controller's
	 * OWN video encoder with {"bitrate": result}. Takes m_mutex (the same single lock, no new lock order);
	 * no libobs signal is emitted by the calls made under it.
	 */
	void apply_congestion_sample(float main_congestion, int64_t now_ms);

	/**
	 * Video bitrate (kbps) this output is currently asked to encode at: the yielded value while yield-first
	 * is active and the output is Live, else the configured video_bitrate_kbps. Lock-free (std::atomic), so
	 * HealthSampler and other threads may call it without any lock order. It can lag a state change by one
	 * driver tick (500 ms): any Live -> non-Live edge is only seen by the next sample.
	 */
	int effective_video_kbps() const;

	/**
	 * Idempotent full teardown: force_stop, join the reconnect thread,
	 * release encoders, obs_output_release(), clear m_output.  Safe to call
	 * more than once — only the first call does any work.
	 *
	 * This is the ONLY place that calls obs_output_release() other than the
	 * destructor's safety-net call.  obs_output_release() -> obs_output_destroy()
	 * -> os_event_wait(output->stopping_event) blocks until the output's
	 * internal send thread has fully exited — indefinitely, if that thread is
	 * stuck in a socket call.  For that reason shutdown_blocking() must only
	 * ever be invoked from the ControllerReaper's worker thread, never from
	 * the Qt UI thread.  See ControllerReaper.
	 */
	void shutdown_blocking();

private:
	void set_state(OutputState s);

	/**
	 * The original start() body after the Idle -> Starting transition:
	 * resolve canvas, create output and encoders, obs_output_start.
	 */
	bool start_output();

#ifdef SMULTI_STREAMLABS_TIKTOK
	/**
	 * Key provider path (UI thread).  start() stays non-blocking: it asks the
	 * StreamlabsClient for a session and returns; the completion callback
	 * (UI thread) either starts the output with the fetched target or fails
	 * the endpoint.  A stop() in between bumps m_key_fetch_gen, so a late
	 * result is not adopted and the client ends that session again.
	 */
	bool request_provider_target();
	bool on_provider_target(uint64_t gen, const StreamlabsResult &r);
	void end_provider_session();
#endif

	/** OBS signal callbacks — registered on the output */
	static void on_start_signal(void *data, calldata_t *cd);
	static void on_stop_signal(void *data, calldata_t *cd);
	/** libobs' own reconnect: "reconnect" fires as a retry begins (state Reconnecting), "reconnect_success"
	 *  fires INSTEAD of "start" when a retry connects. "stop" fires only when libobs gives up. */
	static void on_reconnect_signal(void *data, calldata_t *cd);
	static void on_reconnect_success_signal(void *data, calldata_t *cd);

	/** Canvas "remove"/"destroy" callback — stops the endpoint, no reconnect. */
	static void on_canvas_gone(void *data, calldata_t *cd);

	/**
	 * Outcome of resolving the endpoint's canvas reference.  When `ok` and
	 * `canvas` is non-null the struct owns one strong canvas ref.
	 */
	struct ResolvedVideo {
		bool           ok     {false};
		video_t       *video  {nullptr};
		obs_canvas_t  *canvas {nullptr}; // null for the main canvas
		std::string    uuid;
		std::string    name;
		std::string    reason; // set when !ok
	};

	/** Snapshot canvases, resolve, acquire.  Callable from any thread. */
	ResolvedVideo resolve_video() const;

	/** Connect/disconnect the canvas "remove"/"destroy" signals. */
	void connect_canvas_signals(obs_canvas_t *canvas);
	void disconnect_canvas_signals(obs_canvas_t *canvas);

	/**
	 * Publish `rv` as the session's canvas.  Call with m_mutex HELD, in the
	 * same critical section that validates the session and stores the
	 * encoders, so a concurrent stop() can never be followed by a late
	 * publish.  The caller connected the signals beforehand.  Returns the
	 * previously bound canvas (may equal rv.canvas); pass it to
	 * release_replaced_canvas() after unlocking.
	 */
	obs_canvas_t *swap_canvas_locked(ResolvedVideo &rv);

	/**
	 * Finish a swap (call with m_mutex NOT held): disconnect `old` unless it
	 * is `adopted` (same canvas keeps its connection), then release it — the
	 * old ref, or the extra ref when old == adopted.
	 */
	void release_replaced_canvas(obs_canvas_t *old, obs_canvas_t *adopted);

	/** Drop an unadopted candidate (call with m_mutex NOT held). */
	void discard_canvas_candidate(ResolvedVideo &rv);

	void handle_stop(int error_code);

	/**
	 * Encoder fallback bookkeeping, m_mutex HELD.  effective_backend_locked is
	 * the backend both encoder creation sites use.  After a counted failure,
	 * encoder_fallback_switched_locked returns true (and sets m_last_error)
	 * when the fallback just switched on and x264 exists; the caller then calls
	 * announce_encoder_fallback() after unlocking.
	 */
	EncoderBackend effective_backend_locked(bool x264_registered) const;
	bool encoder_fallback_switched_locked(bool switched, bool x264_registered);
	void announce_encoder_fallback() const;
	/** First-start encoder refusal (on_first_start_failure), m_mutex HELD; sets m_last_error when true. */
	bool first_start_fallback_locked(const StartFailure &failure, bool x264_registered);
	void announce_first_start_fallback(const char *what) const;
	/** Video + audio encoder of `backend`; on a video create failure retries once with x264 (first start). */
	bool create_start_encoders(video_t *video, bool x264, obs_encoder_t *&video_enc, obs_encoder_t *&audio_enc);

	/**
	 * reconnect_thread_func — exponential backoff reconnect loop.
	 *
	 * Session-validity guard (fix-round 1, 2026-07-07): captures the
	 * obs_output_t* this thread was spawned for once, at entry.  Before
	 * creating encoders, and again immediately before obs_output_start(),
	 * re-checks under m_mutex that m_stop_reconnect is still false AND
	 * m_output still equals the captured pointer.  If either check fails —
	 * meaning stop() has since detached this session, or start() has since
	 * replaced it — the thread releases any not-yet-attached, self-created
	 * encoders and returns without touching shared state further; the
	 * ControllerReaper (via stop()'s detached job) owns cleanup of the
	 * captured output from that point on.  This closes the race where this
	 * thread could otherwise call obs_output_start() after a user-issued
	 * stop() already ran.
	 */
	void reconnect_thread_func();

	/** Assumes m_mutex is already held by the caller. */
	void do_release_encoders_locked();
	/** m_mutex HELD: call wherever m_video_enc is set to a NEW encoder (it starts at the configured bitrate). */
	void reset_yield_locked();
	void do_create_output();

	const Endpoint      m_endpoint;
	EncoderFactory      m_factory;
	ControllerReaper   &m_reaper;

	mutable std::mutex  m_mutex;
	OutputState         m_state    {OutputState::Idle};
	std::string         m_last_error;
	/** Attempts of the plugin's own backoff (m_mutex, also in reconnect_thread_func). Reset by start() and by a
	 *  stop that follows a minute of Live (handle_stop, the same measurement as the encoder-failure credit), so
	 *  a long session does not run out of attempts across separate outages, while a connection that drops
	 *  again at once keeps counting towards the limit. */
	int                 m_reconnect_attempt {0};
	EncoderRecoveryState m_recovery; ///< this session only, reset by start()
	/** Yield-first session state (m_mutex). Invariant: current_kbps is the bitrate the current m_video_enc was
	 *  created with / last updated to. Never persisted; the configured bitrate stays in m_endpoint. */
	bitrate_yield::State m_yield;
	/** Yielded bitrate while yield is active and Live, 0 = none (effective_video_kbps() then reports the
	 *  configured one). Written under m_mutex, read lock-free. */
	std::atomic<int>     m_effective_kbps {0};

	obs_output_t       *m_output   {nullptr};
	/** Strong service ref for m_output's lifetime: obs_output_set_service does NOT addref, and the last
	 *  release nulls output->service, so obs_output_start would refuse silently. Released after m_output. */
	obs_service_t      *m_service  {nullptr};
	obs_encoder_t      *m_video_enc{nullptr};
	obs_encoder_t      *m_audio_enc{nullptr};

	/** Strong canvas ref while a session on a non-main canvas lives. */
	obs_canvas_t       *m_canvas   {nullptr};
	std::string         m_canvas_uuid;
	std::string         m_canvas_name;

	std::chrono::steady_clock::time_point m_connected_since{};

	/** m_mutex. True while libobs retries the connection itself (set by on_reconnect_signal, state is then
	 *  Reconnecting); false while the plugin's own backoff (handle_stop -> reconnect_thread_func) is the one
	 *  reconnecting. m_connected_since stays untouched in between, so a stop after a long healthy session
	 *  still earns the encoder-recovery credit. Always read together with m_state == Reconnecting. handle_stop()
	 *  clears it in the same critical section as its final state write, never earlier (start() reads it to
	 *  decide "libobs is still retrying"). */
	bool                m_libobs_reconnecting {false};

	std::thread         m_reconnect_thread;
	std::atomic<bool>   m_stop_reconnect {false};

	/** Guards shutdown_blocking() idempotency — set once, never reset. */
	std::atomic<bool>   m_shutdown_done {false};

#ifdef SMULTI_STREAMLABS_TIKTOK
	/* Key provider session, guarded by m_mutex.  The fetched server/key live
	 * only here (never in m_endpoint, never persisted). */
	uint64_t            m_key_fetch_gen      {0};
	bool                m_key_fetch_pending  {false};
	bool                m_provider_session   {false};
	std::string         m_session_server;
	std::string         m_session_key;
#endif

	static constexpr int REATTACH_WAIT_TIMEOUT_MS = 2000;
	static constexpr int REATTACH_POLL_MS         = 20;
};

} // namespace smulti
