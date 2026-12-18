/* The real fan_control.c thread against stubbed hardware and settings. */
#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "emc2301.h"
#include "fan_calibrate.h"
#include "fan_control.h"
#include "settings.h"
#include "sr_latch.h"
#include "temperature.h"

/* The curve's answer at the stubbed 45 C, and the duty the host asks for. */
#define CURVE_DUTY emc2301_percent_to_duty(55)
#define HOST_DUTY  emc2301_percent_to_duty(10)
#define FULL_DUTY  emc2301_percent_to_duty(100)

static struct openjbod_settings st = { .environment = {
	.fan_curve = {{20, 0}, {30, 20}, {40, 40}, {50, 70}, {60, 100}},
	.fan_cal_min_spin_percent = 50,
}};
static int duty, reads, read_rc, active_rc;

struct openjbod_settings *openjbod_settings_get(void) { return &st; }
int openjbod_settings_set_environment(const struct environment_settings *e) { return 0; }
int temperature_read(struct temperature_data *d) { reads++; return read_rc; }
void temperature_cache_store(const struct temperature_data *d) { }
int temperature_get_active(const struct temperature_data *d, uint8_t source,
			   float *temp_c, const char **source_name)
{
	*temp_c = 45.0f;
	*source_name = "onboard";
	return active_rc;
}
int emc2301_set_pwm_duty(uint8_t d) { duty = d; return 0; }
bool emc2301_is_initialized(void) { return true; }
int emc2301_apply_config(const struct emc2301_config *cfg) { return 0; }
bool sr_latch_get_state(void) { return false; }
bool fan_calibrate_pending(void) { return false; }
void fan_calibrate_run(void) { }
int fan_calibrate_request(void) { return -1; }

/* What /api/fan/set does on success. */
static void host_set(void)
{
	duty = HOST_DUTY;
	fan_control_external_set();
}

static void configure(uint32_t timeout_s, uint32_t interval_ms)
{
	st.environment.fan_external_timeout_s = timeout_s;
	st.environment.fan_update_interval_ms = interval_ms;
	fan_control_kick();
	k_sleep(K_MSEC(100));
}

static void *start(void)
{
	st.environment.use_external_fan_control = true;
	st.environment.fan_update_interval_ms = 5000;
	fan_control_init();
	fan_control_start();
	return NULL;
}

/* Every test starts under external control, expired, with a working sensor. */
static void expire(void *fixture)
{
	read_rc = 0;
	active_rc = 0;
	st.environment.use_external_fan_control = true;
	configure(30, 5000);
	k_sleep(K_SECONDS(60));
}

ZTEST(fan_loop, test_silent_host_falls_back_to_curve)
{
	host_set();
	k_sleep(K_SECONDS(10));
	zassert_equal(duty, HOST_DUTY);
	zassert_str_equal(fan_control_mode(), "external");

	k_sleep(K_SECONDS(30));
	zassert_equal(duty, CURVE_DUTY);
	zassert_str_equal(fan_control_mode(), "external-expired");
}

ZTEST(fan_loop, test_expiry_survives_uptime_wrap)
{
	host_set();

	int64_t set_at = k_uptime_get();

	k_sleep(K_SECONDS(40));
	configure(30, 3600000);
	/* 5 s past the wrap, the 32-bit age of that set reads young again. */
	k_sleep(K_TIMEOUT_ABS_MS(set_at + (1LL << 32) + 5000));
	zassert_str_equal(fan_control_mode(), "external-expired");
}

ZTEST(fan_loop, test_takeover_does_not_wait_for_the_interval)
{
	configure(30, 600000);
	host_set();
	k_sleep(K_SECONDS(29));
	zassert_equal(duty, HOST_DUTY);
	k_sleep(K_SECONDS(2));
	zassert_equal(duty, CURVE_DUTY);
}

ZTEST(fan_loop, test_later_set_moves_the_deadline)
{
	configure(30, 600000);
	host_set();
	k_sleep(K_SECONDS(20));
	host_set();
	k_sleep(K_SECONDS(29));
	zassert_equal(duty, HOST_DUTY);
	k_sleep(K_SECONDS(2));
	zassert_equal(duty, CURVE_DUTY);
}

ZTEST(fan_loop, test_expired_without_temperature_drives_full)
{
	/* The read fails... */
	read_rc = -EIO;
	host_set();
	k_sleep(K_SECONDS(10));
	zassert_equal(duty, HOST_DUTY);
	k_sleep(K_SECONDS(30));
	zassert_equal(duty, FULL_DUTY);
	zassert_equal(fan_control_current_target(), 100);

	/* ...or it succeeds with no usable source. */
	read_rc = 0;
	active_rc = -EIO;
	host_set();
	k_sleep(K_SECONDS(40));
	zassert_equal(duty, FULL_DUTY);
}

ZTEST(fan_loop, test_zero_timeout_keeps_host_duty)
{
	configure(0, 600000);

	int before = reads;

	host_set();
	k_sleep(K_SECONDS(1));
	zassert_equal(reads, before, "a set must not wake the loop");
	configure(0, 5000);
	read_rc = -EIO;
	k_sleep(K_SECONDS(120));
	zassert_equal(duty, HOST_DUTY);
	read_rc = 0;
	k_sleep(K_SECONDS(120));
	zassert_equal(duty, HOST_DUTY);
}

ZTEST(fan_loop, test_auto_mode_without_temperature_is_unchanged)
{
	st.environment.use_external_fan_control = false;
	configure(30, 5000);
	duty = HOST_DUTY;
	read_rc = -EIO;
	k_sleep(K_SECONDS(60));
	zassert_equal(duty, HOST_DUTY);
}

/* Auto control still overrides a set within one interval, not at once. */
ZTEST(fan_loop, test_set_in_auto_mode_does_not_wake_the_loop)
{
	st.environment.use_external_fan_control = false;
	configure(30, 600000);
	host_set();
	k_sleep(K_SECONDS(1));
	zassert_equal(duty, HOST_DUTY);
}

ZTEST_SUITE(fan_loop, NULL, start, expire, NULL, NULL);
