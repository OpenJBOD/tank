/* Which ports the real Zephyr HTTP server listens on as services are switched on and off. */
#include <zephyr/kernel.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/net_context.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/ztest.h>

#include "certificate.h"
#include "http/routes/routes_auth.h"
#include "http/routes/routes_certificates.h"
#include "http/routes/routes_core.h"
#include "http/routes/routes_environment.h"
#include "http/routes/routes_power.h"
#include "http/routes/routes_reset.h"
#include "http/routes/routes_settings.h"
#include "http/routes/routes_tokens.h"
#include "http/routes/routes_users.h"
#include "http/server_control.h"
#include "http/static_assets.h"
#include "settings.h"

#define HTTP_PORT 80
#define HTTPS_PORT 443

/* The router's table needs every route to exist; none is requested here. */
struct http_resource_detail_static index_html_gz_resource_detail, about_html_gz_resource_detail,
	network_html_gz_resource_detail, power_html_gz_resource_detail,
	users_html_gz_resource_detail, reset_html_gz_resource_detail,
	http_html_gz_resource_detail, environment_html_gz_resource_detail,
	firmware_html_gz_resource_detail, console_html_gz_resource_detail,
	login_html_gz_resource_detail, tokens_html_gz_resource_detail;
struct http_resource_detail_dynamic login_resource_detail, logout_resource_detail,
	tokens_resource_detail, device_info_resource_detail, led_resource_detail,
	power_on_resource_detail, power_off_resource_detail, power_status_resource_detail,
	temp_resource_detail, fan_resource_detail, fan_set_resource_detail,
	fan_calibrate_resource_detail, settings_resource_detail, status_resource_detail,
	users_resource_detail, certificates_upload_resource_detail, reset_device_resource_detail,
	reset_config_resource_detail, settings_backup_resource_detail,
	settings_restore_resource_detail;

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
	return -ENOTSUP;
}

static struct openjbod_settings settings = {
	.http = { .http_port = HTTP_PORT, .https_port = HTTPS_PORT },
};

struct openjbod_settings *openjbod_settings_get(void)
{
	return &settings;
}

struct listeners {
	int count;
	bool http;
	bool https;
};

static void find_listener(struct net_context *context, void *user_data)
{
	struct listeners *found = user_data;
	uint16_t port = ntohs(net_sin_ptr(&context->local)->sin_port);

	if (net_context_get_state(context) != NET_CONTEXT_LISTENING) {
		return;
	}

	found->count++;
	found->http |= port == HTTP_PORT;
	found->https |= port == HTTPS_PORT;
}

static void *setup(void)
{
	zassert_ok(tls_credential_add(OPENJBOD_SERVER_CERTIFICATE_TAG,
				      TLS_CREDENTIAL_PUBLIC_CERTIFICATE, server_certificate,
				      sizeof(server_certificate)));
	zassert_ok(tls_credential_add(OPENJBOD_SERVER_CERTIFICATE_TAG, TLS_CREDENTIAL_PRIVATE_KEY,
				      private_key, sizeof(private_key)));
	return NULL;
}

/* Applies the setting the way a settings change does, then checks every open listener. */
static void check_listeners(bool http, bool https)
{
	struct listeners found = { 0 };

	settings.http.enable_http = http;
	settings.http.enable_https = https;
	restart_http_server();
	k_sleep(K_MSEC(100));

	net_context_foreach(find_listener, &found);
	zassert_equal(found.http, http, "port %d", HTTP_PORT);
	zassert_equal(found.https, https, "port %d", HTTPS_PORT);
	zassert_equal(found.count, http + https, "%d listeners", found.count);
}

ZTEST(http_listeners, test_https_disabled)
{
	check_listeners(true, true);
	check_listeners(true, false);
	check_listeners(true, true);
}

ZTEST(http_listeners, test_http_disabled)
{
	check_listeners(true, true);
	check_listeners(false, true);
	check_listeners(true, true);
}

ZTEST_SUITE(http_listeners, NULL, setup, NULL, NULL, NULL);
