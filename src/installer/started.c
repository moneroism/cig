/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * started.c - "the system that starts now" is what the firmware's boot order says, not the first one
 * in the menu: with Windows and two Linux systems that would be the wrong one. A boot entry names a partition
 * and a file; the menu's entries do too. Both are only text and bytes from elsewhere here.
 */
#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "started.h"
#include "sys.h"
#include "../efi/efi.h"

struct option {
	char desc[128], file[256], guid[37];   /* file: with slashes; "" = none named */
};

/* UCS-2 to plain text (others become '?'), at most max bytes; the bytes read, 0: no end found */
static size_t text(const unsigned char *p, size_t max, char *out, size_t n)
{
	size_t o = 0;
	for (size_t i = 0; i + 1 < max; i += 2) {
		unsigned c = p[i] | (unsigned)p[i + 1] << 8;
		if (o + 1 < n)
			out[o++] = !c ? '\0' : c == '\\' ? '/' : c >= 32 && c < 127 ? (char)c : '?';
		if (!c) {
			out[o < n ? o : n - 1] = '\0';
			return i + 2;
		}
	}
	return 0;
}

/* an active entry for a file on a GPT partition */
static bool parse(const unsigned char *b, size_t n, struct option *o)
{
	memset(o, 0, sizeof(*o));
	if (n < 12 || !(b[4] & 1))   /* efivarfs' attributes, the entry's own, the path's length, the name */
		return false;
	size_t at = 10 + text(b + 10, n - 10, o->desc, sizeof(o->desc)), end = at + (b[8] | (size_t)b[9] << 8);
	if (at == 10)
		return false;
	if (end > n)
		end = n;
	while (at + 4 <= end) {
		size_t len = b[at + 2] | (size_t)b[at + 3] << 8;
		if (len < 4 || len > end - at || b[at] == 0x7f)
			break;
		if (b[at] == 4 && b[at + 1] == 1 && len >= 42 && b[at + 41] == 2)
			efi_guid_text(b + at + 24, o->guid);
		else if (b[at] == 4 && b[at + 1] == 4 && !*o->file)
			text(b + at + 4, len - 4, o->file, sizeof(o->file));
		at += len;
	}
	return *o->guid;
}

struct entry {
	const char *name, *where, *path;   /* in limine.conf, not ended: up to the ends below */
	size_t nl, wl, pl;
	bool firmware;                     /* started by the firmware's own entry: path is that one's name */
};

/* the next entry smoke wrote, from *at on; the new cig's are left out */
static bool next(const char **at, struct entry *e)
{
	bool have = false;
	for (const char *l = *at; *l; ) {
		size_t n = strcspn(l, "\n"), s = strspn(l, " \t");
		const char *t = l + s;
		if (*l == '/') {
			e->name = l + 1;
			e->nl = n - 1;
			have = !(e->nl >= 3 && !strncmp(e->name, "cig", 3) && (e->nl == 3 || e->name[3] == ','));
		} else if (have && s < n && (!strncmp(t, "path: ", 6) || !strncmp(t, "entry: ", 7))) {
			e->firmware = *t == 'e';
			t += e->firmware ? 7 : 6;
			e->where = e->path = t;
			e->wl = 0;
			e->pl = (size_t)(l + n - t);
			const char *c = e->firmware ? NULL : memchr(t, ':', e->pl);
			if (c) {
				e->wl = (size_t)(c - t);
				e->pl -= e->wl + 1;
				e->path = c + 1;
			}
			if (e->firmware || c) {
				*at = l + n;
				return true;
			}
		}
		l += n + (l[n] == '\n');
	}
	return false;
}

static bool same(const char *a, size_t n, const char *b)
{
	return strlen(b) == n && !strncasecmp(a, b, n);
}

/* /EFI/ubuntu/shimx64.efi: the length of /EFI/ubuntu/, 0 when there is none */
static size_t folder(const char *p, size_t n)
{
	size_t slash = 0, last = 0;
	for (size_t i = 0; i < n; i++)
		if (p[i] == '/') {
			slash++;
			last = i + 1;
		}
	return slash >= 3 ? last : 0;
}

char *started_entry(const char *conf, const unsigned char *opt, size_t n, const char *own)
{
	struct option o;
	struct entry e;
	char *best = NULL;
	int rank = 0;
	if (!parse(opt, n, &o))
		return NULL;
	char *guid = xasprintf("guid(%s)", o.guid);
	/* no file of its own: whatever the partition starts by itself */
	bool any = !*o.file || !strcasecmp(o.file, "/EFI/BOOT/BOOTX64.EFI");
	for (const char *at = conf; next(&at, &e); ) {
		int r = 0;
		if (e.firmware) {
			r = same(e.path, e.pl, o.desc) ? 4 : 0;
		} else if (same(e.where, e.wl, guid) || (same(e.where, e.wl, "boot()") && !strcasecmp(own, o.guid))) {
			size_t f = folder(e.path, e.pl);
			r = same(e.path, e.pl, o.file) ? 3
			    : f && f == folder(o.file, strlen(o.file)) && !strncasecmp(e.path, o.file, f) ? 2 : any;
		}
		if (r > rank) {
			rank = r;
			free(best);
			best = xasprintf("%.*s", (int)e.nl, e.name);
		}
	}
	free(guid);
	return best;
}

char *started_guess(const char *conf, const char *table)
{
	struct entry e;
	char *first = NULL, *lower = table ? xstrdup(table) : NULL;
	for (char *c = lower; c && *c; c++)
		*c = (char)tolower((unsigned char)*c);
	for (const char *at = conf; next(&at, &e); ) {
		char *g = NULL;
		bool here = same(e.where, e.wl, "boot()");
		if (e.wl == 42 && !strncmp(e.where, "guid(", 5)) {
			g = xasprintf("%.36s", e.where + 5);
			for (char *c = g; *c; c++)
				*c = (char)tolower((unsigned char)*c);
			here |= lower && strstr(lower, g);
			free(g);
		}
		if (here || !first) {
			free(first);
			first = xasprintf("%.*s", (int)e.nl, e.name);
		}
		if (here)
			break;
	}
	free(lower);
	return first;
}
