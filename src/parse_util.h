#ifndef PARSE_UTIL_H
#define PARSE_UTIL_H

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/**
 * Parse a non-negative decimal integer from the start of a form value,
 * clamping values above max to max.
 * The number must end the string or be followed by '&', "\r\n" or "\n".
 * @return true and *out set on success, false for empty, non-numeric,
 *         negative or trailing-junk input.
 */
static inline bool parse_uint_form(const char *s, long max, long *out)
{
	char *end;

	errno = 0;
	long v = strtol(s, &end, 10);

	if (end == s || (errno != 0 && errno != ERANGE) || v < 0) {
		return false;
	}
	if (*end != '\0' && *end != '&' && strcmp(end, "\n") != 0 && strcmp(end, "\r\n") != 0) {
		return false;
	}
	*out = v > max ? max : v;
	return true;
}

#endif /* PARSE_UTIL_H */
