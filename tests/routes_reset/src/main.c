#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "http/auth.h"
#include "http/routes/routes_reset.h"
#include "settings.h"

static int reset_all_rc;

int openjbod_settings_reset_all(void)
{
	return reset_all_rc;
}

int http_check_auth(struct http_client_ctx *client)
{
	return 0;
}

void http_send_auth_required_h2(struct http_client_ctx *client) { }

void http_send_auth_required_response(struct http_response_ctx *response_ctx)
{
}

extern struct k_work_delayable reset_reboot_work;

static __noinline void post_reset_config(struct http_response_ctx *resp)
{
	static const struct http_request_ctx req;

	(void)reset_config_resource_detail.cb(NULL, HTTP_SERVER_DATA_FINAL, &req, resp, NULL);
	(void)k_work_cancel_delayable(&reset_reboot_work);
}

/* Overwrite the stack the handler just used, as the HTTP server would. */
static __noinline void scrub_stack(void)
{
	volatile char junk[4096];

	for (size_t i = 0; i < sizeof(junk); i++) {
		junk[i] = 'x';
	}
}

/* The server reads the body after the handler returns. */
static void check_body_outlives_handler(int rc, enum http_status status, const char *body)
{
	struct http_response_ctx resp = {0};

	reset_all_rc = rc;
	post_reset_config(&resp);
	scrub_stack();

	zassert_equal(resp.status, status);
	zassert_equal(resp.body_len, strlen(body));
	zassert_mem_equal(resp.body, body, strlen(body));
}

ZTEST(routes_reset, test_reset_config_accepted_body)
{
	check_body_outlives_handler(0, HTTP_200_OK,
		"{\"status\":\"reset_config\",\"result\":\"accepted\"}");
}

ZTEST(routes_reset, test_reset_config_error_body)
{
	check_body_outlives_handler(-5, HTTP_500_INTERNAL_SERVER_ERROR,
		"{\"status\":\"reset_config\",\"result\":\"error\",\"code\":-5}");
}

ZTEST_SUITE(routes_reset, NULL, NULL, NULL, NULL, NULL);
