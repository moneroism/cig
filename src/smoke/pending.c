/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* pending.c - an add or update that did not finish. /usr/pkg/PENDING is there while one
 * changes the system: the command, then every package installed before it began. A power cut
 * leaves it behind, and so does an update that failed halfway */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "smoke.h"

static char *file;      /* set while this process is changing something */
static bool is_update;

/* packages that came after was was written and that nothing chosen or older needs */
static void left_over(const struct strv *was, struct strv *out)
{
	struct strv used = { 0 };
	inv_reload();   /* cigbuild's own smoke may have put dependencies in */
	for (size_t i = 0; i < inv_count(); i++)
		if (!strcmp(inv_at(i)->reason, "explicit") || sv_has(was, inv_at(i)->name))
			sv_push(&used, inv_at(i)->name);
	for (size_t i = 0; i < used.n; i++) {
		const struct inv_ent *e = inv_get(used.v[i]);
		char *d = e ? xstrdup(e->depends) : NULL, *save = NULL;
		for (char *w = d ? strtok_r(d, ",", &save) : NULL; w; w = strtok_r(NULL, ",", &save))
			if (!sv_has(&used, w))
				sv_push(&used, w);
		free(d);
	}
	for (size_t i = 0; i < inv_count(); i++)
		if (!sv_has(&used, inv_at(i)->name))
			sv_push(out, inv_at(i)->name);
	sv_free(&used);
}

static void show_left_over(const struct strv *was)
{
	struct strv left = { 0 };
	if (starts_with(was->v[0], "smoke update") || starts_with(was->v[0], "smoke rollback"))   /* the rest of it may need them */
		return;
	left_over(was, &left);
	if (left.n) {
		char *l = xstrdup("");
		for (size_t i = 0; i < left.n; i++) {
			char *n = xasprintf("%s %s", l, left.v[i]);
			free(l);
			l = n;
		}
		warn("installed for it, needed by nothing now:%s (smoke autoremove)", l);
		free(l);
	}
	sv_free(&left);
}

/* did an earlier command stop halfway? Shown; true if so */
bool pending_show(void)
{
	char *f = xasprintf("%s/PENDING", PKGROOT);
	struct strv was = { 0 };
	read_lines(f, &was);
	free(f);
	if (!was.n)
		return false;
	warn("'%s' did not finish%s", was.v[0],
	     starts_with(was.v[0], "smoke update") ? ": some packages may still be the old ones (smoke update goes on)" :
	     starts_with(was.v[0], "smoke rollback") ? ": some packages may still be the newer ones (smoke rollback goes on)" : "");
	show_left_over(&was);
	sv_free(&was);
	return true;
}

/* the process ends with the change unfinished: a failure, die() has said which */
static void failed(void)
{
	struct strv was = { 0 };
	if (!file)
		return;
	if (is_update) {   /* stays, for smoke audit and the next command */
		pending_show();
		return;
	}
	read_lines(file, &was);
	unlink(file);
	show_left_over(&was);
	sv_free(&was);
}

/* from here on something changes; what: the command */
void pending_begin(const char *what)
{
	if (file)
		return;
	inv_init();
	if (pending_show() && strcmp(what, "smoke update") && strcmp(what, "smoke rollback")) {
		char *f = xasprintf("%s/PENDING", PKGROOT), *was = read_file(f);
		size_t n = strlen(what);   /* the same command again finishes it */
		bool update_open = was && (starts_with(was, "smoke update") || starts_with(was, "smoke rollback")) && !(starts_with(was, what) && was[n] == '\n');
		free(f); free(was);
		if (update_open)   /* that one is still to be finished: its note stays */
			return;
	}
	char *s = xasprintf("%s\n", what);
	for (size_t i = 0; i < inv_count(); i++) {
		char *n = xasprintf("%s%s\n", s, inv_at(i)->name);
		free(s);
		s = n;
	}
	file = xasprintf("%s/PENDING", PKGROOT);
	is_update = starts_with(what, "smoke update") || starts_with(what, "smoke rollback");
	write_file(file, s);
	free(s);
	atexit(failed);
}

/* the change this process began is finished */
void pending_end(void)
{
	if (file)
		pending_forget();
}

/* nothing is open any more, not from an earlier command either */
void pending_forget(void)
{
	char *f = xasprintf("%s/PENDING", PKGROOT);
	unlink(f);
	free(f);
	free(file);
	file = NULL;
}

/* did any command not finish? */
bool pending_any(void)
{
	char *f = xasprintf("%s/PENDING", PKGROOT);
	bool yes = exists(f);
	free(f);
	return yes;
}

/* is there an update that did not finish? */
bool pending_update(void)
{
	char *f = xasprintf("%s/PENDING", PKGROOT), *was = read_file(f);
	bool yes = was && starts_with(was, "smoke update");
	free(f); free(was);
	return yes;
}

/* or a rollback? */
bool pending_rollback(void)
{
	char *f = xasprintf("%s/PENDING", PKGROOT), *was = read_file(f);
	bool yes = was && starts_with(was, "smoke rollback");
	free(f); free(was);
	return yes;
}

/* an update found nothing to do: one that was cut off is finished then (if it looked at
 * everything, or is the same command), an add that was cut off is still to be cleaned up */
void pending_nothing_to_do(const char *what)
{
	char *f = xasprintf("%s/PENDING", PKGROOT);
	struct strv was = { 0 };
	read_lines(f, &was);
	bool same = was.n && !strcmp(was.v[0], what);
	sv_free(&was);
	free(f);
	if (pending_update() && (same || !strcmp(what, "smoke update")))
		pending_forget();
	else
		pending_show();
}
