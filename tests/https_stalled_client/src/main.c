/* What an HTTPS client that stops reading does to the rest of the real Zephyr HTTP server. */
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/ztest.h>

#include "certificate.h"
#include "http/router.h"
#include "http/routes/routes_auth.h"
#include "http/routes/routes_certificates.h"
#include "http/routes/routes_core.h"
#include "http/routes/routes_environment.h"
#include "http/routes/routes_power.h"
#include "http/routes/routes_reset.h"
#include "http/routes/routes_settings.h"
#include "http/routes/routes_tokens.h"
#include "http/routes/routes_users.h"
#include "http/static_assets.h"
#include "settings.h"

#define HTTP_PORT 80
#define HTTPS_PORT 443

static const char get_login[] = "GET /login HTTP/1.1\r\nHost: tank\r\n\r\n";
static const char post_power_off[] =
	"POST /api/power/off HTTP/1.1\r\nHost: tank\r\nContent-Length: 0\r\n\r\n";

static char page[8192];
static int power_off_calls;

static int page_handler(struct http_client_ctx *client, enum http_data_status status,
			const struct http_request_ctx *request_ctx,
			struct http_response_ctx *response_ctx, void *user_data)
{
	if (status == HTTP_SERVER_DATA_FINAL) {
		response_ctx->body = page;
		response_ctx->body_len = sizeof(page);
		response_ctx->final_chunk = true;
	}

	return 0;
}

static int power_off_handler(struct http_client_ctx *client, enum http_data_status status,
			     const struct http_request_ctx *request_ctx,
			     struct http_response_ctx *response_ctx, void *user_data)
{
	power_off_calls += status == HTTP_SERVER_DATA_FINAL;
	return page_handler(client, status, request_ctx, response_ctx, user_data);
}

/* The router's table needs every route to exist; only two are requested here. */
struct http_resource_detail_static index_html_gz_resource_detail, about_html_gz_resource_detail,
	network_html_gz_resource_detail, power_html_gz_resource_detail,
	users_html_gz_resource_detail, reset_html_gz_resource_detail,
	http_html_gz_resource_detail, environment_html_gz_resource_detail,
	firmware_html_gz_resource_detail, console_html_gz_resource_detail,
	login_html_gz_resource_detail, tokens_html_gz_resource_detail;
struct http_resource_detail_dynamic login_resource_detail, logout_resource_detail,
	tokens_resource_detail, device_info_resource_detail, led_resource_detail,
	power_on_resource_detail, power_status_resource_detail,
	temp_resource_detail, fan_resource_detail, fan_set_resource_detail,
	fan_calibrate_resource_detail, settings_resource_detail, status_resource_detail,
	users_resource_detail, certificates_upload_resource_detail, reset_device_resource_detail,
	reset_config_resource_detail, settings_backup_resource_detail,
	settings_restore_resource_detail;
struct http_resource_detail_dynamic power_off_resource_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_POST),
	},
	.cb = power_off_handler,
};

int authenticated_static_handler(struct http_client_ctx *client, enum http_data_status status,
				 const struct http_request_ctx *request_ctx,
				 struct http_response_ctx *response_ctx, void *user_data)
{
	return -ENOTSUP;
}

int public_static_handler(struct http_client_ctx *client, enum http_data_status status,
			  const struct http_request_ctx *request_ctx,
			  struct http_response_ctx *response_ctx, void *user_data)
{
	return page_handler(client, status, request_ctx, response_ctx, user_data);
}

/* Runs on the system work queue every 100 ms and records the longest gap. */
static int64_t last_tick, longest_gap;

static void tick(struct k_work *work)
{
	int64_t now = k_uptime_get();

	longest_gap = MAX(longest_gap, now - last_tick);
	last_tick = now;
	k_work_schedule(k_work_delayable_from_work(work), K_MSEC(100));
}

static K_WORK_DELAYABLE_DEFINE(tick_work, tick);

static void check_work_queue(void)
{
	int64_t gap = MAX(longest_gap, k_uptime_get() - last_tick);

	zassert_true(gap < 1000, "system work queue blocked for %lld ms", gap);
}

static int open_socket(uint16_t port, int proto)
{
	const struct sockaddr_in addr = {
		.sin_family = AF_INET,
		.sin_port = htons(port),
		.sin_addr = INADDR_LOOPBACK_INIT,
	};
	const struct zsock_timeval timeout = { .tv_sec = 5 };
	const int verify = TLS_PEER_VERIFY_NONE;
	const int window = 1152;
	int fd = zsock_socket(AF_INET, SOCK_STREAM, proto);

	zassert_true(fd >= 0);
	zassert_ok(zsock_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
	if (proto == IPPROTO_TLS_1_2) {
		zassert_ok(zsock_setsockopt(fd, SOL_TLS, TLS_PEER_VERIFY, &verify,
					    sizeof(verify)));
		zassert_ok(zsock_setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &window, sizeof(window)));
	}
	zassert_ok(zsock_connect(fd, (const struct sockaddr *)&addr, sizeof(addr)));

	return fd;
}

static int https_clients(void)
{
	HTTP_SERVICE_FOREACH(svc) {
		if (svc->sec_tag_list != NULL) {
			return svc->data->num_clients;
		}
	}

	return -1;
}

static int stalled;

static void stall(const char *request)
{
	stalled = open_socket(HTTPS_PORT, IPPROTO_TLS_1_2);
	zassert_equal(zsock_send(stalled, request, strlen(request), 0), strlen(request));
	k_sleep(K_MSEC(500));
	zassert_equal(https_clients(), 1);
}

static void check_http_answers(void)
{
	static const char request[] = "GET /missing HTTP/1.1\r\nHost: tank\r\n\r\n";
	int fd = open_socket(HTTP_PORT, IPPROTO_TCP);
	char reply[16];
	int ret;

	zsock_send(fd, request, sizeof(request) - 1, 0);
	ret = zsock_recv(fd, reply, sizeof(reply), 0);
	zsock_close(fd);
	zassert_true(ret > 0, "no HTTP reply");
}

/* GET /login needs no session. */
ZTEST(https_stalled_client, test_server_keeps_running)
{
	stall(get_login);
	check_http_answers();
	k_sleep(K_SECONDS(12));
	check_work_queue();
	zassert_equal(https_clients(), 0, "stalled client still connected");
}

/* The timed out request is dropped. The next one on that connection must not run it again. */
ZTEST(https_stalled_client, test_post_runs_once)
{
	stall(post_power_off);
	k_sleep(K_SECONDS(5));
	zsock_send(stalled, post_power_off, sizeof(post_power_off) - 1, 0);
	k_sleep(K_SECONDS(16));
	zassert_equal(power_off_calls, 1, "handler ran %d times", power_off_calls);
	check_work_queue();
	zassert_equal(https_clients(), 0, "stalled client still connected");
}

/* The limit is per send, not per reply: a slow client that keeps reading gets the whole page. */
ZTEST(https_stalled_client, test_slow_reader)
{
	static char buf[2048];
	int64_t start = k_uptime_get();
	size_t total = 0;
	size_t next = 0;

	stall(get_login);
	while (total < sizeof(page)) {
		int ret;

		if (total >= next) {
			k_sleep(K_SECONDS(3));
			next = total + 1024;
		}
		ret = zsock_recv(stalled, buf, sizeof(buf), 0);
		zassert_true(ret > 0, "reply cut after %zu bytes", total);
		total += ret;
	}

	zassert_true(k_uptime_get() - start > 10000);
	check_work_queue();
}

static void *setup(void)
{
	const struct openjbod_settings settings = {
		.http = {
			.enable_http = true,
			.http_port = HTTP_PORT,
			.enable_https = true,
			.https_port = HTTPS_PORT,
		},
	};

	zassert_ok(tls_credential_add(OPENJBOD_SERVER_CERTIFICATE_TAG,
				      TLS_CREDENTIAL_PUBLIC_CERTIFICATE, server_certificate,
				      sizeof(server_certificate)));
	zassert_ok(tls_credential_add(OPENJBOD_SERVER_CERTIFICATE_TAG, TLS_CREDENTIAL_PRIVATE_KEY,
				      private_key, sizeof(private_key)));
	tank_http_router_configure(&settings);
	zassert_ok(http_server_start());
	k_sleep(K_MSEC(100));
	return NULL;
}

static void before(void *fixture)
{
	power_off_calls = 0;
	stalled = -1;
	longest_gap = 0;
	last_tick = k_uptime_get();
	k_work_schedule(&tick_work, K_NO_WAIT);
}

static void after(void *fixture)
{
	zsock_close(stalled);
	k_sleep(K_SECONDS(12));
}

ZTEST_SUITE(https_stalled_client, NULL, setup, before, after, NULL);
