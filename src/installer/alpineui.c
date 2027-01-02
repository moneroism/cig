/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* alpineui.c - Alpine Linux's programs under Components: well-known ones by category (alpine-popular)
 * and, when asked for, its whole index (fetched and checked by cigbuild alpine --index).
 * Alpine's builds, not compiled here: marked as such everywhere (docs/alpine.md). */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alpineui.h"
#include "sys.h"
#include "ui.h"

#define TITLE "Alpine packages"
#define ALPINE_VAR WORKDIR "/alpine-var"   /* the installer's own CIG_VAR for the index */

static const char *keys_dir(const struct state *s, char *buf, size_t n)
{
	const char *k = getenv("CIG_ALPINE_KEYS");
	if (k && *k)
		return k;
	snprintf(buf, n, "%s/keys/alpine", s->share);
	return buf;
}

bool alpine_keys(const struct state *s)
{
	char buf[4200];
	DIR *d = opendir(keys_dir(s, buf, sizeof(buf)));
	struct dirent *e;
	bool any = false;
	while (d && !any && (e = readdir(d)))
		any = e->d_name[0] != '.';
	if (d)
		closedir(d);
	return any;
}

bool alpine_name_ok(const char *name)
{
	if (!*name || *name == '-' || *name == '.' || strlen(name) > 100)
		return false;
	for (const char *c = name; *c; c++)
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
		      strchr("+._-", *c)))
			return false;
	return true;
}

char *alpine_value(const struct state *s)
{
	if (s->alpine && *s->alpine)
		return xasprintf("prebuilt by Alpine:%s", s->alpine);
	return xstrdup(alpine_keys(s) ? "none" : "none (no Alpine key on this medium)");
}

/* a part of another package (documentation, headers, ...), or one cig has a recipe for */
static bool skipped(const struct state *s, const char *name)
{
	static const char *const ends[] = { "-doc", "-dev", "-dbg", "-pyc", "-lang", "-openrc", "-completion" };
	size_t n = strlen(name);
	for (size_t i = 0; i < sizeof(ends) / sizeof(*ends); i++) {
		size_t l = strlen(ends[i]);
		if (n > l && !strcmp(name + n - l, ends[i]))
			return true;
	}
	char *r = xasprintf("%s/packages/%s/recipe", s->share, name);
	bool cig = file_exists(r);
	free(r);
	return cig;
}

bool alpine_chosen(const struct state *s, const char *name)
{
	if (!s->alpine)
		return false;
	char *hay = xasprintf(" %s ", s->alpine), *needle = xasprintf(" %s ", name);
	bool hit = strstr(hay, needle) != NULL;
	free(hay);
	free(needle);
	return hit;
}

void alpine_choose(struct state *s, const char *name, bool on)
{
	if (alpine_chosen(s, name) == on)
		return;
	char *old = s->alpine ? s->alpine : xstrdup(""), *list = NULL, *save = NULL;
	if (on) {
		list = xasprintf("%s %s", old, name);
	} else {
		list = xstrdup("");
		for (char *w = strtok_r(old, " ", &save); w; w = strtok_r(NULL, " ", &save))
			if (strcmp(w, name)) {
				char *l = xasprintf("%s %s", list, w);
				free(list);
				list = l;
			}
	}
	free(old);
	s->alpine = list;
}

/* <share>/alpine-popular: "<category>|<package>|<description>" per line. None without Alpine's key */
int alpine_popular(const struct state *s, struct program **out)
{
	char *f = xasprintf("%s/alpine-popular", s->share), *text = alpine_keys(s) ? read_text(f) : NULL, *save = NULL;
	struct program *v = NULL;
	int n = 0;
	for (char *l = text ? strtok_r(text, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
		char *name = strchr(l, '|'), *desc = name ? strchr(name + 1, '|') : NULL;
		if (*l == '#' || !desc)
			continue;
		*name++ = '\0';
		*desc++ = '\0';
		if (!alpine_name_ok(name) || skipped(s, name))   /* cig has a recipe for it by now */
			continue;
		struct program *nv = realloc(v, (size_t)(n + 1) * sizeof(*v));
		if (!nv)
			exit(1);
		v = nv;
		v[n].group = l;   /* the text stays allocated: the entries point into it */
		v[n].name = name;
		v[n++].desc = desc;
	}
	free(f);
	if (!n)   /* no entry points into it */
		free(text);
	*out = v;
	return n;
}

/* every package in the checked indexes (ALPINE_VAR/alpine/<branch>/<repo>/APKINDEX) */
static int load_index(const struct state *s, struct program **out)
{
	int n = 0, cap = 0;
	struct program *v = NULL;
	char *top = xasprintf("%s/alpine", ALPINE_VAR);
	DIR *b = opendir(top);
	struct dirent *be, *re;
	while (b && (be = readdir(b))) {
		if (be->d_name[0] == '.')
			continue;
		char *bd = xasprintf("%s/%s", top, be->d_name);
		DIR *r = opendir(bd);
		while (r && (re = readdir(r))) {
			if (re->d_name[0] == '.')
				continue;
			char *f = xasprintf("%s/%s/APKINDEX", bd, re->d_name), *text = read_text(f);
			char *group = xasprintf("All of Alpine %s: %s", be->d_name, re->d_name);
			int first = n;
			free(f);
			/* records of "X:value" lines, a blank line between them; the text stays allocated:
			 * the entries point into it */
			for (char *rec = text, *next; rec && *rec; rec = next) {
				next = strstr(rec, "\n\n");
				if (next)
					*next = 0, next += 2;
				char *P = NULL, *V = "", *T = "";
				long I = -1;
				for (char *l = rec, *e; l; l = e) {
					e = strchr(l, '\n');
					if (e)
						*e++ = 0;
					if (!strncmp(l, "P:", 2))
						P = l + 2;
					else if (!strncmp(l, "V:", 2))
						V = l + 2;
					else if (!strncmp(l, "T:", 2))
						T = l + 2;
					else if (!strncmp(l, "I:", 2))
						I = atol(l + 2);
				}
				if (!P || !alpine_name_ok(P) || skipped(s, P))
					continue;
				if (n == cap) {
					cap = cap ? cap * 2 : 4096;
					struct program *nv = realloc(v, (size_t)cap * sizeof(*v));
					if (!nv)
						exit(1);
					v = nv;
				}
				char *size = I < 0 ? xstrdup("") : I >= 1048576 ? xasprintf("%.1f MiB", (double)I / 1048576)
				                                                : xasprintf("%ld KiB", (I + 1023) / 1024);
				v[n].name = P;
				v[n].group = group;
				v[n].desc = xasprintf("%9s  %s (%s)", size, T, V);
				free(size);
				n++;
			}
			if (n == first) {   /* none of them points into it */
				free(text);
				free(group);
			}
		}
		if (r)
			closedir(r);
		free(bd);
	}
	if (b)
		closedir(b);
	free(top);
	*out = v;
	return n;
}

/* Alpine's whole index, read once; -1: not to be had now (said), or cancelled */
int alpine_all(const struct state *s, struct program **out)
{
	static struct program *all;
	static int nall = -1;
	if (nall < 0) {
		ui_wait(TITLE, "Fetching Alpine's package list and checking its signature...\n\nEsc: cancel");
		char *var = xasprintf("CIG_VAR=%s", ALPINE_VAR);
		char *argv[] = { "env", var, s->cigbuild, "alpine", "--index", NULL };
		run_stop = ui_esc_pressed;
		int st = run(argv);
		run_stop = NULL;
		free(var);
		if (st == RUN_STOPPED)
			return -1;
		if (st != 0) {
			ui_msg(TITLE, "Alpine's package list could not be fetched or checked (see the install log). It needs a "
			              "network connection.");
			return -1;
		}
		nall = load_index(s, &all);
	}
	*out = all;
	return nall;
}
