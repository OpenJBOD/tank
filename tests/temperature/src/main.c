/* The real temperature.c against fake sensors that notice overlapping reads. */
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "temperature.h"

#define CONVERSION_MS 94

struct fake {
	int celsius;
	atomic_t busy;
};

static struct fake onboard, header, die;
static atomic_t overlaps;

static int fake_fetch(const struct device *dev, enum sensor_channel chan)
{
	struct fake *f = dev->data;

	if (atomic_inc(&f->busy) != 0) {
		atomic_inc(&overlaps);
	}
	k_msleep(CONVERSION_MS);
	atomic_dec(&f->busy);
	return 0;
}

static int fake_get(const struct device *dev, enum sensor_channel chan, struct sensor_value *val)
{
	const struct fake *f = dev->data;

	val->val1 = f->celsius;
	val->val2 = 0;
	return 0;
}

static DEVICE_API(sensor, fake_api) = {
	.sample_fetch = fake_fetch,
	.channel_get = fake_get,
};

#define FAKE_SENSOR(label)                                                                         \
	DEVICE_DT_DEFINE(DT_NODELABEL(label), NULL, NULL, &label, NULL, POST_KERNEL,               \
			 CONFIG_SENSOR_INIT_PRIORITY, &fake_api)

FAKE_SENSOR(onboard);
FAKE_SENSOR(header);
DEVICE_DT_DEFINE(DT_NODELABEL(die_temp), NULL, NULL, &die, NULL, POST_KERNEL,
		 CONFIG_SENSOR_INIT_PRIORITY, &fake_api);

static K_THREAD_STACK_DEFINE(console_stack, 4096);
static struct k_thread console;
static int console_rc;

static void console_read(void *a, void *b, void *c)
{
	struct temperature_data t;

	console_rc = temperature_read(&t);
}

/* A read from a preemptible thread, as "tank status" does on the shell. */
static void start_console_read(void)
{
	console_rc = -1;
	k_thread_create(&console, console_stack, K_THREAD_STACK_SIZEOF(console_stack),
			console_read, NULL, NULL, NULL, K_PRIO_PREEMPT(10), 0, K_NO_WAIT);
}

static void before(void *fixture)
{
	onboard.celsius = 30;
	header.celsius = 25;
	die.celsius = 40;
	zassert_ok(temperature_init());
	zassert_true(temperature_ext_present());
	atomic_clear(&overlaps);
}

ZTEST(temperature, test_concurrent_reads_do_not_overlap)
{
	struct temperature_data t;

	start_console_read();
	k_msleep(CONVERSION_MS / 2);
	zassert_ok(temperature_read(&t));
	zassert_ok(k_thread_join(&console, K_SECONDS(5)));

	zassert_ok(console_rc);
	zassert_true(t.ds18b20_valid && t.ds18b20_ext_valid && t.rp2040_valid);
	zassert_equal(atomic_get(&overlaps), 0, "%ld overlapping reads",
		      atomic_get(&overlaps));
}

ZTEST(temperature, test_boot_probe_does_not_overlap_a_read)
{
	start_console_read();
	/* The console thread is now converting on the header probe. */
	k_msleep(CONVERSION_MS + CONVERSION_MS / 2);
	zassert_ok(temperature_init());
	zassert_ok(k_thread_join(&console, K_SECONDS(5)));

	zassert_equal(atomic_get(&overlaps), 0, "%ld overlapping reads",
		      atomic_get(&overlaps));
}

ZTEST(temperature, test_shorted_line_falls_back)
{
	struct temperature_data t;
	const char *name;
	float c;

	header.celsius = 0;
	zassert_ok(temperature_read(&t));
	zassert_false(t.ds18b20_ext_valid);
	zassert_ok(temperature_get_active(&t, TEMP_SOURCE_HEADER, &c, &name));
	zassert_str_equal(name, "onboard");
	zassert_equal(c, 30.0f);

	onboard.celsius = 0;
	zassert_ok(temperature_read(&t));
	zassert_false(t.ds18b20_valid);
	zassert_ok(temperature_get_active(&t, TEMP_SOURCE_ONBOARD, &c, &name));
	zassert_str_equal(name, "rp2040");
	zassert_equal(c, 40.0f);

	/* The probe is used again once the line recovers. */
	onboard.celsius = 30;
	zassert_ok(temperature_read(&t));
	zassert_true(t.ds18b20_valid);
}

ZTEST(temperature, test_readings_near_zero_stay_valid)
{
	struct temperature_data t;

	onboard.celsius = -1;
	header.celsius = 1;
	zassert_ok(temperature_read(&t));
	zassert_true(t.ds18b20_valid && t.ds18b20_ext_valid);
}

ZTEST_SUITE(temperature, NULL, NULL, before, NULL, NULL);
