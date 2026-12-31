/* POST /api/users and the sessions it ends, through the real session store. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/net/http/server.h>
#include <zephyr/net/socket.h>
#include <zephyr/ztest.h>

#include "http/api_token.h"
#include "http/routes/routes_users.h"
#include "http/session.h"
#include "settings.h"

#define UPDATE_ALICE "{\"action\":\"update\",\"username\":\"alice\",\"password\":\"password2\"}"
#define DELETE_ALICE "{\"action\":\"delete\",\"username\":\"alice\"}"

static struct openjbod_settings settings;
static int save_rc;

struct openjbod_settings *openjbod_settings_get(void) { return &settings; }
int openjbod_settings_create_user(const char *u, const char *p) { return 0; }
int openjbod_settings_update_user_password(const char *u, const char *p) { return save_rc; }
int openjbod_settings_delete_user(int idx) { return save_rc; }
/* auth.c answers HTTP/2 clients itself; there is no socket here. */
ssize_t z_impl_zsock_sendto(int sock, const void *buf, size_t len, int flags,
			    const struct sockaddr *dest, socklen_t addrlen) { return len; }

int api_token_validate(const char *token) { return strcmp(token, "script") == 0 ? 0 : -EACCES; }

static char alice1[SESSION_ID_HEX_LEN + 1];
static char alice2[SESSION_ID_HEX_LEN + 1];
static char bob[SESSION_ID_HEX_LEN + 1];

/* POST `body` with one header, as the server does for a body in one piece. */
static enum http_status post(const char *header, const char *value, const char *body)
{
	static struct http_client_ctx client;
	struct http_request_ctx req = {
		.data = (uint8_t *)body,
		.data_len = strlen(body),
		.headers_status = HTTP_HEADER_STATUS_OK,
	};
	struct http_response_ctx resp = {0};

	client.method = HTTP_POST;
	client.header_capture_ctx.headers[0] =
		(struct http_header){ .name = header, .value = value };
	client.header_capture_ctx.count = 1;
	zassert_ok(users_resource_detail.cb(&client, HTTP_SERVER_DATA_FINAL, &req, &resp, NULL));
	return resp.status;
}

static enum http_status post_as(const char *id, const char *body)
{
	char cookie[sizeof("session=") + SESSION_ID_HEX_LEN];

	snprintf(cookie, sizeof(cookie), "session=%s", id);
	return post("Cookie", cookie, body);
}

ZTEST(routes_users, test_password_change_ends_the_users_other_sessions)
{
	zassert_equal(post_as(alice1, UPDATE_ALICE), HTTP_200_OK);
	zassert_ok(session_validate(alice1), "the caller was logged out");
	zassert_not_ok(session_validate(alice2), "another session outlived the password");
	zassert_ok(session_validate(bob), "another user was logged out");
}

ZTEST(routes_users, test_password_change_by_someone_else_ends_all_sessions)
{
	zassert_equal(post_as(bob, UPDATE_ALICE), HTTP_200_OK);
	zassert_not_ok(session_validate(alice1));
	zassert_not_ok(session_validate(alice2));
	zassert_ok(session_validate(bob));

	zassert_ok(session_create("alice", alice1, sizeof(alice1)));
	zassert_equal(post("Authorization", "Bearer script", UPDATE_ALICE), HTTP_200_OK);
	zassert_not_ok(session_validate(alice1));
}

ZTEST(routes_users, test_delete_ends_all_of_the_users_sessions)
{
	zassert_equal(post_as(alice1, DELETE_ALICE), HTTP_200_OK);
	zassert_not_ok(session_validate(alice1), "a deleted user is still logged in");
	zassert_not_ok(session_validate(alice2), "a deleted user is still logged in");
	zassert_ok(session_validate(bob), "another user was logged out");
}

/* The change is live in RAM even when it could not be saved. */
ZTEST(routes_users, test_failed_save_still_ends_sessions)
{
	save_rc = -EIO;
	zassert_equal(post_as(alice1, UPDATE_ALICE), HTTP_500_INTERNAL_SERVER_ERROR);
	zassert_ok(session_validate(alice1));
	zassert_not_ok(session_validate(alice2));

	zassert_equal(post_as(alice1, DELETE_ALICE), HTTP_500_INTERNAL_SERVER_ERROR);
	zassert_not_ok(session_validate(alice1));
}

static void before(void *fixture)
{
	save_rc = 0;
	strcpy(settings.auth.users[0].username, "alice");
	session_destroy_user("alice", NULL);
	session_destroy_user("bob", NULL);
	zassert_ok(session_create("alice", alice1, sizeof(alice1)));
	zassert_ok(session_create("alice", alice2, sizeof(alice2)));
	zassert_ok(session_create("bob", bob, sizeof(bob)));
}

ZTEST_SUITE(routes_users, NULL, NULL, before, NULL, NULL);
