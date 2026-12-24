/*
 * The real Zephyr HTTP server, the real handlers and the real auth.c over
 * loopback. Sessions, storage and hardware are faked.
 */
#include <stdio.h>
#include <string.h>

#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/socket.h>
#include <zephyr/ztest.h>

#include "emc2301.h"
#include "firmware_update.h"
#include "http/routes/routes_auth.h"
#include "http/routes/routes_certificates.h"
#include "http/routes/routes_core.h"
#include "http/routes/routes_environment.h"
#include "http/routes/routes_reset.h"
#include "http/routes/routes_settings.h"
#include "http/routes/routes_tokens.h"
#include "http/routes/routes_users.h"
#include "stubs.h"

static uint16_t port = 8080;

HTTP_SERVICE_DEFINE(test_service, "127.0.0.1", &port, CONFIG_HTTP_SERVER_MAX_CLIENTS, 4,
		    NULL, NULL, NULL);
HTTP_RESOURCE_DEFINE(settings_res, test_service, "/api/settings", &settings_resource_detail);
HTTP_RESOURCE_DEFINE(users_res, test_service, "/api/users", &users_resource_detail);
HTTP_RESOURCE_DEFINE(certs_res, test_service, "/api/certificates/upload",
		     &certificates_upload_resource_detail);
HTTP_RESOURCE_DEFINE(fan_set_res, test_service, "/api/fan/set", &fan_set_resource_detail);
HTTP_RESOURCE_DEFINE(led_res, test_service, "/api/led", &led_resource_detail);
HTTP_RESOURCE_DEFINE(cal_res, test_service, "/api/fan/calibrate", &fan_calibrate_resource_detail);
HTTP_RESOURCE_DEFINE(tokens_res, test_service, "/api/tokens", &tokens_resource_detail);
HTTP_RESOURCE_DEFINE(login_res, test_service, "/api/login", &login_resource_detail);
HTTP_RESOURCE_DEFINE(restore_res, test_service, "/api/settings/restore",
		     &settings_restore_resource_detail);
HTTP_RESOURCE_DEFINE(firmware_res, test_service, "/api/firmware",
		     &firmware_upload_resource_detail);

#define SETTLE() k_msleep(200)

#define ATTACKER   "{\"power\":{\"on_boot\":true,\"on_boot_delay\":666}}"
#define VICTIM     "{\"power\":{\"on_boot_delay\":5}}"
#define MALLORY    "{\"action\":\"create\",\"username\":\"mallory\",\"password\":\"password1\"}"
#define BOB        "{\"action\":\"create\",\"username\":\"bob\",\"password\":\"password2\"}"

static int dial(void)
{
	struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(8080)};
	struct timeval tv = {.tv_sec = 2};
	int fd = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

	zassert_true(fd >= 0);
	zsock_inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
	zassert_ok(zsock_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)));
	zassert_ok(zsock_connect(fd, (struct sockaddr *)&addr, sizeof(addr)));
	return fd;
}

static void put(int fd, const void *buf, size_t len)
{
	zassert_equal(zsock_send(fd, buf, len, 0), (ssize_t)len);
}

static void hang_up(int fd)
{
	zsock_close(fd);
	SETTLE();
}

/* POST headers announcing `declared` bytes, followed by only `part`. */
static void send_post(int fd, const char *path, const char *cookie, size_t declared,
		      const char *part)
{
	char buf[512];
	int n = snprintf(buf, sizeof(buf),
			 "POST %s HTTP/1.1\r\nHost: tank\r\n%s%s%sContent-Length: %zu\r\n\r\n%s",
			 path, cookie ? "Cookie: " : "", cookie ? cookie : "",
			 cookie ? "\r\n" : "", declared, part);

	put(fd, buf, n);
}

static int read_status(int fd)
{
	char buf[256];
	size_t got = 0;
	int code = 0;

	while (got < 12) {
		ssize_t n = zsock_recv(fd, buf + got, sizeof(buf) - 1 - got, 0);

		zassert_true(n > 0, "no response");
		got += n;
	}
	buf[got] = '\0';
	zassert_equal(sscanf(buf, "HTTP/1.1 %d", &code), 1);
	return code;
}

static int victim_post(const char *path, const char *body)
{
	int fd = dial();

	send_post(fd, path, VICTIM_COOKIE, strlen(body), body);

	int code = read_status(fd);

	hang_up(fd);
	return code;
}

static void attacker_h1_partial_then_drop(const char *path, const char *part)
{
	int fd = dial();

	send_post(fd, path, NULL, strlen(part) + 100, part);
	SETTLE();
	hang_up(fd);
}

/* --- minimal HTTP/2 with prior knowledge (no TLS, no Huffman) --- */

#define H2_DATA        0
#define H2_HEADERS     1
#define H2_SETTINGS    4
#define END_STREAM     0x1
#define END_HEADERS    0x4

static size_t frame(uint8_t *out, uint8_t type, uint8_t flags, uint8_t stream,
		    const void *payload, size_t len)
{
	uint8_t hdr[9] = {0, len >> 8, len & 0xff, type, flags, 0, 0, 0, stream};

	memcpy(out, hdr, sizeof(hdr));
	if (len) {
		memcpy(out + sizeof(hdr), payload, len);
	}
	return sizeof(hdr) + len;
}

static size_t headers(uint8_t *out, uint8_t flags, uint8_t stream, bool post, const char *path,
		      const char *cookie)
{
	uint8_t block[96];
	size_t n = 0, plen = strlen(path);

	block[n++] = post ? 0x83 : 0x82; /* :method */
	block[n++] = 0x86;               /* :scheme http */
	block[n++] = 0x04;               /* :path, literal value */
	block[n++] = plen;
	memcpy(block + n, path, plen);
	n += plen;
	if (cookie) {
		block[n++] = 0x0f;       /* cookie (static index 32), literal value */
		block[n++] = 32 - 15;
		block[n++] = strlen(cookie);
		memcpy(block + n, cookie, strlen(cookie));
		n += strlen(cookie);
	}
	return frame(out, H2_HEADERS, flags, stream, block, n);
}

static size_t data(uint8_t *out, uint8_t flags, const char *part)
{
	return frame(out, H2_DATA, flags, 1, part, strlen(part));
}

static size_t preface(uint8_t *out)
{
	static const char magic[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
	size_t n = sizeof(magic) - 1;

	memcpy(out, magic, n);
	return n + frame(out + n, H2_SETTINGS, 0, 0, NULL, 0);
}

/* For connections the server may already have closed. */
static void send_and_drain(int fd, const uint8_t *out, size_t n)
{
	uint8_t in[256];

	(void)zsock_send(fd, out, n, 0);
	SETTLE();
	while (zsock_recv(fd, in, sizeof(in), ZSOCK_MSG_DONTWAIT) > 0) {
	}
}

/*
 * One connection. Stream 1 starts a POST (sending `before`, if any) and never
 * finishes it. Stream 3 completes another request on the same resource, which
 * releases it. Stream 1 then sends `after`, if any. Left open for the caller.
 */
static int h2_two_streams(const char *path, const char *cookie, const char *before,
			  bool release_post, const char *after)
{
	uint8_t out[768];
	int fd = dial();
	size_t n = preface(out);

	n += headers(out + n, END_HEADERS, 1, true, path, cookie);
	if (before) {
		n += data(out + n, 0, before);
	}
	n += headers(out + n, END_HEADERS | END_STREAM, 3, release_post, path, cookie);
	if (after) {
		n += data(out + n, 0, after);
	}
	send_and_drain(fd, out, n);
	return fd;
}

/* Unfinished body, then an empty POST releases the resource, then close. */
static void attacker_partial_empty_post(const char *path, const char *part)
{
	hang_up(h2_two_streams(path, NULL, part, true, NULL));
}

/* An empty POST releases the resource first; the DATA follows it, then close. */
static void attacker_data_after_release(const char *path, const char *part)
{
	hang_up(h2_two_streams(path, NULL, NULL, true, part));
}

static void attacker_h2_partial_get_drop(const char *path, const char *part)
{
	hang_up(h2_two_streams(path, NULL, part, false, NULL));
}

static void report_power(const char *what, int code)
{
	TC_PRINT("%s: victim got %d, applied on_boot=%d on_boot_delay=%u saves=%d\n", what, code,
		 stub_settings.power.on_boot, stub_settings.power.on_boot_delay, power_sets);
}

ZTEST(server, test_h1_abort_then_victim_post)
{
	attacker_h1_partial_then_drop("/api/settings", ATTACKER);
	zassert_equal(power_sets, 0, "applied before the victim posted");

	int code = victim_post("/api/settings", VICTIM);

	report_power("h1 abort", code);
	zassert_equal(code, 200);
	zassert_false(stub_settings.power.on_boot, "attacker's on_boot applied");
	zassert_equal(stub_settings.power.on_boot_delay, 5, "victim's body was not applied");
}

/* An unauthenticated client cannot hold a resource, and still gets its answer. */
ZTEST(server, test_h1_unauth_open_request_does_not_lock_out)
{
	int fd = dial();

	send_post(fd, "/api/settings", NULL, sizeof(ATTACKER) + 100, ATTACKER);
	SETTLE();

	int code = victim_post("/api/settings", VICTIM);

	report_power("h1 held open", code);
	zassert_equal(code, 200);
	zassert_equal(stub_settings.power.on_boot_delay, 5);

	char rest[sizeof(ATTACKER) + 100 - strlen(ATTACKER)];

	memset(rest, ' ', sizeof(rest));
	put(fd, rest, sizeof(rest));
	zassert_equal(read_status(fd), 401);
	zassert_equal(power_sets, 1, "the refused body was applied");
	hang_up(fd);
}

ZTEST(server, test_h1_authed_body_in_two_segments)
{
	static const char head[] = "{\"power\":{\"on_";
	int fd = dial();

	send_post(fd, "/api/settings", VICTIM_COOKIE, sizeof(VICTIM) - 1, head);
	SETTLE();
	put(fd, VICTIM + sizeof(head) - 1, sizeof(VICTIM) - sizeof(head));

	int code = read_status(fd);

	hang_up(fd);
	report_power("h1 two segments", code);
	zassert_equal(code, 200);
	zassert_equal(stub_settings.power.on_boot_delay, 5);
}

ZTEST(server, test_h2_get_releases_resource_without_abort)
{
	attacker_h2_partial_get_drop("/api/settings", ATTACKER);
	zassert_equal(power_sets, 0);

	int code = victim_post("/api/settings", VICTIM);

	report_power("h2 get", code);
	zassert_equal(code, 200);
	zassert_false(stub_settings.power.on_boot, "attacker's on_boot applied");
	zassert_equal(stub_settings.power.on_boot_delay, 5, "victim's body was not applied");
}

ZTEST(server, test_h2_users_stale_body_creates_attacker_account)
{
	attacker_h2_partial_get_drop("/api/users", MALLORY);
	zassert_equal(user_creates, 0);

	int code = victim_post("/api/users", BOB);

	TC_PRINT("h2 users: victim got %d, created user '%s'\n", code, created_user);
	zassert_equal(code, 200);
	zassert_str_equal(created_user, "bob");
}

/* --- the other handlers that buffer a body --- */

#define PART(b, name, value) \
	"--" b "\r\nContent-Disposition: form-data; name=\"" name "\"\r\n\r\n" value "\r\n"
#define UPLOAD(b, cert, key) PART(b, "certificate", cert) PART(b, "private_key", key) "--" b "--\r\n"

#define CERT_PATH "/api/certificates/upload"
#define EVIL_UPLOAD UPLOAD("AAAA", "EVILC", "EVILK")
#define GOOD_UPLOAD UPLOAD("VVVV", "GOODC", "GOODK")
#define GOOD_CERT_HEX "474f4f4443"
#define GOOD_KEY_HEX "474f4f444b"

/* POST with a session, the body in two segments. */
static int victim_split_post(const char *path, const char *body, size_t first)
{
	char head[96];
	int fd = dial();

	memcpy(head, body, first);
	head[first] = '\0';
	send_post(fd, path, VICTIM_COOKIE, strlen(body), head);
	SETTLE();
	put(fd, body + first, strlen(body) - first);

	int code = read_status(fd);

	hang_up(fd);
	return code;
}

/*
 * Another client's DATA arrives while the victim's body is half received. The
 * attacker's stream 3 (a POST, or a GET from a logged-in attacker) releases the
 * resource first.
 */
static int victim_post_injected_by(const char *path, const char *body, size_t first,
				   const char *injected, const char *cookie)
{
	uint8_t out[256];
	char head[96];
	int attacker = h2_two_streams(path, cookie, NULL, cookie == NULL, NULL);
	int fd = dial();

	memcpy(head, body, first);
	head[first] = '\0';
	send_post(fd, path, VICTIM_COOKIE, strlen(body), head);
	SETTLE();
	send_and_drain(attacker, out, data(out, 0, injected));
	put(fd, body + first, strlen(body) - first);

	int code = read_status(fd);

	hang_up(fd);
	hang_up(attacker);
	return code;
}

static int victim_post_with_injection(const char *path, const char *body, size_t first,
				      const char *injected)
{
	return victim_post_injected_by(path, body, first, injected, NULL);
}

static void assert_fan_55(const char *what, int code)
{
	TC_PRINT("%s: victim got %d, duty set %u (%d calls)\n", what, code, set_duty, duty_sets);
	zassert_equal(code, 200);
	zassert_equal(set_duty, emc2301_percent_to_duty(55), "victim's duty was not applied");
}

static void assert_beacon_off(const char *what, int code)
{
	TC_PRINT("%s: victim got %d, beacon=%d (%d calls)\n", what, code, beacon, beacon_sets);
	zassert_equal(code, 200);
	zassert_equal(beacon_sets, 1, "victim's body was not applied");
	zassert_false(beacon, "attacker's beacon applied");
}

static void assert_victim_cert(const char *what, int code)
{
	TC_PRINT("%s: victim got %d, stored cert=%s key=%s\n", what, code, stored_cert,
		 stored_key);
	zassert_equal(code, 200);
	zassert_str_equal(stored_cert, GOOD_CERT_HEX, "not the victim's certificate");
	zassert_str_equal(stored_key, GOOD_KEY_HEX, "not the victim's key");
}

static void assert_only_start(const char *what, int code)
{
	TC_PRINT("%s: victim got %d, start=%d abort=%d hw_reset=%d\n", what, code, cal_starts,
		 cal_aborts, hw_resets);
	zassert_equal(code, 202);
	zassert_equal(cal_starts, 1, "victim's start was not run");
	zassert_equal(cal_aborts + hw_resets, 0, "attacker's action run");
}

ZTEST(server, test_fan_set_partial_then_empty_post)
{
	attacker_partial_empty_post("/api/fan/set", "percent=0&");
	assert_fan_55("fan/set partial", victim_post("/api/fan/set", "percent=55"));
}

ZTEST(server, test_fan_set_data_after_release)
{
	attacker_data_after_release("/api/fan/set", "percent=0&");
	assert_fan_55("fan/set late data", victim_post("/api/fan/set", "percent=55"));
}

ZTEST(server, test_fan_set_injection_mid_body)
{
	assert_fan_55("fan/set injection",
		      victim_post_with_injection("/api/fan/set", "percent=55", 8, "0&percent="));
}

ZTEST(server, test_led_partial_then_empty_post)
{
	attacker_partial_empty_post("/api/led", "{\"beacon\":true}");
	assert_beacon_off("led partial", victim_post("/api/led", "{\"beacon\":false}"));
}

ZTEST(server, test_led_data_after_release)
{
	attacker_data_after_release("/api/led", "{\"beacon\":true}");
	assert_beacon_off("led late data", victim_post("/api/led", "{\"beacon\":false}"));
}

ZTEST(server, test_led_injection_mid_body)
{
	assert_beacon_off("led injection",
			  victim_post_with_injection("/api/led", "{\"beacon\":false}", 10,
						     "true}"));
}

ZTEST(server, test_certs_partial_then_empty_post)
{
	attacker_partial_empty_post(CERT_PATH, EVIL_UPLOAD);
	assert_victim_cert("certs partial", victim_post(CERT_PATH, GOOD_UPLOAD));
}

ZTEST(server, test_certs_data_after_release)
{
	attacker_data_after_release(CERT_PATH, EVIL_UPLOAD);
	assert_victim_cert("certs late data", victim_post(CERT_PATH, GOOD_UPLOAD));
}

/* The victim lands in another client slot than the attacker used. */
ZTEST(server, test_certs_stale_bytes_do_not_lock_out_other_slot)
{
	int idle = dial();

	SETTLE();
	attacker_partial_empty_post(CERT_PATH, EVIL_UPLOAD);
	hang_up(idle);
	assert_victim_cert("certs other slot", victim_post(CERT_PATH, GOOD_UPLOAD));
}

/* A control on main: this handler resets when auth fails on the final chunk. */
ZTEST(server, test_calibrate_partial_then_empty_post)
{
	attacker_partial_empty_post("/api/fan/calibrate", "action=reset&");
	assert_only_start("calibrate partial",
			  victim_post("/api/fan/calibrate", "action=start"));
}

ZTEST(server, test_calibrate_data_after_release)
{
	attacker_data_after_release("/api/fan/calibrate", "action=reset&");
	assert_only_start("calibrate late data",
			  victim_post("/api/fan/calibrate", "action=start"));
}

ZTEST(server, test_tokens_data_after_release)
{
	attacker_data_after_release("/api/tokens", "{\"label\":\"evil\"}");

	int code = victim_post("/api/tokens", "{\"label\":\"ci\"}");

	TC_PRINT("tokens late data: victim got %d, label '%s'\n", code, token_label);
	zassert_equal(code, 200);
	zassert_str_equal(token_label, "ci");
}

#define EVIL_LOGIN "{\"username\":\"mallory\",\"password\":\"password1\"}"
#define GOOD_LOGIN "{\"username\":\"alice\",\"password\":\"password2\"}"

static void assert_alice(const char *what, int code)
{
	TC_PRINT("%s: victim got %d, session for '%s'\n", what, code, session_user);
	zassert_equal(code, 200);
	zassert_str_equal(session_user, "alice");
}

ZTEST(server, test_login_data_after_release)
{
	attacker_data_after_release("/api/login", EVIL_LOGIN);
	assert_alice("login late data", victim_post("/api/login", GOOD_LOGIN));
}

ZTEST(server, test_login_stale_bytes_do_not_lock_out_other_slot)
{
	int idle = dial();

	SETTLE();
	attacker_data_after_release("/api/login", EVIL_LOGIN);
	hang_up(idle);
	assert_alice("login other slot", victim_post("/api/login", GOOD_LOGIN));
}

ZTEST(server, test_settings_data_after_release)
{
	attacker_data_after_release("/api/settings", ATTACKER);

	int code = victim_post("/api/settings", VICTIM);

	report_power("settings late data", code);
	zassert_equal(code, 200);
	zassert_false(stub_settings.power.on_boot, "attacker's on_boot applied");
	zassert_equal(stub_settings.power.on_boot_delay, 5);
}

/* An authenticated client's own unfinished stream: no ABORTED, no auth failure. */
ZTEST(server, test_settings_authed_unfinished_stream)
{
	hang_up(h2_two_streams("/api/settings", VICTIM_COOKIE, ATTACKER, false, NULL));

	int code = victim_post("/api/settings", VICTIM);

	report_power("settings authed stranded", code);
	zassert_equal(code, 200);
	zassert_false(stub_settings.power.on_boot, "earlier request's on_boot applied");
	zassert_equal(stub_settings.power.on_boot_delay, 5);
}

ZTEST(server, test_calibrate_authed_unfinished_stream)
{
	hang_up(h2_two_streams("/api/fan/calibrate", VICTIM_COOKIE, "action=abort&", false, NULL));
	assert_only_start("calibrate authed stranded",
			  victim_post("/api/fan/calibrate", "action=start"));
}

/*
 * A logged-in client releases the resource with a GET on its second stream,
 * then sends DATA on its first. tokens buffers a body whatever the method.
 */
ZTEST(server, test_tokens_authed_injection_mid_body)
{
	int code = victim_post_injected_by("/api/tokens", "{\"label\":\"ci\"}", 6,
					   "l\":\"evil\",\"x", VICTIM_COOKIE);

	TC_PRINT("tokens authed injection: victim got %d, label '%s'\n", code, token_label);
	zassert_equal(code, 200);
	zassert_str_equal(token_label, "ci");
}

/* Bodies that arrive in pieces must still be collected whole. */
ZTEST(server, test_split_bodies_still_apply)
{
	assert_fan_55("split fan/set", victim_split_post("/api/fan/set", "percent=55", 8));
	assert_beacon_off("split led", victim_split_post("/api/led", "{\"beacon\":false}", 10));
	assert_victim_cert("split certs", victim_split_post(CERT_PATH, GOOD_UPLOAD, 60));
	assert_only_start("split calibrate",
			  victim_split_post("/api/fan/calibrate", "action=start", 7));
	assert_alice("split login", victim_split_post("/api/login", GOOD_LOGIN, 20));
	zassert_equal(victim_split_post("/api/tokens", "{\"label\":\"ci\"}", 6), 200);
	zassert_str_equal(token_label, "ci");
	zassert_equal(victim_split_post("/api/users", BOB, 20), 200);
	zassert_str_equal(created_user, "bob");
}

/* The caller's cookie, sent with the first part, still names the session to keep. */
ZTEST(server, test_split_password_change_keeps_the_callers_session)
{
	static const char body[] =
		"{\"action\":\"update\",\"username\":\"bob\",\"password\":\"password3\"}";

	zassert_equal(victim_split_post("/api/users", body, 20), 200);
	zassert_str_equal(kept_session, "victim");
}

ZTEST(server, test_h2_body_in_two_data_frames_applies)
{
	static const char body[] = GOOD_UPLOAD;
	char first[61] = {0};
	uint8_t out[512];
	int fd = dial();
	size_t n = preface(out);

	memcpy(first, body, sizeof(first) - 1);
	n += headers(out + n, END_HEADERS, 1, true, CERT_PATH, VICTIM_COOKIE);
	n += data(out + n, 0, first);
	send_and_drain(fd, out, n);
	send_and_drain(fd, out, data(out, END_STREAM, body + sizeof(first) - 1));
	hang_up(fd);
	assert_victim_cert("h2 two frames", 200);
}

/* Read one chunked response to its end, so that the next one starts clean. */
static int read_response(int fd)
{
	char buf[512];
	size_t got = 0;
	int code = 0;

	do {
		ssize_t n = zsock_recv(fd, buf + got, sizeof(buf) - 1 - got, 0);

		zassert_true(n > 0, "no response");
		got += n;
		buf[got] = '\0';
	} while (strstr(buf, "\r\n0\r\n\r\n") == NULL);
	zassert_equal(sscanf(buf, "HTTP/1.1 %d", &code), 1);
	return code;
}

/* A finished body must not stay owned: the connection's next one is new. */
ZTEST(server, test_split_posts_on_one_connection)
{
	static const char *const bodies[] = {"{\"beacon\":true}", "{\"beacon\":false}"};
	int fd = dial();

	ARRAY_FOR_EACH(bodies, i) {
		send_post(fd, "/api/led", VICTIM_COOKIE, strlen(bodies[i]), "{\"beacon\":");
		SETTLE();
		put(fd, bodies[i] + 10, strlen(bodies[i]) - 10);
		zassert_equal(read_response(fd), 200, "request %zu", i);
		zassert_equal(beacon_sets, i + 1, "request %zu not applied", i);
		zassert_equal(beacon, i == 0, "request %zu not applied", i);
	}
	hang_up(fd);
}

/* --- a login that is missing, or ends while the body arrives --- */

static const struct {
	const char *path;
	const char *body;
} body_routes[] = {
	{"/api/settings", ATTACKER},
	{"/api/users", MALLORY},
	{CERT_PATH, EVIL_UPLOAD},
	{"/api/fan/set", "percent=55"},
	{"/api/led", "{\"beacon\":true}"},
	{"/api/fan/calibrate", "action=start"},
	{"/api/tokens", "{\"label\":\"evil\"}"},
	{"/api/settings/restore", "0123456789"},
	{"/api/firmware", "0123456789"},
};

static void assert_nothing_applied(const char *path)
{
	zassert_equal(power_sets + network_sets + user_creates + duty_sets + beacon_sets +
		      cert_saves + cal_starts + cal_aborts + hw_resets + token_creates +
		      restores + upgrades, 0, "%s: applied", path);
	zassert_false(restore_open, "%s: upload left open", path);
}

/* The web UI goes to the login page on a 401, and on nothing else. */
ZTEST(server, test_split_body_without_login_is_401)
{
	static const size_t first[] = {0, 4};

	ARRAY_FOR_EACH(body_routes, i) {
		const char *path = body_routes[i].path, *body = body_routes[i].body;

		ARRAY_FOR_EACH(first, j) {
			char head[8] = "";
			int fd = dial();

			memcpy(head, body, first[j]);
			send_post(fd, path, "session=expired", strlen(body), head);
			SETTLE();
			put(fd, body + first[j], strlen(body) - first[j]);

			int code = read_response(fd);

			TC_PRINT("%s, %zu bytes with the headers: %d\n", path, first[j], code);
			zassert_equal(code, 401, "%s: got %d", path, code);
			assert_nothing_applied(path);
			zassert_equal(stored_bytes, 0, "%s: body stored", path);

			/* The connection is still good, for a login for example. */
			send_post(fd, "/api/login", NULL, strlen(GOOD_LOGIN), GOOD_LOGIN);
			zassert_equal(read_response(fd), 200, "%s: connection lost", path);
			hang_up(fd);
		}
	}
}

ZTEST(server, test_login_that_ends_mid_body_is_401)
{
	ARRAY_FOR_EACH(body_routes, i) {
		const char *path = body_routes[i].path, *body = body_routes[i].body;
		char head[5] = "";
		int fd = dial();

		stub_reset();
		memcpy(head, body, 4);
		send_post(fd, path, VICTIM_COOKIE, strlen(body), head);
		SETTLE();
		victim_logged_in = false;
		put(fd, body + 4, strlen(body) - 4);

		int code = read_response(fd);

		TC_PRINT("%s, login ended: %d\n", path, code);
		zassert_equal(code, 401, "%s: got %d", path, code);
		assert_nothing_applied(path);
		hang_up(fd);
	}
}

/* A request opened before its user's password changed must not complete after it. */
ZTEST(server, test_open_request_ends_with_the_users_sessions)
{
	static const char label[] = "{\"label\":\"evil\"}";
	static const char *const changes[] = {
		"{\"action\":\"update\",\"username\":\"alice\",\"password\":\"password3\"}",
		"{\"action\":\"delete\",\"username\":\"alice\"}",
	};

	ARRAY_FOR_EACH(changes, i) {
		int fd = dial();
		int admin = dial();

		stub_reset();
		strcpy(stub_settings.auth.users[0].username, "alice");
		send_post(fd, "/api/tokens", VICTIM_COOKIE, strlen(label), "{\"label\"");
		SETTLE();
		send_post(admin, "/api/users", ADMIN_COOKIE, strlen(changes[i]), changes[i]);
		zassert_equal(read_status(admin), 200);
		put(fd, label + 8, strlen(label) - 8);

		int code = read_status(fd);

		TC_PRINT("change %zu: open token request got %d, %d tokens\n", i, code,
			 token_creates);
		hang_up(fd);
		hang_up(admin);
		zassert_equal(token_creates, 0, "token created after the change");
		zassert_equal(code, 401);
	}
}

/* HTTP/2: a 401 on the stream, then the connection is closed. */
ZTEST(server, test_h2_without_login_is_401)
{
	static const uint8_t status_401[] = {0x08, 3, '4', '0', '1'};

	ARRAY_FOR_EACH(body_routes, i) {
		uint8_t out[256], in[256];
		size_t got = 0;
		ssize_t r;
		int hits = 0;
		int fd = dial();
		size_t n = preface(out);

		n += headers(out + n, END_HEADERS, 1, true, body_routes[i].path, NULL);
		put(fd, out, n);
		while ((r = zsock_recv(fd, in + got, sizeof(in) - got, 0)) > 0) {
			got += r;
		}
		zassert_equal(r, 0, "%s: not closed", body_routes[i].path);
		for (size_t k = 0; k + sizeof(status_401) <= got; k++) {
			hits += memcmp(in + k, status_401, sizeof(status_401)) == 0;
		}
		zassert_equal(hits, 1, "%s: no 401", body_routes[i].path);
		zassert_mem_equal(in + got - sizeof(status_401), status_401, sizeof(status_401),
				  "%s: more after the 401", body_routes[i].path);
		hang_up(fd);
	}
}

/* HTTP/2, the login ends mid-body: the 401 frees the resource, connection open or not. */
ZTEST(server, test_h2_login_that_ends_mid_body_frees_the_resource)
{
	static const uint8_t status_401[] = {0x82, 0x68, 0x01}; /* Huffman coded */

	ARRAY_FOR_EACH(body_routes, i) {
		const char *path = body_routes[i].path, *body = body_routes[i].body;
		uint8_t out[512], in[256];
		char head[5] = "";
		int hits = 0;
		int fd = dial();
		size_t n = preface(out);

		stub_reset();
		memcpy(head, body, 4);
		n += headers(out + n, END_HEADERS, 1, true, path, VICTIM_COOKIE);
		n += data(out + n, 0, head);
		send_and_drain(fd, out, n);
		victim_logged_in = false;
		put(fd, out, data(out, END_STREAM, body + 4));
		SETTLE();

		ssize_t got = zsock_recv(fd, in, sizeof(in), ZSOCK_MSG_DONTWAIT);

		for (ssize_t k = 0; k + (ssize_t)sizeof(status_401) <= got; k++) {
			hits += memcmp(in + k, status_401, sizeof(status_401)) == 0;
		}
		zassert_equal(hits, 1, "%s: no 401", path);
		assert_nothing_applied(path);

		victim_logged_in = true; /* someone else, who is logged in */
		int code = victim_post(path, body);

		TC_PRINT("%s, after a late 401 on HTTP/2: next client got %d\n", path, code);
		zassert_true(code == 200 || code == 202, "%s: next client got %d", path, code);
		zassert_equal(zsock_recv(fd, in, sizeof(in), ZSOCK_MSG_DONTWAIT), -1,
			      "%s: connection closed", path);
		hang_up(fd);
	}
}

/* --- streamed uploads --- */

static int unauth_post(const char *path, const char *body)
{
	int fd = dial();

	send_post(fd, path, NULL, strlen(body), body);

	int code = read_status(fd);

	hang_up(fd);
	return code;
}

/*
 * A logged-in client interleaves two requests and leaves. Whoever gets its
 * client slot next must still authenticate.
 */
static void assert_stranded_upload_needs_auth(const char *path, const int *applied)
{
	hang_up(h2_two_streams(path, VICTIM_COOKIE, NULL, true, "AAAA"));

	int before = *applied;
	int code = unauth_post(path, "EVIL");

	TC_PRINT("%s after a stranded upload: unauthenticated POST got %d, applied %d\n", path,
		 code, *applied - before);
	zassert_equal(code, 401);
	zassert_equal(*applied, before, "unauthenticated upload applied");
}

ZTEST(server, test_restore_stranded_upload_needs_auth)
{
	assert_stranded_upload_needs_auth("/api/settings/restore", &restores);
}

ZTEST(server, test_firmware_stranded_upload_needs_auth)
{
	assert_stranded_upload_needs_auth("/api/firmware", &upgrades);
}

ZTEST(server, test_split_uploads_still_apply)
{
	zassert_equal(victim_split_post("/api/settings/restore", "0123456789", 4), 200);
	zassert_equal(restores, 1);
	zassert_equal(stored_bytes, 10);

	stored_bytes = 0;
	zassert_equal(victim_split_post("/api/firmware", "0123456789", 4), 200);
	zassert_equal(upgrades, 1);
	zassert_equal(stored_bytes, 10);
}

/* --- HTTP/1.1 Upgrade: h2c, whose headers come again with every segment --- */

static void send_whole(int fd, const char *buf, size_t len)
{
	while (len > 0) {
		ssize_t n = zsock_send(fd, buf, len, 0);

		zassert_true(n > 0);
		buf += n;
		len -= n;
	}
}

/* `first` bytes of the body go with the headers, the rest in a second segment. */
static void h2c_upgrade_post(const char *path, const char *body, size_t first)
{
	static char buf[7000];
	size_t len = strlen(body);
	int fd = dial();
	int n = snprintf(buf, sizeof(buf),
			 "POST %s HTTP/1.1\r\nHost: tank\r\nCookie: " VICTIM_COOKIE "\r\n"
			 "Connection: Upgrade, HTTP2-Settings\r\nUpgrade: h2c\r\n"
			 "HTTP2-Settings: AAMAAABkAAQCAAAAAAIAAAAA\r\nContent-Length: %zu\r\n\r\n",
			 path, len);

	first = MIN(first, len);
	memcpy(buf + n, body, first);
	send_whole(fd, buf, n + first);
	if (first < len) {
		SETTLE();
		send_whole(fd, body + first, len - first);
	}
	SETTLE();
	hang_up(fd);
}

ZTEST(server, test_h2c_body_in_two_segments)
{
	h2c_upgrade_post("/api/settings/restore", "0123456789", 4);
	zassert_equal(restores, 1);
	zassert_equal(stored_bytes, 10, "restore lost the first segment");

	h2c_upgrade_post("/api/firmware", "0123456789", 4);
	zassert_equal(upgrades, 1);
	zassert_equal(stored_bytes, 10, "firmware lost the first segment");

	h2c_upgrade_post("/api/settings", VICTIM, 10);
	zassert_equal(stub_settings.power.on_boot_delay, 5, "settings lost the first segment");

	h2c_upgrade_post("/api/fan/set", "percent=55", 4);
	zassert_equal(set_duty, emc2301_percent_to_duty(55), "fan/set lost the first segment");

	h2c_upgrade_post(CERT_PATH, GOOD_UPLOAD, 60);
	assert_victim_cert("h2c certs", 200);
}

/* Larger than the server's 2048-byte buffer: several reads, without any pause. */
ZTEST(server, test_h2c_large_upload)
{
	static char big[6001];

	memset(big, 'x', sizeof(big) - 1);
	h2c_upgrade_post("/api/firmware", big, sizeof(big));
	zassert_equal(upgrades, 1);
	zassert_equal(stored_bytes, 6000);
}

/* --- unauthenticated HTTP/2 clients against a request in flight --- */

/* Stream 1 opens `path`, stream 3 completes there, which releases the resource. */
static int stranger_h2_release(const char *path)
{
	return h2_two_streams(path, NULL, NULL, true, NULL);
}

/* Stream 1 ends with a HEADERS frame for another path: its FINAL releases `path`. */
static void stranger_h2_end_stream_1(int fd)
{
	uint8_t out[64];

	send_and_drain(fd, out, headers(out, END_HEADERS | END_STREAM, 1, true, "/nope", NULL));
}

ZTEST(server, test_unauth_h2_cannot_release_a_held_resource)
{
	int stranger = stranger_h2_release("/api/settings");
	int fd = dial();

	send_post(fd, "/api/settings", VICTIM_COOKIE, sizeof(VICTIM) - 1, "{\"power\"");
	SETTLE();
	stranger_h2_end_stream_1(stranger);

	int other = dial();

	send_post(other, "/api/settings", NULL, 2, "{}");
	int third = read_status(other);

	hang_up(other);
	put(fd, VICTIM + 8, sizeof(VICTIM) - 9);
	int code = read_status(fd);

	hang_up(fd);
	hang_up(stranger);
	TC_PRINT("held resource: third client got %d, victim %d\n", third, code);
	zassert_equal(third, 409, "resource released under the victim");
	zassert_equal(code, 200);
	zassert_equal(stub_settings.power.on_boot_delay, 5);
}

/* The owner leaves after its resource was released under it, so without an ABORTED. */
ZTEST(server, test_next_client_in_a_stale_owners_slot)
{
	int other = h2_two_streams("/api/settings", VICTIM_COOKIE, NULL, false, NULL);
	int owner = dial();

	send_post(owner, "/api/settings", VICTIM_COOKIE, sizeof(ATTACKER) - 1, "{\"power\"");
	SETTLE();
	stranger_h2_end_stream_1(other); /* releases it, and is closed */
	hang_up(other);

	int idle = dial(); /* takes the first slot: the next one gets the owner's */

	SETTLE();
	hang_up(owner);

	int fd = dial();

	send_post(fd, "/api/settings", VICTIM_COOKIE, sizeof(VICTIM) - 1, "{\"power\"");
	SETTLE();
	(void)zsock_send(fd, VICTIM + 8, sizeof(VICTIM) - 9, 0);

	int code = read_status(fd);

	hang_up(fd);
	hang_up(idle);
	zassert_equal(code, 200, "next client in the slot got %d", code);
	zassert_equal(stub_settings.power.on_boot_delay, 5);
}

ZTEST(server, test_unauth_h2_cannot_restart_a_restore)
{
	uint8_t out[128];
	int stranger = stranger_h2_release("/api/settings/restore");
	int fd = dial();

	send_post(fd, "/api/settings/restore", VICTIM_COOKIE, 10, "0123");
	SETTLE();
	stranger_h2_end_stream_1(stranger);
	send_and_drain(stranger, out,
		       headers(out, END_HEADERS, 5, true, "/api/settings/restore", NULL));
	hang_up(stranger);
	put(fd, "456789", 6);

	int code = read_status(fd);

	hang_up(fd);
	TC_PRINT("restore: victim got %d, %zu bytes stored\n", code, stored_bytes);
	zassert_equal(code, 200);
	zassert_equal(restores, 1);
	zassert_equal(stored_bytes, 10, "a truncated file was applied");
}

/* The stranger then opens stream 5 there with one byte of its own. */
static int victim_post_while_taken(const char *path, const char *body, size_t first)
{
	uint8_t out[128];
	char head[96];
	int stranger = stranger_h2_release(path);
	int fd = dial();

	memcpy(head, body, first);
	head[first] = '\0';
	send_post(fd, path, VICTIM_COOKIE, strlen(body), head);
	SETTLE();
	stranger_h2_end_stream_1(stranger);

	size_t n = headers(out, END_HEADERS, 5, true, path, NULL);

	n += frame(out + n, H2_DATA, 0, 5, "x", 1);
	send_and_drain(stranger, out, n);
	put(fd, body + first, strlen(body) - first);

	int code = read_status(fd);

	hang_up(fd);
	hang_up(stranger);
	return code;
}

ZTEST(server, test_unauth_h2_cannot_take_over_tokens)
{
	int code = victim_post_while_taken("/api/tokens", "{\"label\":\"ci\"}", 6);

	TC_PRINT("tokens taken over: victim got %d, label '%s'\n", code, token_label);
	zassert_equal(code, 200);
	zassert_str_equal(token_label, "ci");
}

ZTEST(server, test_h2_client_cannot_take_over_login)
{
	assert_alice("login taken over", victim_post_while_taken("/api/login", GOOD_LOGIN, 20));
}

static void *setup(void)
{
	zassert_ok(http_server_start());
	SETTLE();
	return NULL;
}

static void before(void *f)
{
	/* Let the server close the last test's connections: client slots are
	 * then predictable, and some of these bugs depend on the slot.
	 */
	k_msleep(1000);
	flush_handlers();
}

static void teardown(void *f)
{
	http_server_stop();
}

ZTEST_SUITE(server, NULL, setup, before, NULL, teardown);
