#include <zephyr/ztest.h>

#include "fan_timeout.h"

ZTEST(fan_timeout, test_zero_timeout_never_expires)
{
	zassert_false(fan_external_expired(0, false, 0, 0));
	zassert_false(fan_external_expired(0, false, 0, UINT32_MAX));
	zassert_false(fan_external_expired(0, true, 1000, UINT32_MAX));
}

ZTEST(fan_timeout, test_expired_until_first_set)
{
	/* Just booted: now - 0 is within the timeout, but nothing was set. */
	zassert_true(fan_external_expired(30, false, 0, 0));
	zassert_true(fan_external_expired(30, false, 0, 1000));
}

ZTEST(fan_timeout, test_boundary)
{
	zassert_false(fan_external_expired(30, true, 5000, 5000));
	zassert_false(fan_external_expired(30, true, 5000, 5000 + 29999));
	zassert_true(fan_external_expired(30, true, 5000, 5000 + 30000));
	zassert_false(fan_external_expired(FAN_EXTERNAL_TIMEOUT_MAX_S, true, 0, 86399999));
	zassert_true(fan_external_expired(FAN_EXTERNAL_TIMEOUT_MAX_S, true, 0, 86400000));
}

ZTEST(fan_timeout, test_uptime_wrap)
{
	/* 0xFFFFF000 to 0x800 across the wrap is 6144 ms. */
	zassert_false(fan_external_expired(7, true, 0xFFFFF000U, 0x800U));
	zassert_true(fan_external_expired(6, true, 0xFFFFF000U, 0x800U));
}

ZTEST(fan_timeout, test_wait_ends_at_expiry)
{
	zassert_equal(fan_external_wait_ms(0, 5000, 0, 100000), 5000);
	zassert_equal(fan_external_wait_ms(30, 5000, 1000, 1000), 5000);
	zassert_equal(fan_external_wait_ms(30, 600000, 1000, 11000), 20000);
	zassert_equal(fan_external_wait_ms(30, 600000, 1000, 31000), 0);
}

ZTEST(fan_timeout, test_wait_does_not_wrap)
{
	/* 4294968 s in ms wraps 32 bits to 704: the loop would spin. */
	zassert_equal(fan_external_wait_ms(4294968, 5000, 0, 1000), 5000);
}

ZTEST_SUITE(fan_timeout, NULL, NULL, NULL, NULL, NULL);
