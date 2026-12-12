// Linked start must skip endpoints that duplicate the main service or an
// earlier selected endpoint (same normalized server + key).
#include "TestRunner.hpp"
#include "core/LinkedStart.hpp"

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

SMULTI_TEST(plan_skips_endpoint_equal_to_main_service)
{
	std::vector<Endpoint> all = {make("same-as-main", "rtmp://host/app", "k"), make("other", "rtmp://x/app", "k2")};
	StreamTarget main_t{"RTMP://Host/app/", "k"};
	auto plan = smulti::plan_linked_start(all, main_t, {});
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(1));
	if (plan.to_start.size() == 1 && plan.skipped_duplicates.size() == 1) {
		EXPECT_EQ(plan.to_start[0].name, "other");
		EXPECT_EQ(plan.skipped_duplicates[0].name, "same-as-main");
		EXPECT_TRUE(plan.skipped_duplicates[0].reason == DuplicateKind::MainService);
	}
}

SMULTI_TEST(plan_first_of_two_duplicate_endpoints_wins)
{
	std::vector<Endpoint> all = {make("first", "rtmp://host/app", "k"), make("second", "rtmp://HOST/app/", "k")};
	auto plan = smulti::plan_linked_start(all, std::nullopt, {});
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(1));
	if (plan.to_start.size() == 1 && plan.skipped_duplicates.size() == 1) {
		EXPECT_EQ(plan.to_start[0].name, "first");
		EXPECT_EQ(plan.skipped_duplicates[0].name, "second");
		EXPECT_TRUE(plan.skipped_duplicates[0].reason == DuplicateKind::OtherEndpoint);
	}
}

SMULTI_TEST(plan_without_duplicates_starts_everything_selected)
{
	std::vector<Endpoint> all = {make("a", "rtmp://a/app", "k"), make("b", "rtmp://b/app", "k"),
				     make("off", "rtmp://c/app", "k", false)};
	auto plan = smulti::plan_linked_start(all, StreamTarget{"rtmp://m/app", "k"}, {});
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(2));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(0));
}

SMULTI_TEST(plan_duplicate_of_disabled_endpoint_still_starts)
{
	std::vector<Endpoint> all = {make("off", "rtmp://host/app", "k", false), make("on", "rtmp://host/app", "k")};
	auto plan = smulti::plan_linked_start(all, std::nullopt, {});
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(0));
}

/* ---- Endpoints that already run when the main stream starts (started by hand, or reconnecting) ---- */

static bool contains_name(const std::vector<Endpoint> &eps, const char *name)
{
	for (const auto &ep : eps)
		if (ep.name == name)
			return true;
	return false;
}

SMULTI_TEST(plan_linked_endpoint_with_the_target_of_an_active_endpoint_is_skipped)
{
	Endpoint manual = make("manual", "rtmp://host/app", "k", true, false);
	Endpoint linked = make("linked", "RTMP://Host/app/", "k");
	auto plan = smulti::plan_linked_start({manual, linked}, std::nullopt, {manual.id});
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(0));
	EXPECT_EQ(plan.to_stop.size(), static_cast<size_t>(0));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(1));
	if (plan.skipped_duplicates.size() == 1) {
		EXPECT_EQ(plan.skipped_duplicates[0].name, "linked");
		EXPECT_TRUE(plan.skipped_duplicates[0].reason == DuplicateKind::OtherEndpoint);
	}
}

SMULTI_TEST(plan_active_linked_endpoint_listed_later_keeps_its_target_over_an_earlier_one)
{
	/* Without the active set the first one in list order would win and the running one would be "skipped". */
	Endpoint earlier = make("earlier", "rtmp://host/app", "k");
	Endpoint running = make("running", "rtmp://host/app", "k");
	auto plan = smulti::plan_linked_start({earlier, running}, std::nullopt, {running.id});
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(0));
	EXPECT_EQ(plan.to_stop.size(), static_cast<size_t>(0));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(1));
	if (plan.skipped_duplicates.size() == 1)
		EXPECT_EQ(plan.skipped_duplicates[0].name, "earlier");
}

SMULTI_TEST(plan_does_not_start_an_active_linked_endpoint_again)
{
	Endpoint running = make("running", "rtmp://a/app", "k");
	Endpoint idle = make("idle", "rtmp://b/app", "k");
	auto plan = smulti::plan_linked_start({running, idle}, std::nullopt, {running.id});
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(0));
	EXPECT_EQ(plan.to_stop.size(), static_cast<size_t>(0));
	if (plan.to_start.size() == 1)
		EXPECT_EQ(plan.to_start[0].name, "idle");
}

SMULTI_TEST(plan_stops_an_active_endpoint_that_equals_the_main_target)
{
	Endpoint running = make("running", "rtmp://host/app", "k", true, false);
	Endpoint other = make("other", "rtmp://x/app", "k2");
	auto plan = smulti::plan_linked_start({running, other}, StreamTarget{"rtmp://HOST/app/", "k"}, {running.id});
	EXPECT_EQ(plan.to_stop.size(), static_cast<size_t>(1));
	if (plan.to_stop.size() == 1)
		EXPECT_EQ(plan.to_stop[0].name, "running");
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(0));
}

SMULTI_TEST(plan_active_linked_endpoint_on_the_main_target_is_stopped_not_also_skipped)
{
	Endpoint running = make("running", "rtmp://host/app", "k");
	auto plan = smulti::plan_linked_start({running}, StreamTarget{"rtmp://host/app", "k"}, {running.id});
	EXPECT_EQ(plan.to_stop.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(0));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(0));
}

SMULTI_TEST(plan_idle_linked_endpoint_on_the_main_target_is_skipped_and_nothing_is_stopped)
{
	Endpoint idle = make("idle", "rtmp://host/app", "k");
	auto plan = smulti::plan_linked_start({idle}, StreamTarget{"rtmp://host/app", "k"}, {});
	EXPECT_EQ(plan.to_stop.size(), static_cast<size_t>(0));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(0));
}

SMULTI_TEST(plan_active_but_disabled_endpoint_still_claims_its_target)
{
	Endpoint running = make("running", "rtmp://host/app", "k", false, false);
	Endpoint linked = make("linked", "rtmp://host/app", "k");
	auto plan = smulti::plan_linked_start({running, linked}, std::nullopt, {running.id});
	EXPECT_TRUE(!contains_name(plan.to_start, "linked"));
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(1));
}

SMULTI_TEST(plan_stopping_an_active_endpoint_does_not_block_unrelated_linked_ones)
{
	/* The stopped endpoint equals the main target, so a linked one with the same target is skipped by the
	 * main-service rule; an unrelated linked endpoint still starts. */
	Endpoint running = make("running", "rtmp://host/app", "k", true, false);
	Endpoint same = make("same", "rtmp://host/app", "k");
	Endpoint unrelated = make("unrelated", "rtmp://y/app", "k3");
	auto plan = smulti::plan_linked_start({running, same, unrelated}, StreamTarget{"rtmp://host/app", "k"}, {running.id});
	EXPECT_EQ(plan.to_stop.size(), static_cast<size_t>(1));
	EXPECT_EQ(plan.to_start.size(), static_cast<size_t>(1));
	if (plan.to_start.size() == 1)
		EXPECT_EQ(plan.to_start[0].name, "unrelated");
	EXPECT_EQ(plan.skipped_duplicates.size(), static_cast<size_t>(1));
	if (plan.skipped_duplicates.size() == 1) {
		EXPECT_EQ(plan.skipped_duplicates[0].name, "same");
		EXPECT_TRUE(plan.skipped_duplicates[0].reason == DuplicateKind::MainService);
	}
}
