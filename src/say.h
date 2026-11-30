/*
 * snprintf into a buffer, cut short if it's too long (a path or a message is, now and then: what's shown or kept is
 * then the start of it). GCC's -Wformat-truncation, which clang has no copy of, looks at the calls whose result isn't
 * used and whose strings it knows the sizes of (an array's, or the one a path was just made in): a copy of a bigger
 * array into a smaller, or a path and a name after it in a buffer that a long path fills. They're errors with
 * -Werror, as CI has it. These go through vsnprintf, whose arguments it doesn't follow, and say whether it all fit.
 */
#ifndef BLUE_SAY_H
#define BLUE_SAY_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>

static inline __attribute__((format(printf, 3, 4))) bool say(char *out, size_t size, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(out, size, fmt, ap);
	va_end(ap);
	return n >= 0 && (size_t)n < size;
}

#endif
