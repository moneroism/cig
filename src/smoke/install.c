/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* install.c - unpack a package into its own folder and link it into the system */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "smoke.h"

/* the fields of .PKGINFO smoke uses (shell assignments, values optionally in "") */
struct meta {
	char *name, *version, *depends, *config, *linkdirs, *copy;
	bool has_linkdirs;
};

static void free_meta(struct meta *m)
{
	free(m->name);
	free(m->version);
	free(m->depends);
	free(m->config);
	free(m->linkdirs);
	free(m->copy);
}

/* parse key=value / key="value" lines (a quoted value may span lines, as in
 * depends="a b\n    c d"); *rel receives rel= if asked for */
static void parse_assignments(const char *text, struct meta *m, char **rel)
{
	char *copy = xstrdup(text), *l = copy;
	while (*l) {
		size_t n = strcspn(l, "\n");
		char *eq = memchr(l, '=', n), *v, *end, *next;
		bool quoted;
		if (!eq || l[0] == '#') {   /* not an assignment: next line */
			l += n + (l[n] != '\0');
			continue;
		}
		*eq = '\0';
		v = eq + 1;
		quoted = *v == '"';
		if (quoted) {   /* up to the closing quote, line breaks included */
			v++;
			end = strchr(v, '"');
			if (!end)
				end = v + strlen(v);
		} else {
			end = v + strcspn(v, "\n");
		}
		next = end + (quoted && *end == '"');   /* past the closing quote */
		next += strcspn(next, "\n");              /* rest of that line */
		next += *next != '\0';
		*end = '\0';
		char **slot = !strcmp(l, "name") ? &m->name : !strcmp(l, "version") ? &m->version :
		              !strcmp(l, "depends") ? &m->depends : !strcmp(l, "config_files") ? &m->config :
		              !strcmp(l, "link_dirs") ? &m->linkdirs : !strcmp(l, "copy_files") ? &m->copy :
		              (rel && !strcmp(l, "rel")) ? rel : NULL;
		if (slot) {
			if (slot == &m->linkdirs)
				m->has_linkdirs = true;
			free(*slot);
			*slot = xstrdup(v);
		}
		l = next;
	}
	free(copy);
}

static void read_meta(const char *dir, struct meta *m)
{
	char *p = xasprintf("%s/.PKGINFO", dir), *text = read_file(p), *rel = NULL;
	if (!text)
		die("%s: not a package (no .PKGINFO)", dir);
	memset(m, 0, sizeof(*m));
	parse_assignments(text, m, &rel);
	if (!m->name || !m->version || !rel)
		die("%s: incomplete .PKGINFO", p);
	/* the version names the package folder and is an INVENTORY field */
	if (!valid_name(m->version) || !valid_name(rel))
		die("%s: invalid version %s-%s", p, m->version, rel);
	char *v = xasprintf("%s-%s", m->version, rel);
	free(m->version);
	m->version = v;
	/* older packages: take the layout fields from the recipe */
	if (!m->has_linkdirs) {
		char *argv[] = { (char *)CIGBUILD, "meta", m->name, NULL };
		char *out = capture(argv);
		if (out) {
			struct meta r = { 0 };
			parse_assignments(out, &r, NULL);
			if (r.config && *r.config) {
				free(m->config);
				m->config = xstrdup(r.config);
			}
			free(m->linkdirs);
			m->linkdirs = xstrdup(r.linkdirs ? r.linkdirs : "");
			free(m->copy);
			m->copy = xstrdup(r.copy ? r.copy : "");
			free_meta(&r);
			free(out);
		}
	}
	char **fields[] = { &m->depends, &m->config, &m->linkdirs, &m->copy };
	for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++)
		if (!*fields[i])
			*fields[i] = xstrdup("");
	free(rel);
	free(text);
	free(p);
}

/* path of the current package file for a recipe; builds it if missing */
char *pkgfile_of(const char *name, bool build)
{
	char *argv[] = { (char *)CIGBUILD, "pkgfile", (char *)name, NULL };
	char *f = capture(argv);
	if (!f || !*f)
		die("no recipe for %s", name);
	if (build && !is_file(f)) {
		char *b[] = { (char *)CIGBUILD, "build", (char *)name, NULL };
		run(b, 2);   /* progress to stderr: stdout stays clean */
		if (!is_file(f))
			die("building %s produced no package", name);
	}
	return f;
}

/* owner of a link in /usr: the package whose folder it points into */
char *link_owner(const char *path)
{
	char *t = read_link(path), *owner = NULL;
	if (t && starts_with(t, "/usr/pkg/")) {
		const char *s = t + strlen("/usr/pkg/");
		size_t n = strcspn(s, "/");
		owner = xmalloc(n + 1);
		memcpy(owner, s, n);
		owner[n] = '\0';
	}
	free(t);
	return owner;
}

static bool owned_by(const char *path, const char *name)
{
	char *o = link_owner(path);
	bool yes = o && strcmp(o, name) == 0;
	free(o);
	return yes;
}

/* a refused install: its new folder goes, and /usr/pkg/<name> if nothing else is in it */
static void drop_new(const char *D)
{
	char *parent = dir_name(D);
	rm_rf(D);
	rmdir(parent);
	free(parent);
}

/* does folder d hold anything but name's own links (another package's links, real files)? */
static bool holds_others(const char *d, const char *name)
{
	DIR *dir = opendir(d);
	struct dirent *e;
	bool others = false;
	if (!dir)
		return true;
	while (!others && (e = readdir(dir))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char *p = xasprintf("%s/%s", d, e->d_name);
		others = is_real_dir(p) ? holds_others(p, name) : !(is_link(p) && owned_by(p, name));
		free(p);
	}
	closedir(dir);
	return others;
}

/* build dst.smoke-new, then rename it over dst (atomic, even for the running libc) */
static void swap_in(const char *dst, bool link, const char *what)
{
	char *nw = xasprintf("%s.smoke-new", dst);
	rm_rf(nw);
	if (link) {
		if (symlink(what, nw) != 0)
			die("cannot create link %s: %s", nw, strerror(errno));
	} else {
		copy_file(what, nw);
		if (ima_active() && ima_wants(nw))   /* Layer 3: signed before it is in place */
			ima_sign(nw);
	}
	if (is_real_dir(dst)) {
		char *old = xasprintf("%s.smoke-old", dst);
		rm_rf(old);
		if (rename(dst, old) != 0 || rename(nw, dst) != 0)
			die("cannot replace %s: %s", dst, strerror(errno));
		rm_rf(old);
		free(old);
	} else if (rename(nw, dst) != 0) {   /* replaces a file or a link, never follows it */
		die("cannot replace %s: %s", dst, strerror(errno));
	}
	free(nw);
}

static void mkdir_parent(const char *p)
{
	char *d = dir_name(p);
	mkdir_p(d);
	free(d);
}

/* checksums of every file in the package folder, as `sha256sum` prints them */
static void collect_files(const char *base, const char *rel, struct strv *out)
{
	char *dirp = *rel ? xasprintf("%s/%s", base, rel) : xstrdup(base);
	DIR *dir = opendir(dirp);
	struct dirent *e;
	if (!dir)
		die("cannot open %s: %s", dirp, strerror(errno));
	while ((e = readdir(dir))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (!*rel && !strcmp(e->d_name, ".meta"))
			continue;
		char *r = *rel ? xasprintf("%s/%s", rel, e->d_name) : xstrdup(e->d_name);
		char *full = xasprintf("%s/%s", base, r);
		if (is_real_dir(full))
			collect_files(base, r, out);
		else if (!is_link(full) && is_file(full))
			sv_push(out, r);
		free(full);
		free(r);
	}
	closedir(dir);
	free(dirp);
}

static void write_sums(const char *d)
{
	struct strv files = { 0 };
	char hex[65], *out = xstrdup(""), *p = xasprintf("%s/.meta/SUMS", d);
	collect_files(d, "", &files);
	for (size_t i = 0; i < files.n; i++) {
		char *dot = xasprintf("./%s", files.v[i]);
		files.v[i] = (free(files.v[i]), dot);
	}
	sv_sort(&files);
	for (size_t i = 0; i < files.n; i++) {
		char *f = xasprintf("%s/%s", d, files.v[i] + 2);
		if (!sha256_file(f, hex))
			die("cannot read %s", f);
		char *n = xasprintf("%s%s  %s\n", out, hex, files.v[i]);
		free(out);
		out = n;
		free(f);
	}
	write_file(p, out);
	free(out);
	free(p);
	sv_free(&files);
}

/* the link_dirs entry that p lies below (and is not equal to), or NULL */
static char *link_dir_top(const char *p, const char *globs)
{
	struct strv g = { 0 };
	char *top = NULL;
	sv_words(&g, globs);
	for (size_t i = 0; i < g.n && !top; i++) {
		size_t depth = 1, len = 0;
		for (const char *c = g.v[i]; *c; c++)
			depth += *c == '/';
		for (const char *c = p; *c; c++, len++)   /* first `depth` path components of p */
			if (*c == '/' && --depth == 0)
				break;
		if (depth != 0 && p[len] == '\0')         /* p has no more components than g */
			continue;
		char *t = xmalloc(len + 1);
		memcpy(t, p, len);
		t[len] = '\0';
		if (glob_match(g.v[i], t) && strcmp(t, p) != 0)
			top = t;
		else
			free(t);
	}
	sv_free(&g);
	return top;
}

static char *join_depends(const char *depends)
{
	struct strv d = { 0 };
	char *out;
	sv_words(&d, depends);
	if (d.n == 0) {
		sv_free(&d);
		return xstrdup("-");
	}
	out = xstrdup(d.v[0]);
	for (size_t i = 1; i < d.n; i++) {
		char *n = xasprintf("%s,%s", out, d.v[i]);
		free(out);
		out = n;
	}
	sv_free(&d);
	return out;
}

/* may name put its file p (usr/...) there? NULL, or why not: a link that belongs to a different
 * package, or a real folder where the package has a file (replacing it would drop the other
 * packages' links inside; a folder of only its own links, from an older build, is replaced).
 * *owner: the other package, when it is one */
static char *conflict(const char *name, const char *p, const char *linkdirs, char **owner)
{
	char *dst = xasprintf("%s/%s", ROOT, p), *o = link_owner(dst), *why = NULL;
	char *top = link_dir_top(p, linkdirs);
	*owner = NULL;
	if (o && strcmp(o, name) && inv_get(o)) {
		why = xasprintf("%s: /%s already belongs to %s", name, p, o);
		*owner = xstrdup(o);
	} else if (!top && is_real_dir(dst) && holds_others(dst, name)) {
		why = xasprintf("%s: /%s is a folder of other packages' files, the package has a file there", name, p);
	}
	free(top); free(o); free(dst);
	return why;
}

/* the prebuilt packages of order, all of them fetched: compares their files with /usr and with
 * each other, so that a conflict stops everything before the first one goes in. A file of a
 * package that is updated in the same go is left to install_pkg: its new version may not
 * have it any more */
void check_conflicts(const struct strv *order)
{
	struct strv all = { 0 };   /* "<path>\t<package>" */
	size_t bad = 0;
	for (size_t i = 0; i < order->n; i++) {
		const char *name = order->v[i], *f = plan_file(name);
		char *argv[] = { "tar", "-xzOf", (char *)f, "./.PKGINFO", "./.FILES", NULL };
		char *text = f && is_file(f) ? capture(argv) : NULL;
		struct meta m = { 0 };
		if (!text)
			continue;   /* install_pkg says what is wrong with it */
		parse_assignments(text, &m, NULL);
		for (char *l = strtok(text, "\n"); l; l = strtok(NULL, "\n")) {
			char *owner, *why;
			if (!starts_with(l, "usr/"))
				continue;
			why = conflict(name, l, m.linkdirs ? m.linkdirs : "", &owner);
			if (why && !(owner && sv_has(order, owner)) && ++bad <= 5)
				warn("%s", why);
			free(why); free(owner);
			char *e = xasprintf("%s\t%s", l, name);
			sv_push(&all, e);
			free(e);
		}
		free_meta(&m);
		free(text);
	}
	sv_sort(&all);
	for (size_t i = 1; i < all.n; i++) {
		size_t n = strcspn(all.v[i], "\t") + 1;
		if (!strncmp(all.v[i - 1], all.v[i], n) && ++bad <= 5)
			warn("/%.*s is in both %s and %s", (int)n - 1, all.v[i], all.v[i - 1] + n, all.v[i] + n);
	}
	sv_free(&all);
	if (bad > 5)
		warn("... %zu files in all", bad);
	if (bad)
		die("nothing changed: two packages cannot have the same file");
}

void install_pkg(const char *name, const char *reason_in)
{
	char hex[65], *reason = xstrdup(reason_in), *f, *tmp, *D, *Dpart, *mypath, *id, *prevD = NULL;
	const struct inv_ent *e;
	struct strv files = { 0 }, deps = { 0 }, done_dirs = { 0 };
	struct meta m;
	static struct strv active;   /* the installs this one is a dependency of */

	if (!valid_name(name))
		die("not a package name: %s", name);
	/* plan.c refuses a circle among the recipes; a package's own metadata has the last word */
	if (sv_has(&active, name))
		die("%s needs itself, through %s: circular dependencies", name, active.v[active.n - 1]);
	inv_init();
	/* checked before anything changes: the write at the end would be refused, and the
	 * package would be installed but not recorded */
	if (!inv_sealed())
		die("inventory checksum mismatch - refusing to install %s (smoke audit, then smoke seal)", name);
	/* "keep": rebuilds keep the current reason (explicit for a new install) */
	if (!strcmp(reason, "keep")) {
		e = inv_get(name);
		free(reason);
		reason = xstrdup(e ? e->reason : "explicit");
	}

	f = pkgfile_of(name, true);
	if (!sha256_file(f, hex))
		die("cannot read %s", f);
	if ((e = inv_get(name)) && !strcmp(e->sha, hex)) {
		if (!strcmp(reason, "explicit") && strcmp(e->reason, "explicit")) {
			char *v = xstrdup(e->version), *d = xstrdup(e->depends), *fo = xstrdup(e->folder);
			inv_put(name, v, "explicit", d, hex, fo);
			info("%s: now marked explicit", name);
			free(v); free(d); free(fo);
		}
		free(f); free(reason);
		return;
	}

	tmp = xasprintf("%s/build/.smoke-%s", CIG_VAR, name);
	rm_rf(tmp);
	mkdir_p(tmp);
	{
		char *argv[] = { "tar", "-C", tmp, "-xzf", f, NULL };
		if (run(argv, -1) != 0)
			die("cannot unpack %s", f);
	}
	read_meta(tmp, &m);
	if (strcmp(m.name, name))
		die("%s contains %s, not %s", f, m.name, name);

	/* dependencies first */
	sv_words(&deps, m.depends);
	sv_push(&active, name);
	for (size_t i = 0; i < deps.n; i++)
		if (!inv_get(deps.v[i]))
			install_pkg(deps.v[i], "dependency");
	free(active.v[--active.n]);

	/* keep the old reason on upgrade (explicit wins) */
	if ((e = inv_get(name))) {
		if (strcmp(reason, "explicit")) {
			free(reason);
			reason = xstrdup(e->reason);
		}
		prevD = xasprintf("%s/%s/%s", PKGROOT, name, e->folder);
	}
	id = xasprintf("%s-%.8s", m.version, hex);
	D = xasprintf("%s/%s/%s", PKGROOT, name, id);
	Dpart = xasprintf("%s.part", D);
	mypath = xasprintf("/usr/pkg/%s/%s", name, id);
	info("%s %s: installing into %s", name, m.version, mypath);

	{
		char *p = xasprintf("%s/.FILES", tmp);
		read_lines(p, &files);
		free(p);
	}
	for (size_t i = 0; i < files.n; i++)
		if (!safe_relpath(files.v[i]))
			die("%s: unsafe path in the package: %s", f, files.v[i]);

	/* 1. the package folder */
	rm_rf(Dpart);
	{
		char *root = xasprintf("%s/.meta/root", Dpart), *usr = xasprintf("%s/usr", tmp);
		mkdir_p(root);
		if (is_real_dir(usr)) {
			DIR *dir = opendir(usr);
			struct dirent *de;
			if (!dir)
				die("cannot open %s", usr);
			while ((de = readdir(dir))) {
				if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
					continue;
				char *s = xasprintf("%s/%s", usr, de->d_name), *d = xasprintf("%s/%s", Dpart, de->d_name);
				copy_entry(s, d);
				free(s); free(d);
			}
			closedir(dir);
		}
		/* .RECIPE: the recipe it was built from (packages built before 2026-12-04 have none) */
		const char *metaf[][2] = { { ".PKGINFO", "PKGINFO" }, { ".FILES", "FILES" }, { ".INSTALL", "INSTALL" },
		                           { ".RECIPE", "RECIPE" } };
		for (size_t i = 0; i < 4; i++) {
			char *s = xasprintf("%s/%s", tmp, metaf[i][0]), *d = xasprintf("%s/.meta/%s", Dpart, metaf[i][1]);
			if (i < 2 || is_file(s))
				copy_file(s, d);
			else if (is_real_dir(s))   /* .RECIPE: the recipe's folder */
				copy_entry(s, d);
			free(s); free(d);
		}
		char *layout = xasprintf("config_files=\"%s\"\nlink_dirs=\"%s\"\ncopy_files=\"%s\"\n",
		                         m.config, m.linkdirs, m.copy);
		char *lp = xasprintf("%s/.meta/LAYOUT", Dpart);
		write_file(lp, layout);
		free(layout); free(lp);
		/* pristine copies of everything outside /usr (configs etc.) */
		for (size_t i = 0; i < files.n; i++) {
			if (starts_with(files.v[i], "usr/"))
				continue;
			char *d = xasprintf("%s/%s", root, files.v[i]), *s = xasprintf("%s/%s", tmp, files.v[i]);
			mkdir_parent(d);
			copy_entry(s, d);
			free(d); free(s);
		}
		write_sums(Dpart);
		if (ima_active())   /* Layer 3: every program and library signed before any link to it */
			ima_sign_tree(Dpart);
		rm_rf(D);
		if (rename(Dpart, D) != 0)
			die("cannot create %s: %s", D, strerror(errno));
		free(root); free(usr);
	}

	/* 2. conflicts */
	for (size_t i = 0; i < files.n; i++) {
		if (!starts_with(files.v[i], "usr/"))
			continue;
		char *owner, *why = conflict(name, files.v[i], m.linkdirs, &owner);
		if (why) {
			drop_new(D);
			die("%s", why);
		}
	}

	/* 3. links (whole directories for link_dirs, real copies for copy_files) */
	for (size_t i = 0; i < files.n; i++) {
		const char *p = files.v[i], *rel = p + 4;
		if (!starts_with(p, "usr/"))
			continue;
		char *dst = xasprintf("%s/%s", ROOT, p), *top = link_dir_top(p, m.linkdirs);
		if (top) {
			if (!sv_has(&done_dirs, top)) {
				char *tdst = xasprintf("%s/%s", ROOT, top), *t = xasprintf("%s/%s", mypath, top + 4);
				sv_push(&done_dirs, top);
				mkdir_parent(tdst);
				swap_in(tdst, true, t);
				free(tdst); free(t);
			}
		} else {
			mkdir_parent(dst);
			if (*m.copy && matches_any(p, m.copy)) {
				char *src = xasprintf("%s/%s", D, rel);
				swap_in(dst, false, src);
				free(src);
			} else {
				char *t = xasprintf("%s/%s", mypath, rel);
				swap_in(dst, true, t);
				free(t);
			}
		}
		free(top); free(dst);
	}

	/* 4. files outside /usr: real copies; changed config files are kept */
	for (size_t i = 0; i < files.n; i++) {
		const char *p = files.v[i];
		if (starts_with(p, "usr/"))
			continue;
		char *dst = xasprintf("%s/%s", ROOT, p), *src = xasprintf("%s/%s", tmp, p);
		bool keep = false;
		mkdir_parent(dst);
		/* a config file is only protected if the USER changed it: compare with what
		 * the previous build of this package installed (its pristine copy) */
		if (is_file(dst) && !is_link(dst) && matches_any(p, m.config) && !same_content(src, dst)) {
			char *prev = prevD ? xasprintf("%s/.meta/root/%s", prevD, p) : NULL;
			if (!(prev && is_file(prev) && same_content(prev, dst))) {
				char *nw = xasprintf("%s.new", dst);
				copy_file(src, nw);
				warn("%s: /%s was changed locally, kept it. New version: /%s.new", name, p, p);
				keep = true;
				free(nw);
			}
			free(prev);
		}
		if (!keep) {
			char *t = read_link(src);
			if (t)
				swap_in(dst, true, t);
			else
				swap_in(dst, false, src);
			free(t);
		}
		free(dst); free(src);
	}

	/* 5. previous build: drop what the new one no longer has, then its folder */
	if (prevD && is_real_dir(prevD) && strcmp(prevD, D)) {
		struct strv old = { 0 };
		struct meta om = { 0 };
		char *of = xasprintf("%s/.meta/FILES", prevD);
		char *lp = xasprintf("%s/.meta/LAYOUT", prevD), *layout = read_file(lp);
		char *into = xasprintf("%s/", prevD + strlen(ROOT));   /* what its links start with */
		if (layout)
			parse_assignments(layout, &om, NULL);
		read_lines(of, &old);
		for (size_t i = 0; i < old.n; i++) {
			const char *p = old.v[i];
			if (sv_has(&files, p))
				continue;
			char *dst = xasprintf("%s/%s", ROOT, p);
			if (starts_with(p, "usr/")) {
				/* below one of its link_dirs the link is the folder itself: it goes if it
				 * still points into the old build (the modules of the kernel before) */
				char *top = om.linkdirs ? link_dir_top(p, om.linkdirs) : NULL;
				if (top) {
					char *tdst = xasprintf("%s/%s", ROOT, top), *t = read_link(tdst);
					if (t && starts_with(t, into))
						unlink(tdst);
					free(tdst); free(t);
				} else if (owned_by(dst, name)) {
					unlink(dst);
				}
				free(top);
			} else {
				char *prist = xasprintf("%s/.meta/root/%s", prevD, p);
				if (is_file(prist) && same_content(prist, dst))
					unlink(dst);
				free(prist);
			}
			free(dst);
			/* its folder too, once the last file is gone */
			char *dir = dir_name(p);
			rmdir_up(dir);
			free(dir);
		}
		rm_rf(prevD);
		sv_free(&old);
		free_meta(&om);
		free(of); free(lp); free(layout); free(into);
	}

	{
		char *d = join_depends(m.depends);
		inv_put(name, m.version, reason, d, hex, id);
		free(d);
	}
	rm_rf(tmp);

	if (!*ROOT) {
		char *inst = xasprintf("%s/.meta/INSTALL", D);
		if (is_file(inst)) {
			char *argv[] = { "bash", "-c", ". \"$0\"; post_install", inst, NULL };
			if (run(argv, -1) != 0)
				warn("%s: post_install failed", name);
		}
		free(inst);
	}
	info("%s %s: installed (%s)", name, m.version, reason);

	free_meta(&m);
	sv_free(&files); sv_free(&deps); sv_free(&done_dirs);
	free(f); free(tmp); free(D); free(Dpart); free(mypath); free(id); free(prevD); free(reason);
}
