/*
StreamMulticast — OBS Multi-RTMP Plugin with Per-Output Re-Encode
Copyright (C) 2026 Avanatro <contact@avanatro.com>

GPLv2 — see LICENSE for full text.
*/

#include "ConfigStore.hpp"
#include "CanvasMigration.hpp"
#include "../plugin-support.h"

#include <obs-module.h>
#include <obs-data.h>
#include <util/platform.h>
#include <util/base.h>

#include <chrono>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>

namespace smulti {

static constexpr int CURRENT_SCHEMA_VERSION = 2;
static constexpr int SAVE_DEBOUNCE_MS       = 500;

/* libobs hands out UTF-8 paths. MSVC's std::filesystem reads a plain std::string with the ANSI code
 * page (OBS does not run with a UTF-8 active code page), so a profile folder like "Jürgen" would be
 * looked up under a different name: endpoints silently never load, or the first-start path throws
 * inside obs_module_load. Every path therefore goes through u8path, and only the error_code overloads
 * are used. (libobs' own file functions, obs_data_save_json_safe and friends, are UTF-8 aware.) */
namespace fs = std::filesystem;

static bool path_exists(const std::string &utf8_path, std::error_code &ec) noexcept
{
	try {
		return fs::exists(fs::u8path(utf8_path), ec);
	} catch (const std::exception &) {
		ec = std::make_error_code(std::errc::invalid_argument);
		return false;
	}
}

/* Create the directory that will hold the config file. */
static void ensure_config_dir(const std::string &utf8_file_path) noexcept
{
	if (utf8_file_path.empty())
		return;
	std::error_code ec;
	try {
		const fs::path dir = fs::u8path(utf8_file_path).parent_path();
		if (dir.empty() || fs::exists(dir, ec))
			return;
		ec.clear();
		fs::create_directories(dir, ec);
	} catch (const std::exception &) {
		ec = std::make_error_code(std::errc::invalid_argument);
	}
	if (ec)
		obs_log(LOG_WARNING, "Could not create config dir: %s", ec.message().c_str());
}

/* Copy `from` to `to`, keeping an existing `to`. */
static void copy_file_keep_existing(const std::string &from, const std::string &to, std::error_code &ec) noexcept
{
	try {
		fs::copy_file(fs::u8path(from), fs::u8path(to), fs::copy_options::skip_existing, ec);
	} catch (const std::exception &) {
		ec = std::make_error_code(std::errc::invalid_argument);
	}
}

/* -----------------------------------------------------------------------
 * Constructor / Destructor
 * ----------------------------------------------------------------------- */
ConfigStore::ConfigStore() : ConfigStore(resolve_config_path()) {}

ConfigStore::ConfigStore(std::string config_path) : m_config_path(std::move(config_path))
{
	ensure_config_dir(m_config_path);
	m_save_thread_running.store(true);
	m_save_thread = std::thread(&ConfigStore::save_thread_func, this);
}

ConfigStore::~ConfigStore()
{
	m_save_thread_running.store(false);
	if (m_save_thread.joinable())
		m_save_thread.join();
}

/* -----------------------------------------------------------------------
 * Path resolution
 *
 * AVANATRO-VERIFY: obs_module_get_config_path — the returned char* must
 * be freed with bfree().  Confirm API in OBS 31.x.
 * Also verify that the path is created automatically or if we need
 * os_mkdirs().
 * ----------------------------------------------------------------------- */
std::string ConfigStore::resolve_config_path()
{
	// obs_module_get_config_path allocates — caller must bfree()
	char *raw = obs_module_get_config_path(obs_current_module(), "config.json");
	if (!raw) {
		obs_log(LOG_WARNING, "obs_module_get_config_path returned null — using fallback path");
		return "";
	}
	std::string path(raw);
	bfree(raw);
	return path;
}

/* -----------------------------------------------------------------------
 * load()
 * ----------------------------------------------------------------------- */
bool ConfigStore::load()
{
	std::lock_guard<std::mutex> lock(m_mutex);

	if (m_config_path.empty()) {
		obs_log(LOG_WARNING, "ConfigStore: no config path — cannot load");
		return false;
	}

	/* A missing file is the normal first start, not a failure: one INFO line, no warning. */
	std::error_code exists_ec;
	if (!path_exists(m_config_path, exists_ec) && !exists_ec) {
		obs_log(LOG_INFO, "ConfigStore: no config.json yet — first start, empty config");
		m_endpoints.clear();
		return false;
	}

	std::vector<Endpoint> loaded;
	bool needs_write_back = false;
	if (!read_from_disk(m_config_path, loaded, needs_write_back)) {
		obs_log(LOG_WARNING, "ConfigStore: config.json (%s) is unreadable or corrupt — starting with an empty config",
		        m_config_path.c_str());
		m_endpoints.clear();
		return false;
	}

	m_endpoints = std::move(loaded);
	obs_log(LOG_INFO, "ConfigStore: loaded %zu endpoints from %s",
	        m_endpoints.size(), m_config_path.c_str());

	/* A migrated config is written back right now (temp file + rename, the old file stays as
	 * .bak). Waiting for the next save is not enough: that is obs_module_unload, which never
	 * runs when OBS crashes while closing (seen 2026-10-19), leaving schema 1 on disk and
	 * re-running the migration on every start. */
	if (needs_write_back) {
		/* The migration is lossy (framing mode 1/2 is dropped), so keep the original once.
		 * Never overwritten: later saves rotate config.json.bak, this copy stays. */
		std::error_code ec;
		copy_file_keep_existing(m_config_path, m_config_path + ".v1.bak", ec);
		if (ec)
			obs_log(LOG_WARNING, "ConfigStore: could not keep a copy of the old config: %s",
			        ec.message().c_str());

		if (write_to_disk(m_endpoints, m_config_path))
			obs_log(LOG_INFO, "ConfigStore: migrated config written back as schema v%d",
			        CURRENT_SCHEMA_VERSION);
		else {
			/* Stays dirty: the shutdown flush retries, otherwise the next start migrates again. */
			m_change_gen.fetch_add(1);
			obs_log(LOG_WARNING, "ConfigStore: could not write the migrated config back");
		}
	}
	return true;
}

/* -----------------------------------------------------------------------
 * save() — synchronous (used from obs_module_unload)
 * ----------------------------------------------------------------------- */
bool ConfigStore::save(const std::vector<Endpoint> &endpoints)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_endpoints = endpoints;

	if (m_config_path.empty()) {
		obs_log(LOG_WARNING, "ConfigStore: no config path — cannot save");
		return false;
	}

	const auto gen = m_change_gen.load();
	const bool ok = write_to_disk(endpoints, m_config_path);
	if (ok)
		m_written_gen.store(gen);
	return ok;
}

bool ConfigStore::save_if_dirty(const std::vector<Endpoint> &endpoints)
{
	if (m_change_gen.load() == m_written_gen.load())
		return true;
	return save(endpoints);
}

/* -----------------------------------------------------------------------
 * schedule_save() — debounced (used from UI on every change)
 *
 * The request timestamp is set HERE, and only here — see save_thread_func()
 * for why the wait branch must never touch it (that was the livelock bug).
 * ----------------------------------------------------------------------- */
void ConfigStore::schedule_save(const std::vector<Endpoint> &endpoints)
{
	std::lock_guard<std::mutex> lock(m_pending_mutex);
	m_pending_endpoints   = endpoints;
	m_last_change_request = std::chrono::steady_clock::now();
	m_pending_gen         = m_change_gen.fetch_add(1) + 1;
	m_save_pending.store(true);
	/* The save_thread_func() will pick this up within SAVE_DEBOUNCE_MS */
}

/* -----------------------------------------------------------------------
 * save_thread_func — background thread, wakes every 100 ms
 * ----------------------------------------------------------------------- */
void ConfigStore::save_thread_func()
{
	using namespace std::chrono;

	while (m_save_thread_running.load()) {
		std::this_thread::sleep_for(milliseconds(100));

		if (!m_save_pending.load())
			continue;

		std::vector<Endpoint> to_save;
		bool should_save = false;
		unsigned long long gen_to_save = 0;
		{
			std::lock_guard<std::mutex> lock(m_pending_mutex);
			auto elapsed = duration_cast<milliseconds>(steady_clock::now() - m_last_change_request);
			if (elapsed.count() >= SAVE_DEBOUNCE_MS) {
				to_save = m_pending_endpoints;
				gen_to_save = m_pending_gen;
				m_save_pending.store(false);
				should_save = true;
			}
			/* else: still within the debounce window.  Previously this
			 * branch reset last_change = now, which — with a 100 ms poll
			 * interval and a 500 ms threshold — meant the elapsed time could
			 * never reach the threshold as long as schedule_save() itself
			 * wasn't called again: autosave died silently after the first
			 * save, a data-loss bug on crash.  m_last_change_request is now
			 * owned exclusively by schedule_save(); this thread only reads it. */
		}

		if (should_save) {
			std::lock_guard<std::mutex> lock(m_mutex);
			m_endpoints = to_save;
			if (!m_config_path.empty() && write_to_disk(to_save, m_config_path))
				m_written_gen.store(gen_to_save);
		}
	}

	/* Final flush if something was pending when we shut down */
	if (m_save_pending.load()) {
		std::lock_guard<std::mutex> pending_lock(m_pending_mutex);
		std::lock_guard<std::mutex> main_lock(m_mutex);
		if (!m_config_path.empty() && write_to_disk(m_pending_endpoints, m_config_path))
			m_written_gen.store(m_pending_gen);
	}
}

/* -----------------------------------------------------------------------
 * endpoints() — returns a copy (thread-safe)
 * ----------------------------------------------------------------------- */
std::vector<Endpoint> ConfigStore::endpoints() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_endpoints;
}

/* -----------------------------------------------------------------------
 * write_to_disk — serialise endpoint list to JSON
 *
 * AVANATRO-VERIFY: obs_data_save_json — confirm function name in OBS 31.x
 * (was obs_data_save_json() in OBS 29-30, may be obs_data_save_json_safe()
 * in newer builds).  Use obs_data_save_json_safe with tmp/bak files.
 * ----------------------------------------------------------------------- */
bool ConfigStore::write_to_disk(const std::vector<Endpoint> &endpoints, const std::string &path)
{
	obs_data_t *root = obs_data_create();
	obs_data_set_int(root, "schema_version", CURRENT_SCHEMA_VERSION);

	obs_data_array_t *arr = obs_data_array_create();
	for (const auto &ep : endpoints) {
		obs_data_t *ep_data = ep.serialize();
		obs_data_array_push_back(arr, ep_data);
		obs_data_release(ep_data); // array addref'd — safe to release our handle
	}
	obs_data_set_array(root, "endpoints", arr);
	obs_data_array_release(arr);

	// AVANATRO-VERIFY: obs_data_save_json_safe signature and availability in OBS 31.x.
	// The safe variant writes to .tmp then renames, preventing corruption on crash.
	bool ok = obs_data_save_json_safe(root, path.c_str(), "tmp", "bak");
	if (!ok)
		obs_log(LOG_WARNING, "ConfigStore: obs_data_save_json_safe failed for %s", path.c_str());

	obs_data_release(root);
	return ok;
}

/* -----------------------------------------------------------------------
 * read_from_disk — deserialise endpoint list from JSON
 * ----------------------------------------------------------------------- */
bool ConfigStore::read_from_disk(const std::string &path, std::vector<Endpoint> &out, bool &needs_write_back)
{
	needs_write_back = false;
	std::error_code ec;
	if (path.empty() || !path_exists(path, ec))
		return false;

	// AVANATRO-VERIFY: obs_data_create_from_json_file — confirm it returns nullptr on
	// missing file vs. empty/corrupt file, and whether it logs internally.
	obs_data_t *root = obs_data_create_from_json_file(path.c_str());
	if (!root)
		return false;

	int schema_version = static_cast<int>(obs_data_get_int(root, "schema_version"));

	obs_data_array_t *arr = obs_data_get_array(root, "endpoints");
	if (!arr) {
		obs_data_release(root);
		return false;
	}

	size_t count = obs_data_array_count(arr);
	out.reserve(count);
	for (size_t i = 0; i < count; ++i) {
		obs_data_t *ep_data = obs_data_array_item(arr, i);
		Endpoint ep = Endpoint::deserialize(ep_data);
		obs_data_release(ep_data);
		if (!ep.id.empty())
			out.push_back(std::move(ep));
	}

	obs_data_array_release(arr);

	if (schema_version < CURRENT_SCHEMA_VERSION)
		needs_write_back = migrate(schema_version, out);

	obs_data_release(root);
	return true;
}

/* -----------------------------------------------------------------------
 * migrate — logs and applies the pure schema migration.
 * Returns true when the migrated list must be written back to disk.
 * ----------------------------------------------------------------------- */
bool ConfigStore::migrate(int from_version, std::vector<Endpoint> &endpoints)
{
	obs_log(LOG_INFO, "ConfigStore: migrating config from schema v%d to v%d",
	        from_version, CURRENT_SCHEMA_VERSION);

	/* Names only in the log (never keys or URLs). */
	const ConfigMigrationResult res = migrate_config(from_version, CURRENT_SCHEMA_VERSION, endpoints);
	for (const auto &m : res.migrated)
		obs_log(LOG_WARNING,
		        "ConfigStore: endpoint '%s' used removed framing mode %d, migrated to canvas '%s'",
		        m.name.c_str(), m.old_orientation, kOwnedVerticalCanvasName);
	return res.needs_save;
}

} // namespace smulti
