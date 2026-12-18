#ifndef HTTP_COOKIE_H
#define HTTP_COOKIE_H

#include <stddef.h>

/**
 * Find a cookie value in a Cookie header value ("a=1; b=2").
 * @return 0 and the NUL-terminated value in out, -ENOENT if absent,
 *         -ENOMEM if the value does not fit in out_len.
 */
int http_cookie_find(const char *cookie, const char *name, char *out, size_t out_len);

#endif /* HTTP_COOKIE_H */
