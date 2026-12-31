/* A power loss while settings.dat is replaced, on the real settings_file backend. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "http/auth.h"
#include "http/routes/routes_reset.h"
#include "settings.h"

void http_send_auth_required_h2(struct http_client_ctx *client) { }

#define SETTINGS_PATH CONFIG_SETTINGS_FILE_PATH
#define CMP_PATH      CONFIG_SETTINGS_FILE_PATH ".cmp"

extern struct k_work_delayable reset_reboot_work;

static struct openjbod_settings defaults;
static char file_buf[8192];
static bool cut_power;
static bool power_lost;

int __real_fs_rename(const char *from, const char *to);
int __real_fs_unlink(const char *path);

/* The FAT driver removes the target, then renames. The power goes in between. */
int __wrap_fs_rename(const char *from, const char *to)
{
	if (cut_power && strcmp(to, SETTINGS_PATH) == 0) {
		(void)__real_fs_unlink(to);
		power_lost = true;
	}
	return power_lost ? -EIO : __real_fs_rename(from, to);
}

int __wrap_fs_unlink(const char *path)
{
	return power_lost ? -EIO : __real_fs_unlink(path);
}

int http_check_auth(struct http_client_ctx *client) { return 0; }
void http_send_auth_required_response(struct http_response_ctx *response_ctx) { }
int fan_control_apply_hw_config(void) { return 0; }

static void boot(void)
{
	cut_power = false;
	power_lost = false;
	*openjbod_settings_get() = defaults;
	zassert_ok(openjbod_settings_init());
	(void)openjbod_settings_load_all();
}

static int set_hostname(const char *name)
{
	struct network_settings net = openjbod_settings_get()->network;

	snprintf(net.hostname, sizeof(net.hostname), "%s", name);
	return openjbod_settings_set_network(&net);
}

static void check_hostname(const char *name)
{
	zassert_str_equal(openjbod_settings_get()->network.hostname, name);
}

static bool exists(const char *path)
{
	struct fs_dirent ent;

	return fs_stat(path, &ent) == 0;
}

static size_t read_settings(void)
{
	struct fs_file_t file;

	fs_file_t_init(&file);
	zassert_ok(fs_open(&file, SETTINGS_PATH, FS_O_READ));

	ssize_t len = fs_read(&file, file_buf, sizeof(file_buf));

	zassert_ok(fs_close(&file));
	zassert_between_inclusive(len, 1, (ssize_t)sizeof(file_buf) - 1);
	return len;
}

static void write_copy(size_t len)
{
	struct fs_file_t file;

	fs_file_t_init(&file);
	zassert_ok(fs_open(&file, CMP_PATH, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC));
	zassert_equal(fs_write(&file, file_buf, len), len);
	zassert_ok(fs_close(&file));
}

static enum http_status post_restore(size_t len)
{
	const struct http_request_ctx req = { .data = (uint8_t *)file_buf, .data_len = len };
	struct http_response_ctx resp = {0};

	(void)settings_restore_resource_detail.cb(NULL, HTTP_SERVER_DATA_FINAL, &req, &resp, NULL);
	(void)k_work_cancel_delayable(&reset_reboot_work);
	return resp.status;
}

ZTEST(settings_recovery, test_power_loss_during_compaction)
{
	char name[HOSTNAME_MAX_LEN];

	zassert_true(openjbod_settings_create_user("alice", "correct horse") >= 0);

	cut_power = true;
	for (int i = 0; i < 2 * CONFIG_SETTINGS_FILE_MAX_LINES && !power_lost; i++) {
		snprintf(name, sizeof(name), "shelf%d", i);
		(void)set_hostname(name);
	}
	zassert_true(power_lost, "no compaction");
	zassert_false(exists(SETTINGS_PATH));

	boot();
	check_hostname(name);
	zassert_ok(openjbod_auth_verify_credentials("alice", "correct horse"));
	zassert_false(exists(CMP_PATH));
}

ZTEST(settings_recovery, test_power_loss_during_restore)
{
	/* A stale copy must not win over the upload. */
	zassert_ok(set_hostname("stale"));
	write_copy(read_settings());

	zassert_ok(set_hostname("uploaded"));
	size_t len = read_settings();

	zassert_ok(set_hostname("current"));

	cut_power = true;
	(void)post_restore(len);
	zassert_true(power_lost);

	boot();
	check_hostname("uploaded");
}

ZTEST(settings_recovery, test_restore)
{
	zassert_ok(set_hostname("uploaded"));
	size_t len = read_settings();

	zassert_ok(set_hostname("current"));
	zassert_equal(post_restore(len), HTTP_200_OK);
	zassert_false(exists(CMP_PATH));

	boot();
	check_hostname("uploaded");
}

ZTEST(settings_recovery, test_reset_does_not_bring_old_settings_back)
{
	zassert_ok(set_hostname("old"));
	write_copy(read_settings());

	zassert_ok(openjbod_settings_reset_all());

	boot();
	check_hostname(defaults.network.hostname);
	zassert_false(exists(CMP_PATH));
}

ZTEST(settings_recovery, test_partial_copy_is_ignored)
{
	zassert_ok(set_hostname("good"));
	/* A power loss while the copy is written leaves both files. */
	write_copy(read_settings() / 2);

	boot();
	check_hostname("good");
}

static void *setup(void)
{
	defaults = *openjbod_settings_get();
	return NULL;
}

static void before(void *fixture)
{
	power_lost = false;
	(void)fs_unlink(SETTINGS_PATH);
	(void)fs_unlink(CMP_PATH);
	boot();
}

ZTEST_SUITE(settings_recovery, NULL, setup, before, NULL, NULL);
