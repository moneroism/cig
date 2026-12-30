/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* rollback.c - smoke rollback: undo the last update as a whole. Off by default (rollback=yes in
 * /etc/smoke/smoke.conf). An update then writes /usr/pkg/ROLLBACK before it changes anything:
 *   # smoke update                    the command, then its packages in the order they go in:
 *   <an INVENTORY line>               what was installed; its folder stays
 *   + <name>                          new to the system
 * The record before it, and its folders, stay as ROLLBACK.prev until the update has finished: the
 * last successful update can be undone, or the one that just failed (then the one before again). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "smoke.h"

static char *record(bool prev)
{
	return xasprintf("%s/ROLLBACK%s", PKGROOT, prev ? ".prev" : "");
}

/* the entries of a record. false: there is none. added: the packages that were new (may be NULL) */
static bool load(bool prev, struct strv *old, struct strv *added)
{
	char *f = record(prev);
	struct strv l = { 0 };
	bool there = is_file(f);
	read_lines(f, &l);
	for (size_t i = 0; i < l.n; i++) {
		struct strv w = { 0 };
		if (l.v[i][0] == '#')
			continue;
		sv_words(&w, l.v[i]);
		if (w.n == 2 && !strcmp(w.v[0], "+") && valid_name(w.v[1])) {
			if (added)
				sv_push(added, w.v[1]);
		} else if (w.n == 6 && valid_name(w.v[0]) && w.v[5][0] != '.' && !strchr(w.v[5], '/')) {
			sv_push(old, l.v[i]);
		} else if (w.n) {
			die("%s: malformed line: %s", f, l.v[i]);
		}
		sv_free(&w);
	}
	sv_free(&l);
	free(f);
	return there;
}

/* field n (0: name, 5: folder) of an INVENTORY line */
static char *field(const char *line, size_t n)
{
	struct strv w = { 0 };
	sv_words(&w, line);
	char *r = xstrdup(w.v[n]);
	sv_free(&w);
	return r;
}

static bool names(bool prev, const char *name, const char *folder)
{
	struct strv old = { 0 };
	bool yes = false;
	load(prev, &old, NULL);
	for (size_t i = 0; i < old.n && !yes; i++) {
		char *n = field(old.v[i], 0), *d = field(old.v[i], 5);
		yes = !strcmp(n, name) && !strcmp(d, folder);
		free(n); free(d);
	}
	sv_free(&old);
	return yes;
}

/* is this folder kept for smoke rollback? */
bool rollback_keeps(const char *name, const char *folder)
{
	return names(false, name, folder) || names(true, name, folder);
}

/* rollback=yes in /etc/smoke/smoke.conf */
bool rollback_on(void)
{
	char *f = xasprintf("%s/etc/smoke/smoke.conf", ROOT);
	struct strv l = { 0 };
	bool on = false;
	read_lines(f, &l);
	for (size_t i = 0; i < l.n; i++) {
		char key[32], val[32], more[2];
		const char *s = l.v[i] + strspn(l.v[i], " \t");
		if (!*s || *s == '#')
			continue;
		int n = sscanf(s, "%31[a-z_] = %31[a-z] %1s", key, val, more);
		if (n == 2 && !strcmp(key, "rollback") && (!strcmp(val, "yes") || !strcmp(val, "no")))
			on = !strcmp(val, "yes");
		else
			warn("%s: not understood: %s", f, s);
	}
	sv_free(&l);
	free(f);
	return on;
}

/* an old build's folder, and the whole-folder links into it (the modules of the kernel before) */
void drop_folder(const char *name, const char *folder)
{
	char *into = xasprintf("/usr/pkg/%s/%s/", name, folder), *D = xasprintf("%s%s", ROOT, into);
	char *lp = xasprintf("%s.meta/LAYOUT", D), *ff = xasprintf("%s.meta/FILES", D), *layout = read_file(lp);
	char *globs = layout ? meta_field(layout, "link_dirs") : NULL;
	struct strv files = { 0 };
	if (globs && *globs)
		read_lines(ff, &files);
	for (size_t i = 0; i < files.n; i++) {
		char *top = link_dir_top(files.v[i], globs);
		char *at = top ? xasprintf("%s/%s", ROOT, top) : NULL, *t = at ? read_link(at) : NULL;
		if (t && starts_with(t, into)) {
			unlink(at);
			char *d = dir_name(top);
			rmdir_up(d);
			free(d);
		}
		free(top); free(at); free(t);
	}
	sv_free(&files);
	D[strlen(D) - 1] = '\0';
	rm_rf(D);
	char *pd = dir_name(D);
	rmdir(pd);   /* only when nothing else of the package is left */
	free(pd); free(into); free(D); free(lp); free(ff); free(layout); free(globs);
}

/* a record and the folders only it keeps */
static void drop(bool prev)
{
	struct strv old = { 0 };
	char *f = record(prev);
	if (load(prev, &old, NULL)) {
		for (size_t i = 0; i < old.n; i++) {
			char *n = field(old.v[i], 0), *d = field(old.v[i], 5);
			const struct inv_ent *e = inv_get(n);
			if (!(e && !strcmp(e->folder, d)) && !names(!prev, n, d))
				drop_folder(n, d);
			free(n); free(d);
		}
		unlink(f);
	}
	sv_free(&old);
	free(f);
}

/* before an update's first change. again: it goes on with one that did not finish, whose record
 * stays, with the packages that are new in the plan */
void rollback_begin(const char *what, const struct strv *going, bool again)
{
	struct strv old = { 0 }, added = { 0 };
	char *f = record(false), *p = record(true), *text;
	if (!rollback_on()) {
		drop(true);
		drop(false);
		free(f); free(p);
		return;
	}
	if (again && is_file(f)) {
		load(false, &old, &added);
		text = read_file(f);
	} else {
		time_t now = time(NULL);
		char day[32];
		strftime(day, sizeof(day), "%Y-%m-%d %H:%M", localtime(&now));
		if (is_file(f)) {
			drop(true);
			if (rename(f, p) != 0)
				die("cannot rename %s", f);
		}
		text = xasprintf("# %s (%s)\n", what, day);
	}
	for (size_t i = 0; i < going->n; i++) {
		const struct inv_ent *e = inv_get(going->v[i]);
		bool known = sv_has(&added, going->v[i]);
		for (size_t j = 0; j < old.n && !known; j++) {
			char *n = field(old.v[j], 0);
			known = !strcmp(n, going->v[i]);
			free(n);
		}
		if (known)
			continue;
		char *t = e ? xasprintf("%s%s %s %s %s %s %s\n", text, e->name, e->version, e->reason, e->depends, e->sha, e->folder)
		            : xasprintf("%s+ %s\n", text, going->v[i]);
		free(text);
		text = t;
	}
	write_file(f, text);
	free(text); free(f); free(p);
	sv_free(&old); sv_free(&added);
}

/* the update is complete: the one before it can no longer be undone */
void rollback_finished(void)
{
	drop(true);
	if (!rollback_on())
		drop(false);
}

/* the package was removed: its old build goes too, and rollback does not bring it back */
void rollback_forget(const char *name)
{
	for (int prev = 0; prev < 2; prev++) {
		char *f = record(prev), *out = xstrdup("");
		struct strv l = { 0 };
		bool found = false;
		read_lines(f, &l);
		for (size_t i = 0; i < l.n; i++) {
			struct strv w = { 0 };
			sv_words(&w, l.v[i]);
			bool mine = (w.n == 6 && !strcmp(w.v[0], name)) || (w.n == 2 && !strcmp(w.v[0], "+") && !strcmp(w.v[1], name));
			if (mine && w.n == 6)
				drop_folder(name, w.v[5]);
			if (!mine) {
				char *t = xasprintf("%s%s\n", out, l.v[i]);
				free(out);
				out = t;
			}
			found |= mine;
			sv_free(&w);
		}
		if (found)
			write_file(f, out);
		sv_free(&l);
		free(f); free(out);
	}
}

/* b took the place of a: what goes back needs b from now on */
void rollback_renamed(const char *a, const char *b)
{
	for (int prev = 0; prev < 2; prev++) {
		char *f = record(prev), *out = xstrdup("");
		struct strv l = { 0 };
		read_lines(f, &l);
		for (size_t i = 0; i < l.n; i++) {
			struct strv w = { 0 };
			sv_words(&w, l.v[i]);
			char *d = w.n == 6 && l.v[i][0] != '#' ? depends_renamed(w.v[3], a, b) : NULL;
			char *t = d ? xasprintf("%s%s %s %s %s %s %s\n", out, w.v[0], w.v[1], w.v[2], d, w.v[4], w.v[5])
			            : xasprintf("%s%s\n", out, l.v[i]);
			free(out); free(d);
			out = t;
			sv_free(&w);
		}
		if (l.n)
			write_file(f, out);
		sv_free(&l);
		free(f); free(out);
	}
}

/* every file of a kept folder is what was installed then */
static bool intact(const char *D)
{
	char *sf = xasprintf("%s/.meta/SUMS", D), hex[65];
	struct strv sums = { 0 };
	bool ok = is_file(sf);
	read_lines(sf, &sums);
	for (size_t i = 0; i < sums.n && ok; i++) {
		const char *rel = strstr(sums.v[i], "  ");
		char *f = rel ? xasprintf("%s/%s", D, rel + 2) : NULL;
		ok = f && sha256_file(f, hex) && !strncmp(hex, sums.v[i], 64);
		if (!ok)
			warn("%s: missing or changed since it was installed", f ? f : sf);
		free(f);
	}
	sv_free(&sums);
	free(sf);
	return ok;
}

static bool needs(const char *depends, const char *name)
{
	char *d = xstrdup(depends), *save = NULL;
	bool yes = false;
	for (char *w = strtok_r(d, ",", &save); w; w = strtok_r(NULL, ",", &save))
		yes |= !strcmp(w, name);
	free(d);
	return yes;
}

static bool in_names(const struct strv *lines, const char *name)
{
	for (size_t i = 0; i < lines->n; i++) {
		char *n = field(lines->v[i], 0);
		bool yes = !strcmp(n, name);
		free(n);
		if (yes)
			return true;
	}
	return false;
}

/* smoke rollback: the whole last update, or nothing. False: not wanted */
bool rollback(bool yes)
{
	struct strv old = { 0 }, added = { 0 }, back = { 0 }, gone = { 0 };
	bool bad = false;
	inv_init();
	if (!inv_sealed())
		die("inventory checksum mismatch - refusing to go back (smoke audit, then smoke seal)");
	if (!load(false, &old, &added)) {
		if (!rollback_on())
			die("nothing to go back to: old versions are not kept. For the next updates: rollback=yes in /etc/smoke/smoke.conf");
		die("nothing to go back to: there was no update since rollback was switched on, or it was undone already");
	}

	/* 1. what goes back, and which of the update's new packages leave again */
	for (size_t i = 0; i < old.n; i++) {
		char *n = field(old.v[i], 0), *d = field(old.v[i], 5);
		const struct inv_ent *e = inv_get(n);
		char *half = placing(n);   /* cut off between its links: they may lead into either build */
		if (e && (strcmp(e->folder, d) || half))
			sv_push(&back, old.v[i]);
		free(n); free(d); free(half);
	}
	for (size_t i = 0; i < added.n; i++) {
		const struct inv_ent *e = inv_get(added.v[i]);
		if (e && strcmp(e->reason, "explicit"))
			sv_push(&gone, added.v[i]);
	}
	for (bool again = true; again; ) {   /* one that is still needed stays, and what it needs */
		again = false;
		for (size_t i = 0; i < gone.n && !again; i++) {
			bool used = false;
			for (size_t j = 0; j < back.n && !used; j++) {
				char *d = field(back.v[j], 3);
				used = needs(d, gone.v[i]);
				free(d);
			}
			for (size_t j = 0; j < inv_count() && !used; j++)
				used = !in_names(&back, inv_at(j)->name) && !sv_has(&gone, inv_at(j)->name) &&
				       needs(inv_at(j)->depends, gone.v[i]);
			if (used) {
				free(gone.v[i]);
				gone.v[i] = gone.v[--gone.n];
				again = true;
			}
		}
	}

	/* 2. can it be done? Everything is checked before anything changes */
	for (size_t i = 0; i < back.n; i++) {
		struct strv w = { 0 }, files = { 0 }, deps = { 0 };
		sv_words(&w, back.v[i]);
		char *D = xasprintf("%s/%s/%s", PKGROOT, w.v[0], w.v[5]), *ff = xasprintf("%s/.meta/FILES", D);
		const struct inv_ent kept = { .name = w.v[0], .folder = w.v[5] };
		char *lp = xasprintf("%s/.meta/LAYOUT", D);
		if (!is_real_dir(D) || !is_file(lp) || !has_file_list(&kept) || !intact(D)) {
			warn("%s %s: its old files are not all there", w.v[0], w.v[1]);
			bad = true;
		}
		char *d = xstrdup(w.v[3]), *save = NULL;
		for (char *t = strtok_r(d, ",", &save); t; t = strtok_r(NULL, ",", &save))
			if (strcmp(t, "-") && !inv_get(t)) {
				warn("%s %s needs %s, which was removed since (smoke add %s)", w.v[0], w.v[1], t, t);
				bad = true;
			}
		free(d);
		read_lines(ff, &files);
		for (size_t j = 0; j < files.n; j++) {
			char *at = xasprintf("%s/%s", ROOT, files.v[j]), *o = link_owner(at);
			if (o && strcmp(o, w.v[0]) && inv_get(o) && !in_names(&back, o) && !sv_has(&gone, o)) {
				warn("%s %s: /%s belongs to %s now", w.v[0], w.v[1], files.v[j], o);
				bad = true;
			}
			free(at); free(o);
		}
		sv_free(&w); sv_free(&files); sv_free(&deps);
		free(D); free(ff); free(lp);
	}
	if (bad)
		die("this update cannot be undone as a whole (above): nothing changed");

	/* 3. shown, and asked */
	char *f = record(false), *p = record(true);
	struct strv l = { 0 };
	read_lines(f, &l);
	printf("Back to before: %s\n", l.n && starts_with(l.v[0], "# ") ? l.v[0] + 2 : "the last update");
	sv_free(&l);
	for (size_t i = 0; i < back.n; i++) {
		char *n = field(back.v[i], 0), *v = field(back.v[i], 1);
		printf("  %-22s %s -> %s\n", n, inv_get(n)->version, v);
		free(n); free(v);
	}
	for (size_t i = 0; i < gone.n; i++)
		printf("  %-22s %s: came with the update, removed again\n", gone.v[i], inv_get(gone.v[i])->version);
	if (!back.n && !gone.n)
		puts("  nothing of it is installed any more");
	else
		puts("This undoes the update's security fixes too. The next smoke update installs it again.");
	if ((back.n || gone.n) && !yes && !ask_yn("Go back?", false)) {
		puts("  nothing changed");
		free(f); free(p);
		return false;
	}

	/* 4. the reverse of the order they came in. Cut off here, smoke rollback goes on: what is
	 * back already is skipped */
	pending_begin("smoke rollback");
	for (size_t i = back.n; i-- > 0; ) {
		struct strv w = { 0 };
		sv_words(&w, back.v[i]);
		restore_pkg(w.v[0], w.v[1], w.v[2], w.v[3], w.v[4], w.v[5]);
		sv_free(&w);
	}
	for (size_t i = gone.n; i-- > 0; )
		remove_pkg(gone.v[i], true);
	placing_undo();
	unlink(f);
	if (is_file(p) && rename(p, f) != 0)   /* it had failed: the one before can be undone again */
		die("cannot rename %s", p);
	pending_forget();
	info("%zu package(s) back to the version before the update", back.n);
	free(f); free(p);
	sv_free(&old); sv_free(&added); sv_free(&back); sv_free(&gone);
	return true;
}
