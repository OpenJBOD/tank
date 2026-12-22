/* Route-level: the real handlers, called the way Zephyr 4.3.0 calls them. */
#include <errno.h>
#include <string.h>

#include <zephyr/ztest.h>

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

#define SETTINGS (&settings_resource_detail)
#define USERS    (&users_resource_detail)
#define CERTS    (&certificates_upload_resource_detail)
#define RESTORE  (&settings_restore_resource_detail)

#define FIRST true
#define NEXT  false

/* Two client slots: one logged in, one not. */
static struct http_client_ctx victim, stranger;
static enum http_status code;

static void connect(struct http_client_ctx *client)
{
	memset(client, 0, sizeof(*client));
	client->method = HTTP_POST;
	if (client == &victim) {
		client->header_capture_ctx.headers[0].name = "Cookie";
		client->header_capture_ctx.headers[0].value = VICTIM_COOKIE;
		client->header_capture_ctx.count = 1;
	}
}

/* One callback; the server passes headers only on a request's first. */
static int call(struct http_client_ctx *client, struct http_resource_detail_dynamic *route,
		enum http_data_status status, bool first, const char *body)
{
	struct http_request_ctx req = {
		.data = (uint8_t *)body,
		.data_len = body ? strlen(body) : 0,
		.headers_status = first ? HTTP_HEADER_STATUS_OK : HTTP_HEADER_STATUS_NONE,
	};
	struct http_response_ctx resp = {0};
	int rc = route->cb(client, status, &req, &resp, route->user_data);

	code = resp.status;
	return rc;
}

void flush_handlers(void)
{
	static struct http_resource_detail_dynamic *const routes[] = {
		SETTINGS, USERS, CERTS, RESTORE, &firmware_upload_resource_detail,
		&fan_set_resource_detail, &led_resource_detail, &fan_calibrate_resource_detail,
		&tokens_resource_detail, &login_resource_detail,
	};

	stub_reset();
	/* A whole request from a new client drops whatever anyone left. */
	connect(&victim);
	ARRAY_FOR_EACH(routes, i) {
		(void)call(&victim, routes[i], HTTP_SERVER_DATA_FINAL, FIRST, "");
	}
	stub_reset();
}

#define ATTACKER "{\"power\":{\"on_boot\":true,\"on_boot_delay\":666}}"
#define VICTIM   "{\"power\":{\"on_boot_delay\":5}}"
#define BOB      "{\"action\":\"create\",\"username\":\"bob\",\"password\":\"password2\"}"
#define CERT_UPLOAD                                                                        \
	"--VVVV\r\nContent-Disposition: form-data; name=\"certificate\"\r\n\r\nGOODC\r\n"  \
	"--VVVV\r\nContent-Disposition: form-data; name=\"private_key\"\r\n\r\nGOODK\r\n"  \
	"--VVVV--\r\n"

struct body_case {
	struct http_resource_detail_dynamic *route;
	const char *body;
	size_t first;
};

static const struct body_case cases[] = {
	{SETTINGS, VICTIM, 10},
	{USERS, BOB, 20},
	{CERTS, CERT_UPLOAD, 40},
};

static void assert_applied(const struct body_case *c)
{
	if (c->route == SETTINGS) {
		zassert_false(stub_settings.power.on_boot, "another client's on_boot applied");
		zassert_equal(stub_settings.power.on_boot_delay, 5, "victim's settings not applied");
	} else if (c->route == USERS) {
		zassert_str_equal(created_user, "bob", "victim's user not created");
	} else {
		zassert_str_equal(stored_cert, "474f4f4443", "victim's certificate not stored");
	}
}

/*
 * The victim's body arrives in three callbacks; `between` runs after the first.
 * The final chunk is empty: users drops data that comes with it.
 */
static void victim_body(const struct body_case *c, void (*between)(const struct body_case *c))
{
	char head[64];

	flush_handlers();
	connect(&victim);
	memcpy(head, c->body, c->first);
	head[c->first] = '\0';
	zassert_ok(call(&victim, c->route, HTTP_SERVER_DATA_MORE, FIRST, head));
	between(c);
	zassert_ok(call(&victim, c->route, HTTP_SERVER_DATA_MORE, NEXT, c->body + c->first));
	zassert_ok(call(&victim, c->route, HTTP_SERVER_DATA_FINAL, NEXT, ""));
	assert_applied(c);
}

static void unauth_request_starts(const struct body_case *c)
{
	connect(&stranger);
	zassert_ok(call(&stranger, c->route, HTTP_SERVER_DATA_MORE, FIRST, ATTACKER));
	zassert_ok(call(&stranger, c->route, HTTP_SERVER_DATA_MORE, NEXT, ATTACKER));
	zassert_ok(call(&stranger, c->route, HTTP_SERVER_DATA_FINAL, NEXT, ATTACKER));
	zassert_equal(code, HTTP_401_UNAUTHORIZED);
}

/* Without the gate on a request's first chunk, the stranger takes the body over. */
ZTEST(route, test_unauth_first_chunk_does_not_take_over_a_body)
{
	ARRAY_FOR_EACH_PTR(cases, c) {
		victim_body(c, unauth_request_starts);
	}
}

static void stranger_closes(const struct body_case *c)
{
	(void)call(&stranger, c->route, HTTP_SERVER_DATA_ABORTED, NEXT, NULL);
}

/* ABORTED goes to whoever holds the resource at close, not to the body's owner. */
ZTEST(route, test_abort_from_another_client_keeps_the_body)
{
	ARRAY_FOR_EACH_PTR(cases, c) {
		victim_body(c, stranger_closes);
	}

	connect(&victim);
	zassert_ok(call(&victim, RESTORE, HTTP_SERVER_DATA_MORE, FIRST, "0123"));
	(void)call(&stranger, RESTORE, HTTP_SERVER_DATA_ABORTED, NEXT, NULL);
	zassert_ok(call(&victim, RESTORE, HTTP_SERVER_DATA_FINAL, NEXT, "456789"));
	zassert_equal(code, HTTP_200_OK);
	zassert_equal(restores, 1);
	zassert_equal(stored_bytes, 10);
}

/* A slot whose request was aborted is free for the next connection in it. */
ZTEST(route, test_abort_frees_the_client_slot)
{
	connect(&victim);
	zassert_ok(call(&victim, SETTINGS, HTTP_SERVER_DATA_MORE, FIRST, "{\"power\":"));
	zassert_ok(call(&victim, SETTINGS, HTTP_SERVER_DATA_ABORTED, NEXT, NULL));

	connect(&victim);
	zassert_ok(call(&victim, SETTINGS, HTTP_SERVER_DATA_MORE, FIRST, "{\"power\":"),
		   "new request in the slot refused");
	zassert_ok(call(&victim, SETTINGS, HTTP_SERVER_DATA_FINAL, NEXT, "{\"on_boot_delay\":5}}"));
	zassert_equal(stub_settings.power.on_boot_delay, 5);
}

/* HTTP/2: a second request on a connection with a body still open. */
ZTEST(route, test_second_request_on_a_connection_is_refused)
{
	connect(&victim);
	victim.current_stream = &victim.streams[0];
	zassert_ok(call(&victim, &login_resource_detail, HTTP_SERVER_DATA_MORE, FIRST, "{"));
	zassert_equal(call(&victim, &login_resource_detail, HTTP_SERVER_DATA_MORE, FIRST, ""),
		      -EBUSY);
}

ZTEST(route, test_unauth_whole_request_is_401)
{
	connect(&stranger);
	zassert_ok(call(&stranger, SETTINGS, HTTP_SERVER_DATA_FINAL, FIRST, ATTACKER));
	zassert_equal(code, HTTP_401_UNAUTHORIZED);
	zassert_equal(power_sets, 0);
}

ZTEST(route, test_unauth_request_has_no_side_effect)
{
	static const struct {
		struct http_resource_detail_dynamic *route;
		const char *body;
	} requests[] = {
		{&tokens_resource_detail, "{\"label\":\"evil\"}"},
		{&led_resource_detail, "{\"beacon\":true}"},
		{&fan_set_resource_detail, "percent=55"},
		{&fan_calibrate_resource_detail, "action=start"},
	};

	ARRAY_FOR_EACH(requests, i) {
		connect(&stranger);
		code = 0;
		zassert_ok(call(&stranger, requests[i].route, HTTP_SERVER_DATA_FINAL, FIRST,
				requests[i].body));
		zassert_equal(code, HTTP_401_UNAUTHORIZED, "request %zu: got %d", i, code);
	}
	zassert_equal(token_creates, 0, "token created");
	zassert_equal(beacon_sets, 0, "LED set");
	zassert_equal(duty_sets, 0, "fan duty set");
	zassert_equal(cal_starts + cal_aborts + hw_resets, 0, "calibration action run");
}

static void before(void *f)
{
	flush_handlers();
}

ZTEST_SUITE(route, NULL, NULL, before, NULL, NULL);
