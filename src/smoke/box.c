/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * box.c - smoke box: which of Alpine's desktop programs run in a box, and what each sees of your
 * files (docs/box.md). pledge -B makes the boxes; this shows and writes /etc/box/<name>, whose
 * lines are: on | off | unveil <perms> <path>. The file "default" holds for every program.
 */
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "smoke.h"

/* the programs whose start script names a box: "<name> B" in one by default, "<name> b" only when
 * told to; sorted. Only Alpine's have one. */
static void boxes(struct strv *out)
{
	char *dir = xasprintf("%s/usr/bin", ROOT);
	DIR *d = opendir(dir);
	struct strv all = { 0 };
	for (struct dirent *e; d && (e = readdir(d)); ) {
		char *p = xasprintf("%s/%s", dir, e->d_name), *to = read_link(p), line[512], name[256], b[2];
		free(p);
		p = to && starts_with(to, "/usr/pkg/alpine-") ? xasprintf("%s%s", ROOT, to) : NULL;
		free(to);
		FILE *f = p && is_file(p) ? fopen(p, "re") : NULL;
		free(p);
		if (!f)
			continue;
		if (fgets(line, sizeof(line), f) && starts_with(line, "#!"))   /* not a program itself */
			while (fgets(line, sizeof(line), f))
				if (sscanf(line, "exec pledge -%1[Bb] %255s", b, name) == 2) {
					char *s = xasprintf("%s %s", name, b);
					sv_push(&all, s);
					free(s);
				}
		fclose(f);
	}
	if (d)
		closedir(d);
	free(dir);
	sv_sort(&all);   /* "x B" before "x b" */
	for (size_t i = 0; i < all.n; i++) {
		size_t l = strlen(all.v[i]) - 1;
		if (!out->n || strncmp(out->v[out->n - 1], all.v[i], l) || strlen(out->v[out->n - 1]) != l + 1)
			sv_push(out, all.v[i]);
	}
	sv_free(&all);
}

static char *settings_of(const char *name)
{
	return xasprintf("%s/etc/box/%s", ROOT, name);
}

/* the path of an unveil line, or NULL */
static const char *unveiled(const char *l)
{
	if (!starts_with(l, "unveil "))
		return NULL;
	l += strspn(l + 6, " ") + 6;
	l += strcspn(l, " ");
	return l + strspn(l, " ");
}

/* one settings file: its last on or off (1, 0; as before when it has neither), its paths added */
static int look(const char *name, int on, struct strv *paths)
{
	char *f = settings_of(name);
	struct strv l = { 0 };
	read_lines(f, &l);
	for (size_t i = 0; i < l.n; i++) {
		const char *s = l.v[i] + strspn(l.v[i], " \t"), *p = unveiled(s);
		if (p && !sv_has(paths, p))
			sv_push(paths, p);
		else if (!strcmp(s, "on") || !strcmp(s, "off"))
			on = !s[2];
	}
	sv_free(&l);
	free(f);
	return on;
}

static int show(void)
{
	struct strv all = { 0 };
	boxes(&all);
	if (!all.n)
		puts("no program here has a box: only Alpine's desktop programs do");
	for (size_t i = 0; i < all.n; i++) {
		struct strv paths = { 0 };
		char *n = all.v[i], *b = strrchr(n, ' ');
		*b++ = '\0';
		if (look(n, look("default", *b == 'B', &paths), &paths)) {
			printf("%s: boxed in ~/.boxes/%s; sees also:", n, n);
			sv_sort(&paths);
			for (size_t j = 0; j < paths.n; j++)
				printf(" %s", paths.v[j]);
			putchar('\n');
		} else {
			printf("%s: no box\n", n);
		}
		sv_free(&paths);
	}
	sv_free(&all);
	return 0;
}

/* is path the folder, or in it? */
static bool in(const char *path, const char *dir)
{
	size_t l = strlen(dir);
	while (l && dir[l - 1] == '/')
		l--;
	return !strncmp(path, dir, l) && (path[l] == '/' || !path[l]);
}

/* arg as it is written down: ~/... in the user's home folder, otherwise from the root. As the user:
 * as root it is written already, and "~" would be root's. */
static char *written(const char *arg, const char *name, bool share)
{
	char *home = getenv("HOME") ? realpath(getenv("HOME"), NULL) : NULL, *p;
	if (starts_with(arg, "~/")) {
		p = xstrdup(arg);
	} else if (!(p = realpath(arg, NULL))) {
		if (share || *arg != '/')
			die("%s: no such file or folder", arg);
		p = xstrdup(arg);   /* it is gone, and may be taken back all the same */
	}
	for (size_t l = strlen(p); l > 2 && p[l - 1] == '/'; )
		p[--l] = '\0';
	if (home && *p == '/') {
		if (share && in(home, p))
			die("that is your whole home folder: then turn the box off (smoke box off %s)", name);
		if (in(p, home) && strlen(p) > strlen(home)) {
			char *r = xasprintf("~%s", p + strlen(home));
			free(p);
			p = r;
		}
	}
	free(home);
	if (!strcmp(p, "~/.boxes") || starts_with(p, "~/.boxes/"))
		die("the boxes themselves stay apart");
	if (strlen(p) > PATH_MAX - 64)
		die("%s: too long", arg);
	for (const char *c = p; *c; c++)
		if ((unsigned char)*c < ' ' || *c == 127)
			die("not a path that can be written down");
	for (const char *c = strchr(p, '/'); c; c = strchr(c, '/')) {
		size_t l = strcspn(++c, "/");
		if (!l || (l == 1 && *c == '.') || (l == 2 && !strncmp(c, "..", 2)))
			die("%s: write the path without \".\", \"..\" and \"//\"", arg);
	}
	return p;
}

/* smoke box ...: false when it is not understood. Before the change of user it only checks, and
 * puts the path into args as it is written down. */
bool box_args(int n, char **args)
{
	if (!n)
		return true;
	bool share = !strcmp(args[0], "share");
	if (!((n == 2 && (!strcmp(args[0], "on") || !strcmp(args[0], "off"))) ||
	      (n == 3 && (share || !strcmp(args[0], "unshare")))))
		return false;
	const char *name = args[1];
	if (!*name || *name == '.' || strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-") != strlen(name))
		die("not a program's name: %s", name);
	if (strcmp(name, "all") && strcmp(name, "default")) {
		struct strv all = { 0 };
		boxes(&all);
		bool found = false;
		for (size_t i = 0; i < all.n; i++)
			found |= !strncmp(all.v[i], name, strlen(name)) && strlen(all.v[i]) == strlen(name) + 2;
		sv_free(&all);
		if (!found)
			die("%s has no box (\"smoke box\" lists the programs that can)", name);
	}
	if (n == 3)
		args[2] = written(args[2], name, share);
	return true;
}

int box_cmd(int n, char **args)
{
	if (!n)
		return show();
	const char *name = strcmp(args[1], "all") ? args[1] : "default", *path = n == 3 ? args[2] : NULL;
	bool share = !strcmp(args[0], "share"), had = false;
	char *f = settings_of(name), *d = dir_name(f), *text = xstrdup("");
	char *want = share ? xasprintf("unveil rwc %s", path) : !path ? xstrdup(args[0]) : NULL;
	struct strv l = { 0 };

	read_lines(f, &l);
	/* "on all" takes "off all" back: file managers and terminals stay without a box */
	if (want && !path && !strcmp(name, "default") && !strcmp(want, "on")) {
		free(want);
		want = NULL;
	}
	if (want)
		sv_push(&l, want);
	for (size_t i = 0; i < l.n; i++) {
		const char *s = l.v[i] + strspn(l.v[i], " \t"), *p = unveiled(s);
		bool last = want && i == l.n - 1;
		if (!path && !last && (!strcmp(s, "on") || !strcmp(s, "off")))
			continue;
		if (path && !last && p && !strcmp(p, path)) {   /* share: once, with these rights */
			had = true;
			continue;
		}
		char *t = xasprintf("%s%s\n", text, l.v[i]);
		free(text);
		text = t;
	}
	if (path && !share && !had)
		die("%s was not shared with %s", path, args[1]);
	umask(022);
	mkdir_p(d);
	write_file(f, text);
	info("%s: from its next start", strcmp(name, "default") ? name : "every program");
	sv_free(&l);
	free(want);
	free(text);
	free(d);
	free(f);
	return 0;
}
