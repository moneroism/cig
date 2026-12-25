/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* fwlog.c - which firmware files each driver loaded, which packages' setup failed (fwlog.h) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fwlog.h"

#define MARK ": Loaded FW: "

bool word_in(const char *list, const char *word)
{
	size_t l = strlen(word);
	for (const char *p = list; l && (p = strstr(p, word)); p += l)
		if ((p == list || p[-1] == ' ') && (p[l] == ' ' || !p[l]))
			return true;
	return false;
}

static void add_word(char **list, const char *word)
{
	if (word_in(*list, word))
		return;
	char *n = xasprintf("%s%s%s", *list, **list ? " " : "", word);
	free(*list);
	*list = n;
}

static bool same_module(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if ((*a == '-' ? '_' : *a) != (*b == '-' ? '_' : *b))
			return false;
	return *a == *b;
}

/* the driver in "[    3.141592] iwlwifi 0000:00:14.3" (malloc); "" when the line names none */
static char *line_driver(const char *line, const char *mark)
{
	const char *b = line, *e = mark, *close;
	if (*b == '[' && (close = memchr(b, ']', (size_t)(e - b))))
		for (b = close + 1; b < e && *b == ' ';)
			b++;
	if (b < e && *b == '(')   /* "(NULL device *)" */
		return xstrdup("");
	while (e > b && e[-1] != ' ')   /* the device's name */
		e--;
	while (e > b && e[-1] == ' ')
		e--;
	return xasprintf("%.*s", (int)(e - b), b);
}

void fwlog_keep(struct drv **dvp, int *np, const char *log, char *(*module_of)(const char *driver))
{
	int n0 = *np;
	const char *m = log ? strstr(log, MARK) : NULL;
	for (int i = 0; i < n0; i++) {
		struct drv *d = &(*dvp)[i];
		d->loaded = m ? 0 : -1;
		d->nreq = 0;
		for (const char *p = d->files; *p; p += strspn(p, " ")) {
			d->nreq++;
			p += strcspn(p, " ");
		}
	}
	if (!m)
		return;

	/* the kernel's buffer is a ring: without its first line, lines are missing, and a file that
	 * is not in the log may still have been loaded */
	bool whole = strstr(log, "Linux version ") != NULL;
	char **kept = xmalloc((size_t)(n0 + 1) * sizeof(*kept));
	for (int i = 0; i < n0; i++)
		kept[i] = xstrdup("");
	for (; m; m = strstr(m, MARK)) {
		const char *line = m;
		while (line > log && line[-1] != '\n')
			line--;
		char *drv = line_driver(line, m);
		m += sizeof(MARK) - 1;
		char *file = xasprintf("%.*s", (int)strcspn(m, ", \n"), m);
		bool named = false;
		for (int i = 0; i < n0; i++)
			if (word_in((*dvp)[i].files, file)) {
				add_word(&kept[i], file);
				named = true;
			}
		/* never CPU microcode */
		if (!named && *file && *drv && strncmp(file, "intel-ucode/", 12) && strncmp(file, "amd-ucode/", 10)) {
			char *mod = module_of ? module_of(drv) : NULL;
			const char *name = mod ? mod : drv;
			int i = 0;
			while (i < *np && !same_module((*dvp)[i].name, name))
				i++;
			if (i == *np) {
				struct drv *r = realloc(*dvp, (size_t)(*np + 1) * sizeof(*r));
				char **k = realloc(kept, (size_t)(*np + 1) * sizeof(*k));
				if (!r || !k)
					exit(1);
				*dvp = r;
				kept = k;
				memset(&r[i], 0, sizeof(r[i]));
				snprintf(r[i].name, sizeof(r[i].name), "%s", name);
				r[i].files = xstrdup("");
				r[i].on = true;
				kept[i] = xstrdup("");
				(*np)++;
			}
			if (!word_in(kept[i], file))
				(*dvp)[i].nreq++;
			add_word(&kept[i], file);
			free(mod);
		}
		free(file);
		free(drv);
	}
	for (int i = 0; i < *np; i++) {
		struct drv *d = &(*dvp)[i];
		if (*kept[i]) {
			for (const char *p = kept[i]; *p; p += strspn(p, " ")) {
				d->loaded++;
				p += strcspn(p, " ");
			}
			if (!whole) {   /* the files it names stay too */
				char *sv = NULL;
				for (char *f = strtok_r(d->files, " ", &sv); f; f = strtok_r(NULL, " ", &sv))
					add_word(&kept[i], f);
			}
			free(d->files);
			d->files = kept[i];
		} else if (!whole) {
			free(kept[i]);
			d->loaded = -1;
		} else {   /* a driver that loaded nothing needs nothing: off (it can be checked) */
			free(kept[i]);
			d->on = false;
		}
	}
	free(kept);
}

char *setup_failed(const char *log)
{
	static const char end[] = ": setup failed";
	char *list = xstrdup("");
	for (const char *l = log; l && *l;) {
		size_t len = strcspn(l, "\n"), el = sizeof(end) - 1;
		if (len > 5 + el && !strncmp(l, "   ! ", 5) && !strncmp(l + len - el, end, el)) {
			char *name = xasprintf("%.*s", (int)(len - 5 - el), l + 5);
			if (!strchr(name, ' '))
				add_word(&list, name);
			free(name);
		}
		l += len + (l[len] == '\n');
	}
	return list;
}
