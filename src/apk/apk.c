/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* apk.c - Alpine's package list (apk.h) */
#include <stdlib.h>
#include <string.h>

#include "../mem/mem.h"
#include "apk.h"

/* records of "X:value" lines, a blank line between them */
bool apk_next(char **text, struct apk *a)
{
	for (char *rec = *text, *next; rec && *rec; rec = next) {
		next = strstr(rec, "\n\n");
		if (next) {
			*next = '\0';
			next += 2;
		}
		*a = (struct apk){ NULL, rec + strlen(rec), rec + strlen(rec), -1 };   /* "": not given */
		for (char *l = rec, *e; l; l = e) {
			e = strchr(l, '\n');
			if (e)
				*e++ = '\0';
			if (!strncmp(l, "P:", 2))
				a->name = l + 2;
			else if (!strncmp(l, "V:", 2))
				a->version = l + 2;
			else if (!strncmp(l, "T:", 2))
				a->what = l + 2;
			else if (!strncmp(l, "I:", 2))
				a->size = atol(l + 2);
		}
		*text = next;
		if (a->name)
			return true;
	}
	return false;
}

bool apk_part(const char *name)
{
	static const char *const ends[] = { "-doc", "-dev", "-dbg", "-pyc", "-lang", "-openrc", "-completion" };
	size_t n = strlen(name);
	for (size_t i = 0; i < sizeof(ends) / sizeof(*ends); i++) {
		size_t l = strlen(ends[i]);
		if (n > l && !strcmp(name + n - l, ends[i]))
			return true;
	}
	return false;
}

char *apk_size(long size)
{
	return size < 0 ? xstrdup("") : size >= 1048576 ? xasprintf("%.1f MiB", (double)size / 1048576)
	                                                 : xasprintf("%ld KiB", (size + 1023) / 1024);
}
