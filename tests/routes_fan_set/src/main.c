#include <string.h>

#include <zephyr/ztest.h>

#include "emc2301.h"
#include "fan_calibrate.h"
#include "fan_control.h"
#include "http/auth.h"
#include "http/routes/routes_environment.h"
#include "settings.h"
#include "temperature.h"

static int set_calls, fed_calls, set_rc;
static uint8_t set_duty;

int emc2301_set_pwm_duty(uint8_t duty)
{
	set_calls++;
	set_duty = duty;
	return set_rc;
}

/* Restarts fan_external_timeout_s. */
void fan_control_external_set(void)
{
	fed_calls++;
}

int http_check_auth(struct http_client_ctx *client)
{
	return 0;
}

void http_send_auth_required_h2(struct http_client_ctx *client) { }

void http_send_auth_required_response(struct http_response_ctx *response_ctx)
{
}

/* Referenced by the other handlers in routes_environment.c; never called here. */
int emc2301_get_status(struct emc2301_data *data) { return -1; }
void emc2301_get_config(struct emc2301_config *out) { }
uint32_t emc2301_effective_pwm_hz(void) { return 0; }
uint16_t emc2301_config_min_rpm(const struct emc2301_config *cfg) { return 0; }
uint8_t emc2301_config_edges(const struct emc2301_config *cfg) { return 0; }
int fan_calibrate_request(void) { return -1; }
int fan_calibrate_abort(void) { return -1; }
void fan_calibrate_get_status(struct fan_cal_status *out) { }
const char *fan_cal_state_str(enum fan_cal_state s) { return ""; }
const char *fan_cal_phase_str(enum fan_cal_phase p) { return ""; }
int fan_control_apply_hw_config(void) { return -1; }
uint8_t fan_control_current_target(void) { return 0; }
const char *fan_control_mode(void) { return ""; }
struct openjbod_settings *openjbod_settings_get(void) { return NULL; }
int openjbod_settings_reset_fan_hw(void) { return -1; }
bool temperature_ext_present(void) { return false; }
int temperature_read_cached(struct temperature_data *out) { return -1; }
int temperature_get_active(const struct temperature_data *temp_data, uint8_t source,
			   float *temp_c, const char **source_name) { return -1; }

static enum http_status post_fan_set(const char *body)
{
	struct http_request_ctx req = {
		.data = (uint8_t *)body,
		.data_len = strlen(body),
	};
	struct http_response_ctx resp = {0};

	set_calls = 0;
	fed_calls = 0;
	(void)fan_set_resource_detail.cb(NULL, HTTP_SERVER_DATA_FINAL, &req, &resp, NULL);
	zassert_not_null(resp.body);
	return resp.status;
}

ZTEST(routes_fan_set, test_junk_is_400_and_fan_untouched)
{
	static const char *const bad[] = {
		"percent=abc", "percent=-5", "percent=50x", "percent=",
		"duty=abc", "duty=-1", "duty=12x", "duty=",
	};

	ARRAY_FOR_EACH(bad, i) {
		zassert_equal(post_fan_set(bad[i]), HTTP_400_BAD_REQUEST, "%s", bad[i]);
		zassert_equal(set_calls, 0, "%s", bad[i]);
		zassert_equal(fed_calls, 0, "%s", bad[i]);
	}
}

ZTEST(routes_fan_set, test_number_sets_fan)
{
	zassert_not_equal(post_fan_set("percent=100"), HTTP_400_BAD_REQUEST);
	zassert_equal(set_calls, 1);
	zassert_equal(set_duty, 255);
	zassert_equal(fed_calls, 1);

	zassert_not_equal(post_fan_set("duty=128"), HTTP_400_BAD_REQUEST);
	zassert_equal(set_calls, 1);
	zassert_equal(set_duty, 128);
	zassert_equal(fed_calls, 1);
}

ZTEST(routes_fan_set, test_failed_write_does_not_restart_timeout)
{
	set_rc = -5;
	zassert_equal(post_fan_set("percent=50"), HTTP_500_INTERNAL_SERVER_ERROR);
	set_rc = 0;
	zassert_equal(set_calls, 1);
	zassert_equal(fed_calls, 0);
}

ZTEST_SUITE(routes_fan_set, NULL, NULL, NULL, NULL, NULL);
