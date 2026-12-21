/* /api/tokens and request authentication, through the real token and session stores. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/data/json.h>
#include <zephyr/kernel.h>
#include <zephyr/net/http/server.h>
#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "http/api_token.h"
#include "http/routes/routes_tokens.h"
#include "http/session.h"

/* Documented limits. */
#define ID_LEN     8
#define MAX_TOKENS 8
#define LABEL_31   "abcdefghijklmnopqrstuvwxyz01234"

/* ---- RAM settings backend ------------------------------------------------ */

struct entry {
	char name[32];
	char value[80];
	size_t len;
};

static struct entry store[3 * MAX_TOKENS];
static struct entry saved_store[ARRAY_SIZE(store)];

static ssize_t read_entry(void *cb_arg, void *data, size_t len)
{
	const struct entry *e = cb_arg;

	len = MIN(len, e->len);
	memcpy(data, e->value, len);
	return len;
}

static int store_load(struct settings_store *cs, const struct settings_load_arg *arg)
{
	ARRAY_FOR_EACH_PTR(store, e) {
		if (e->name[0] != '\0') {
			(void)settings_call_set_handler(e->name, e->len, read_entry, e, arg);
		}
	}
	return 0;
}

static int store_save(struct settings_store *cs, const char *name, const char *value,
		      size_t val_len)
{
	struct entry *slot = NULL;

	ARRAY_FOR_EACH_PTR(store, e) {
		if (strcmp(e->name, name) == 0) {
			slot = e;
			break;
		}
		if (slot == NULL && e->name[0] == '\0') {
			slot = e;
		}
	}
	zassert_not_null(slot);
	memset(slot, 0, sizeof(*slot));
	if (val_len == 0) {
		return 0; /* settings_delete() */
	}
	zassert_true(strlen(name) < sizeof(slot->name));
	zassert_true(val_len <= sizeof(slot->value));
	strcpy(slot->name, name);
	memcpy(slot->value, value, val_len);
	slot->len = val_len;
	return 0;
}

static const struct settings_store_itf store_itf = {
	.csi_load = store_load,
	.csi_save = store_save,
};
static struct settings_store ram_store = { .cs_itf = &store_itf };

int settings_backend_init(void)
{
	settings_src_register(&ram_store);
	settings_dst_register(&ram_store);
	return 0;
}

/* ---- requests ------------------------------------------------------------ */

struct token {
	char id[ID_LEN + 1];
	char full[128]; /* "<id>.<secret>" */
};

static struct http_client_ctx client;
static char session[SESSION_ID_HEX_LEN + 1];
static char reply[1024];

/* Present these header values, either of which may be NULL. */
static void present(const char *cookie, const char *authorization)
{
	struct http_header_capture_ctx *capture = &client.header_capture_ctx;

	capture->count = 0;
	if (cookie != NULL) {
		capture->headers[capture->count++] =
			(struct http_header){ .name = "Cookie", .value = cookie };
	}
	if (authorization != NULL) {
		capture->headers[capture->count++] =
			(struct http_header){ .name = "Authorization", .value = authorization };
	}
}

static void present_session(void)
{
	static char cookie[sizeof("session=") + SESSION_ID_HEX_LEN];

	snprintf(cookie, sizeof(cookie), "session=%s", session);
	present(cookie, NULL);
}

static void present_bearer(const char *token)
{
	static char authorization[160];

	snprintf(authorization, sizeof(authorization), "Bearer %s", token);
	present(NULL, authorization);
}

/* Send one request as `client`. The reply body is left in `reply`. */
static enum http_status request(enum http_method method, const char *url, const char *body)
{
	struct http_request_ctx req = {
		.data = (uint8_t *)body,
		.data_len = strlen(body),
	};
	struct http_response_ctx resp = {0};

	client.method = method;
	strcpy((char *)client.url_buffer, url);
	zassert_ok(tokens_resource_detail.cb(&client, HTTP_SERVER_DATA_FINAL, &req, &resp, NULL));

	zassert_true(resp.final_chunk);
	zassert_not_null(resp.body);
	zassert_true(resp.body_len < sizeof(reply));
	memcpy(reply, resp.body, resp.body_len);
	reply[resp.body_len] = '\0';

	zassert_equal(resp.header_count, 1);
	zassert_str_equal(resp.headers[0].name, "Content-Type");
	zassert_str_equal(resp.headers[0].value, "application/json");
	return resp.status;
}

static enum http_status list(void)
{
	return request(HTTP_GET, "/api/tokens", "");
}

static enum http_status delete(const char *id)
{
	char url[64];

	snprintf(url, sizeof(url), "/api/tokens?id=%s", id);
	return request(HTTP_DELETE, url, "");
}

/* Create a token, checking the whole documented reply. */
static struct token create(const char *body)
{
	struct create_reply {
		bool success;
		char *id;
		char *token;
	} parsed = {0};
	static const struct json_obj_descr descr[] = {
		JSON_OBJ_DESCR_PRIM(struct create_reply, success, JSON_TOK_TRUE),
		JSON_OBJ_DESCR_PRIM(struct create_reply, id, JSON_TOK_STRING),
		JSON_OBJ_DESCR_PRIM(struct create_reply, token, JSON_TOK_STRING),
	};
	static struct token t;

	zassert_equal(request(HTTP_POST, "/api/tokens", body), HTTP_200_OK);
	zassert_equal(json_obj_parse(reply, strlen(reply), descr, ARRAY_SIZE(descr), &parsed),
		      BIT_MASK(ARRAY_SIZE(descr)));
	zassert_true(parsed.success);
	zassert_equal(strlen(parsed.id), ID_LEN);
	zassert_equal(strspn(parsed.id, "0123456789abcdef"), ID_LEN);
	zassert_true(strlen(parsed.token) > ID_LEN + 1);
	zassert_true(strlen(parsed.token) < sizeof(t.full));
	zassert_mem_equal(parsed.token, parsed.id, ID_LEN);
	zassert_equal(parsed.token[ID_LEN], '.');

	strcpy(t.id, parsed.id);
	strcpy(t.full, parsed.token);
	return t;
}

static const char *secret_of(const struct token *t)
{
	return t->full + ID_LEN + 1;
}

/* The list holds exactly this one token. */
static void check_only_token(const struct token *t, const char *label)
{
	char expected[128];

	snprintf(expected, sizeof(expected), "[{\"id\":\"%s\",\"label\":\"%s\"}]", t->id, label);
	zassert_equal(list(), HTTP_200_OK);
	zassert_str_equal(reply, expected);
}

static void check_unauthorized(enum http_status status)
{
	zassert_equal(status, HTTP_401_UNAUTHORIZED);
	zassert_str_equal(reply, "{\"error\":\"unauthorized\"}");
}


/* ---- token table --------------------------------------------------------- */

static void collect_id(const char *id, const char *label, void *user)
{
	char (**next)[ID_LEN + 1] = user;

	strcpy(*(*next)++, id);
}

static void destroy_all_tokens(void)
{
	char ids[MAX_TOKENS][ID_LEN + 1] = {0};
	char (*next)[ID_LEN + 1] = ids;

	api_token_list(collect_id, &next);
	ARRAY_FOR_EACH(ids, i) {
		api_token_destroy(ids[i]);
	}
}

/* Empty the token table, then load what had been saved, as a reboot does. */
static void reload_tokens(void)
{
	memcpy(saved_store, store, sizeof(store));
	destroy_all_tokens();
	zassert_equal(list(), HTTP_200_OK);
	zassert_str_equal(reply, "[]");
	memcpy(store, saved_store, sizeof(store));
	zassert_ok(settings_load_subtree("tok"));
}

static void *init(void)
{
	zassert_ok(settings_subsys_init());
	return NULL;
}

/* Each test starts logged in, with no tokens. */
static void before(void *fixture)
{
	destroy_all_tokens();
	zassert_ok(session_create("admin", session, sizeof(session)));
	present_session();
}

static void after(void *fixture)
{
	session_destroy(session);
}

/* ---- POST ---------------------------------------------------------------- */

ZTEST(routes_tokens, test_create)
{
	struct token t = create("{\"label\":\"backup\"}");

	check_only_token(&t, "backup");
}

ZTEST(routes_tokens, test_create_without_usable_label)
{
	static const char *const bodies[] = { "", "{}", "label=backup", "[]", "{\"label\":5}" };

	ARRAY_FOR_EACH(bodies, i) {
		struct token t = create(bodies[i]);

		check_only_token(&t, "token");
		zassert_equal(delete(t.id), HTTP_200_OK);
	}
}

ZTEST(routes_tokens, test_create_label_length)
{
	struct token t = create("{\"label\":\"" LABEL_31 "\"}");

	check_only_token(&t, LABEL_31);
	zassert_equal(delete(t.id), HTTP_200_OK);

	t = create("{\"label\":\"" LABEL_31 "5\"}");
	check_only_token(&t, LABEL_31);
}

ZTEST(routes_tokens, test_create_label_characters)
{
	struct token t = create("{\"label\":\"A z_0.9-<b>\\\"\\\\/&,:{}\"}");

	check_only_token(&t, "A z_0.9-b");
}

ZTEST(routes_tokens, test_create_when_full)
{
	struct token t[MAX_TOKENS];

	ARRAY_FOR_EACH(t, i) {
		t[i] = create("");
	}
	zassert_equal(request(HTTP_POST, "/api/tokens", ""), HTTP_409_CONFLICT);

	ARRAY_FOR_EACH(t, i) {
		present_bearer(t[i].full);
		zassert_equal(list(), HTTP_200_OK);
		zassert_not_null(strstr(reply, t[i].id));
	}

	zassert_equal(delete(t[3].id), HTTP_200_OK);
	(void)create("");
}

/* ---- GET ----------------------------------------------------------------- */

ZTEST(routes_tokens, test_list_empty)
{
	zassert_equal(list(), HTTP_200_OK);
	zassert_str_equal(reply, "[]");
}

struct list_item {
	char *id;
	char *label;
};
struct token_list {
	struct list_item items[MAX_TOKENS];
	size_t count;
};
static const struct json_obj_descr item_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct list_item, id, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct list_item, label, JSON_TOK_STRING),
};
static const struct json_obj_descr list_descr[] = {
	JSON_OBJ_DESCR_OBJ_ARRAY(struct token_list, items, MAX_TOKENS, count, item_descr,
				 ARRAY_SIZE(item_descr)),
};

ZTEST(routes_tokens, test_list_full)
{
	struct token_list parsed = {0};
	struct token t[MAX_TOKENS];

	ARRAY_FOR_EACH(t, i) {
		t[i] = create("{\"label\":\"" LABEL_31 "\"}");
	}

	zassert_equal(list(), HTTP_200_OK);
	ARRAY_FOR_EACH(t, i) {
		zassert_is_null(strstr(reply, secret_of(&t[i])));
	}
	zassert_ok(json_arr_parse(reply, strlen(reply), list_descr, &parsed));
	zassert_equal(parsed.count, MAX_TOKENS);
	ARRAY_FOR_EACH(t, i) {
		int found = 0;

		ARRAY_FOR_EACH(parsed.items, j) {
			found += strcmp(parsed.items[j].id, t[i].id) == 0;
		}
		zassert_equal(found, 1);
		zassert_str_equal(parsed.items[i].label, LABEL_31);
	}
}

/* ---- DELETE -------------------------------------------------------------- */

ZTEST(routes_tokens, test_delete)
{
	struct token gone = create("{\"label\":\"gone\"}");
	struct token kept = create("{\"label\":\"kept\"}");

	zassert_equal(delete(gone.id), HTTP_200_OK);
	zassert_str_equal(reply, "{\"success\":true}");
	check_only_token(&kept, "kept");
}

ZTEST(routes_tokens, test_delete_id_in_body)
{
	struct token gone = create("{\"label\":\"gone\"}");
	struct token kept = create("{\"label\":\"kept\"}");
	char body[32];

	snprintf(body, sizeof(body), "{\"id\":\"%s\"}", gone.id);
	zassert_equal(request(HTTP_DELETE, "/api/tokens", body), HTTP_200_OK);
	zassert_str_equal(reply, "{\"success\":true}");
	check_only_token(&kept, "kept");
}

ZTEST(routes_tokens, test_delete_unknown_id)
{
	struct token t = create("{\"label\":\"kept\"}");
	char unknown[ID_LEN + 1];

	strcpy(unknown, t.id);
	unknown[0] = (unknown[0] == '0') ? '1' : '0';

	zassert_equal(delete(unknown), HTTP_200_OK);
	zassert_str_equal(reply, "{\"success\":true}");
	check_only_token(&t, "kept");
}

ZTEST(routes_tokens, test_delete_without_id)
{
	struct token t = create("{\"label\":\"kept\"}");

	zassert_equal(request(HTTP_DELETE, "/api/tokens", ""), HTTP_400_BAD_REQUEST);
	zassert_equal(request(HTTP_DELETE, "/api/tokens?label=kept", ""), HTTP_400_BAD_REQUEST);
	check_only_token(&t, "kept");
}

/* ---- any method ---------------------------------------------------------- */

ZTEST(routes_tokens, test_methods)
{
	struct token t = create("{\"label\":\"kept\"}");

	zassert_equal(tokens_resource_detail.common.bitmask_of_supported_http_methods,
		      BIT(HTTP_GET) | BIT(HTTP_POST) | BIT(HTTP_DELETE));
	zassert_equal(request(HTTP_PUT, "/api/tokens", ""), HTTP_405_METHOD_NOT_ALLOWED);
	check_only_token(&t, "kept");
}

ZTEST(routes_tokens, test_request_during_another_is_409)
{
	static const char first[] = "{\"label\":";
	static struct http_client_ctx other;
	struct http_request_ctx req = { .data = (uint8_t *)first, .data_len = strlen(first) };
	struct http_response_ctx resp = {0};

	/* `other` is logged in too, and has sent only part of its body. */
	other.header_capture_ctx = client.header_capture_ctx;
	other.method = HTTP_POST;
	zassert_ok(tokens_resource_detail.cb(&other, HTTP_SERVER_DATA_MORE, &req, &resp, NULL));

	zassert_equal(request(HTTP_POST, "/api/tokens", ""), HTTP_409_CONFLICT);

	/* It gives up, which lets the next request in. */
	zassert_ok(tokens_resource_detail.cb(&other, HTTP_SERVER_DATA_ABORTED, &req, &resp, NULL));
	zassert_equal(list(), HTTP_200_OK);
	zassert_str_equal(reply, "[]");
}

ZTEST(routes_tokens, test_body_in_two_parts)
{
	static const char first[] = "{\"label\":";
	struct http_request_ctx req = { .data = (uint8_t *)first, .data_len = strlen(first) };
	struct http_response_ctx resp = {0};
	struct token t;

	client.method = HTTP_POST;
	zassert_ok(tokens_resource_detail.cb(&client, HTTP_SERVER_DATA_MORE, &req, &resp, NULL));
	t = create("\"backup\"}");
	check_only_token(&t, "backup");
}

ZTEST(routes_tokens, test_every_method_needs_authentication)
{
	struct token t = create("{\"label\":\"kept\"}");

	present(NULL, NULL);
	check_unauthorized(list());
	check_unauthorized(request(HTTP_POST, "/api/tokens", "{\"label\":\"new\"}"));
	check_unauthorized(delete(t.id));

	present_session();
	check_only_token(&t, "kept");
}

/* ---- bearer tokens ------------------------------------------------------- */

ZTEST(routes_tokens, test_token_authenticates_until_deleted)
{
	struct token t = create("");
	struct token other = create("");

	present_bearer(t.full);
	zassert_equal(list(), HTTP_200_OK);

	/* A token may revoke itself. */
	zassert_equal(delete(t.id), HTTP_200_OK);
	check_unauthorized(list());

	present_bearer(other.full);
	zassert_equal(list(), HTTP_200_OK);
}

ZTEST(routes_tokens, test_token_survives_reload)
{
	struct token t = create("{\"label\":\"backup\"}");

	reload_tokens();
	check_only_token(&t, "backup");
	present_bearer(t.full);
	zassert_equal(list(), HTTP_200_OK);
}

ZTEST(routes_tokens, test_deleted_token_stays_deleted_after_reload)
{
	struct token t = create("");

	zassert_equal(delete(t.id), HTTP_200_OK);
	reload_tokens();
	zassert_equal(list(), HTTP_200_OK);
	zassert_str_equal(reply, "[]");
	present_bearer(t.full);
	check_unauthorized(list());
}

ZTEST(routes_tokens, test_secret_is_not_stored)
{
	struct token t = create("");
	int used = 0;

	ARRAY_FOR_EACH(store, i) {
		used += store[i].len > 0;
		zassert_is_null(strstr(store[i].value, secret_of(&t)));
	}
	zassert_true(used > 0);
}

ZTEST(routes_tokens, test_wrong_token)
{
	struct token a = create("");
	struct token b = create("");
	char wrong[sizeof(a.full) + 1];
	char *last = wrong + strlen(a.full) - 1;

	/* Last character of the secret changed. */
	strcpy(wrong, a.full);
	*last = (*last == '0') ? '1' : '0';
	present_bearer(wrong);
	check_unauthorized(list());

	/* Truncated by one, then to the id with and without its dot. */
	*last = '\0';
	present_bearer(wrong);
	check_unauthorized(list());
	wrong[ID_LEN + 1] = '\0';
	present_bearer(wrong);
	check_unauthorized(list());
	present_bearer(a.id);
	check_unauthorized(list());

	/* One character too many. */
	snprintf(wrong, sizeof(wrong), "%s0", a.full);
	present_bearer(wrong);
	check_unauthorized(list());

	/* The id of one token with the secret of another. */
	snprintf(wrong, sizeof(wrong), "%s.%s", a.id, secret_of(&b));
	present_bearer(wrong);
	check_unauthorized(list());
}

ZTEST(routes_tokens, test_malformed_authorization)
{
	static const char *const formats[] = {
		"%s", "Bearer%s", "Basic %s", "Digest %s", "Bearer id=%s",
	};
	static const char *const values[] = { "", "Bearer", "Bearer ", "Bearer .", "Bearer dummy" };
	struct token t = create("");
	char authorization[160];

	ARRAY_FOR_EACH(formats, i) {
		snprintf(authorization, sizeof(authorization), formats[i], t.full);
		present(NULL, authorization);
		check_unauthorized(list());
	}
	ARRAY_FOR_EACH(values, i) {
		present(NULL, values[i]);
		check_unauthorized(list());
	}
}

/* ---- session cookie ------------------------------------------------------ */

ZTEST(routes_tokens, test_session_cookie)
{
	char cookie[160];

	snprintf(cookie, sizeof(cookie), "theme=dark; session=%s", session);
	present(cookie, NULL);
	zassert_equal(list(), HTTP_200_OK);

	/* The same value under another name is not a session. */
	snprintf(cookie, sizeof(cookie), "theme=%s", session);
	present(cookie, NULL);
	check_unauthorized(list());

	/* Truncated by one. */
	snprintf(cookie, sizeof(cookie), "session=%.*s", SESSION_ID_HEX_LEN - 1, session);
	present(cookie, NULL);
	check_unauthorized(list());

	session_destroy(session);
	present_session();
	check_unauthorized(list());
}

ZTEST(routes_tokens, test_session_lasts_24_hours_from_last_use)
{
	k_sleep(K_HOURS(23));
	zassert_equal(list(), HTTP_200_OK);
	k_sleep(K_HOURS(23));
	zassert_equal(list(), HTTP_200_OK);
	k_sleep(K_HOURS(25));
	check_unauthorized(list());
}

ZTEST(routes_tokens, test_token_with_stale_cookie)
{
	struct token t = create("");
	char authorization[160];

	session_destroy(session);
	snprintf(authorization, sizeof(authorization), "Bearer %s", t.full);
	present("session=stale", authorization);
	zassert_equal(list(), HTTP_200_OK);
}

ZTEST_SUITE(routes_tokens, NULL, init, before, after, NULL);
