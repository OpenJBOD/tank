#include <errno.h>
#include <string.h>

#include <zephyr/ztest.h>

#include "http/cookie.h"

ZTEST(http_cookie, test_single)
{
	char v[16];

	zassert_equal(http_cookie_find("session=abc123", "session", v, sizeof(v)), 0);
	zassert_str_equal(v, "abc123");
}

ZTEST(http_cookie, test_among_others)
{
	char v[16];

	zassert_equal(http_cookie_find("a=1; session=xyz; b=2", "session", v, sizeof(v)), 0);
	zassert_str_equal(v, "xyz");
	zassert_equal(http_cookie_find("a=1;session=xyz", "session", v, sizeof(v)), 0);
	zassert_str_equal(v, "xyz");
}

ZTEST(http_cookie, test_missing)
{
	char v[16];

	zassert_equal(http_cookie_find("a=1; b=2", "session", v, sizeof(v)), -ENOENT);
	zassert_equal(http_cookie_find("", "session", v, sizeof(v)), -ENOENT);
}

ZTEST(http_cookie, test_name_must_match_whole_name)
{
	char v[16];

	zassert_equal(http_cookie_find("xsession=1; session2=2", "session", v, sizeof(v)),
		      -ENOENT);
}

ZTEST(http_cookie, test_too_long)
{
	char v[4];

	zassert_equal(http_cookie_find("session=abcd", "session", v, sizeof(v)), -ENOMEM);
	zassert_equal(http_cookie_find("session=abc", "session", v, sizeof(v)), 0);
	zassert_str_equal(v, "abc");
}

ZTEST(http_cookie, test_empty_value)
{
	char v[4] = "zzz";

	zassert_equal(http_cookie_find("session=; a=1", "session", v, sizeof(v)), 0);
	zassert_str_equal(v, "");
}

ZTEST_SUITE(http_cookie, NULL, NULL, NULL, NULL, NULL);
