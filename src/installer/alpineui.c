/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* alpineui.c - the "Alpine packages" section: a word is searched in Alpine Linux's index
 * (fetched and checked by cigbuild alpine --index), the matches are ticked in a catalog.
 * Alpine's builds, not compiled here: marked as such everywhere (docs/alpine.md). */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alpineui.h"
#include "sys.h"
#include "ui.h"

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

/* <share>/alpine-featured: "<category> <package> <description>" per line. None without Alpine's key */
int alpine_featured(const struct state *s, struct featured **out)
{
	char *f = xasprintf("%s/alpine-featured", s->share), *text = alpine_keys(s) ? read_text(f) : NULL, *save = NULL;
	struct featured *v = NULL;
	int n = 0;
	for (char *l = text ? strtok_r(text, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
		char *name = strchr(l, ' '), *desc = name ? strchr(name + 1, ' ') : NULL;
		if (*l == '#' || !desc)
			continue;
		*name++ = '\0';
		*desc++ = '\0';
		if (!alpine_name_ok(name) || skipped(s, name))   /* cig has a recipe for it by now */
			continue;
		struct featured *nv = realloc(v, (size_t)(n + 1) * sizeof(*v));
		if (!nv)
			exit(1);
		v = nv;
		v[n].group = l;   /* the text stays allocated: the entries point into it */
		v[n].name = name;
		v[n++].desc = xasprintf("   alpine  %s", desc);
	}
	free(f);
	*out = v;
	return n;
}

/* case-insensitive substring */
static bool has(const char *s, const char *w)
{
	size_t n = strlen(w);
	for (; *s; s++) {
		size_t i = 0;
		while (i < n && s[i] && (s[i] | 0x20) == (w[i] | 0x20))
			i++;
		if (i == n)
			return true;
	}
	return !n;
}

struct apk { char *name, *group, *desc; };

/* every package in the checked indexes (ALPINE_VAR/alpine/<branch>/<repo>/APKINDEX) */
static int load_index(const struct state *s, struct apk **out)
{
	int n = 0, cap = 0;
	struct apk *v = NULL;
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
			char *group = xasprintf("Alpine %s %s (prebuilt by Alpine, not compiled here)", be->d_name, re->d_name);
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
					struct apk *nv = realloc(v, (size_t)cap * sizeof(*v));
					if (!nv)
						exit(1);
					v = nv;
				}
				char *size = I < 0 ? xstrdup("") : I >= 1048576 ? xasprintf("%.1f MiB", (double)I / 1048576)
				                                                : xasprintf("%ld KiB", (I + 1023) / 1024);
				v[n].name = P;
				v[n].group = group;
				v[n].desc = xasprintf("%9s  alpine  %s (%s)", size, T, V);
				free(size);
				n++;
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

void alpine_screen(struct state *s)
{
	static struct apk *all;
	static int nall = -1;
	if (!alpine_keys(s)) {
		ui_msg("Alpine packages",
		       "No signing key of Alpine Linux is trusted on this medium (keys/alpine).\n\n"
		       "Alpine's packages are checked against its signed index; the owner adds Alpine's key "
		       "after checking it (docs/alpine.md).");
		return;
	}
	if (nall < 0) {
		ui_wait("Alpine packages", "Fetching Alpine's package list and checking its signature...\n\nEsc: cancel");
		char *var = xasprintf("CIG_VAR=%s", ALPINE_VAR);
		char *argv[] = { "env", var, s->cigbuild, "alpine", "--index", NULL };
		run_stop = ui_esc_pressed;
		int st = run(argv);
		run_stop = NULL;
		free(var);
		if (st == RUN_STOPPED)
			return;
		if (st != 0) {
			ui_msg("Alpine packages", "Alpine's package list could not be fetched or checked (see the install "
			                          "log). It needs a network connection.");
			return;
		}
		nall = load_index(s, &all);
	}
	char word[48] = "";
	for (;;) {
		char *prompt = xasprintf("Packages built by Alpine Linux, for programs cig has no recipe for. They are "
		                         "checked against Alpine's signed index and installed after cig's own packages; "
		                         "they need a network connection during the install.\n\nChosen: %s\n\n"
		                         "Search (a word in the name or description; empty: done):",
		                         s->alpine && *s->alpine ? s->alpine + 1 : "none");   /* " a b" */
		word[0] = '\0';
		bool go = ui_input("Alpine packages", prompt, word, sizeof(word), false);
		free(prompt);
		if (!go || !*word)
			return;
		/* the matches, and what is chosen already (so it can be unticked) */
		const char **names = xmalloc((size_t)(nall + 1) * sizeof(char *));
		const char **groups = xmalloc((size_t)(nall + 1) * sizeof(char *));
		const char **descs = xmalloc((size_t)(nall + 1) * sizeof(char *));
		bool *on = xmalloc((size_t)(nall + 1) * sizeof(bool));
		int m = 0;
		for (int i = 0; i < nall; i++) {
			bool c = alpine_chosen(s, all[i].name);
			if (!c && !has(all[i].name, word) && !has(all[i].desc, word))
				continue;
			names[m] = all[i].name;
			groups[m] = all[i].group;
			descs[m] = all[i].desc;
			on[m++] = c;
		}
		if (!m) {
			char *t = xasprintf("Nothing in Alpine's index matches \"%s\".", word);
			ui_msg("Alpine packages", t);
			free(t);
		} else {
			char *t = xasprintf("Matches for \"%s\" (cig's own packages are under Components)", word);
			ui_catalog("Alpine packages", t, groups, names, descs, on, NULL, m);
			free(t);
			char *list = xstrdup("");
			for (int i = 0; i < m; i++)   /* chosen ones always matched: the list is complete */
				if (on[i]) {
					char *l = xasprintf("%s %s", list, names[i]);
					free(list);
					list = l;
				}
			free(s->alpine);
			s->alpine = list;
		}
		free(names);
		free(groups);
		free(descs);
		free(on);
	}
}
