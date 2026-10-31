// Pure yield-first bitrate policy. No OBS calls, no clock: every time is a parameter.
#include "TestRunner.hpp"
#include "core/BitrateYield.hpp"
#include "core/Endpoint.hpp"

#include <string>

using namespace smulti;
namespace by = smulti::bitrate_yield;

namespace {
constexpr int kCfg = 3000;

// Feeds samples every 500 ms (2 Hz) and keeps the clock.
struct Sim {
	by::State st;
	int64_t now = 0;
	int cfg = kCfg;
	int last = 0;

	Sim()
	{
		by::reset(st, cfg);
		last = st.current_kbps;
	}
	int step(float main_c, float own_c)
	{
		last = by::on_sample(st, cfg, main_c, own_c, now);
		now += 500;
		return last;
	}
	void run(float main_c, float own_c, int64_t ms)
	{
		const int64_t end = now + ms;
		while (now < end)
			step(main_c, own_c);
	}
};
} // namespace

SMULTI_TEST(bitrate_yield_no_congestion_keeps_target)
{
	Sim s;
	for (int i = 0; i < 40; ++i)
		EXPECT_EQ(s.step(0.0f, 0.0f), kCfg);
	EXPECT_EQ(s.st.current_kbps, kCfg);
}

SMULTI_TEST(bitrate_yield_congestion_lowers_after_two_samples)
{
	Sim s;
	EXPECT_EQ(s.step(0.0f, 0.2f), kCfg); // first congested sample: not yet
	EXPECT_EQ(s.step(0.0f, 0.2f), 2400); // second: configured/5 = 600 lower
}

SMULTI_TEST(bitrate_yield_main_congestion_triggers_endpoint)
{
	Sim s;
	s.step(0.2f, 0.0f);
	EXPECT_EQ(s.step(0.2f, 0.0f), 2400);
}

SMULTI_TEST(bitrate_yield_never_below_floor)
{
	Sim s;
	s.run(0.5f, 0.5f, 60000);
	EXPECT_EQ(s.st.current_kbps, 1500);
	EXPECT_EQ(by::floor_kbps(3000), 1500);

	Sim small;
	small.cfg = 800;
	by::reset(small.st, 800);
	small.run(0.5f, 0.5f, 60000);
	EXPECT_EQ(small.st.current_kbps, 500);
}

SMULTI_TEST(bitrate_yield_restores_after_recovery)
{
	Sim s;
	s.run(0.0f, 0.5f, 60000);
	EXPECT_EQ(s.st.current_kbps, 1500);
	const int64_t clear_start = s.now;

	// Not before 10 s of continuous clear.
	while (s.now < clear_start + 10000)
		EXPECT_EQ(s.step(0.0f, 0.0f), 1500);
	// First raise exactly at 10 s, then +300 every 4 s.
	EXPECT_EQ(s.step(0.0f, 0.0f), 1800);
	EXPECT_EQ(s.now, clear_start + 10500);
	s.run(0.0f, 0.0f, 3500);
	EXPECT_EQ(s.st.current_kbps, 1800);
	s.step(0.0f, 0.0f); // 4 s after the first raise
	EXPECT_EQ(s.st.current_kbps, 2100);
	s.run(0.0f, 0.0f, 60000);
	EXPECT_EQ(s.st.current_kbps, kCfg); // exactly the target, never above
}

SMULTI_TEST(bitrate_yield_reset_restores_configured)
{
	Sim s;
	s.run(0.0f, 0.5f, 10000);
	EXPECT_TRUE(s.st.current_kbps < kCfg);
	by::reset(s.st, kCfg);
	EXPECT_EQ(s.st.current_kbps, kCfg);
	EXPECT_EQ(s.st.congested_samples, 0);
	EXPECT_EQ(s.st.clear_since_ms, (int64_t)-1);
}

SMULTI_TEST(bitrate_yield_inactive_when_dynamic_bitrate_on)
{
	Endpoint ep;
	EXPECT_TRUE(!by::active(ep)); // old configs: both off
	ep.yield_first = true;
	EXPECT_TRUE(by::active(ep));
	ep.dynamic_bitrate = true; // both true on disk: libobs DBR owns the bitrate
	EXPECT_TRUE(!by::active(ep));
	ep.yield_first = false;
	EXPECT_TRUE(!by::active(ep));
	// active() never normalises the endpoint.
	ep.yield_first = true;
	(void)by::active(ep);
	EXPECT_TRUE(ep.yield_first && ep.dynamic_bitrate);
}

SMULTI_TEST(bitrate_yield_floor_edge_cases)
{
	EXPECT_EQ(by::floor_kbps(0), 0);
	EXPECT_EQ(by::floor_kbps(400), 400); // below kFloorMinKbps: the configured value wins
	EXPECT_EQ(by::floor_kbps(500), 500);
	EXPECT_EQ(by::floor_kbps(800), 500); // half is 400 < 500
	EXPECT_EQ(by::floor_kbps(1000), 500);
	EXPECT_EQ(by::floor_kbps(1001), 500); // 1001/2 = 500
	EXPECT_EQ(by::floor_kbps(6000), 3000);
}

SMULTI_TEST(bitrate_yield_exact_thresholds)
{
	// 0.10 counts as congested.
	Sim a;
	a.step(by::kCongestedAt, 0.0f);
	EXPECT_EQ(a.step(0.0f, by::kCongestedAt), 2400);

	// Just below 0.10 is the neutral band: never lowers.
	Sim b;
	b.run(0.0f, 0.0999f, 20000);
	EXPECT_EQ(b.st.current_kbps, kCfg);

	// 0.02 is NOT clear (clear is strictly below kClearBelow): no recovery.
	Sim c;
	c.run(0.0f, 0.5f, 20000);
	const int low = c.st.current_kbps;
	c.run(0.0f, by::kClearBelow, 60000);
	EXPECT_EQ(c.st.current_kbps, low);

	// Just below 0.02 is clear.
	Sim d;
	d.run(0.0f, 0.5f, 20000);
	const int low2 = d.st.current_kbps;
	d.run(0.0f, 0.0199f, 20000);
	EXPECT_TRUE(d.st.current_kbps > low2);
}

SMULTI_TEST(bitrate_yield_single_congested_sample_does_not_lower)
{
	Sim s;
	EXPECT_EQ(s.step(0.0f, 0.5f), kCfg);
	EXPECT_EQ(s.step(0.0f, 0.0f), kCfg); // streak broken
	EXPECT_EQ(s.step(0.0f, 0.5f), kCfg);
	EXPECT_EQ(s.step(0.0f, 0.0f), kCfg);
	EXPECT_EQ(s.step(0.0f, 0.5f), kCfg);
}

SMULTI_TEST(bitrate_yield_step_interval_respected)
{
	Sim s;
	s.step(0.0f, 0.5f);
	EXPECT_EQ(s.step(0.0f, 0.5f), 2400); // t = 500
	// t = 1000, 1500, 2000 are all < 2000 ms after the step at t = 500.
	EXPECT_EQ(s.step(0.0f, 0.5f), 2400);
	EXPECT_EQ(s.step(0.0f, 0.5f), 2400);
	EXPECT_EQ(s.step(0.0f, 0.5f), 2400);
	EXPECT_EQ(s.now, (int64_t)2500);
	EXPECT_EQ(s.step(0.0f, 0.5f), 1800); // t = 2500: exactly 2000 ms later
}

SMULTI_TEST(bitrate_yield_hysteresis_band_holds)
{
	Sim s;
	s.run(0.0f, 0.5f, 5000);
	const int low = s.st.current_kbps;
	EXPECT_TRUE(low < kCfg);
	// 0.05 is between kClearBelow and kCongestedAt: neither lowers nor recovers.
	s.run(0.0f, 0.05f, 60000);
	EXPECT_EQ(s.st.current_kbps, low);
	EXPECT_EQ(s.st.clear_since_ms, (int64_t)-1);
	EXPECT_EQ(s.st.congested_samples, 0);
}

SMULTI_TEST(bitrate_yield_band_sample_restarts_recovery_timer)
{
	Sim s;
	s.run(0.0f, 0.5f, 5000);
	const int low = s.st.current_kbps;
	s.run(0.0f, 0.0f, 9000); // 9 s clear, not yet 10 s
	EXPECT_EQ(s.st.current_kbps, low);
	s.step(0.0f, 0.05f); // band sample: timer restarts
	s.run(0.0f, 0.0f, 9000);
	EXPECT_EQ(s.st.current_kbps, low);
	s.run(0.0f, 0.0f, 2000);
	EXPECT_TRUE(s.st.current_kbps > low);
}

SMULTI_TEST(bitrate_yield_recovery_timer_resets_when_congestion_returns)
{
	Sim s;
	s.run(0.0f, 0.5f, 5000);
	s.run(0.0f, 0.0f, 9000);
	const int before = s.st.current_kbps;
	s.step(0.0f, 0.5f); // congestion returns: clear timer must reset
	EXPECT_EQ(s.st.clear_since_ms, (int64_t)-1);
	s.run(0.0f, 0.0f, 9000); // fewer than 10 s clear again: no raise
	EXPECT_TRUE(s.st.current_kbps <= before);
	s.run(0.0f, 0.0f, 3000);
	EXPECT_TRUE(s.st.current_kbps > before);
}

SMULTI_TEST(bitrate_yield_default_state_initialises_to_configured)
{
	by::State st; // never reset: current_kbps == 0
	EXPECT_EQ(by::on_sample(st, kCfg, 0.0f, 0.0f, 100), kCfg);
	by::State st2;
	by::on_sample(st2, kCfg, 0.5f, 0.0f, 100);
	EXPECT_EQ(by::on_sample(st2, kCfg, 0.5f, 0.0f, 600), 2400);
}

SMULTI_TEST(bitrate_yield_configured_change_clamps_current)
{
	Sim s;
	EXPECT_EQ(by::on_sample(s.st, 2000, 0.0f, 0.0f, 0), 2000); // lowered config applies at once
	EXPECT_EQ(by::on_sample(s.st, 0, 0.0f, 0.0f, 500), 0);     // unusable config: no bitrate
}

SMULTI_TEST(bitrate_capability_note_warns_without_cap)
{
	const std::string cap = "The selected encoder cannot change its bitrate while live "
				"(OBS_ENCODER_CAP_DYN_BITRATE missing), so dynamic bitrate and yield first have no effect.";
	EXPECT_EQ(by::capability_note(false, true, false), cap);
	EXPECT_EQ(by::capability_note(false, false, true), cap);
	EXPECT_EQ(by::capability_note(false, true, true), cap); // the missing cap outranks the conflict note
}

SMULTI_TEST(bitrate_capability_note_empty_with_cap)
{
	EXPECT_EQ(by::capability_note(true, false, false), std::string());
	EXPECT_EQ(by::capability_note(true, true, false), std::string());
	EXPECT_EQ(by::capability_note(true, false, true), std::string());
	EXPECT_EQ(by::capability_note(false, false, false), std::string());
}

SMULTI_TEST(bitrate_capability_note_dynamic_and_yield_conflict)
{
	EXPECT_EQ(by::capability_note(true, true, true),
		  std::string("Yield first is ignored while dynamic bitrate is on: OBS then controls this output's bitrate."));
}
