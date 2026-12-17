#ifndef FAN_TIMEOUT_H
#define FAN_TIMEOUT_H

#include <stdbool.h>
#include <stdint.h>

/** Upper bound for fan_external_timeout_s. */
#define FAN_EXTERNAL_TIMEOUT_MAX_S 86400U

/**
 * Whether external fan control has gone stale.
 * @param timeout_s   fan_external_timeout_s; 0 never expires.
 * @param fed         false until the first fan set, and once expired.
 * @param last_set_ms k_uptime_get_32() at the last fan set.
 * @param now_ms      k_uptime_get_32(); the subtraction survives the wrap.
 */
static inline bool fan_external_expired(uint32_t timeout_s, bool fed,
					uint32_t last_set_ms, uint32_t now_ms)
{
	if (timeout_s == 0U) {
		return false;
	}
	return !fed || (now_ms - last_set_ms) / 1000U >= timeout_s;
}

/**
 * How long the control loop may sleep while external control is live: the
 * interval, cut short at the expiry. 0 only once fan_external_expired() holds.
 */
static inline uint32_t fan_external_wait_ms(uint32_t timeout_s, uint32_t interval_ms,
					    uint32_t last_set_ms, uint32_t now_ms)
{
	/* 64-bit: a loaded settings file is not held to FAN_EXTERNAL_TIMEOUT_MAX_S. */
	uint64_t timeout_ms = (uint64_t)timeout_s * 1000U;
	uint32_t age_ms = now_ms - last_set_ms;

	if (timeout_s == 0U) {
		return interval_ms;
	}
	if (age_ms >= timeout_ms) {
		return 0U;
	}
	return timeout_ms - age_ms < interval_ms ? (uint32_t)(timeout_ms - age_ms) : interval_ms;
}

#endif /* FAN_TIMEOUT_H */
