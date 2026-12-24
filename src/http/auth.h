/*
 * Authentication helpers for the web server.
 */

#ifndef TANK_HTTP_AUTH_H_
#define TANK_HTTP_AUTH_H_

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>

#include <zephyr/net/http/server.h>

/* Unified auth gate: valid session cookie OR bearer API token. 0 if authenticated. */
int http_check_auth(struct http_client_ctx *client);

/* Extract a cookie value by name into out (NUL-terminated). 0 / -ENOENT / -ENOMEM. */
int http_get_cookie(struct http_client_ctx *client, const char *name, char *out, size_t out_len);

/* 401 JSON for API endpoints (no WWW-Authenticate, so no browser popup). */
void http_send_auth_required_response(struct http_response_ctx *response_ctx);

/* The same status on the current HTTP/2 stream, for a client about to be closed. */
void http_send_auth_required_h2(struct http_client_ctx *client);

/* 302 redirect to /login for HTML page requests. */
void http_send_login_redirect(struct http_response_ctx *response_ctx);

enum { HTTP_BODY_START = 1, HTTP_BODY_MORE };

/*
 * Turn down a request without a login. What it sent is dropped, never kept.
 *
 * HTTP/1.1: the client gets its 401 when its body is complete, because closing
 * a connection that is still sending can lose the answer. Until then the
 * resource is free for others. A client on HTTP/2 could use an open stream to
 * release a resource that someone else holds, so it gets a 401 and is closed.
 */
static inline int http_body_refuse(struct http_client_ctx *client, enum http_data_status status,
				   struct http_response_ctx *response_ctx,
				   struct http_resource_detail_dynamic *detail)
{
	if (status == HTTP_SERVER_DATA_FINAL) {
		http_send_auth_required_response(response_ctx);
		if (detail->holder == client) {
			/* Zephyr keeps it if an HTTP/2 response ends the stream. */
			detail->holder = NULL;
		}
		return 0;
	}

	if (client->current_stream != NULL) {
		http_send_auth_required_h2(client);
		return -EACCES;
	}

	detail->holder = NULL;
	return 0;
}

/*
 * For a handler that keeps a request body across callbacks: call first, every
 * time. Zephyr 4.3.0 locks a resource per connection, not per HTTP/2 stream; it
 * can release it with a body still open, passes DATA without checking it, and
 * sends ABORTED to whoever holds it at close. So *owner tracks whose body *len
 * belongs to. Headers come only with a request's first callback.
 *
 * detail is the handler's own resource, or NULL if it needs no login. The login
 * is checked when a request starts, and again when its body is complete: it may
 * have ended in between.
 *
 * Returns HTTP_BODY_START (new request, *len is 0) or HTTP_BODY_MORE (its next
 * chunk); 0 when the handler has nothing to do; otherwise a negative errno for
 * the handler to return, which makes the server close the connection.
 */
static inline int http_body_gate(struct http_client_ctx *client, enum http_data_status status,
				 const struct http_request_ctx *request_ctx,
				 struct http_response_ctx *response_ctx,
				 struct http_resource_detail_dynamic *detail,
				 struct http_client_ctx **owner, size_t *len)
{
	if (status == HTTP_SERVER_DATA_ABORTED) {
		if (*owner == client) {
			*owner = NULL;
			*len = 0;
		}
		return 0;
	}

	if (request_ctx->headers_status == HTTP_HEADER_STATUS_NONE) {
		if (*owner != client) {
			/* On HTTP/1.1, only the rest of a refused body gets here. */
			if (detail != NULL && client->current_stream == NULL) {
				return http_body_refuse(client, status, response_ctx, detail);
			}
			return -EBUSY;
		}
		if (status == HTTP_SERVER_DATA_FINAL) {
			*owner = NULL;
			if (detail != NULL && http_check_auth(client) != 0) {
				return http_body_refuse(client, status, response_ctx, detail);
			}
		}
		return HTTP_BODY_MORE;
	}

	if (detail != NULL && http_check_auth(client) != 0) {
		if (*owner == client) {
			*owner = NULL;
		}
		return http_body_refuse(client, status, response_ctx, detail);
	}

	if (status != HTTP_SERVER_DATA_FINAL) {
		/* One open body per connection: no second HTTP/2 stream alongside.
		 * On HTTP/1.1, *owner left this slot and got no ABORTED.
		 */
		if (*owner == client && client->current_stream != NULL) {
			return -EBUSY;
		}
		/* An HTTP/1.1 Upgrade: h2c request repeats its headers per segment. */
		client->header_capture_ctx.status = HTTP_HEADER_STATUS_NONE;
	}

	*owner = status == HTTP_SERVER_DATA_FINAL ? NULL : client;
	*len = 0;
	return HTTP_BODY_START;
}

#endif /* TANK_HTTP_AUTH_H_ */
