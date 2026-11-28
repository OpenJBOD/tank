#include <zephyr/ztest.h>

#include "emc2301.h"

ZTEST(emc2301_math, test_duty_to_percent)
{
	zassert_equal(emc2301_duty_to_percent(0), 0);
	zassert_equal(emc2301_duty_to_percent(1), 0);
	zassert_equal(emc2301_duty_to_percent(3), 1);
	zassert_equal(emc2301_duty_to_percent(128), 50);
	zassert_equal(emc2301_duty_to_percent(255), 100);
}

ZTEST(emc2301_math, test_percent_to_duty)
{
	zassert_equal(emc2301_percent_to_duty(0), 0);
	zassert_equal(emc2301_percent_to_duty(1), 3);
	zassert_equal(emc2301_percent_to_duty(50), 128);
	zassert_equal(emc2301_percent_to_duty(100), 255);
}

ZTEST(emc2301_math, test_percent_clamps_and_never_wraps)
{
	zassert_equal(emc2301_percent_to_duty(101), 255);
	zassert_equal(emc2301_percent_to_duty(255), 255);
}

ZTEST(emc2301_math, test_percent_round_trip)
{
	for (unsigned int p = 0; p <= 100; p++) {
		zassert_equal(emc2301_duty_to_percent(emc2301_percent_to_duty(p)), p,
			      "percent %u", p);
	}
}

ZTEST(emc2301_math, test_edges_and_range)
{
	zassert_equal(emc2301_edges_for_ppr(1), 3);
	zassert_equal(emc2301_edges_for_ppr(2), 5);
	zassert_equal(emc2301_range_min_rpm(1), EMC2301_TACH_RANGE_BASE_RPM);
	zassert_equal(emc2301_range_min_rpm(4), 4 * EMC2301_TACH_RANGE_BASE_RPM);
}

ZTEST_SUITE(emc2301_math, NULL, NULL, NULL, NULL, NULL);
