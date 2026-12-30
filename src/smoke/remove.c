/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* remove.c - remove a package's links and files, then dependencies nothing needs */
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "smoke.h"

/* links anywhere in /usr (outside /usr/pkg) that point into name's folder */
static void unlink_owned(const char *dir, const char *name)
{
	char *pkg = xasprintf("%s/usr/pkg", ROOT);
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d) {
		free(pkg);
		return;
	}
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char *p = xasprintf("%s/%s", dir, e->d_name);
		if (is_link(p)) {
			char *o = link_owner(p);
			if (o && !strcmp(o, name))
				unlink(p);
			free(o);
		} else if (is_real_dir(p) && strcmp(p, pkg)) {
			unlink_owned(p, name);
		}
		free(p);
	}
	closedir(d);
	free(pkg);
}

/* like rmdir -p, but never above $ROOT, and /usr, /etc and /var stay */
void rmdir_up(const char *rel)
{
	char *p = xstrdup(rel);
	while (*p && strcmp(p, ".") && strcmp(p, "usr") && strcmp(p, "etc") && strcmp(p, "var")) {
		char *full = xasprintf("%s/%s", ROOT, p);
		int r = rmdir(full);
		free(full);
		if (r != 0)
			break;
		char *d = dir_name(p);
		free(p);
		p = d;
	}
	free(p);
}

/* does another installed package have this file too? Outside /usr nothing at the place itself tells whose it is.
 * For the moment in an update or rollback when a file has gone over from one package to another */
bool others_have(const char *p, const char *name)
{
	bool found = false;
	for (size_t i = 0; i < inv_count() && !found; i++) {
		const struct inv_ent *e = inv_at(i);
		struct strv files = { 0 };
		if (!strcmp(e->name, name))
			continue;
		char *ff = xasprintf("%s/%s/%s/.meta/FILES", PKGROOT, e->name, e->folder);
		if (is_file(ff))
			read_lines(ff, &files);
		found = sv_has(&files, p);
		sv_free(&files);
		free(ff);
	}
	return found;
}

void remove_pkg(const char *name, bool force)
{
	const struct inv_ent *e = inv_get(name);
	struct strv users = { 0 }, files = { 0 }, dirs = { 0 };
	char *D, *ff;

	if (!e)
		die("%s is not installed", name);
	/* checked before anything is deleted: the write at the end would be refused, and the
	 * inventory would still list a package that is gone */
	if (!inv_sealed())
		die("inventory checksum mismatch - refusing to remove %s (smoke audit, then smoke seal)", name);
	needed_by(name, &users);
	if (users.n && !force) {
		char *list = xstrdup("");
		for (size_t i = 0; i < users.n; i++) {
			char *n = xasprintf("%s%s ", list, users.v[i]);
			free(list);
			list = n;
		}
		die("%s is needed by: %s", name, list);
	}
	D = xasprintf("%s/%s/%s", PKGROOT, name, e->folder);
	info("%s: removing", name);
	ff = xasprintf("%s/.meta/FILES", D);
	if (is_file(ff)) {
		char *lp = xasprintf("%s/.meta/LAYOUT", D), *layout = read_file(lp);
		bool linkdirs = layout && strstr(layout, "link_dirs=\"") &&
		                !strstr(layout, "link_dirs=\"\"");
		read_lines(ff, &files);
		for (size_t i = 0; i < files.n; i++) {
			const char *p = files.v[i];
			char *dst = xasprintf("%s/%s", ROOT, p);
			if (starts_with(p, "usr/")) {
				char *mine = xasprintf("%s/%s", D, p + 4), *o = link_owner(dst);
				if (is_link(dst) && o && !strcmp(o, name))
					unlink(dst);
				else if (is_file(dst) && !is_link(dst) && same_content(mine, dst))
					unlink(dst);   /* copy_files */
				free(mine);
				free(o);
			} else {
				char *prist = xasprintf("%s/.meta/root/%s", D, p);
				if (is_file(prist) && others_have(p, name))
					;   /* it went over to that one */
				else if (is_file(prist) && same_content(prist, dst))
					unlink(dst);
				else if (exists(dst))
					warn("%s: kept /%s (changed locally)", name, p);
				free(prist);
			}
			free(dst);
		}
		if (linkdirs) {   /* directory links */
			char *usr = xasprintf("%s/usr", ROOT);
			unlink_owned(usr, name);
			free(usr);
		}
		/* directories that became empty, deepest first */
		for (size_t i = 0; i < files.n; i++) {
			char *d = dir_name(files.v[i]);
			if (!sv_has(&dirs, d))
				sv_push(&dirs, d);
			free(d);
		}
		sv_sort(&dirs);
		for (size_t i = dirs.n; i-- > 0; ) {
			rmdir_up(dirs.v[i]);
		}
		free(layout);
		free(lp);
	}
	inv_del(name);   /* before its folder goes: cut off here, the same command finishes it or only the folder is left */
	rm_rf(D);
	rollback_forget(name);   /* and the build before it, kept for smoke rollback */
	{
		char *pd = xasprintf("%s/%s", PKGROOT, name);
		rmdir(pd);
		free(pd);
	}
	info("%s: removed", name);
	sv_free(&users); sv_free(&files); sv_free(&dirs);
	free(D); free(ff);
}

/* what the system cannot start, become root or change its packages without. Hardly any recipe
 * names them (everything needs musl), so needed_by does not protect them */
static bool essential(const char *name)
{
	static const char *const all[] = { "musl", "busybox", "sinit", "bash", "linux", "opendoas", "cig-base", "cig-tools" };
	for (size_t i = 0; i < sizeof(all) / sizeof(*all); i++)
		if (!strcmp(all[i], name))
			return true;
	return false;
}

/* add name's depends to s */
static void push_depends(struct strv *s, const char *name)
{
	const struct inv_ent *e = inv_get(name);
	char *d = e ? xstrdup(e->depends) : NULL, *save = NULL;
	for (char *w = d ? strtok_r(d, ",", &save) : NULL; w; w = strtok_r(NULL, ",", &save))
		if (strcmp(w, "-") && !sv_has(s, w))
			sv_push(s, w);
	free(d);
}

void remove_with_depends(char **names, int n, bool essential_too)
{
	struct strv freed = { 0 }, going = { 0 };
	bool refused = false;
	/* all of them are checked first: one that is needed or unknown, and nothing is removed */
	for (int i = 0; i < n; i++) {
		if (!inv_get(names[i]))
			die("%s is not installed (nothing removed)", names[i]);
		if (essential(names[i]) && !essential_too) {
			warn("%s: without it the system does not start, or can no longer be changed", names[i]);
			refused = true;
		}
		if (!sv_has(&going, names[i]))
			sv_push(&going, names[i]);
	}
	if (refused)
		die("nothing removed (smoke remove --essential, if you mean it)");
	for (size_t i = 0; i < going.n; i++) {
		struct strv users = { 0 };
		needed_by(going.v[i], &users);
		for (size_t j = 0; j < users.n; j++) {
			if (sv_has(&going, users.v[j]))
				continue;
			warn("%s is needed by %s", going.v[i], users.v[j]);
			refused = true;
		}
		sv_free(&users);
	}
	if (refused)
		die("nothing removed");
	/* what needs others goes before them, whatever the order of the names */
	while (going.n) {
		size_t pick = 0;
		for (size_t i = 0; i < going.n; i++) {
			struct strv users = { 0 };
			needed_by(going.v[i], &users);
			bool free_now = users.n == 0;
			sv_free(&users);
			if (free_now) {
				pick = i;
				break;
			}
		}
		push_depends(&freed, going.v[pick]);   /* before the inventory forgets them */
		remove_pkg(going.v[pick], true);
		free(going.v[pick]);
		going.v[pick] = going.v[--going.n];
	}
	sv_free(&going);
	autoremove(&freed);
	sv_free(&freed);
}

void orphans(struct strv *out)
{
	for (size_t i = 0; i < inv_count(); i++) {
		struct strv users = { 0 };
		if (strcmp(inv_at(i)->reason, "dependency") || essential(inv_at(i)->name))
			continue;
		needed_by(inv_at(i)->name, &users);
		if (!users.n)
			sv_push(out, inv_at(i)->name);
		sv_free(&users);
	}
}

/* build dependencies (reason build) that nothing installed needs, then what only they needed:
 * Python, meson and the like are on the system only while something is compiled. Their package
 * files stay in $CIG_VAR/pkgs, so the next build installs them again in seconds. Kept with
 * /etc/cig/keep-build-deps, or one by one with smoke mark explicit <name>. Returns how many
 * packages went. */
size_t remove_build_deps(void)
{
	struct strv freed = { 0 };
	size_t before = inv_count();
	bool changed = true;
	char *keep = xasprintf("%s/etc/cig/keep-build-deps", ROOT);
	bool kept = exists(keep);
	free(keep);
	if (kept)
		return 0;
	while (changed) {
		struct strv cand = { 0 };
		changed = false;
		for (size_t i = 0; i < inv_count(); i++)
			if (!strcmp(inv_at(i)->reason, "build") && !essential(inv_at(i)->name))
				sv_push(&cand, inv_at(i)->name);
		for (size_t i = 0; i < cand.n; i++) {
			struct strv users = { 0 };
			if (!inv_get(cand.v[i]))
				continue;
			needed_by(cand.v[i], &users);
			if (users.n == 0) {
				info("%s: only needed to compile", cand.v[i]);
				push_depends(&freed, cand.v[i]);
				remove_pkg(cand.v[i], false);
				changed = true;
			}
			sv_free(&users);
		}
		sv_free(&cand);
	}
	autoremove(&freed);
	sv_free(&freed);
	return before - inv_count();
}

/* dependencies nothing needs any more: all of them (only = NULL), or only those in *only
 * and what they depend on (smoke remove: the removed packages' own, never other orphans) */
void autoremove(struct strv *only)
{
	if (pending_rollback()) {   /* the versions it brings back may need them */
		if (!only || only->n)
			warn("dependencies nothing needs stay until smoke rollback is done");
		return;
	}
	if (pending_update()) {   /* a file may have moved to a package that only the rest of it needs */
		if (!only || only->n)
			warn("dependencies nothing needs stay until the unfinished update is done (smoke update)");
		return;
	}
	bool changed = true;
	while (changed) {
		struct strv cand = { 0 };
		changed = false;
		for (size_t i = 0; i < inv_count(); i++)
			if (!strcmp(inv_at(i)->reason, "dependency") && !essential(inv_at(i)->name) && (!only || sv_has(only, inv_at(i)->name)))
				sv_push(&cand, inv_at(i)->name);
		for (size_t i = 0; i < cand.n; i++) {
			struct strv users = { 0 };
			if (!inv_get(cand.v[i]))
				continue;
			needed_by(cand.v[i], &users);
			if (users.n == 0) {
				info("%s: no longer needed", cand.v[i]);
				if (only)
					push_depends(only, cand.v[i]);
				remove_pkg(cand.v[i], false);
				changed = true;
			}
			sv_free(&users);
		}
		sv_free(&cand);
	}
}
