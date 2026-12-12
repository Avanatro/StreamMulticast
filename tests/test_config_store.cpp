// ConfigStore must work when the config path contains letters outside the ANSI code page's
// ASCII range (a Windows user name like "Jürgen"). libobs hands out UTF-8 paths; std::filesystem
// would read a plain std::string with the ANSI code page and look at a different folder.
#include "TestRunner.hpp"
#include "core/ConfigStore.hpp"

#include <obs-module.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

/* ConfigStore logs through the plugin's obs_log (plugin-support.c, not part of this test build). */
extern "C" void obs_log(int, const char *, ...) {}

/* obs_current_module() is generated per plugin by OBS_DECLARE_MODULE. Only the default constructor
 * resolves the config path through it; every test here passes an explicit path. */
extern "C" obs_module_t *obs_current_module(void)
{
	return nullptr;
}

using smulti::Endpoint;
namespace fs = std::filesystem;

namespace {

/* UTF-8 text of a path, independent of the C++17/C++20 u8string() return type. */
std::string utf8_of(const fs::path &p)
{
	const auto u8 = p.u8string();
	return std::string(reinterpret_cast<const char *>(u8.c_str()), u8.size());
}

/* A fresh ASCII-named scratch directory, removed again at scope end. */
struct ScratchDir {
	fs::path root;

	ScratchDir()
	{
		std::error_code ec;
		const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
		root = fs::temp_directory_path(ec) / ("smulti_cfg_" + std::to_string(tick));
		fs::create_directories(root, ec);
	}
	~ScratchDir()
	{
		std::error_code ec;
		fs::remove_all(root, ec);
	}
	/* "<root>/Jürgen/streammulticast/<file>" as UTF-8 text, the way libobs reports paths. */
	std::string non_ascii_file(const char *file) const
	{
		return utf8_of(root) + "/J\xC3\xBCrgen/streammulticast/" + file;
	}
};

bool exists_utf8(const std::string &utf8)
{
	std::error_code ec;
	return fs::exists(fs::u8path(utf8), ec) && !ec;
}

Endpoint make_endpoint(const char *id, const char *name, const char *key)
{
	Endpoint ep = Endpoint::make_default(name);
	ep.id = id;
	ep.server_url = "rtmp://live.example.com/app";
	ep.stream_key = key;
	return ep;
}

} // namespace

SMULTI_TEST(config_store_roundtrips_in_non_ascii_directory)
{
	ScratchDir tmp;
	const std::string file = tmp.non_ascii_file("config.json");

	{
		smulti::ConfigStore store(file);
		/* First start in a not yet existing "Jürgen" folder: no file, no throw, an empty config. */
		EXPECT_TRUE(!store.load());
		EXPECT_TRUE(store.save({make_endpoint("id-a", "First", "key-a"), make_endpoint("id-b", "Second", "key-b")}));
	}
	EXPECT_TRUE(exists_utf8(file));

	smulti::ConfigStore reloaded(file);
	EXPECT_TRUE(reloaded.load());
	const auto eps = reloaded.endpoints();
	EXPECT_EQ(eps.size(), static_cast<size_t>(2));
	if (eps.size() == 2) {
		EXPECT_EQ(eps[0].name, "First");
		EXPECT_EQ(eps[1].stream_key, "key-b");
	}
}

SMULTI_TEST(config_store_keeps_a_copy_of_a_migrated_config_in_non_ascii_directory)
{
	ScratchDir tmp;
	const std::string file = tmp.non_ascii_file("config.json");

	std::error_code ec;
	fs::create_directories(fs::u8path(file).parent_path(), ec);
	{
		/* Schema 1 with the removed framing mode 1 (letterbox): load() migrates and writes back. */
		std::ofstream out(fs::u8path(file), std::ios::binary);
		out << R"({"schema_version":1,"endpoints":[{"id":"id-old","name":"Old","server_url":"rtmp://h/app",)"
		       R"("stream_key":"key-old","orientation":1}]})";
	}

	smulti::ConfigStore store(file);
	EXPECT_TRUE(store.load());
	EXPECT_TRUE(exists_utf8(file + ".v1.bak")); // the pre-migration original stays
	const auto eps = store.endpoints();
	EXPECT_EQ(eps.size(), static_cast<size_t>(1));
}

SMULTI_TEST(config_store_without_a_path_does_not_load_or_save)
{
	smulti::ConfigStore store{std::string()};
	EXPECT_TRUE(!store.load());
	EXPECT_TRUE(!store.save({}));
}
