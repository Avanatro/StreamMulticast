/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#pragma once

#include "Endpoint.hpp"

#include <vector>
#include <string>
#include <functional>
#include <chrono>
#include <mutex>
#include <atomic>
#include <thread>

namespace smulti {

/**
 * ConfigStore — persistent storage for all Endpoint configurations.
 *
 * Persists to:
 *   %APPDATA%/obs-studio/plugin_config/streammulticast/config.json
 * via obs_module_get_config_path().
 *
 * Auto-saves with 500 ms debounce (schedule_save() starts the debounce timer;
 * a background thread fires the actual write).  Thread-safe for concurrent
 * schedule_save() calls from the Qt UI thread.
 *
 * Schema version is embedded in the JSON root so future migrations can detect
 * old formats.
 *
 * Current schema version: 2 (see CURRENT_SCHEMA_VERSION in ConfigStore.cpp)
 */
class ConfigStore {
public:
	/** Config at obs_module_get_config_path("config.json"). */
	ConfigStore();
	/** Config at an explicit UTF-8 path (tests; the directory is created when missing). */
	explicit ConfigStore(std::string config_path);
	~ConfigStore();

	/* Non-copyable, non-movable (owns a mutex and background thread) */
	ConfigStore(const ConfigStore &) = delete;
	ConfigStore &operator=(const ConfigStore &) = delete;

	/**
	 * Load configuration from disk. A config of an older schema is migrated and
	 * written back immediately (atomically), so the migration runs only once.
	 * Returns true on success, false if the file doesn't exist (first run, logged
	 * as INFO) or is unreadable/corrupt (logged as WARNING); both start with an
	 * empty config. load() logs the reason itself, callers must not log it again.
	 * Always safe to call from main thread before the save thread is started.
	 */
	bool load();

	/**
	 * Save the given endpoint list to disk immediately (synchronous).
	 * Called from obs_module_unload to guarantee flush on exit.
	 */
	bool save(const std::vector<Endpoint> &endpoints);

	/**
	 * Synchronous save that does nothing when nothing changed since the last
	 * successful write (generation counter bumped by schedule_save() and by a
	 * failed migration write-back). Shutdown paths call this, so an unchanged
	 * config is written at most once and .bak is not rotated repeatedly.
	 * Returns true when the file is up to date afterwards.
	 */
	bool save_if_dirty(const std::vector<Endpoint> &endpoints);

	/**
	 * Schedule a debounced save (500 ms delay).  Cheap to call on every UI
	 * change — the actual disk write happens at most once per 500 ms.
	 *
	 * Locking: takes only m_pending_mutex (never m_mutex).  Callers such as
	 * EndpointRegistry::persist() call this while already holding their own,
	 * unrelated mutex — that is safe precisely because ConfigStore never
	 * tries to lock back into any registry-owned lock; the two mutexes are
	 * never acquired in conflicting order.
	 */
	void schedule_save(const std::vector<Endpoint> &endpoints);

	/** Loaded endpoints (copy) — call after load() succeeds */
	std::vector<Endpoint> endpoints() const;

	/** Current on-disk config path (may be empty before load()) */
	std::string config_path() const { return m_config_path; }

private:
	/** Resolve the full (UTF-8) path of config.json; empty when libobs gives none */
	static std::string resolve_config_path();

	/** Low-level write — serialises endpoint list to JSON and writes to path */
	bool write_to_disk(const std::vector<Endpoint> &endpoints, const std::string &path);

	/** Low-level read — deserialises JSON from path into endpoint list */
	bool read_from_disk(const std::string &path, std::vector<Endpoint> &out, bool &needs_write_back);

	/** Migrate schema from older versions; returns true when the result must be written back */
	bool migrate(int from_version, std::vector<Endpoint> &endpoints);

	mutable std::mutex       m_mutex;
	std::string              m_config_path;
	std::vector<Endpoint>    m_endpoints;

	/* Debounce save.  m_last_change_request is set ONLY by schedule_save() —
	 * save_thread_func() must never write it (see the .cpp for the livelock
	 * this used to cause: with 100 ms polling and a 500 ms threshold,
	 * refreshing the timestamp on every "not yet elapsed" tick meant it could
	 * never elapse). */
	std::atomic<bool>                    m_save_pending{false};
	std::vector<Endpoint>                m_pending_endpoints;
	unsigned long long                   m_pending_gen = 0;
	std::chrono::steady_clock::time_point m_last_change_request{};
	std::mutex                           m_pending_mutex;
	std::thread                          m_save_thread;
	std::atomic<bool>                    m_save_thread_running{false};

	/* Dirty tracking: m_change_gen is bumped on every change request, m_written_gen holds
	 * the generation covered by the last successful write. */
	std::atomic<unsigned long long>      m_change_gen{0};
	std::atomic<unsigned long long>      m_written_gen{0};

	void save_thread_func();
};

} // namespace smulti
