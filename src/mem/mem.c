/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"

static _Noreturn void fail(const char *why)
{
	fprintf(stderr, "!! %s\n", why);
	exit(1);
}

void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p)
		fail("out of memory");
	return p;
}

void *xmalloc(size_t n)
{
	return xrealloc(NULL, n);
}

char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	return memcpy(xmalloc(n), s, n);
}

/* head, then the formatted text, in new memory */
static char *format(const char *head, const char *fmt, va_list ap)
{
	va_list again;
	va_copy(again, ap);
	int n = vsnprintf(NULL, 0, fmt, again);
	va_end(again);
	if (n < 0)
		fail("formatting failed");
	size_t old = strlen(head);
	char *s = xmalloc(old + (size_t)n + 1);
	memcpy(s, head, old);
	vsnprintf(s + old, (size_t)n + 1, fmt, ap);
	return s;
}

char *xasprintf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	char *s = format("", fmt, ap);
	va_end(ap);
	return s;
}

void xappend(char **s, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	char *t = format(*s ? *s : "", fmt, ap);   /* the text may point into *s: freed after it */
	va_end(ap);
	free(*s);
	*s = t;
}
