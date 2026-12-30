/*
 * Follow USB: switch ATX power with the USB supply of the host.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "settings.h"
#include "sr_latch.h"
#include "usb_follow.h"

LOG_MODULE_REGISTER(usb_follow, LOG_LEVEL_INF);

static const struct gpio_dt_spec usb_sense = GPIO_DT_SPEC_GET_OR(DT_ALIAS(usb_sense), gpios, {0});
static struct gpio_callback usb_sense_cb_data;
static struct k_work_delayable usb_follow_work;
static bool last_usb_state;

static void usb_follow_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	bool current_usb_state;
	int ret;

	if (!device_is_ready(usb_sense.port)) {
		LOG_ERR("USB sense GPIO port not ready");
		return;
	}

	/* Read current USB state */
	ret = gpio_pin_get_dt(&usb_sense);
	if (ret < 0) {
		LOG_ERR("Failed to read USB sense pin: %d", ret);
		return;
	}
	current_usb_state = (ret == 1);

	LOG_DBG("USB follow work: current state=%s, last state=%s", 
		current_usb_state ? "HIGH" : "LOW", 
		last_usb_state ? "HIGH" : "LOW");

	/* If state hasn't changed during delay, take action */
	if (current_usb_state == last_usb_state) {
		if (current_usb_state) {
			LOG_INF("USB power still detected - turning ATX power ON");
			sr_latch_set_on();
		} else {
			LOG_INF("USB power still removed - turning ATX power OFF");
			sr_latch_set_off();
		}
	} else {
		LOG_INF("USB state changed during delay, no action taken");
	}
}

static void usb_sense_callback(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);

	struct openjbod_settings *settings = openjbod_settings_get();
	bool current_usb_state;
	int ret;

	if (!settings->power.follow_usb) {
		return;  /* USB following is disabled */
	}

	/* Read current USB state */
	ret = gpio_pin_get_dt(&usb_sense);
	if (ret < 0) {
		LOG_ERR("Failed to read USB sense pin: %d", ret);
		return;
	}
	current_usb_state = (ret == 1);
	last_usb_state = current_usb_state;

	/* Cancel any pending work */
	k_work_cancel_delayable(&usb_follow_work);

	if (settings->power.follow_usb_delay == 0) {
		/* No delay, take action immediately */
		if (current_usb_state) {
			LOG_INF("USB power detected - turning ATX power ON (immediate)");
			sr_latch_set_on();
		} else {
			LOG_INF("USB power removed - turning ATX power OFF (immediate)");
			sr_latch_set_off();
		}
	} else {
		/* Schedule delayed action */
		if (current_usb_state) {
			LOG_INF("USB power detected - turning ATX power ON in %u seconds", settings->power.follow_usb_delay);
		} else {
			LOG_INF("USB power removed - turning ATX power OFF in %u seconds", settings->power.follow_usb_delay);
		}
		k_work_schedule(&usb_follow_work, K_SECONDS(settings->power.follow_usb_delay));
	}
}

int usb_follow_init(void)
{
	struct openjbod_settings *settings = openjbod_settings_get();
	int ret;

	k_work_init_delayable(&usb_follow_work, usb_follow_work_handler);

	/* Configure USB sense GPIO */
	if (!gpio_is_ready_dt(&usb_sense)) {
		LOG_ERR("USB sense GPIO port not ready");
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&usb_sense, GPIO_INPUT);
	if (ret < 0) {
		LOG_ERR("Failed to configure USB sense GPIO: %d", ret);
		return ret;
	}

	/* Set up interrupt callback for USB sense changes if follow_usb is enabled */
	if (settings->power.follow_usb) {
		gpio_init_callback(&usb_sense_cb_data, usb_sense_callback, BIT(usb_sense.pin));
		ret = gpio_add_callback(usb_sense.port, &usb_sense_cb_data);
		if (ret < 0) {
			LOG_ERR("Failed to add USB sense callback: %d", ret);
			return ret;
		}

		ret = gpio_pin_interrupt_configure_dt(&usb_sense, GPIO_INT_EDGE_BOTH);
		if (ret < 0) {
			LOG_ERR("Failed to configure USB sense interrupt: %d", ret);
			return ret;
		}

		/* Read initial USB state */
		ret = gpio_pin_get_dt(&usb_sense);
		if (ret >= 0) {
			last_usb_state = (ret == 1);
			LOG_INF("USB follow enabled. Initial USB state: %s", 
				last_usb_state ? "HIGH" : "LOW");
		}
	}

	return 0;
}
