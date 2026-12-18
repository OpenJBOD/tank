#include <zephyr/ztest.h>

#include "parse_util.h"

ZTEST(parse_util, test_valid)
{
	long v = -1;

	zassert_true(parse_uint_form("0", 100, &v));
	zassert_equal(v, 0);
	zassert_true(parse_uint_form("100", 100, &v));
	zassert_equal(v, 100);
	zassert_true(parse_uint_form("42&duty=1", 100, &v));
	zassert_equal(v, 42);
}

ZTEST(parse_util, test_rejects_junk)
{
	long v = 7;

	zassert_false(parse_uint_form("abc", 100, &v));
	zassert_false(parse_uint_form("", 100, &v));
	zassert_false(parse_uint_form("50x", 100, &v));
	zassert_false(parse_uint_form("&5", 100, &v));
	zassert_false(parse_uint_form("5 \n", 100, &v));
	zassert_equal(v, 7, "output untouched on failure");
}

ZTEST(parse_util, test_negative_rejected)
{
	long v = 7;

	zassert_false(parse_uint_form("-1", 100, &v));
	zassert_false(parse_uint_form("-99999999999999999999", 100, &v));
	zassert_equal(v, 7, "output untouched on failure");
}

ZTEST(parse_util, test_high_clamps)
{
	long v;

	zassert_true(parse_uint_form("101", 100, &v));
	zassert_equal(v, 100);
	zassert_true(parse_uint_form("256", 255, &v));
	zassert_equal(v, 255);
	zassert_true(parse_uint_form("255", 255, &v));
	zassert_equal(v, 255);
	zassert_true(parse_uint_form("99999999999999999999", 100, &v));
	zassert_equal(v, 100);
}

ZTEST(parse_util, test_trailing_newline)
{
	long v = -1;

	zassert_true(parse_uint_form("42\n", 100, &v));
	zassert_equal(v, 42);
	zassert_true(parse_uint_form("43\r\n", 100, &v));
	zassert_equal(v, 43);
}

ZTEST_SUITE(parse_util, NULL, NULL, NULL, NULL, NULL);
