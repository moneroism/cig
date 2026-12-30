/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* takeover.c - one library from Alpine and from cig. A command-line program from Alpine brings the
 * libraries this system lacks along (alpine-xz-libs, for ffmpeg). When cig's own package with the
 * same library comes in later, or at the same time, it takes over: the links lead to cig's, what
 * needed Alpine's package needs cig's, and Alpine's goes. Only if nothing of it is lost and no
 * library becomes older. */
#define _GNU_SOURCE   /* strverscmp */
#include <stdlib.h>
#include <string.h>

#include "smoke.h"

/* usr/lib/<lib>.so.<version>: where the version starts, or 0 */
static size_t so_version(const char *p)
{
	const char *so;
	if (!starts_with(p, "usr/lib/") || strchr(p + 8, '/') || !(so = strstr(p, ".so.")) || !so[4])
		return 0;
	return (size_t)(so - p) + 4;
}

/* the line in text that starts with the first n characters of p and has the highest version there;
 * whole: that is exactly p. NULL: none */
static char *in_text(const char *text, const char *p, size_t n, bool whole)
{
	char *best = NULL, *start = xasprintf("%.*s", (int)n, p);
	for (const char *l = text; (l = strstr(l, start)); l += n) {
		if (l != text && l[-1] != '\n')
			continue;
		char *line = xasprintf("%.*s", (int)strcspn(l, "\n"), l);
		if (whole ? !strcmp(line, p) : !best || strverscmp(line + n, best + n) > 0) {
			free(best);
			best = line;
		} else {
			free(line);
		}
	}
	free(start);
	return best;
}

/* a: a package from Alpine and its files; b: one of cig's, text: its files, one on each line.
 * Every file of a must be in b. Only the library itself, behind the links that programs name, may
 * have another version in its name (liblzma.so.5 is in both, liblzma.so.5.8.4 is .5.8.5 there) */
bool takes_over(const char *a, const struct strv *files, const char *b, const char *text)
{
	size_t libs = 0;
	if (!starts_with(a, "alpine-") || starts_with(a, "alpine-app-") || starts_with(b, "alpine-") || !text)
		return false;
	for (size_t i = 0; i < files->n; i++) {
		const char *p = files->v[i];
		size_t n = so_version(p);
		char *same = in_text(text, p, strlen(p), true);
		bool there = same != NULL;
		free(same);
		if (!n) {
			if (!there)
				return false;
			continue;
		}
		libs++;
		char *newest = in_text(text, p, n, false);
		bool older = !newest || strverscmp(newest + n, p + n) < 0, link = false;
		free(newest);
		for (size_t j = 0; j < files->n && !there && !link; j++)   /* a shorter name leads to it */
			link = starts_with(p, files->v[j]) && p[strlen(files->v[j])] == '.' && so_version(files->v[j]) == n;
		if (older || (!there && !link))
			return false;
	}
	return libs > 0;
}

static char *installed_files(const struct inv_ent *e)
{
	char *f = xasprintf("%s/%s/%s/.meta/FILES", PKGROOT, e->name, e->folder), *text = read_file(f);
	free(f);
	return text;
}

/* the installed package of cig's that has everything a (a package from Alpine, these files) has */
char *taken_by(const char *a, const struct strv *files)
{
	char *by = NULL;
	for (size_t i = 0; i < files->n && !by && starts_with(a, "alpine-"); i++) {
		if (!so_version(files->v[i]))
			continue;
		char *at = xasprintf("%s/%s", ROOT, files->v[i]), *o = link_owner(at);
		const struct inv_ent *e = o ? inv_get(o) : NULL;
		char *text = e ? installed_files(e) : NULL;
		if (text && takes_over(a, files, o, text))
			by = xstrdup(o);
		free(at); free(o); free(text);
	}
	return by;
}

/* the same for a package that is not installed: its package file is read */
char *taken_by_installed(const char *a)
{
	struct strv files = { 0 };
	char *by = NULL;
	if (!starts_with(a, "alpine-") || starts_with(a, "alpine-app-") || inv_get(a))
		return NULL;
	char *f = pkgfile_of(a, true);
	package_files(package_text(f), &files);
	by = taken_by(a, &files);
	sv_free(&files);
	free(f);
	return by;
}

/* list, with commas, has b instead of a */
char *depends_renamed(const char *list, const char *a, const char *b)
{
	struct strv out = { 0 };
	char *d = xstrdup(list), *save = NULL, *text = NULL;
	for (char *w = strtok_r(d, ",", &save); w; w = strtok_r(NULL, ",", &save)) {
		const char *n = strcmp(w, a) ? w : b;
		if (!sv_has(&out, n))
			sv_push(&out, n);
	}
	for (size_t i = 0; i < out.n; i++) {
		char *t = text ? xasprintf("%s,%s", text, out.v[i]) : xstrdup(out.v[i]);
		free(text);
		text = t;
	}
	sv_free(&out);
	free(d);
	return text ? text : xstrdup("-");
}

/* name has just been installed: what it has in place of a package from Alpine is its own now. A
 * power cut in between: the next add or update of name goes on here */
void take_over(const char *name)
{
	struct strv gone = { 0 };
	const struct inv_ent *me = inv_get(name);
	char *text = me && !starts_with(name, "alpine-") ? installed_files(me) : NULL;
	for (size_t i = 0; text && i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		if (!starts_with(e->name, "alpine-") || starts_with(e->name, "alpine-app-"))
			continue;
		struct strv files = { 0 };
		char *f = xasprintf("%s/%s/%s/.meta/FILES", PKGROOT, e->name, e->folder);
		read_lines(f, &files);
		if (takes_over(e->name, &files, name, text))
			sv_push(&gone, e->name);
		sv_free(&files);
		free(f);
	}
	free(text);
	for (size_t i = 0; i < gone.n; i++) {
		struct strv users = { 0 };
		const char *a = gone.v[i];
		info("%s has the libraries of %s: it takes its place", name, a);
		needed_by(a, &users);
		if (!strcmp(inv_get(a)->reason, "explicit") && strcmp(inv_get(name)->reason, "explicit"))
			sv_push(&users, name);   /* the user asked for these libraries */
		for (size_t j = 0; j < users.n; j++) {
			const struct inv_ent *u = inv_get(users.v[j]);
			bool mine = !strcmp(u->name, name);
			char *n = xstrdup(u->name), *v = xstrdup(u->version), *r = xstrdup(mine ? "explicit" : u->reason),
			     *d = depends_renamed(u->depends, a, name), *s = xstrdup(u->sha), *fo = xstrdup(u->folder);
			inv_put(n, v, r, d, s, fo);
			free(n); free(v); free(r); free(d); free(s); free(fo);
		}
		rollback_renamed(a, name);
		remove_pkg(a, true);
		for (size_t j = 0; j < users.n; j++)
			if (strcmp(users.v[j], name) && audit_libraries(users.v[j]))
				warn("%s: does not fit the libraries of %s (above)", users.v[j], name);
		sv_free(&users);
	}
	sv_free(&gone);
}

/* a command that did not finish may have been cut off in the middle of it: gone on with for every package */
void take_over_all(void)
{
	struct strv names = { 0 };
	for (size_t i = 0; i < inv_count(); i++)
		if (!starts_with(inv_at(i)->name, "alpine-"))
			sv_push(&names, inv_at(i)->name);
	for (size_t i = 0; i < names.n; i++)
		take_over(names.v[i]);
	sv_free(&names);
}
