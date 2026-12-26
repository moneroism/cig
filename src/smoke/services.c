/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * services.c - Layer 2: only services from installed packages start.
 *
 * With /etc/cig/listed-services, runsvdir supervises /run/service instead of /etc/service.
 * smoke services (rc.init: --boot) checks every service enabled in /etc/service and links
 * there only the ones an installed package made: /etc/service/<name> points at /etc/sv/<dir>,
 * and every file in that folder is the package's own, unchanged (the same as the pristine
 * copy in the package's .meta/root). Anything else is asked about on the console: y starts it for this
 * boot, a always (remembered in /etc/cig/services.allow with a digest of the folder: a later
 * change asks again), no answer = not started.
 */
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "smoke.h"

#define BOOT_WAIT_MS 30000   /* how long a boot question waits for an answer */

/* the package files below etc/sv, with the checksum of the copy the package installed (or a
 * link's target) */
struct svfile {
	char *rel, *pkg, *want;   /* want: the checksum of a file, "-> target" for a link */
};
static struct svfile *known;
static size_t nknown;

static void load_known(void)
{
	if (known)
		return;
	known = xmalloc(sizeof(*known));
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		char *D = xasprintf("%s/%s/%s", PKGROOT, e->name, e->folder);
		char *ff = xasprintf("%s/.meta/FILES", D);
		struct strv files = { 0 };
		read_lines(ff, &files);
		for (size_t j = 0; j < files.n; j++) {
			const char *rel = files.v[j];
			if (!starts_with(rel, "etc/sv/"))
				continue;
			char *prist = xasprintf("%s/.meta/root/%s", D, rel), *want = NULL;
			char *t = read_link(prist);
			if (t) {
				want = xasprintf("-> %s", t);
				free(t);
			} else {
				/* the pristine copy smoke keeps of every file outside /usr */
				char hex[65];
				struct stat st;
				if (lstat(prist, &st) == 0 && S_ISREG(st.st_mode) && sha256_file(prist, hex))
					want = xstrdup(hex);
			}
			free(prist);
			if (!want)   /* a folder, or no checksum: nothing to compare */
				continue;
			known = xrealloc(known, (nknown + 1) * sizeof(*known));
			known[nknown++] = (struct svfile){ xstrdup(rel), xstrdup(e->name), want };
		}
		sv_free(&files);
		free(ff); free(D);
	}
}

static const struct svfile *known_get(const char *rel)
{
	for (size_t i = 0; i < nknown; i++)
		if (!strcmp(known[i].rel, rel))
			return &known[i];
	return NULL;
}

/* what one service folder holds, relative to /etc/sv: "<rel> <checksum or -> target>" lines,
 * without runsv's supervise folders and the user's down file (it only keeps a service down) */
static void collect(const char *rel, struct strv *out, bool *odd)
{
	char *dir = xasprintf("%s/etc/sv/%s", ROOT, rel);
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d) {
		*odd = true;
		free(dir);
		return;
	}
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, "supervise"))
			continue;
		if (!strchr(rel, '/') && !strcmp(e->d_name, "down"))
			continue;
		char *r = xasprintf("%s/%s", rel, e->d_name), *p = xasprintf("%s/%s", dir, e->d_name);
		char *t = read_link(p), hex[65];
		struct stat st;
		if (t) {
			char *l = xasprintf("%s -> %s", r, t);
			sv_push(out, l);
			free(l);
			free(t);
		} else if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
			collect(r, out, odd);
		} else if (lstat(p, &st) == 0 && S_ISREG(st.st_mode) && sha256_file(p, hex)) {
			char *l = xasprintf("%s %s", r, hex);
			sv_push(out, l);
			free(l);
		} else {
			*odd = true;   /* a device, a fifo, an unreadable file */
		}
		free(r); free(p);
	}
	closedir(d);
	free(dir);
}

/* is /etc/service/<name> a package's service? Returns its folder below /etc/sv (to link) or
 * NULL; *why says what is wrong, *pkg who made it, digest identifies the folder's contents */
static char *check(const char *name, char **why, char **pkg, char digest[65])
{
	char *link = xasprintf("%s/etc/service/%s", ROOT, name), *t = read_link(link), *dir = NULL;
	*why = NULL;
	*pkg = NULL;
	digest[0] = '\0';
	free(link);
	if (!t) {
		*why = xstrdup("not a link to a folder in /etc/sv");
		return NULL;
	}
	const char *base = starts_with(t, "/etc/sv/") ? t + 8 : starts_with(t, "../sv/") ? t + 6 : NULL;
	if (!base || !*base || strchr(base, '/') || !strcmp(base, ".") || !strcmp(base, "..")) {
		*why = xasprintf("points at %s, not at a folder in /etc/sv", t);
		free(t);
		return NULL;
	}
	dir = xstrdup(base);
	free(t);

	struct strv have = { 0 };
	bool odd = false;
	collect(dir, &have, &odd);
	sv_sort(&have);
	{
		char *all = xasprintf("%s\n", dir);
		for (size_t i = 0; i < have.n; i++) {
			char *n = xasprintf("%s%s\n", all, have.v[i]);
			free(all);
			all = n;
		}
		sha256_hex(all, strlen(all), digest);
		free(all);
	}
	char *run = xasprintf("%s/etc/sv/%s/run", ROOT, dir);
	if (odd)
		*why = xasprintf("/etc/sv/%s is missing or holds something that is no file", dir);
	else if (!is_file(run))
		*why = xasprintf("/etc/sv/%s has no run script", dir);
	free(run);
	load_known();
	for (size_t i = 0; i < have.n && !*why; i++) {
		char *l = have.v[i], *sep = strchr(l, ' ');
		*sep = '\0';
		char *rel = xasprintf("etc/sv/%s", l);
		const struct svfile *k = known_get(rel);
		if (!k)
			*why = xasprintf("/%s is from no package", rel);
		else if (strcmp(k->want, sep + 1))
			*why = xasprintf("/%s was changed (not as %s installed it)", rel, k->pkg);
		else if (!*pkg)
			*pkg = xstrdup(k->pkg);
		*sep = ' ';
		free(rel);
	}
	if (!*why && !*pkg)
		*why = xasprintf("/etc/sv/%s is empty", dir);
	sv_free(&have);
	if (*why) {
		free(*pkg);
		*pkg = NULL;
		free(dir);
		return NULL;
	}
	return dir;
}

static bool layer2_on(void)
{
	char *m = xasprintf("%s/etc/cig/listed-services", ROOT);
	bool on = exists(m);
	free(m);
	return on;
}

static bool allowed(const char *name, const char *digest)
{
	char *f = xasprintf("%s/etc/cig/services.allow", ROOT), *want = xasprintf("%s %s", name, digest);
	struct strv l = { 0 };
	read_lines(f, &l);
	bool ok = sv_has(&l, want);
	sv_free(&l);
	free(f); free(want);
	return ok;
}

static void allow(const char *name, const char *digest)
{
	char *f = xasprintf("%s/etc/cig/services.allow", ROOT), *old = read_file(f), *out;
	struct strv l = { 0 };
	read_lines(f, &l);
	out = xstrdup(old ? "" : "# Layer 2: services allowed although no package made them (smoke services).\n"
	                         "# <name> <digest of its folder>: a changed folder is asked about again.\n");
	for (size_t i = 0; i < l.n; i++) {   /* an earlier answer for this name is replaced */
		if (starts_with(l.v[i], name) && l.v[i][strlen(name)] == ' ')
			continue;
		char *n = xasprintf("%s%s\n", out, l.v[i]);
		free(out);
		out = n;
	}
	char *n = xasprintf("%s%s %s\n", out, name, digest);
	free(out);
	umask(077);
	write_file(f, n);
	free(n); free(old); free(f);
	sv_free(&l);
}

/* y (this boot), a (always), anything else or no answer within the time (boot) = no */
static char question(const char *name, const char *why, bool boot)
{
	char buf[64];
	if (!isatty(0)) {
		printf("  %s: not started (%s); no terminal to ask\n", name, why);
		return 'n';
	}
	for (;;) {
		printf("  %s: %s.\n  Start it? y = this boot, a = always (until it changes), n = no%s [y/a/N] ",
		       name, why, boot ? " (30 s)" : "");
		fflush(stdout);
		if (boot) {
			struct pollfd p = { .fd = 0, .events = POLLIN };
			if (poll(&p, 1, BOOT_WAIT_MS) <= 0) {
				printf("\n  no answer: %s not started\n", name);
				return 'n';
			}
		}
		if (!fgets(buf, sizeof(buf), stdin))
			return 'n';
		char *a = buf + strspn(buf, " \t");
		size_t n = strlen(a);
		while (n && strchr(" \t\r\n", a[n - 1]))
			a[--n] = '\0';
		if (!n || !strcasecmp(a, "n") || !strcasecmp(a, "no"))
			return 'n';
		if (!strcasecmp(a, "y") || !strcasecmp(a, "yes"))
			return 'y';
		if (!strcasecmp(a, "a") || !strcasecmp(a, "always"))
			return 'a';
		printf("  please answer y, a or n\n");
	}
}

static void names_in(const char *dir, struct strv *out)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.')
			sv_push(out, e->d_name);
	if (d)
		closedir(d);
	sv_sort(out);
}

/* /run/service/<name> -> /etc/sv/<dir> (runsvdir starts it within 5 s) */
static void link_run(const char *name, const char *dir)
{
	char *l = xasprintf("%s/run/service/%s", ROOT, name), *t = xasprintf("/etc/sv/%s", dir);
	char *cur = read_link(l);
	if (!cur || strcmp(cur, t)) {
		char *tmp = xasprintf("%s.new", l);
		unlink(tmp);
		if (symlink(t, tmp) != 0 || rename(tmp, l) != 0)
			warn("cannot link %s: %s", l, strerror(errno));
		free(tmp);
	}
	free(cur); free(l); free(t);
}

/* after smoke changed packages: newly listed services start, removed ones stop; nothing is
 * asked (smoke services asks) */
void services_refresh(void)
{
	char *rs = xasprintf("%s/run/service", ROOT), *es = xasprintf("%s/etc/service", ROOT);
	/* a list that cannot be read is no empty list: that would stop every service */
	DIR *d = opendir(es);
	if (d)
		closedir(d);
	if (!d || !layer2_on() || !is_real_dir(rs)) {
		free(rs); free(es);
		return;
	}
	struct strv en = { 0 }, run = { 0 };
	names_in(es, &en);
	names_in(rs, &run);
	for (size_t i = 0; i < run.n; i++)
		if (!sv_has(&en, run.v[i])) {
			char *l = xasprintf("%s/%s", rs, run.v[i]);
			unlink(l);
			free(l);
		}
	for (size_t i = 0; i < en.n; i++) {
		char *why, *pkg, digest[65], *dir = check(en.v[i], &why, &pkg, digest);
		if (dir && !sv_has(&run, en.v[i])) {
			link_run(en.v[i], dir);
			info("Layer 2: %s started (from %s)", en.v[i], pkg);
		}
		free(dir); free(why); free(pkg);
	}
	sv_free(&en); sv_free(&run);
	free(rs); free(es);
}

int services_cmd(bool boot)
{
	char *rs = xasprintf("%s/run/service", ROOT), *es = xasprintf("%s/etc/service", ROOT);
	bool on = layer2_on();
	struct strv en = { 0 }, run = { 0 }, keep = { 0 };
	int refused = 0;
	if (!boot)
		printf("Layer 2 (only services from installed packages start): %s\n",
		       on ? "on" : "off (/etc/cig/listed-services is missing)");
	if (on)
		mkdir_p(rs);
	names_in(es, &en);
	names_in(rs, &run);
	for (size_t i = 0; i < en.n; i++) {
		const char *n = en.v[i];
		char *why, *pkg, digest[65], *dir = check(n, &why, &pkg, digest);
		bool start = dir != NULL;
		if (dir) {
			if (!boot)
				printf("  %-20s from %s\n", n, pkg);
		} else if (on && sv_has(&run, n) && !boot) {
			printf("  %-20s %s; running (started this boot)\n", n, why);
			sv_push(&keep, n);
		} else if (on && allowed(n, digest)) {
			printf("  %-20s %s; allowed (/etc/cig/services.allow)\n", n, why);
			start = true;
		} else if (on) {
			char a = question(n, why, boot);
			if (a == 'a')
				allow(n, digest);
			start = a != 'n';
			if (!start)
				refused++;
		} else {
			printf("  %-20s %s\n", n, why);
		}
		if (on && start) {
			/* an allowed folder that is no package's: link what /etc/service points at */
			if (!dir) {
				char *l = xasprintf("%s/%s", es, n), *t = read_link(l);
				if (t) {
					char *r = xasprintf("%s/run/service/%s", ROOT, n);
					unlink(r);
					if (symlink(t, r) != 0)
						warn("cannot link %s: %s", r, strerror(errno));
					free(r);
				}
				free(l); free(t);
			} else {
				link_run(n, dir);
			}
			sv_push(&keep, n);
		}
		free(dir); free(why); free(pkg);
	}
	/* what is no longer enabled, or was refused now, stops */
	for (size_t i = 0; on && i < run.n; i++)
		if (!sv_has(&keep, run.v[i])) {
			char *l = xasprintf("%s/%s", rs, run.v[i]);
			unlink(l);
			free(l);
		}
	if (refused)
		printf("Layer 2: %d service(s) not started. Asked again at the next boot or with: smoke services\n",
		       refused);
	sv_free(&en); sv_free(&run); sv_free(&keep);
	free(rs); free(es);
	return 0;
}
