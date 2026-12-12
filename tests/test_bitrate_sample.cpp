// Pure bitrate sample from two byte-counter readings. No OBS.
#include "TestRunner.hpp"
#include "core/BitrateSample.hpp"

#include <cmath>
#include <cstdint>

using smulti::bitrate_kbps_sample;

SMULTI_TEST(bitrate_sample_first_reading_has_no_sample)
{
	/* last_bytes == 0: nothing to diff against */
	EXPECT_TRUE(!bitrate_kbps_sample(0, 5000, 1.0).has_value());
	EXPECT_TRUE(!bitrate_kbps_sample(0, 0, 1.0).has_value());
}

SMULTI_TEST(bitrate_sample_computes_kbps)
{
	/* 125000 bytes in 1 s = 1,000,000 bit/s = 1000 kbps */
	auto s = bitrate_kbps_sample(1000, 126000, 1.0);
	EXPECT_TRUE(s.has_value());
	EXPECT_TRUE(s && std::fabs(*s - 1000.0) < 1e-9);

	/* half a second, same byte delta: twice the rate */
	auto fast = bitrate_kbps_sample(1000, 126000, 0.5);
	EXPECT_TRUE(fast.has_value());
	EXPECT_TRUE(fast && std::fabs(*fast - 2000.0) < 1e-9);

	/* no traffic is a valid 0 kbps sample, not "no sample" */
	auto idle = bitrate_kbps_sample(5000, 5000, 1.0);
	EXPECT_TRUE(idle.has_value());
	EXPECT_TRUE(idle && *idle == 0.0);
}

SMULTI_TEST(bitrate_sample_counter_reset_has_no_sample)
{
	/* a new connection restarts the byte counter: total < last must not underflow into a huge rate */
	EXPECT_TRUE(!bitrate_kbps_sample(5000000, 100000, 10.0).has_value());
	EXPECT_TRUE(!bitrate_kbps_sample(2, 1, 1.0).has_value());
	EXPECT_TRUE(!bitrate_kbps_sample(UINT64_MAX, 1, 1.0).has_value());
}

SMULTI_TEST(bitrate_sample_needs_positive_elapsed_time)
{
	/* zero or negative elapsed time would give infinite or negative kbps */
	EXPECT_TRUE(!bitrate_kbps_sample(1000, 2000, 0.0).has_value());
	EXPECT_TRUE(!bitrate_kbps_sample(1000, 2000, -1.0).has_value());
	/* counter reset AND zero elapsed: still no sample, never a number */
	EXPECT_TRUE(!bitrate_kbps_sample(5000, 100, 0.0).has_value());
}
