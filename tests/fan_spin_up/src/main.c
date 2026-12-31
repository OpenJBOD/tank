#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/ztest.h>

#include "emc2301.h"

#define SPIN_UP_MS    500
#define SPIN_UP_LEVEL 255

/* EMC2301 whose drive register reads as the spin-up level for 500 ms after
 * leaving 0 %, as the chip does. */
static uint8_t regs[256];
static int64_t spin_up_end;
static bool drive_stuck;

static int chip_transfer(const struct emul *target, struct i2c_msg *msgs, int num_msgs, int addr)
{
	uint8_t reg = msgs[0].buf[0];

	if (num_msgs == 2 && (msgs[1].flags & I2C_MSG_READ)) {
		msgs[1].buf[0] = (reg == EMC2301_REG_FAN_DRIVE && k_uptime_get() < spin_up_end)
					 ? SPIN_UP_LEVEL : regs[reg];
		return 0;
	}
	zassert_equal(num_msgs, 1);
	zassert_equal(msgs[0].len, 2);
	if (reg == EMC2301_REG_FAN_DRIVE) {
		if (drive_stuck) {
			return 0;
		}
		if (regs[reg] == 0 && msgs[0].buf[1] != 0) {
			spin_up_end = k_uptime_get() + SPIN_UP_MS;
		}
	}
	regs[reg] = msgs[0].buf[1];
	return 0;
}

static const struct i2c_emul_api chip_api = {.transfer = chip_transfer};
static const struct device chip_dev = {.name = "emc2301"};
static const struct emul chip_target = {.dev = &chip_dev};
static struct i2c_emul chip = {
	.target = &chip_target, .api = &chip_api, .addr = EMC2301_I2C_ADDR,
};

static void *setup(void)
{
	zassert_ok(i2c_emul_register(DEVICE_DT_GET(DT_NODELABEL(i2c0)), &chip));
	return NULL;
}

static void before(void *fixture)
{
	drive_stuck = false;
	zassert_ok(emc2301_set_pwm_duty(0));
	k_msleep(1000);
	zassert_ok(emc2301_set_pwm_duty(0));
}

ZTEST_SUITE(fan_spin_up, NULL, setup, before, NULL, NULL);

/* The curve starts the fan at boot and the characterization changes it at once. */
ZTEST(fan_spin_up, test_change_during_spin_up)
{
	zassert_ok(emc2301_set_pwm_duty(33));
	zassert_ok(emc2301_set_pwm_duty(128));
	zassert_equal(regs[EMC2301_REG_FAN_DRIVE], 128);
	k_msleep(SPIN_UP_MS - 50);
	zassert_ok(emc2301_set_pwm_duty(64));
	zassert_equal(regs[EMC2301_REG_FAN_DRIVE], 64);
}

ZTEST(fan_spin_up, test_stop_during_spin_up)
{
	zassert_ok(emc2301_set_pwm_duty(33));
	zassert_ok(emc2301_set_pwm_duty(0));
	zassert_equal(regs[EMC2301_REG_FAN_DRIVE], 0);
}

/* A drive register that does not take the write is still an error afterwards. */
ZTEST(fan_spin_up, test_mismatch_after_spin_up)
{
	zassert_ok(emc2301_set_pwm_duty(33));
	k_msleep(1000);
	drive_stuck = true;
	zassert_equal(emc2301_set_pwm_duty(128), -EIO);
}
