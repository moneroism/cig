/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* install.c - unpack a package into its own folder and link it into the system */
#define _GNU_SOURCE   /* syncfs, unshare */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "smoke.h"

/* /usr can be mounted read-only (rc.init, /etc/cig/readonly): smoke, and what it starts, then gets a view
 * of the mounts of its own in which /usr is writable. The rest of the system never sees it writable */
void usr_writable(void)
{
	static const struct { unsigned long has, flag; } keep[] = {
		{ ST_NOSUID, MS_NOSUID }, { ST_NODEV, MS_NODEV }, { ST_NOATIME, MS_NOATIME }, { ST_RELATIME, MS_RELATIME } };
	struct statvfs vf;
	if (statvfs("/usr", &vf) != 0 || !(vf.f_flag & ST_RDONLY) || exists("/etc/cig/live"))
		return;
	unsigned long flags = MS_REMOUNT | MS_BIND;   /* a remount sets them all anew */
	for (size_t i = 0; i < sizeof(keep) / sizeof(*keep); i++)
		if (vf.f_flag & keep[i].has)
			flags |= keep[i].flag;
	/* slave: an unmount elsewhere (rc.init shares the mounts) happens here too, nothing goes back */
	if (unshare(CLONE_NEWNS) != 0 || mount(NULL, "/", NULL, MS_REC | MS_SLAVE, NULL) != 0 ||
	    mount(NULL, "/usr", NULL, flags, NULL) != 0)
		die("/usr is read-only and cannot be made writable: %s", strerror(errno));
}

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

/* one field of a .PKGINFO or LAYOUT (malloc), NULL if it has none */
char *meta_field(const char *text, const char *key)
{
	struct meta m = { 0 };
	char *v;
	parse_assignments(text, &m, NULL);
	v = !strcmp(key, "link_dirs") && m.linkdirs ? xstrdup(m.linkdirs) :
	    !strcmp(key, "depends") && m.depends ? xstrdup(m.depends) : NULL;
	free_meta(&m);
	return v;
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
		inv_reload();   /* cigbuild's own smoke may have put dependencies in */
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
	char hex[65], *out = NULL, *p = xasprintf("%s/.meta/SUMS", d);
	size_t len = 0;
	FILE *o = open_memstream(&out, &len);   /* grows by itself: an icon theme has 60,000 lines */
	if (!o)
		die("out of memory");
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
		fprintf(o, "%s  %s\n", hex, files.v[i]);
		free(f);
	}
	if (fclose(o) != 0)
		die("out of memory");
	write_file(p, out);
	free(out);
	free(p);
	sv_free(&files);
}

/* the link_dirs entry that p lies below (and is not equal to), or NULL */
char *link_dir_top(const char *p, const char *globs)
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
	for (size_t i = 0; i < d.n; i++) {   /* one from Alpine that cig's own package stands in for */
		char *by = inv_get(d.v[i]) ? NULL : taken_by_installed(d.v[i]);
		if (by) {
			free(d.v[i]);
			d.v[i] = by;
		}
	}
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

/* is the installed package's file list there? Without it, it has to go in again */
bool has_file_list(const struct inv_ent *e)
{
	char *d = xasprintf("%s/%s/%s", PKGROOT, e->name, e->folder), *f = xasprintf("%s/.meta/FILES", d);
	char *text = read_file(f);
	bool yes = text != NULL;
	if (text && !*text) {   /* empty: right only for a package without files (build-tools) */
		struct strv own = { 0 };
		collect_files(d, "", &own);
		yes = own.n == 0;
		sv_free(&own);
	}
	free(text); free(f); free(d);
	return yes;
}

/* the installs under way: each one is a dependency of the one before it */
static struct strv active;

const struct strv *installs_under_way(void)
{
	return &active;
}

/* /usr/pkg/PLACING: the packages (with the folder of the new build) whose links are being switched.
 * The inventory names the build before until all of them are: after a power cut in between it is
 * this file that says so. placing: that folder, NULL: none */
char *placing(const char *name)
{
	char *f = xasprintf("%s/PLACING", PKGROOT), *folder = NULL;
	struct strv l = { 0 };
	read_lines(f, &l);
	for (size_t i = 0; i < l.n && !folder; i++) {
		struct strv w = { 0 };
		sv_words(&w, l.v[i]);
		if (w.n == 2 && !strcmp(w.v[0], name) && w.v[1][0] != '.' && !strchr(w.v[1], '/'))
			folder = xstrdup(w.v[1]);
		sv_free(&w);
	}
	sv_free(&l);
	free(f);
	return folder;
}

/* folder NULL: all its links are switched */
static void placing_set(const char *name, const char *folder)
{
	char *f = xasprintf("%s/PLACING", PKGROOT), *out = folder ? xasprintf("%s %s\n", name, folder) : xstrdup("");
	struct strv l = { 0 };
	read_lines(f, &l);
	for (size_t i = 0; i < l.n; i++) {
		size_t n = strlen(name);
		if (!strncmp(l.v[i], name, n) && l.v[i][n] == ' ')
			continue;
		char *t = xasprintf("%s%s\n", out, l.v[i]);
		free(out);
		out = t;
	}
	if (*out)
		write_file(f, out);
	else
		unlink(f);
	sv_free(&l);
	free(f); free(out);
}

/* everything written so far is on the disk. For another root (the installer) that comes at the end */
static void on_disk(const char *dir)
{
	int fd = *ROOT ? -1 : open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		return;
	if (syncfs(fd) != 0)
		die("cannot write %s to the disk: %s", dir, strerror(errno));
	close(fd);
}

/* the package folder D becomes the installed build: its links and its files outside /usr, then what
 * only the build before it (prevD, NULL: none) had goes */
static void place(const char *name, const char *D, const struct meta *m, const struct strv *files, const char *prevD)
{
	const char *mypath = D + strlen(ROOT);
	struct strv done_dirs = { 0 };

	/* links (whole directories for link_dirs, real copies for copy_files) */
	for (size_t i = 0; i < files->n; i++) {
		const char *p = files->v[i], *rel = p + 4;
		if (!starts_with(p, "usr/"))
			continue;
		char *dst = xasprintf("%s/%s", ROOT, p), *top = link_dir_top(p, m->linkdirs);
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
			if (*m->copy && matches_any(p, m->copy)) {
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

	/* files outside /usr: real copies; changed config files are kept */
	for (size_t i = 0; i < files->n; i++) {
		const char *p = files->v[i];
		if (starts_with(p, "usr/"))
			continue;
		char *dst = xasprintf("%s/%s", ROOT, p), *src = xasprintf("%s/.meta/root/%s", D, p);
		bool keep = false;
		mkdir_parent(dst);
		/* a config file is only protected if the USER changed it: compare with what
		 * the previous build of this package installed (its pristine copy) */
		if (is_file(dst) && !is_link(dst) && matches_any(p, m->config) && !same_content(src, dst)) {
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

	/* previous build: drop what the new one no longer has, then its folder */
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
			if (sv_has(files, p))
				continue;
			char *dst = xasprintf("%s/%s", ROOT, p);
			if (starts_with(p, "usr/")) {
				/* below one of its link_dirs the link is the folder itself: it goes if it
				 * still points into the old build. Not the modules of the kernel before: they
				 * go with its folder (drop_folder), once the new kernel is where it starts */
				char *top = om.linkdirs ? link_dir_top(p, om.linkdirs) : NULL;
				if (top) {
					char *tdst = xasprintf("%s/%s", ROOT, top), *t = read_link(tdst);
					if (t && starts_with(t, into) && !starts_with(top, "usr/lib/modules/"))
						unlink(tdst);
					free(tdst); free(t);
				} else if (owned_by(dst, name)) {
					unlink(dst);
				}
				free(top);
			} else {
				char *prist = xasprintf("%s/.meta/root/%s", prevD, p);
				if (is_file(prist) && same_content(prist, dst) && !others_have(p, name))
					unlink(dst);
				free(prist);
			}
			free(dst);
			/* its folder too, once the last file is gone */
			char *dir = dir_name(p);
			rmdir_up(dir);
			free(dir);
		}
		sv_free(&old);
		free_meta(&om);
		free(of); free(lp); free(layout); free(into);
	}
	sv_free(&done_dirs);
}

/* true: done, or there is nothing to do here */
static bool post_install(const char *name, const char *D)
{
	bool ok = true;
	if (*ROOT)
		return ok;
	char *inst = xasprintf("%s/.meta/INSTALL", D);
	if (is_file(inst)) {
		char *argv[] = { "bash", "-c", ". \"$0\"; post_install", inst, NULL };
		ok = run(argv, -1) == 0;
		if (!ok)
			warn("%s: post_install failed", name);
	}
	free(inst);
	return ok;
}

/* the builds of a package that are neither installed nor kept for smoke rollback */
void drop_stale(const char *name)
{
	const struct inv_ent *e = inv_get(name);
	char *pd = xasprintf("%s/%s", PKGROOT, name);
	DIR *d = e ? opendir(pd) : NULL;
	struct dirent *de;
	struct strv old = { 0 };
	while (d && (de = readdir(d)))
		if (de->d_name[0] != '.' && strcmp(de->d_name, e->folder) && !rollback_keeps(name, de->d_name))
			sv_push(&old, de->d_name);
	if (d)
		closedir(d);
	for (size_t i = 0; i < old.n; i++)
		drop_folder(name, old.v[i]);
	sv_free(&old);
	free(pd);
}

/* the build before goes, after the new one's post_install. A kernel that did not get onto the EFI
 * partition: the one before still starts, and needs its modules (smoke hooks linux tries again) */
static void replaced(const char *name, const char *folder, bool ok)
{
	if (!ok && !strcmp(name, "linux")) {
		warn("this computer still starts the kernel before this one: its modules stay. Make room on the EFI partition "
		     "(or connect it), then: smoke hooks linux");
		return;
	}
	if (!strcmp(name, "linux"))
		drop_stale(name);
	else if (!rollback_keeps(name, folder))
		drop_folder(name, folder);
}

/* new packages whose links an update that was cut off had begun to make: undone */
void placing_undo(void)
{
	char *f = xasprintf("%s/PLACING", PKGROOT);
	struct strv l = { 0 }, none = { 0 };
	struct meta m = { .config = (char *)"", .linkdirs = (char *)"", .copy = (char *)"" };
	read_lines(f, &l);
	for (size_t i = 0; i < l.n; i++) {
		struct strv w = { 0 };
		sv_words(&w, l.v[i]);
		char *folder = w.n == 2 && valid_name(w.v[0]) && !inv_get(w.v[0]) ? placing(w.v[0]) : NULL;
		if (folder) {
			char *no = xasprintf("%s/%s/-", PKGROOT, w.v[0]), *D = xasprintf("%s/%s/%s", PKGROOT, w.v[0], folder);
			place(w.v[0], no, &m, &none, D);
			drop_folder(w.v[0], folder);
			free(no); free(D);
		}
		free(folder);
		sv_free(&w);
	}
	unlink(f);
	sv_free(&l);
	free(f);
}

/* the kernel among these files onto the EFI partition, by its name: the kernel's own setup does not know which
 * of two to take (cig-kernel-install before 0.7.0 took the newest, the one the rollback is leaving) */
static bool deploy_kernel(const struct strv *files)
{
	const char *in = "usr/lib/modules/";
	bool ok = false;
	if (*ROOT)
		return true;
	for (size_t i = 0; i < files->n && !ok; i++) {
		const char *f = files->v[i], *end = starts_with(f, in) ? strchr(f + strlen(in), '/') : NULL;
		if (!end || strcmp(end, "/vmlinuz"))
			continue;
		char *kver = xasprintf("%.*s", (int)(end - f - (long)strlen(in)), f + strlen(in));
		char *argv[] = { "cig-kernel-install", kver, NULL };
		ok = run(argv, -1) == 0;
		free(kver);
	}
	if (!ok)
		warn("linux: the kernel gone back to is not on the EFI partition");
	return ok;
}

/* smoke rollback: an earlier build, whose folder was kept, becomes the installed one again */
void restore_pkg(const char *name, const char *version, const char *reason_in, const char *depends,
                 const char *sha, const char *folder)
{
	const struct inv_ent *e = inv_get(name);
	char *D = xasprintf("%s/%s/%s", PKGROOT, name, folder);
	char *half = placing(name), *prev = half ? half : e ? xstrdup(e->folder) : NULL;
	char *prevD = prev ? xasprintf("%s/%s/%s", PKGROOT, name, prev) : NULL;
	char *reason = xstrdup(e && !strcmp(e->reason, "explicit") ? "explicit" : reason_in);
	char *ff = xasprintf("%s/.meta/FILES", D), *lp = xasprintf("%s/.meta/LAYOUT", D), *layout = read_file(lp);
	struct strv files = { 0 };
	struct meta m = { 0 };

	if (!layout)
		die("%s: no layout kept for %s", lp, name);
	parse_assignments(layout, &m, NULL);
	char **fields[] = { &m.config, &m.linkdirs, &m.copy };
	for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++)
		if (!*fields[i])
			*fields[i] = xstrdup("");
	read_lines(ff, &files);
	for (size_t i = 0; i < files.n; i++)
		if (!safe_relpath(files.v[i]))
			die("%s: unsafe path: %s", ff, files.v[i]);
	info("%s: back to %s", name, version);
	place(name, D, &m, &files, prevD);
	on_disk(D);
	inv_put(name, version, reason, depends, sha, folder);
	placing_set(name, NULL);
	bool ok = strcmp(name, "linux") ? post_install(name, D) : deploy_kernel(&files);
	if (prevD && strcmp(prevD, D))
		replaced(name, prev, ok);
	free_meta(&m);
	sv_free(&files);
	free(D); free(prevD); free(prev); free(reason); free(ff); free(lp); free(layout);
}

void install_pkg(const char *name, const char *reason_in)
{
	char hex[65], *reason = xstrdup(reason_in), *f, *tmp, *D, *Dpart, *mypath, *id, *prevD = NULL;
	const struct inv_ent *e;
	struct strv files = { 0 }, deps = { 0 };
	struct meta m;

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
	char *half = placing(name);
	if (!half && (e = inv_get(name)) && !strcmp(e->sha, hex) && has_file_list(e)) {
		if (!strcmp(reason, "explicit") && strcmp(e->reason, "explicit")) {
			char *v = xstrdup(e->version), *d = xstrdup(e->depends), *fo = xstrdup(e->folder);
			inv_put(name, v, "explicit", d, hex, fo);
			info("%s: now marked explicit", name);
			free(v); free(d); free(fo);
		}
		take_over(name);
		free(f); free(reason);
		return;
	}
	free(half);
	char *by = taken_by_installed(name);
	if (by) {
		info("%s: not needed, %s has its libraries", name, by);
		free(by); free(f); free(reason);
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
	if (claims_check_one(name, &files, m.linkdirs))
		die("%s: not installed, its files are in the way of others", name);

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
		/* the same build again (its file list was lost, or a power cut came before the
		 * inventory): the links may lead into this folder already, musl's loader among them,
		 * so the two folders change places in one step */
		/* on the disk before anything leads to it: a power cut would leave empty files */
		on_disk(Dpart);
		if (is_real_dir(D) && syscall(SYS_renameat2, AT_FDCWD, Dpart, AT_FDCWD, D, 2 /* RENAME_EXCHANGE */) == 0)
			rm_rf(Dpart);
		else if (is_real_dir(D))
			die("cannot replace %s: %s", D, strerror(errno));
		else if (rename(Dpart, D) != 0)
			die("cannot create %s: %s", D, strerror(errno));
		free(root); free(usr);
	}

	placing_set(name, id);
	place(name, D, &m, &files, prevD);
	on_disk(D);

	{
		char *d = join_depends(m.depends);
		inv_put(name, m.version, reason, d, hex, id);
		free(d);
	}
	placing_set(name, NULL);
	take_over(name);
	rm_rf(tmp);

	bool ok = post_install(name, D);
	/* only now: until here the inventory names the previous folder and its file list */
	if (prevD && strcmp(prevD, D))
		replaced(name, strrchr(prevD, '/') + 1, ok);
	info("%s %s: installed (%s)", name, m.version, reason);

	free_meta(&m);
	sv_free(&files); sv_free(&deps);
	free(f); free(tmp); free(D); free(Dpart); free(mypath); free(id); free(prevD); free(reason);
}
