/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* claims.c - which package owns which path in /usr, and until when. A claim is a file, or a
 * whole folder (link_dirs). Packages go in one after the other: an installed package claims
 * its files until the step that updates it, its new version from that step on. Two packages
 * conflict where claims from the same time are equal or one lies below the other. */
#include <dirent.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "smoke.h"

#define FOREVER SIZE_MAX

struct claim {
	char *path;
	const char *pkg;
	size_t from, to;   /* from 0: installed already */
};

struct claims {
	struct claim *v;
	size_t n, cap;
};

static void claim(struct claims *c, const char *path, const char *pkg, size_t from, size_t to)
{
	if (c->n == c->cap) {
		c->cap = c->cap ? c->cap * 2 : 1024;
		c->v = xrealloc(c->v, c->cap * sizeof(*c->v));
	}
	c->v[c->n++] = (struct claim){ xstrdup(path), pkg, from, to };
}

static void claim_files(struct claims *c, const struct strv *files, const char *linkdirs,
                        const char *pkg, size_t from, size_t to)
{
	char *last = NULL;
	for (size_t i = 0; i < files->n; i++) {
		if (!starts_with(files->v[i], "usr/"))
			continue;
		char *top = linkdirs && *linkdirs ? link_dir_top(files->v[i], linkdirs) : NULL;
		if (!top) {
			claim(c, files->v[i], pkg, from, to);
		} else if (!last || strcmp(last, top)) {
			claim(c, top, pkg, from, to);
			free(last);
			last = top;
			continue;
		}
		free(top);
	}
	free(last);
}

static void claims_free(struct claims *c)
{
	for (size_t i = 0; i < c->n; i++)
		free(c->v[i].path);
	free(c->v);
}

/* by path, what lies below a folder right after it: '/' before every other character */
static int path_cmp(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	int x = *a == '/' ? 1 : *a ? (unsigned char)*a + 1 : 0;
	int y = *b == '/' ? 1 : *b ? (unsigned char)*b + 1 : 0;
	return x - y;
}

static int claim_cmp(const void *a, const void *b)
{
	const struct claim *x = a, *y = b;
	int d = path_cmp(x->path, y->path);
	return d ? d : (x->from > y->from) - (x->from < y->from);
}

/* is b the path a, or below it? */
static bool covers(const char *a, const char *b)
{
	size_t n = strlen(a);
	return !strncmp(a, b, n) && (b[n] == '\0' || b[n] == '/');
}

/* a covers b: can both be there? */
static bool conflict(const struct claim *a, const struct claim *b)
{
	const struct claim *old = a->from <= b->from ? a : b, *new = old == a ? b : a;
	if (!new->from || !strcmp(a->pkg, b->pkg) || old->to <= new->from)
		return false;
	/* the old owner is updated later and has the file no more (its new version's claims say
	 * so): the new link simply replaces the old one, and the update leaves it alone */
	return old->to == FOREVER || strcmp(a->path, b->path);
}

/* something in the real folder rel (below ROOT) that no package put there, or NULL */
static char *unowned(const struct claims *c, const char *rel, const char *name)
{
	char *d = xasprintf("%s/%s", ROOT, rel), *found = NULL;
	DIR *dir = opendir(d);
	struct dirent *e;
	if (!dir)
		die("cannot open %s", d);
	while (!found && (e = readdir(dir))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char *r = xasprintf("%s/%s", rel, e->d_name), *p = xasprintf("%s/%s", ROOT, r);
		if (is_real_dir(p)) {
			found = unowned(c, r, name);
		} else {
			struct claim key = { r, NULL, 0, 0 };
			char *o = link_owner(p);   /* a link of its own, left by an older build, may go */
			bool known = (o && !strcmp(o, name));
			free(o);
			for (size_t lo = 0, hi = c->n; !known && lo < hi;) {
				size_t mid = lo + (hi - lo) / 2;
				int x = path_cmp(key.path, c->v[mid].path);
				known = x == 0;
				if (x < 0)
					hi = mid;
				else
					lo = mid + 1;
			}
			if (!known)
				found = xstrdup(r);
		}
		free(r); free(p);
	}
	closedir(dir);
	free(d);
	return found;
}

static size_t check(struct claims *c)
{
	size_t bad = 0, depth = 0, *stack = xmalloc((c->n + 1) * sizeof(*stack));
	if (c->n)
		qsort(c->v, c->n, sizeof(*c->v), claim_cmp);
	for (size_t i = 0; i < c->n; i++) {
		const struct claim *b = &c->v[i];
		while (depth && !covers(c->v[stack[depth - 1]].path, b->path))
			depth--;
		for (size_t j = 0; j < depth; j++) {
			const struct claim *a = &c->v[stack[j]];
			if (!conflict(a, b) || ++bad > 5)
				continue;
			if (strcmp(a->path, b->path))
				warn("/%s (%s) and /%s (%s) cannot both be there", a->path, a->pkg, b->path, b->pkg);
			else if (!a->from)
				warn("%s: /%s already belongs to %s", b->pkg, b->path, a->pkg);
			else
				warn("/%s is in both %s and %s", b->path, a->pkg, b->pkg);
		}
		stack[depth++] = i;
		char *dst = b->from ? xasprintf("%s/%s", ROOT, b->path) : NULL;
		if (dst && is_real_dir(dst)) {
			char *u = unowned(c, b->path, b->pkg);
			if (u && ++bad <= 5)
				warn("%s: /%s would replace a folder with /%s in it, which no package owns", b->pkg, b->path, u);
			free(u);
		}
		free(dst);
	}
	free(stack);
	if (bad > 5)
		warn("... %zu conflicts in all", bad);
	return bad;
}

/* .PKGINFO and .FILES of a package file, read once: unpacking a big one takes seconds. NULL if
 * one of them is not there */
const char *package_text(const char *f)
{
	static struct { char *file, *text; } *known;
	static size_t n;
	for (size_t i = 0; i < n; i++)
		if (!strcmp(known[i].file, f))
			return known[i].text;
	char *argv[] = { "tar", "-xzOf", (char *)f, "./.PKGINFO", "./.FILES", NULL };
	char *text = is_file(f) ? capture(argv) : NULL;
	if (!text)
		return NULL;
	known = xrealloc(known, (n + 1) * sizeof(*known));
	known[n].file = xstrdup(f);
	known[n].text = text;
	return known[n++].text;
}

/* the files named in package_text() */
void package_files(const char *known, struct strv *out)
{
	char *text = xstrdup(known ? known : ""), *save = NULL;
	for (char *l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		if (starts_with(l, "usr/") || starts_with(l, "etc/"))
			sv_push(out, l);
	free(text);
}

/* .PKGINFO and .FILES of a package that is not installed yet, NULL if its package file is not there */
static const char *text_of(const char *name)
{
	const char *f = plan_file(name);
	char *asked = f ? NULL : pkgfile_of(name, false);   /* nothing was planned (smoke install --as) */
	const char *known = package_text(f ? f : asked);
	free(asked);
	return known;
}

/* the place in order (counted from 1) of the package of cig's that takes over from a, one from Alpine */
static size_t taken_at(const char *a, const struct strv *files, const struct strv *order, size_t first)
{
	if (!order || !starts_with(a, "alpine-") || starts_with(a, "alpine-app-"))
		return FOREVER;
	for (size_t j = first; j < order->n; j++)
		if (!starts_with(order->v[j], "alpine-") && takes_over(a, files, order->v[j], text_of(order->v[j])))
			return j - first + 1;
	return FOREVER;
}

/* every installed package's claims, each until its place in order (counted from 1) */
static void claim_installed(struct claims *c, const struct strv *order, size_t first, const char *name)
{
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		size_t to = FOREVER;
		for (size_t j = first; order && j < order->n && to == FOREVER; j++)
			if (!strcmp(order->v[j], e->name))
				to = j - first + 1;
		struct strv files = { 0 };
		char *f = xasprintf("%s/%s/%s/.meta/FILES", PKGROOT, e->name, e->folder);
		char *l = xasprintf("%s/%s/%s/.meta/LAYOUT", PKGROOT, e->name, e->folder), *layout = read_file(l);
		char *dirs = layout ? meta_field(layout, "link_dirs") : NULL;
		/* without its list nobody knows what is its own; it can only be put in again itself */
		if (!has_file_list(e) && to == FOREVER && !(name && !strcmp(name, e->name)))
			die("%s: its file list is missing, nothing changed; smoke add %s puts it in again", e->name, e->name);
		read_lines(f, &files);
		size_t taken = taken_at(e->name, &files, order, first);
		claim_files(c, &files, dirs, e->name, 0, taken < to ? taken : to);
		sv_free(&files);
		free(f); free(l); free(layout); free(dirs);
	}
}

/* the packages of an update that are still to come (their order from place first on) */
static const struct strv *coming;
static size_t coming_first;
static bool coming_proven;

void claims_coming(const struct strv *order, size_t first, bool proven)
{
	coming = order;
	coming_first = first;
	coming_proven = proven;
}

/* the files of a package that is not installed yet; false if its package file is not there */
static bool claim_package(struct claims *c, const char *name, size_t from, size_t to)
{
	const char *text = text_of(name);
	struct strv files = { 0 };
	if (!text)
		return false;
	char *dirs = meta_field(text, "link_dirs");
	package_files(text, &files);
	claim_files(c, &files, dirs, name, from, to);
	sv_free(&files);
	free(dirs);
	return true;
}

/* may name put these files into /usr now? The number of conflicts, each one shown */
size_t claims_check_one(const char *name, const struct strv *files, const char *linkdirs)
{
	struct claims c = { 0 };
	struct strv later = { 0 };   /* packages whose new files are known: they may give some up */
	/* compiled ones: what is packed already (gcc, when its build has just made gcc-libs) */
	const char *own = text_of(name);
	for (size_t i = coming_first; coming && i < coming->n; i++) {
		const char *n = coming->v[i];
		bool taken = false;   /* one from Alpine that this one stands in for will not go in */
		if (!coming_proven && starts_with(n, "alpine-")) {
			struct strv theirs = { 0 };
			package_files(text_of(n), &theirs);
			taken = takes_over(n, &theirs, name, own);
			sv_free(&theirs);
		}
		if (strcmp(n, name) && (coming_proven || taken || claim_package(&c, n, 2, FOREVER)))
			sv_push(&later, n);
	}
	/* and what this one is a dependency of: its new build goes in right after (cigbuild rebuild gcc) */
	const struct strv *under = installs_under_way();
	for (size_t i = 0; i < under->n; i++)
		if (strcmp(under->v[i], name) && inv_get(under->v[i]) && !sv_has(&later, under->v[i]) &&
		    claim_package(&c, under->v[i], 2, FOREVER))
			sv_push(&later, under->v[i]);
	claim_installed(&c, &later, 0, name);
	for (size_t i = 0; i < c.n; i++)   /* its own update is now, the others' are later */
		if (!c.v[i].from)
			c.v[i].to = !strcmp(c.v[i].pkg, name) ? 1 : c.v[i].to == FOREVER ? FOREVER : 2;
	const char *before = NULL;   /* and what it takes over from Alpine's packages, now too */
	for (size_t i = 0; i < c.n; i++) {
		if (c.v[i].from || c.v[i].to != FOREVER || !starts_with(c.v[i].pkg, "alpine-"))
			continue;
		static bool mine;
		if (!before || strcmp(before, c.v[i].pkg)) {
			struct strv theirs = { 0 };
			const struct inv_ent *e = inv_get(c.v[i].pkg);
			char *f = xasprintf("%s/%s/%s/.meta/FILES", PKGROOT, e->name, e->folder);
			read_lines(f, &theirs);
			mine = takes_over(e->name, &theirs, name, own);
			sv_free(&theirs);
			free(f);
			before = c.v[i].pkg;
		}
		if (mine)
			c.v[i].to = 1;
	}
	claim_files(&c, files, linkdirs, name, 1, taken_at(name, files, &later, 0) == FOREVER ? FOREVER : 2);
	size_t bad = check(&c);
	claims_free(&c);
	sv_free(&later);
	return bad;
}

/* the prebuilt packages of order, all of them fetched: a conflict stops everything before the
 * first one goes in */
void claims_check(const struct strv *order)
{
	struct claims c = { 0 };
	claim_installed(&c, order, 0, NULL);
	for (size_t i = 0; i < order->n; i++) {
		const char *f = plan_file(order->v[i]);
		struct strv files = { 0 };
		package_files(text_of(order->v[i]), &files);
		size_t taken = taken_at(order->v[i], &files, order, 0);
		char *by = taken_by(order->v[i], &files);
		sv_free(&files);
		if (by || taken <= i) {   /* cig's own package has its libraries: it will not go in */
			free(by);
			continue;
		}
		if (!claim_package(&c, order->v[i], i + 1, taken))
			die("cannot read %s, nothing changed", f ? f : order->v[i]);
	}
	size_t bad = check(&c);
	claims_free(&c);
	if (bad)
		die("nothing changed: these files are in the way of each other");
}
