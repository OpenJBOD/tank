#include <errno.h>
#include <string.h>

#include "http/cookie.h"

int http_cookie_find(const char *cookie, const char *name, char *out, size_t out_len)
{
	size_t name_len = strlen(name);

	/* Cookie: name1=value1; name2=value2 */
	for (const char *p = cookie; p && *p;) {
		while (*p == ' ') {
			p++;
		}
		if (strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
			const char *v = p + name_len + 1;
			const char *end = strchr(v, ';');
			size_t vlen = end ? (size_t)(end - v) : strlen(v);

			if (vlen >= out_len) {
				return -ENOMEM;
			}
			memcpy(out, v, vlen);
			out[vlen] = '\0';
			return 0;
		}
		const char *semi = strchr(p, ';');

		p = semi ? semi + 1 : NULL;
	}
	return -ENOENT;
}
