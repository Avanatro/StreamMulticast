// A manual start (Start button, or enabling an endpoint mid-stream) must never
// double-stream: it is refused for a disabled endpoint and for a target equal to the
// live main stream or to a running endpoint. Enabling starts only linked endpoints
// while the main stream is streaming.
#include "TestRunner.hpp"
#include "core/ManualStart.hpp"

using smulti::DuplicateKind;
using smulti::Endpoint;
using smulti::StreamTarget;

static Endpoint make(const char *name, const char *server, const char *key, bool enabled = true, bool linked = true)
{
	Endpoint ep = Endpoint::make_default(name);
	ep.server_url = server;
	ep.stream_key = key;
	ep.enabled = enabled;
	ep.linked_to_main = linked;
	return ep;
}

SMULTI_TEST(manual_start_refuses_disabled_endpoint)
{
	Endpoint ep = make("off", "rtmp://a/app", "k", false);
	auto d = smulti::decide_manual_start(ep, {}, std::nullopt);
	EXPECT_TRUE(!d.allowed);
	EXPECT_TRUE(d.duplicate == DuplicateKind::None);
}

SMULTI_TEST(manual_start_refuses_target_equal_to_live_main_stream)
{
	Endpoint ep = make("same-as-main", "rtmp://host/app", "k");
	auto d = smulti::decide_manual_start(ep, {}, StreamTarget{"RTMP://Host/app/", "k"});
	EXPECT_TRUE(!d.allowed);
	EXPECT_TRUE(d.duplicate == DuplicateKind::MainService);
}

SMULTI_TEST(manual_start_allows_target_equal_to_idle_main_service)
{
	/* The caller passes nullopt while the main stream is not streaming. */
	Endpoint ep = make("same-as-main", "rtmp://host/app", "k");
	auto d = smulti::decide_manual_start(ep, {}, std::nullopt);
	EXPECT_TRUE(d.allowed);
	EXPECT_TRUE(d.duplicate == DuplicateKind::None);
}

SMULTI_TEST(manual_start_refuses_target_equal_to_running_endpoint)
{
	Endpoint ep = make("second", "rtmp://host/app", "k");
	std::vector<Endpoint> running = {make("first", "rtmp://HOST/app/", "k")};
	auto d = smulti::decide_manual_start(ep, running, std::nullopt);
	EXPECT_TRUE(!d.allowed);
	EXPECT_TRUE(d.duplicate == DuplicateKind::OtherEndpoint);
	EXPECT_EQ(d.other_name, "first");
}

SMULTI_TEST(manual_start_names_running_endpoint_before_main_stream)
{
	Endpoint ep = make("third", "rtmp://host/app", "k");
	std::vector<Endpoint> running = {make("first", "rtmp://host/app", "k")};
	auto d = smulti::decide_manual_start(ep, running, StreamTarget{"rtmp://host/app", "k"});
	EXPECT_TRUE(!d.allowed);
	EXPECT_TRUE(d.duplicate == DuplicateKind::OtherEndpoint);
}

SMULTI_TEST(manual_start_allows_distinct_target)
{
	Endpoint ep = make("mine", "rtmp://x/app", "k1");
	std::vector<Endpoint> running = {make("other", "rtmp://y/app", "k2"), make("same-server", "rtmp://x/app", "k2")};
	auto d = smulti::decide_manual_start(ep, running, StreamTarget{"rtmp://m/app", "k"});
	EXPECT_TRUE(d.allowed);
	EXPECT_TRUE(d.duplicate == DuplicateKind::None);
	EXPECT_EQ(d.other_name, "");
}

SMULTI_TEST(manual_start_ignores_the_endpoint_itself_in_running)
{
	/* A reconnecting endpoint being started again must not collide with its own entry. */
	Endpoint ep = make("self", "rtmp://host/app", "k");
	std::vector<Endpoint> running = {ep};
	auto d = smulti::decide_manual_start(ep, running, std::nullopt);
	EXPECT_TRUE(d.allowed);
}

SMULTI_TEST(manual_start_does_not_require_linked_to_main)
{
	/* An unlinked endpoint is exactly the one that can only be started by hand. */
	Endpoint ep = make("unlinked", "rtmp://a/app", "k", true, false);
	auto d = smulti::decide_manual_start(ep, {}, std::nullopt);
	EXPECT_TRUE(d.allowed);
}

SMULTI_TEST(start_on_enable_truth_table)
{
	Endpoint linked = make("linked", "rtmp://a/app", "k", true, true);
	Endpoint unlinked = make("unlinked", "rtmp://a/app", "k", true, false);
	EXPECT_TRUE(smulti::should_start_on_enable(linked, true));
	EXPECT_TRUE(!smulti::should_start_on_enable(linked, false));
	EXPECT_TRUE(!smulti::should_start_on_enable(unlinked, true));
	EXPECT_TRUE(!smulti::should_start_on_enable(unlinked, false));
}

SMULTI_TEST(start_on_enable_requires_enabled)
{
	Endpoint off = make("off", "rtmp://a/app", "k", false, true);
	EXPECT_TRUE(!smulti::should_start_on_enable(off, true));
}
