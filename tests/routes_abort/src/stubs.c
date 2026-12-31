#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/dfu/flash_img.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "device_info.h"
#include "emc2301.h"
#include "fan_calibrate.h"
#include "http/api_token.h"
#include "http/server_control.h"
#include "http/session.h"
#include "fan_control.h"
#include "sr_latch.h"
#include "status_led.h"
#include "temperature.h"
#include "stubs.h"

struct openjbod_settings stub_settings;
int power_sets, network_sets, user_creates;
char created_user[USERNAME_MAX_LEN];
int duty_sets, beacon_sets, cert_saves, cal_starts, cal_aborts, hw_resets;
int token_creates;
int restores, upgrades;
size_t stored_bytes;
bool victim_logged_in, restore_open;
uint8_t set_duty;
bool beacon;
char stored_cert[64], stored_key[64], token_label[64], session_user[64], kept_session[64];

void stub_reset(void)
{
	victim_logged_in = true;
	memset(&stub_settings, 0, sizeof(stub_settings));
	strcpy(stub_settings.network.hostname, "tank");
	power_sets = network_sets = user_creates = 0;
	memset(created_user, 0, sizeof(created_user));
	duty_sets = beacon_sets = cert_saves = cal_starts = cal_aborts = hw_resets = 0;
	token_creates = 0;
	restores = upgrades = 0;
	stored_bytes = 0;
	set_duty = 0;
	beacon = false;
	stored_cert[0] = stored_key[0] = token_label[0] = session_user[0] = '\0';
	kept_session[0] = '\0';
}

int session_validate(const char *id)
{
	if (victim_logged_in && strcmp(id, "victim") == 0) {
		return 0;
	}
	return strcmp(id, "admin") == 0 ? 0 : -EACCES;
}

int api_token_validate(const char *token) { return -EACCES; }
void restart_http_server(void) { }
int fan_control_apply_hw_config(void) { return 0; }

struct openjbod_settings *openjbod_settings_get(void) { return &stub_settings; }

int openjbod_settings_set_network(const struct network_settings *net)
{
	stub_settings.network = *net;
	network_sets++;
	return 0;
}

int openjbod_settings_set_power(const struct power_settings *power)
{
	stub_settings.power = *power;
	power_sets++;
	return 0;
}

int openjbod_settings_set_http(const struct http_settings *http) { return 0; }
int openjbod_settings_set_environment(const struct environment_settings *env) { return 0; }
int openjbod_settings_set_console(const struct console_settings *console) { return 0; }
int openjbod_settings_validate_network(const struct network_settings *net) { return 0; }
int openjbod_settings_validate_power(const struct power_settings *power) { return 0; }
int openjbod_settings_validate_http(const struct http_settings *http) { return 0; }
int openjbod_settings_validate_environment(const struct environment_settings *env) { return 0; }

int openjbod_settings_create_user(const char *username, const char *password)
{
	strncpy(created_user, username, sizeof(created_user) - 1);
	user_creates++;
	return 0;
}

int openjbod_settings_update_user_password(const char *u, const char *p) { return 0; }
int openjbod_settings_delete_user(int idx) { return 0; }

/* fan/set and fan/calibrate */
int emc2301_set_pwm_duty(uint8_t duty) { set_duty = duty; duty_sets++; return 0; }
int fan_calibrate_request(void) { cal_starts++; return 0; }
int fan_calibrate_abort(void) { cal_aborts++; return 0; }
int openjbod_settings_reset_fan_hw(void) { hw_resets++; return 0; }

/* LED */
void status_led_set_beacon(bool on) { beacon = on; beacon_sets++; }

/* certificates */
void openjbod_settings_take_custom_certificate(char *hex)
{
	snprintf(stored_cert, sizeof(stored_cert), "%s", hex);
	free(hex);
}

void openjbod_settings_take_custom_private_key(char *hex)
{
	snprintf(stored_key, sizeof(stored_key), "%s", hex);
	free(hex);
}

int openjbod_settings_save_all(void) { cert_saves++; return 0; }

/* tokens and login */
int api_token_create(const char *label, char *out, size_t len)
{
	snprintf(token_label, sizeof(token_label), "%s", label);
	snprintf(out, len, "00000000.stub");
	token_creates++;
	return 0;
}

void api_token_destroy(const char *id) { }
void api_token_list(api_token_list_cb cb, void *user) { }
int openjbod_auth_verify_credentials(const char *username, const char *password) { return 0; }

int session_create(const char *username, char *out, size_t len)
{
	snprintf(session_user, sizeof(session_user), "%s", username);
	snprintf(out, len, "stub");
	return 0;
}

void session_destroy(const char *id) { }

void session_destroy_user(const char *username, const char *keep_id)
{
	snprintf(kept_session, sizeof(kept_session), "%s", keep_id ? keep_id : "");
	if (strcmp(username, "alice") == 0 && (!keep_id || strcmp(keep_id, "victim") != 0)) {
		victim_logged_in = false;
	}
}

/* Referenced by handlers linked here; never called by these tests. */
int emc2301_get_status(struct emc2301_data *data) { return -1; }
void emc2301_get_config(struct emc2301_config *out) { }
uint32_t emc2301_effective_pwm_hz(void) { return 0; }
uint16_t emc2301_config_min_rpm(const struct emc2301_config *cfg) { return 0; }
uint8_t emc2301_config_edges(const struct emc2301_config *cfg) { return 0; }
void fan_calibrate_get_status(struct fan_cal_status *out) { memset(out, 0, sizeof(*out)); }
const char *fan_cal_state_str(enum fan_cal_state s) { return ""; }
const char *fan_cal_phase_str(enum fan_cal_phase p) { return ""; }
uint8_t fan_control_current_target(void) { return 0; }
void fan_control_external_set(void) { }
const char *fan_control_mode(void) { return ""; }
bool sr_latch_get_state(void) { return false; }
bool temperature_ext_present(void) { return false; }
int temperature_read_cached(struct temperature_data *out) { return -1; }
int temperature_get_active(const struct temperature_data *temp_data, uint8_t source,
			   float *temp_c, const char **source_name) { return -1; }
int openjbod_device_info_get_serial(char *buf, size_t len) { return -1; }
int openjbod_device_info_get_board_revision(char *buf, size_t len) { return -1; }
const char *openjbod_device_info_get_build_info(void) { return ""; }
const char *openjbod_device_info_get_version(void) { return ""; }

/* settings restore: one file, rewritten from empty on each open */
int fs_open(struct fs_file_t *f, const char *path, fs_mode_t flags)
{
	stored_bytes = 0;
	restore_open = true;
	return 0;
}

int fs_close(struct fs_file_t *f)
{
	restore_open = false;
	return 0;
}

int fs_unlink(const char *path) { return 0; }
int fs_stat(const char *path, struct fs_dirent *entry) { return -ENOENT; }
ssize_t fs_read(struct fs_file_t *f, void *ptr, size_t size) { return 0; }
/* A restore renames twice, through the .cmp copy: count the one onto the settings file. */
int fs_rename(const char *from, const char *to)
{
	restores += strcmp(to, CONFIG_SETTINGS_FILE_PATH) == 0;
	return 0;
}
int openjbod_settings_reset_all(void) { return 0; }

ssize_t fs_write(struct fs_file_t *f, const void *ptr, size_t size)
{
	if (!restore_open) {
		return -EBADF;
	}
	stored_bytes += size;
	return size;
}

/* firmware upload */
int flash_img_init(struct flash_img_context *ctx)
{
	stored_bytes = 0;
	return 0;
}
size_t flash_img_bytes_written(struct flash_img_context *ctx) { return stored_bytes; }
int boot_request_upgrade(int permanent) { upgrades++; return 0; }
bool boot_is_img_confirmed(void) { return true; }
int boot_write_img_confirmed(void) { return 0; }
int stub_work_schedule(struct k_work_delayable *work, k_timeout_t delay) { return 0; }

int flash_img_buffered_write(struct flash_img_context *ctx, const uint8_t *data, size_t len,
			     bool flush)
{
	stored_bytes += len;
	return 0;
}
