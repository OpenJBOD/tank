/* Follow USB from the sense pin interrupt to the latch pins. */
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/irq_offload.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "settings.h"
#include "sr_latch.h"
#include "usb_follow.h"

#define USB_PIN   25
#define SET_PIN   14
#define RESET_PIN 13

static const struct device *const gpio = DEVICE_DT_GET(DT_NODELABEL(gpio0));
static struct openjbod_settings settings = { .power.follow_usb = true };

struct openjbod_settings *openjbod_settings_get(void)
{
	return &settings;
}

static void edge_isr(const void *level)
{
	(void)gpio_emul_input_set(gpio, USB_PIN, POINTER_TO_INT(level));
}

static void usb_edge(int level)
{
	irq_offload(edge_isr, INT_TO_POINTER(level));
}

static void check_latch(int set, int reset)
{
	zassert_equal(gpio_emul_output_get(gpio, SET_PIN), set);
	zassert_equal(gpio_emul_output_get(gpio, RESET_PIN), reset);
}

ZTEST(usb_follow, test_no_delay_gives_a_full_pulse)
{
	settings.power.follow_usb_delay = 0;

	usb_edge(1);
	k_msleep(5);
	check_latch(1, 0);
	k_msleep(10);
	check_latch(0, 0);

	usb_edge(0);
	k_msleep(5);
	check_latch(0, 1);
	k_msleep(10);
	check_latch(0, 0);
}

ZTEST(usb_follow, test_edge_during_the_pulse_is_kept)
{
	settings.power.follow_usb_delay = 0;

	usb_edge(1);
	k_msleep(5);
	check_latch(1, 0);
	usb_edge(0);
	k_msleep(10);
	check_latch(0, 1);
	k_msleep(15);
	check_latch(0, 0);
}

ZTEST(usb_follow, test_edge_restarts_the_delay)
{
	settings.power.follow_usb_delay = 2;

	usb_edge(1);
	k_msleep(1000);
	usb_edge(0);
	k_msleep(500);
	usb_edge(1);
	k_msleep(1900);
	check_latch(0, 0);
	k_msleep(105);
	check_latch(1, 0);
	k_msleep(15);
	check_latch(0, 0);
}

static void *setup(void)
{
	zassert_ok(sr_latch_init());
	zassert_ok(usb_follow_init());
	return NULL;
}

static void before(void *fixture)
{
	settings.power.follow_usb_delay = 0;
	usb_edge(0);
	k_msleep(100);
}

ZTEST_SUITE(usb_follow, NULL, setup, before, NULL, NULL);
