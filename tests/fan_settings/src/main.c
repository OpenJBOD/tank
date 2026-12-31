/* fan_external_timeout_s through the real POST /api/settings and settings.c. */
#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "fan_control.h"
#include "http/auth.h"
#include "http/routes/routes_settings.h"
#include "settings.h"

#define KEY "environment/fan_external_timeout_s"

/* A one-key settings backend: all these tests need to persist. */
static uint32_t stored;
static bool has_stored;

static ssize_t read_stored(void *cb_arg, void *data, size_t len)
{
	memcpy(data, &stored, MIN(len, sizeof(stored)));
	return MIN(len, sizeof(stored));
}

static int store_load(struct settings_store *cs, const struct settings_load_arg *arg)
{
	if (!has_stored) {
		return 0;
	}
	return settings_call_set_handler(KEY, sizeof(stored), read_stored, NULL, arg);
}

static int store_save(struct settings_store *cs, const char *name, const char *value,
		      size_t val_len)
{
	if (strcmp(name, KEY) == 0) {
		zassert_equal(val_len, sizeof(stored));
		memcpy(&stored, value, sizeof(stored));
		has_stored = true;
	}
	return 0;
}

static const struct settings_store_itf store_itf = {
	.csi_load = store_load,
	.csi_save = store_save,
};
static struct settings_store store = { .cs_itf = &store_itf };

int settings_backend_init(void)
{
	settings_src_register(&store);
	settings_dst_register(&store);
	return 0;
}

int http_check_auth(struct http_client_ctx *client) { return 0; }
void http_send_auth_required_h2(struct http_client_ctx *client) { }
void http_send_auth_required_response(struct http_response_ctx *response_ctx) { }
void restart_http_server(void) { }
int fan_control_apply_hw_config(void) { return 0; }

static uint32_t timeout_now(void)
{
	return openjbod_settings_get()->environment.fan_external_timeout_s;
}

static int set_timeout(uint32_t timeout_s)
{
	struct environment_settings env = openjbod_settings_get()->environment;

	env.fan_external_timeout_s = timeout_s;
	return openjbod_settings_set_environment(&env);
}

static enum http_status post(const char *body)
{
	struct http_client_ctx client = { .method = HTTP_POST };
	struct http_request_ctx req = {
		.data = (uint8_t *)body,
		.data_len = strlen(body),
	};
	struct http_response_ctx resp = {0};

	(void)settings_resource_detail.cb(&client, HTTP_SERVER_DATA_FINAL, &req, &resp, NULL);
	zassert_not_null(resp.body);
	return resp.status;
}

static void *init(void)
{
	zassert_ok(settings_subsys_init());
	return NULL;
}

static void reset(void *fixture)
{
	zassert_ok(set_timeout(30));
}

ZTEST(fan_settings, test_post_omitting_the_key_keeps_it)
{
	post("{\"environment\":{\"use_external_fan_control\":true}}");
	zassert_true(openjbod_settings_get()->environment.use_external_fan_control);
	zassert_equal(timeout_now(), 30);

	post("{\"environment\":{\"fan_external_timeout_s\":45}}");
	zassert_equal(timeout_now(), 45);
}

ZTEST(fan_settings, test_persists_across_a_load)
{
	zassert_equal(stored, 30);
	openjbod_settings_get()->environment.fan_external_timeout_s = 0;
	zassert_ok(settings_load());
	zassert_equal(timeout_now(), 30);
}

ZTEST(fan_settings, test_upper_bound)
{
	zassert_ok(set_timeout(86400));
	zassert_equal(set_timeout(86401), -EINVAL);
	zassert_equal(timeout_now(), 86400);
	zassert_equal(stored, 86400);
}

/* The statuses api.md documents. */
/* Numbers beyond int32 are left out: the JSON parser rejects them where long is 32 bits and
 * truncates them where it is 64 bits, so the status differs by host word size. */
ZTEST(fan_settings, test_bad_values_change_nothing)
{
	static const char *const out_of_range[] = { "86401", "-1" };
	static const char *const wrong_type[] = { "\"45\"", "45.5", "true",
						  "null" };
	char body[80];

	ARRAY_FOR_EACH(out_of_range, i) {
		snprintk(body, sizeof(body), "{\"environment\":{\"fan_external_timeout_s\":%s}}",
			 out_of_range[i]);
		zassert_equal(post(body), HTTP_500_INTERNAL_SERVER_ERROR, "%s", body);
		zassert_equal(timeout_now(), 30, "%s", body);
	}
	ARRAY_FOR_EACH(wrong_type, i) {
		snprintk(body, sizeof(body), "{\"environment\":{\"fan_external_timeout_s\":%s}}",
			 wrong_type[i]);
		zassert_equal(post(body), HTTP_400_BAD_REQUEST, "%s", body);
		zassert_equal(timeout_now(), 30, "%s", body);
	}
}

ZTEST_SUITE(fan_settings, NULL, init, reset, NULL, NULL);
