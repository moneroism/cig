/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* main.c - settings, commands and the questions smoke add asks */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "smoke.h"
#include "../libre/libre.h"

const char *ROOT, *PKGROOT, *INV, *CIG_VAR, *CIG_REPO, *CIGBUILD;
static bool repo_from_env;   /* CIG_REPO given (a checkout): its recipes are the ones to use */

static const char usage_text[] =
	"  smoke add [-c|-p] [-y] <pkg>.. add and install (-c compile here, -p prebuilt, -y no questions);\n"
	"                                 without a cig recipe: Alpine Linux's build (not verified by cig)\n"
	"  smoke add [-c] [-y] <url>      a forge repository's newest release, from a drafted recipe\n"
	"                                 (not reviewed: shown first)\n"
	"  smoke install ...              the same as smoke add\n"
	"  smoke remove  <pkg>...         remove, then its own dependencies nothing needs\n"
	"                                 (--essential: also what the system cannot run without)\n"
	"  smoke autoremove               remove every orphaned dependency\n"
	"  smoke update [-c|-p] [-y] [-l] [<pkg>...]\n"
	"                                 fetch the newest cig release (signature checked), rebuild what\n"
	"                                 its recipes changed, report new upstream releases\n"
	"                                 (-l/--local: the installed recipes only, no download)\n"
	"  smoke update --check [<pkg>..] only report\n"
	"  smoke rollback [-y]            undo the last update as a whole (off by default: rollback=yes in\n"
	"                                 /etc/smoke/smoke.conf keeps the old versions, which takes space)\n"
	"  smoke list [-a [<word>]]       installed packages, reason, who needs them\n"
	"                                 (-a: all available by category; a word searches them,\n"
	"                                 and Alpine's packages after cigbuild alpine --index)\n"
	"  smoke search <word>            the same as smoke list -a <word>\n"
	"  smoke why     <pkg>            why a package is installed\n"
	"  smoke files   <pkg>            files of a package\n"
	"  smoke mark    <reason> <pkg>   set reason: explicit | dependency | build\n"
	"  smoke hooks   <pkg>... | --all run a package's setup again (busybox first)\n"
	"  smoke audit [--quick]          check the system against the inventory\n"
	"                                 (--quick skips the package checksums)\n"
	"  smoke seal                     accept an inventory that was changed outside smoke\n"
	"                                 (shows the change, asks)\n"
	"  smoke libre                    how much of this system is free software (libre-meter)\n"
	"  smoke sign --all | <file>...   Layer 3: sign for the kernel (smoke signs what it installs)\n"
	"  smoke boot-menu                look for the systems of this computer again and write the menu\n"
	"                                 at its start (package limine; done with every new kernel too)\n"
	"  smoke box                      Alpine's desktop programs that run in a box, and what each sees\n"
	"  smoke box on|off <program>     (all: every program without a word of its own)\n"
	"  smoke box share|unshare <program> <path>\n"
	"                                 it may read and change this file or folder too, or no more\n"
	"  smoke services                 which enabled services are from installed packages; with Layer 2\n"
	"                                 on, starts those and asks about the others\n";

static _Noreturn void usage(void)
{
	fputs(usage_text, stdout);
	exit(1);
}

static char *joined(const struct strv *s)
{
	char *out = xstrdup("");
	for (size_t i = 0; i < s->n; i++) {
		char *n = xasprintf("%s%s%s", out, i ? " " : "", s->v[i]);
		free(out);
		out = n;
	}
	return out;
}

/* ---------------- queries ---------------- */

/* the value of a recipe's "key=" line (quotes dropped), or "" */
static char *recipe_var(const char *text, const char *key)
{
	size_t kl = strlen(key);
	for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		if (strncmp(l, key, kl) || l[kl] != '=')
			continue;
		const char *v = l + kl + 1;
		size_t n = strcspn(v, "\n");
		char *out = xasprintf("%.*s", (int)n, v);
		if (*out == '"' || *out == '\'') {
			memmove(out, out + 1, strlen(out));
			out[strcspn(out, "\"'")] = '\0';
		}
		return out;
	}
	return xstrdup("");
}

/* the installer's category order; recipes without a group are libraries and helpers */
static const char *const categories[] = { "desktop", "wayland", "terminal", "fonts", "graphics", "editors",
                                          "tools", "development", "network", "sound", "build", "base", "" };

/* case-insensitive substring */
static bool has_word(const char *s, const char *w)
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

/* an Alpine package that is a part of another (documentation, headers, completions, ...):
 * cig builds against its own headers and installs no documentation */
static bool alpine_part(const char *name)
{
	static const char *const ends[] = { "-doc", "-dev", "-dbg", "-pyc", "-lang", "-openrc", "-completion" };
	size_t n = strlen(name);
	for (size_t i = 0; i < sizeof(ends) / sizeof(*ends); i++) {
		size_t l = strlen(ends[i]);
		if (n > l && !strcmp(name + n - l, ends[i]))
			return true;
	}
	return false;
}

/* the indexes cigbuild alpine fetched and checked: $CIG_VAR/alpine/<branch>/<repo>/APKINDEX,
 * sorted (records of "X:value" lines, a blank line between them) */
static void alpine_indexes(struct strv *idx)
{
	char *top = xasprintf("%s/alpine", CIG_VAR);
	DIR *b = opendir(top);
	struct dirent *be, *re;
	while (b && (be = readdir(b))) {
		if (be->d_name[0] == '.')
			continue;
		char *bd = xasprintf("%s/%s", top, be->d_name);
		DIR *r = opendir(bd);
		while (r && (re = readdir(r))) {
			char *f = xasprintf("%s/%s/APKINDEX", bd, re->d_name);
			if (re->d_name[0] != '.' && is_file(f))
				sv_push(idx, f);
			free(f);
		}
		if (r)
			closedir(r);
		free(bd);
	}
	if (b)
		closedir(b);
	free(top);
	sv_sort(idx);
}

/* one index record (changed in place): its name, version, description and size (-1: unknown) */
static void alpine_fields(char *rec, const char **P, const char **V, const char **T, long *I)
{
	*P = NULL, *V = "", *T = "", *I = -1;
	for (char *l = rec, *e; l; l = e) {
		e = strchr(l, '\n');
		if (e)
			*e++ = 0;
		if (starts_with(l, "P:"))
			*P = l + 2;
		else if (starts_with(l, "V:"))
			*V = l + 2;
		else if (starts_with(l, "T:"))
			*T = l + 2;
		else if (starts_with(l, "I:"))
			*I = atol(l + 2);
	}
}

/* Alpine Linux's packages that match a word. Names cig has a recipe for are left out: cig's own
 * is used */
static void list_alpine(const char *word, const struct strv *cig)
{
	char *top = xasprintf("%s/alpine", CIG_VAR);
	struct strv idx = { 0 };
	alpine_indexes(&idx);
	if (!idx.n)
		puts("\nAlpine Linux's packages: not searched (cigbuild alpine --index fetches their list)");
	for (size_t k = 0; k < idx.n; k++) {
		char *text = read_file(idx.v[k]);
		if (!text)
			continue;
		bool head = false;
		const char *rel = idx.v[k] + strlen(top) + 1;   /* <branch>/<repo>/APKINDEX */
		for (char *rec = text, *next; rec && *rec; rec = next) {
			next = strstr(rec, "\n\n");
			if (next)
				*next = 0, next += 2;
			const char *P, *V, *T;
			long I;
			alpine_fields(rec, &P, &V, &T, &I);
			if (!P || sv_has(cig, P) || alpine_part(P) || (!has_word(P, word) && !has_word(T, word)))
				continue;
			if (!head) {
				printf("\nAlpine Linux %.*s (prebuilt by Alpine, not verified by cig: smoke add <name>)\n",
				       (int)(strrchr(rel, '/') - rel), rel);
				head = true;
			}
			char *mine = xasprintf("alpine-%s", P), *size = I < 0 ? xstrdup("") :
			             I >= 1048576 ? xasprintf("%.1f MiB", (double)I / 1048576) : xasprintf("%ld KiB", (I + 1023) / 1024);
			for (char *c = mine; *c; c++)
				*c = (char)tolower((unsigned char)*c);
			printf(" %c %-22s %9s  %s (%s)\n", inv_get(mine) ? '*' : ' ', P, size, T, V);
			free(mine);
			free(size);
		}
		free(text);
	}
	sv_free(&idx);
	free(top);
}

/* every recipe under its category: name, description, installed or not; word filters */
static void list_available(const char *word)
{
	char *dir = xasprintf("%s/packages", CIG_REPO);
	struct strv names = { 0 }, groups = { 0 }, descs = { 0 };
	/* installed sizes of the prebuilt packages: the package pool's (lib/pool.sh), the list an
	 * older installer kept, or the install medium's */
	char *sp = xasprintf("%s/pool/sizes", CIG_VAR), *sizes = read_file(sp);
	if (!sizes) {
		free(sp);
		sp = xasprintf("%s/prebuilt/sizes", CIG_VAR);
		sizes = read_file(sp);
	}
	if (!sizes) {
		free(sp);
		sp = xasprintf("%s/pkgs/sizes", CIG_VAR);   /* the install medium */
		sizes = read_file(sp);
	}
	free(sp);
	DIR *d = opendir(dir);
	struct dirent *de;
	if (!d)
		die("cannot read %s: %s", dir, strerror(errno));
	while ((de = readdir(d)))
		if (de->d_name[0] != '.')
			sv_push(&names, de->d_name);
	closedir(d);
	sv_sort(&names);
	for (size_t i = 0; i < names.n; i++) {
		char *p = xasprintf("%s/%s/recipe", dir, names.v[i]), *text = read_file(p);
		char *group = text ? recipe_var(text, "group") : xstrdup(""), *desc = xstrdup("");
		if (text && starts_with(text, "# ")) {   /* "# name - what it is" */
			const char *dash = strstr(text, " - ");
			size_t n = strcspn(text, "\n");
			if (dash && (size_t)(dash - text) < n) {
				free(desc);
				desc = xasprintf("%.*s", (int)(n - (size_t)(dash + 3 - text)), dash + 3);
			}
		}
		/* the size first (a long description is cut at the screen's edge), then whether its
		 * upstream signs anything (signature= other than "-") */
		char *sig = text ? recipe_var(text, "signature") : xstrdup(""), *size = xstrdup(""), *w, *sv = NULL;
		bool signed_up = false;
		for (w = strtok_r(sig, " \t", &sv); w && !signed_up; w = strtok_r(NULL, " \t", &sv))
			signed_up = strcmp(w, "-") != 0;
		if (sizes) {
			char *needle = xasprintf("\n%s ", names.v[i]), *hay = xasprintf("\n%s", sizes), *hit = strstr(hay, needle);
			if (hit) {
				long kib = atol(hit + strlen(needle));
				free(size);
				size = kib >= 1024 ? xasprintf("%.1f MiB", (double)kib / 1024) : xasprintf("%ld KiB", kib);
			}
			free(needle);
			free(hay);
		}
		char *full = xasprintf("%9s  %s%s", size, desc, signed_up ? "" : " (unsigned upstream)");
		free(desc);
		desc = full;
		free(size);
		free(sig);
		sv_push(&groups, group);
		sv_push(&descs, desc);
		free(group);
		free(desc);
		free(text);
		free(p);
	}
	size_t ncat = sizeof(categories) / sizeof(*categories);
	for (size_t c = 0; c <= ncat; c++) {   /* the last round: categories not in the list */
		bool head = false;
		for (size_t i = 0; i < names.n; i++) {
			bool known = false;
			for (size_t j = 0; j < ncat; j++)
				known |= !strcmp(groups.v[i], categories[j]);
			if (c < ncat ? strcmp(groups.v[i], categories[c]) : known)
				continue;
			if (!has_word(names.v[i], word) && !has_word(descs.v[i], word) && !has_word(groups.v[i], word))
				continue;
			if (!head) {
				printf("%s%s\n", c ? "\n" : "", c < ncat && !*categories[c] ? "libraries and helpers" :
				       c < ncat ? categories[c] : groups.v[i]);
				head = true;
			}
			printf(" %c %-22s %s\n", inv_get(names.v[i]) ? '*' : ' ', names.v[i], descs.v[i]);
		}
	}
	if (*word)   /* all of Alpine's would be thousands of lines */
		list_alpine(word, &names);
	puts(sizes ? "\n* installed; sizes: installed size of the package itself" : "\n* installed");
	free(sizes);
	sv_free(&names);
	sv_free(&groups);
	sv_free(&descs);
	free(dir);
}

static void list_pkgs(void)
{
	printf("%-24s %-22s %-11s %s\n", "NAME", "VERSION", "REASON", "NEEDED-BY");
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		struct strv users = { 0 };
		needed_by(e->name, &users);
		char *u = joined(&users);
		printf("%-24s %-22s %-11s %s\n", e->name, e->version, e->reason, u);
		free(u);
		sv_free(&users);
	}
}

static void why_pkg(const char *name, const char *indent)
{
	const struct inv_ent *e = inv_get(name);
	static struct strv shown;
	struct strv users = { 0 };
	if (!e)
		die("%s is not installed", name);
	printf("%s%s (%s)\n", indent, name, e->reason);
	needed_by(name, &users);
	if (users.n && sv_has(&shown, name)) {   /* needed in several ways, or a circle */
		printf("%*s(see above)\n", (int)(strspn(indent, " ") + 2), "");
		sv_free(&users);
		return;
	}
	sv_push(&shown, name);
	/* one "needed by" a line, two spaces deeper each time */
	char *sub = xasprintf("%*sneeded by ", (int)(strspn(indent, " ") + 2), "");
	for (size_t i = 0; i < users.n; i++)
		why_pkg(users.v[i], sub);
	free(sub);
	sv_free(&users);
}

static void files_pkg(const char *name)
{
	const struct inv_ent *e = inv_get(name);
	struct strv files = { 0 };
	if (!e)
		die("%s is not installed", name);
	char *p = xasprintf("%s/%s/%s/.meta/FILES", PKGROOT, name, e->folder);
	read_lines(p, &files);
	for (size_t i = 0; i < files.n; i++)
		printf("/%s\n", files.v[i]);
	sv_free(&files);
	free(p);
}

static void mark_pkg(const char *reason, const char *name)
{
	const struct inv_ent *e;
	if (strcmp(reason, "explicit") && strcmp(reason, "dependency") && strcmp(reason, "build"))
		die("reason must be explicit, dependency or build");
	if (!(e = inv_get(name)))
		die("%s is not installed", name);
	char *v = xstrdup(e->version), *d = xstrdup(e->depends), *s = xstrdup(e->sha), *f = xstrdup(e->folder);
	inv_put(name, v, reason, d, s, f);
	info("%s: marked %s", name, reason);
	free(v); free(d); free(s); free(f);
}

/* ---------------- add ---------------- */

/* non-interactive -> the default */
bool ask_yn(const char *q, bool def)
{
	char buf[64];
	if (!isatty(0))
		return def;
	for (;;) {
		printf("%s [%s] ", q, def ? "Y/n" : "y/N");
		fflush(stdout);
		if (!fgets(buf, sizeof(buf), stdin))
			return def;
		/* surrounding blanks do not count; anything but yes/no is asked again, never taken
		 * as no (a Cyrillic "у" looks like y) */
		char *a = buf + strspn(buf, " \t");
		size_t n = strlen(a);
		while (n && strchr(" \t\r\n", a[n - 1]))
			a[--n] = '\0';
		if (!n)
			return def;
		if (!strcasecmp(a, "y") || !strcasecmp(a, "yes"))
			return true;
		if (!strcasecmp(a, "n") || !strcasecmp(a, "no"))
			return false;
		printf("  please answer y or n\n");
	}
}

/* smoke seal: smoke refuses to write an inventory that was changed outside it. Show what
 * changed since it was last sealed and, on a yes, seal it as it is now */
static int seal_cmd(void)
{
	struct strv gone = { 0 }, added = { 0 };
	if (!exists(INV))
		die("no inventory at %s", INV);
	if (inv_sealed()) {
		info("the inventory is sealed: nothing to do");
		return 0;
	}
	if (inv_changes(&gone, &added)) {
		puts("The inventory was changed outside smoke since it was last sealed:");
		for (size_t i = 0; i < gone.n; i++)
			printf("  - %s\n", gone.v[i]);
		for (size_t i = 0; i < added.n; i++)
			printf("  + %s\n", added.v[i]);
		if (!gone.n && !added.n)
			puts("  (the same lines: only their order or the blanks differ)");
	} else {
		puts("The inventory was changed outside smoke. What changed cannot be shown: there is no\n"
		     "copy of the sealed inventory (it was sealed by an older smoke), or the copy or the\n"
		     "checksum was changed too. `smoke audit` compares the inventory with the system.");
	}
	sv_free(&gone);
	sv_free(&added);
	if (!ask_yn("Seal the inventory as it is now?", false)) {
		puts("Nothing sealed.");
		return 1;
	}
	inv_reseal();
	info("inventory sealed (smoke audit checks it against the system)");
	return 0;
}

/* a line "key:  value" of `cigbuild info` */
static char *info_field(const char *info_out, const char *key)
{
	char *copy = xstrdup(info_out), *save = NULL, *val = NULL;
	size_t kl = strlen(key);
	for (char *l = strtok_r(copy, "\n", &save); l && !val; l = strtok_r(NULL, "\n", &save))
		if (!strncmp(l, key, kl) && l[kl] == ':')
			val = xstrdup(l + kl + 1 + strspn(l + kl + 1, " "));
	free(copy);
	return val;
}

/* prebuilt packages: the install media's (CIG_PKG_MIRROR), the ones an older installer kept on
 * this system ($CIG_VAR/prebuilt), or cig's package pool (cigbuild prebuilt, lib/pool.sh: a
 * signed index lists every file's SHA256). cigbuild takes prebuilt packages only while
 * CIG_PKG_MIRROR is set, so compiling unsets it: every missing dependency is then compiled too */
static void use_prebuilt(bool yes)
{
	if (!yes) {
		unsetenv("CIG_PKG_MIRROR");
	} else if (!getenv("CIG_PKG_MIRROR")) {
		char *m = xasprintf("%s/prebuilt", CIG_VAR);
		if (setenv("CIG_PKG_MIRROR", m, 1) != 0)
			die("setenv: %s", strerror(errno));
		free(m);
	}
}

/* the prebuilt package file f of name, when there is one: local, or from the package pool */
static void prebuilt_get(const char *name, const char *f)
{
	if (is_file(f))
		return;
	char *argv[] = { (char *)CIGBUILD, "prebuilt", (char *)name, NULL };
	run(argv, -1);   /* its messages explain a miss; the callers check the file */
}

enum compile { ASK, YES, NO };

/* what a package file itself depends on */
static void file_depends(const char *f, struct strv *out)
{
	const char *text = package_text(f);
	char *d = text ? meta_field(text, "depends") : NULL;
	if (!d)
		die("%s: no package information in it", f);
	sv_words(out, d);
	free(d);
}

/* every prebuilt package of order, before the first one goes in: one that cannot be had stops
 * here, with the system as it was. A package may need more than its recipe says on this
 * machine (the pool's Mesa is built for every GPU): those are fetched too, shown, and asked
 * about. Programs from Alpine last: they are packed on this machine, hundreds for some, and in
 * vain when one of cig's own is missing. false: not wanted */
static bool fetch_all(struct strv *order, bool yes)
{
	size_t planned = order->n, own = 0;
	struct strv got = { 0 };
	bool missing = false;
	for (size_t i = 0, pass = 0; pass < 2; i++) {
		if (i >= order->n) {
			if (pass++ || missing)
				break;
			own = i;   /* what came along until here is done, except Alpine's */
			i = (size_t)-1;
			continue;
		}
		bool alpine = starts_with(order->v[i], "alpine-");
		if (pass ? !alpine && i < own : alpine)
			continue;
		const char *n = order->v[i], *f = plan_file(n);
		struct strv deps = { 0 }, more = { 0 };
		if (!f)
			die("no recipe for %s, nothing changed", n);
		if (!is_file(f) && alpine)   /* packed here, from Alpine's package */
			free(pkgfile_of(n, true));
		if (!is_file(f)) {
			prebuilt_get(n, f);
			if (is_file(f))
				sv_push(&got, f);
		}
		if (!is_file(f)) {
			warn("%s %s: no prebuilt package (on this system or in cig's package pool)", n, plan_version(n));
			missing = true;
			continue;
		}
		file_depends(f, &deps);
		plan_needs(n, &deps);
		for (size_t j = 0; j < deps.n; j++)
			if (!inv_get(deps.v[j]) && !sv_has(order, deps.v[j]))
				sv_push(&more, deps.v[j]);
		if (more.n) {
			plan_more(&more, false);
			for (size_t j = 0; j < more.n; j++)
				sv_push(order, more.v[j]);
		}
		sv_free(&deps); sv_free(&more);
	}
	if (missing)   /* a later smoke update -c must compile them, not find these */
		for (size_t i = 0; i < got.n; i++)
			unlink(got.v[i]);
	sv_free(&got);
	if (missing)
		die("nothing changed; compile instead (-c), or add the ones above with smoke add -c first");
	if (order->n == planned)
		return true;
	printf("  the prebuilt packages also need:");
	for (size_t i = planned; i < order->n; i++)
		printf(" %s %s%s", order->v[i], plan_version(order->v[i]), i + 1 < order->n ? "," : "\n");
	return yes || ask_yn("Install these too?", false);
}

/* "  <what>: b 1.2-1, c 3-1": the packages of order that come along with name, at run time or
 * only to compile it */
/* names and what they need, fetched, in order and without conflicts: ready to go in. Dies when
 * something is in the way (a circle in the packages themselves too); false: not wanted */
static bool get_prebuilt(const struct strv *names, struct strv *order, bool yes)
{
	if (!fetch_all(order, yes))
		return false;
	sv_free(order);
	plan_order(names, false, false, order);
	claims_check(order);
	return true;
}

static void print_plan(const char *what, const char *name, const struct strv *order, bool runtime)
{
	bool any = false;
	for (size_t i = 0; i < order->n; i++) {
		const char *n = order->v[i];
		if (!strcmp(n, name) || plan_runtime(name, n) != runtime)
			continue;
		if (any)
			printf(", %s %s", n, plan_version(n));
		else
			printf("  %s: %s %s", what, n, plan_version(n));
		any = true;
	}
	if (any)
		putchar('\n');
}

/* a word in the name files: "<word> <target> [<key>]" lines, the user's /etc/smoke/names
 * first, then cig's own (next to its recipes). The target, or NULL; *from: which file */
static char *name_lookup(const char *word, char **from)
{
	char *files[] = { xasprintf("%s/etc/smoke/names", ROOT), xasprintf("%s/names", CIG_REPO) }, *t = NULL;
	for (size_t i = 0; i < 2 && !t; i++) {
		struct strv l = { 0 };
		read_lines(files[i], &l);
		for (size_t j = 0; j < l.n && !t; j++) {
			char *save = NULL, *w = strtok_r(l.v[j], " \t", &save), *target = strtok_r(NULL, " \t", &save);
			if (w && *w != '#' && target && !strcmp(w, word)) {
				t = xstrdup(target);
				*from = xstrdup(files[i]);
			}
		}
		sv_free(&l);
	}
	free(files[0]);
	free(files[1]);
	return t;
}

/* Alpine's record of a package (name compared without case): name, version, description, all
 * allocated; false: no index has it */
static bool alpine_record(const char *name, char **P, char **V, char **T)
{
	struct strv idx = { 0 };
	bool found = false;
	alpine_indexes(&idx);
	for (size_t k = idx.n; k-- > 0 && !found;) {   /* the newest branch first */
		char *text = read_file(idx.v[k]);
		for (char *rec = text, *next; rec && *rec && !found; rec = next) {
			next = strstr(rec, "\n\n");
			if (next)
				*next = 0, next += 2;
			const char *p, *v, *t;
			long size;
			alpine_fields(rec, &p, &v, &t, &size);
			if (p && !strcasecmp(p, name)) {
				*P = xstrdup(p), *V = xstrdup(v), *T = xstrdup(t);
				found = true;
			}
		}
		free(text);
	}
	sv_free(&idx);
	return found;
}

/* a program built elsewhere (Alpine's) may need what a library here does not have */
static void fits(const char *name)
{
	if (audit_libraries(name))
		warn("%s: installed, but it does not fit this system (smoke remove %s)", name, name);
}

/* name; or alpine-<name> if that is what is installed (smoke add mpv installs alpine-mpv); or the
 * installed package the name files know under it (smoke, kernel: cig-tools, linux) */
static char *installed_name(const char *name)
{
	char *a = xasprintf("alpine-%s", name);
	bool is_alpine = !inv_get(name) && inv_get(a);
	char *r = xstrdup(is_alpine ? a : name), *from = NULL;
	char *t = inv_get(r) ? NULL : name_lookup(name, &from);
	if (t && inv_get(t)) {
		free(r);
		r = xstrdup(t);
	}
	free(a); free(t); free(from);
	return r;
}

/* the record of name, or of name without "alpine-" (smoke add alpine-jq) */
static bool alpine_lookup(const char *name, char **P, char **V, char **T)
{
	return alpine_record(name, P, V, T) ||
	       (starts_with(name, "alpine-") && alpine_record(name + strlen("alpine-"), P, V, T));
}

static void alpine_notice(const char *notice)
{
	char *bar = xstrdup(notice);
	memset(bar, '=', strlen(bar));
	printf("\n[%s]\n[%s]\n[%s]\n\n", bar, notice, bar);
	free(bar);
}

/* cigbuild alpine <what>: checked, and packed here. smoke installs it itself */
static void alpine_import(const char *what)
{
	char *argv[] = { (char *)CIGBUILD, "alpine", (char *)what, NULL };
	if (setenv("CIG_ALPINE_QUIET", "1", 1) != 0)
		die("setenv: %s", strerror(errno));
	if (run(argv, -1) != 0)
		die("cigbuild alpine %s failed", what);
	unsetenv("CIG_ALPINE_QUIET");
}

/* a set's recipes name what was missing here when they were written: since then one of cig's packages may have
 * brought it (an install that failed half-way, then GTK: alpine-gdk-pixbuf beside gdk-pixbuf). Installed: kept */
static bool set_stale(const char *recipe)
{
	struct stat r, i;
	if (inv_get(recipe))
		return false;
	char *p = recipe_path(recipe);
	bool stale = p && stat(p, &r) == 0 && stat(INV, &i) == 0 && r.st_mtime < i.st_mtime;
	free(p);
	return stale;
}

/* one of cig's packages may need a set of Alpine's (plasma: alpine-set-plasma, alpine-sets), whose
 * recipes are written on this machine: before anything can be planned. false: not wanted */
static bool alpine_sets(const char *name, bool yes)
{
	struct strv me = { 0 }, all = { 0 };
	bool go = true;
	sv_push(&me, name);
	plan_load(&me, false);
	plan_names(&all);
	for (size_t i = 0; go && i < all.n; i++) {
		const char *set = all.v[i] + strlen("alpine-");
		if (!starts_with(all.v[i], "alpine-set-") || (plan_version(all.v[i]) && !set_stale(all.v[i])))
			continue;
		alpine_notice("NOTICE: most of this comes from alpine's pool, it has not been independently verified.");
		printf("  %s needs Alpine Linux's packages for it%s\n", name,
		       !strcmp(set, "set-plasma") || !strcmp(set, "set-gnome") ? ": several hundred, over 1 GB when installed" : "");
		printf("  checked: Alpine's signed index and each package's own signature; no upstream source\n");
		go = yes || ask_yn("Fetch and pack them?", false);
		if (go)
			alpine_import(set);
	}
	sv_free(&me); sv_free(&all);
	return go;
}

/* a package cig has no recipe for, from Alpine Linux's pool: cigbuild alpine checks Alpine's
 * signatures and writes a local recipe alpine-<name> (docs/alpine.md), smoke installs it.
 * imported: the local recipe is there already (the installer imports first), only install it */
static void add_alpine(const char *name, enum compile compile, bool yes, bool imported)
{
	char *P = NULL, *V = NULL, *T = NULL;
	bool found = imported || alpine_lookup(name, &P, &V, &T);
	if (!found) {   /* no index yet, or an older one: fetch and check it once */
		char *argv[] = { (char *)CIGBUILD, "alpine", "--index", NULL };
		info("%s: no cig recipe; looking in Alpine Linux's package list", name);
		found = run(argv, -1) == 0 && alpine_lookup(name, &P, &V, &T);
	}
	if (!found)
		die("unknown package: %s (no recipe, not in %s/etc/smoke/names or %s/names, not in Alpine Linux)",
		    name, ROOT, CIG_REPO);
	if (compile == YES)
		die("%s is only in Alpine Linux's pool, as Alpine's build: -c cannot compile it here (add it without -c)",
		    name);
	char *mine = imported ? xstrdup(name) : xasprintf("alpine-%s", P);
	for (char *c = mine; *c; c++)
		*c = (char)tolower((unsigned char)*c);

	alpine_notice("NOTICE: this package is from alpine's pool, it has not been independently verified.");
	if (!imported)
		printf("  %s %s (Alpine Linux): %s\n", P, V, T);
	printf("  checked: Alpine's signed index and the package's own signature; no upstream source\n");
	printf("  build: Alpine's binaries, installed as %s (missing libraries from Alpine too)\n", mine);

	char *q = xasprintf("Install %s?", mine);
	bool go = yes || ask_yn(q, false);
	free(q);
	if (!go) {
		puts("  skipped");
	} else if (!imported) {
		alpine_import(P);
	}
	if (go) {   /* all of them packed first, so that a conflict is found before one goes in */
		struct strv me = { 0 }, order = { 0 };
		char *what = xasprintf("smoke add %s", mine);
		sv_push(&me, mine);
		use_prebuilt(true);   /* cig's own packages among them: the prebuilt ones, if there are any */
		plan_load(&me, false);
		plan_order(&me, false, false, &order);
		for (size_t i = 0; i < order.n; i++) {
			if (!starts_with(order.v[i], "alpine-"))   /* cig's own: from its pool, if it is there */
				prebuilt_get(order.v[i], plan_file(order.v[i]));
			if (compile == NO && !starts_with(order.v[i], "alpine-") && !is_file(plan_file(order.v[i])))
				die("%s needs %s, which has no prebuilt package; nothing changed (add it with -c first)", mine, order.v[i]);
			free(pkgfile_of(order.v[i], true));
		}
		claims_check(&order);
		pending_begin(what);
		install_pkg(mine, "explicit");
		fits(mine);
		free(what);
		sv_free(&me); sv_free(&order);
	}
	free(mine); free(P); free(V); free(T);
}

static void add_pkg(const char *name, enum compile compile, bool yes);

/* smoke add <url> (or a name-file word that names a link): no recipe yet. cigbuild draft
 * writes one from the repository's newest release (lib/draft.sh: local, not reviewed); it is
 * shown, then added like any package, compiled here */
static void add_url(const char *url, enum compile compile, bool yes)
{
	char *argv[] = { (char *)CIGBUILD, "draft", (char *)url, NULL };
	char *out = capture(argv);   /* the draft and the messages on stderr, the name on stdout */
	if (!out)
		die("no recipe could be drafted from %s (above)", url);
	out[strcspn(out, "\n")] = '\0';
	char *rp = valid_name(out) ? recipe_path(out) : NULL;
	if (!rp || !is_file(rp))
		die("cigbuild draft gave no package name for %s", url);
	char *ours = xasprintf("%s/packages/", CIG_REPO);
	bool reviewed = starts_with(rp, ours);   /* cig's own recipe for that repository */
	free(rp);
	free(ours);
	if (!reviewed) {
		if (compile == NO)
			die("%s: a drafted recipe has no prebuilt package: add it without -p", url);
		puts("\n  This recipe was written by a program from the repository, not reviewed by anyone.\n"
		     "  Its source has no signature: it is trusted on first use. Read it above before you say yes.");
		compile = YES;
	}
	add_pkg(out, compile, yes);
	free(out);
}

static void add_pkg(const char *name, enum compile compile, bool yes)
{
	char *recipe = recipe_path(name), *f, *out, *version, *src, *sig;
	const struct inv_ent *e;
	char hex[65];

	if (strstr(name, "://")) {
		free(recipe);
		add_url(name, compile, yes);
		return;
	}
	if (!valid_name(name))   /* a path in the name would make cigbuild source any file */
		die("not a package name: %s", name);
	if (!is_file(recipe)) {
		char *from = NULL, *t = name_lookup(name, &from);
		if (t && strstr(t, "://")) {   /* a link: a drafted recipe */
			info("%s is %s (%s)", name, t, from);
			free(recipe);
			free(from);
			add_url(t, compile, yes);
			free(t);
			return;
		}
		char *tr = t && valid_name(t) ? recipe_path(t) : NULL;
		bool ok = tr && is_file(tr);   /* a recipe itself: names never chain */
		free(tr);
		if (!ok && t)
			die("%s names %s as %s, which is not a package (no recipe)", from, name, t);
		if (!ok) {   /* not cig's: Alpine Linux's pool, if it has it */
			free(t);
			free(from);
			free(recipe);
			add_alpine(name, compile, yes, false);
			return;
		}
		info("%s is the package %s (%s)", name, t, from);
		free(from);
		free(recipe);
		add_pkg(t, compile, yes);
		free(t);
		return;
	}
	bool alpine = starts_with(name, "alpine-") && !starts_with(recipe, CIG_REPO);   /* imported earlier */
	free(recipe);

	if (pending_any() && inv_sealed())
		take_over_all();
	if ((e = inv_get(name)) && compile != YES) {
		f = pkgfile_of(name, false);
		if (is_file(f) && sha256_file(f, hex) && !strcmp(hex, e->sha) && has_file_list(e)) {
			if (strcmp(e->reason, "explicit"))
				mark_pkg("explicit", name);
			info("%s is already added", name);
			free(f);
			return;
		}
		free(f);
	}
	if (alpine) {
		add_alpine(name, compile, yes, true);
		return;
	}

	if (!alpine_sets(name, yes)) {
		puts("  skipped");
		return;
	}

	/* 1. compile on this device? */
	if (compile == ASK) {
		char *q = xasprintf("Compile %s on this device?", name);
		compile = yes || ask_yn(q, true) ? YES : NO;
		free(q);
	}
	use_prebuilt(compile == NO);
	f = pkgfile_of(name, false);
	if (compile == NO)   /* a prebuilt package from the install media */
		prebuilt_get(name, f);
	if (compile == NO && !is_file(f))
		die("%s: no prebuilt package (on this system or in cig's package pool); add it with -c to compile", name);
	/* compiling for this system needs build tools; offer them once */
	if (compile == YES && !*ROOT && !in_path("cc")) {
		puts("Build tools (compiler, make, ...) are not installed; they are needed to compile.");
		if (yes || ask_yn("Install build tools now?", false)) {
			struct strv tools = { 0 }, all = { 0 };
			char *what = xasprintf("smoke add %s", name);
			use_prebuilt(true);   /* nothing can compile them yet */
			sv_push(&tools, "build-tools");
			plan_load(&tools, false);
			plan_order(&tools, false, false, &all);
			if (!get_prebuilt(&tools, &all, yes))
				die("%s: not compiled (no build tools)", name);
			pending_begin(what);
			install_pkg("build-tools", "explicit");
			free(what);
			use_prebuilt(false);
			sv_free(&tools); sv_free(&all);
		} else
			die("%s: not compiled (no build tools)", name);
	}

	/* 2. what is about to be installed, and everything that comes with it */
	struct strv me = { 0 }, order = { 0 };
	sv_push(&me, name);
	plan_load(&me, compile == YES);
	plan_order(&me, false, compile == YES, &order);
	{
		char *argv[] = { (char *)CIGBUILD, "info", (char *)name, NULL };
		if (!(out = capture(argv)))
			die("cigbuild info %s failed", name);
	}
	version = info_field(out, "version");
	src = info_field(out, "source");
	sig = info_field(out, "signature");   /* expanded by cigbuild ($version filled in) */
	if (sig && (!*sig || !strcmp(sig, "-"))) {
		free(sig);
		sig = NULL;
	}
	printf("  %s %s\n", name, version ? version : "?");
	if (src && *src) {
		char *s = src, *colons;
		s[strcspn(s, " \t")] = '\0';
		if ((colons = strstr(s, "::")))
			s = colons + 2;
		printf("  source: %s\n", s);
		if (!sig)
			printf("  warning: %s has no upstream signature recorded (source checked against its pinned SHA256 only)\n", name);
		else
			printf("  signed upstream: %s\n", sig);
	}   /* no source: cig's own or a meta package, nothing is downloaded */
	printf("  build: %s\n", compile == YES ? "compile on this device (missing dependencies too)"
	                                        : "prebuilt package");
	print_plan("also installs", name, &order, true);
	print_plan("only to compile, removed afterwards", name, &order, false);
	char *note = info_field(out, "notice");   /* what it changes for the whole system (notice= in its recipe) */
	if (note && *note)
		printf("\n  WARNING: %s\n\n", note);
	free(note);

	/* 3. install? */
	char *q = xasprintf("Install %s?", name);
	bool go = yes || ask_yn(q, false);
	free(q);
	if (go && compile == NO)
		go = get_prebuilt(&me, &order, yes);
	if (!go) {
		puts("  skipped");
	} else {
		if (compile == YES) {
			char *s = xasprintf("%s.sha256", f);
			unlink(f);
			unlink(s);
			free(s);
		}
		char *what = xasprintf("smoke add %s", name);
		pending_begin(what);
		install_pkg(name, "explicit");
		fits(name);
		free(what);
	}
	free(out); free(version); free(src); free(sig); free(f);
	sv_free(&me); sv_free(&order);
}

/* ---------------- update ---------------- */

/*
 * sync_repo: cig's newest release (cigbuild sync: downloaded, checked with gpgv against the
 * release key, never older than what is installed). A newer one becomes the recipes this
 * update plans with, so cig-tools is rebuilt from it like any package whose recipe changed.
 * A release that does not verify stops the update; no release key, no gpgv or no network
 * only leave the installed recipes.
 */
static void sync_repo(bool check)
{
	char *av[] = { (char *)CIGBUILD, "sync", check ? "--check" : NULL, NULL };
	int st = run(av, -1);
	if (st == 1)
		die("cig's update was refused (above): nothing changed. smoke update --local uses the installed recipes");
	if (st != 0) {
		warn("cig's updates could not be checked: the installed recipes are used");
		return;
	}
	if (check)
		return;
	char *ready = xasprintf("%s/repo/READY", CIG_VAR), *dir = is_file(ready) ? read_file(ready) : NULL;
	free(ready);
	if (!dir)
		return;
	dir[strcspn(dir, "\n")] = '\0';
	char *repo_cigbuild = xasprintf("%s/cigbuild", dir);
	if (!is_file(repo_cigbuild))
		die("%s: no cigbuild in the verified release", dir);
	CIG_REPO = dir;
	CIGBUILD = repo_cigbuild;
	/* cigbuild and the recipes it runs find the release through these */
	if (setenv("CIG_REPO", CIG_REPO, 1) != 0 || setenv("CIGBUILD", CIGBUILD, 1) != 0)
		die("setenv: %s", strerror(errno));
	info("planning with the recipes of %s", dir);
}

/* programs from Alpine: their local recipes as Alpine's signed index has them today (cigbuild alpine
 * --refresh), so that this update finds the new versions like any package's. Without a network
 * they stay as they are */
static void refresh_alpine(const struct strv *names, bool check)
{
	bool any = false;
	for (size_t i = 0; i < names->n && !any; i++)
		any = starts_with(names->v[i], "alpine-");
	if (!any)
		return;
	char *argv[] = { (char *)CIGBUILD, "alpine", "--refresh", check ? "--check" : NULL, NULL };
	if (run(argv, -1) != 0)
		warn("programs from Alpine could not be checked (above): they stay as they are");
}

static bool run_hook(const char *name);
/* a program's setup reads what all of them share (GTK's settings, which program opens what):
 * again when one of its libraries was updated and the program itself was not */
static void alpine_setup(const struct strv *went)
{
	bool lib = false;
	for (size_t i = 0; i < went->n && !lib; i++)
		lib = starts_with(went->v[i], "alpine-app-");
	for (size_t i = 0; lib && i < inv_count(); i++) {
		const char *n = inv_at(i)->name;
		if (starts_with(n, "alpine-") && !starts_with(n, "alpine-app-") && !sv_has(went, n) && !run_hook(n))
			warn("%s: setup failed (run: smoke hooks %s)", n, n);
	}
}

/* what changed in a package's recipe folder (recipe, files/) since the installed build: the
 * folder that build kept (.meta/RECIPE), or, for a build from before smoke kept them, the
 * installed cig-tools' one */
static void recipe_diff(const char *name)
{
	if (starts_with(name, "alpine-"))   /* written by cigbuild: only Alpine's version and checksums differ */
		return;
	const struct inv_ent *e = inv_get(name);
	char *newr = recipe_path(name), *newd = dir_name(newr);
	char *old = xasprintf("%s/%s/%s/.meta/RECIPE", PKGROOT, name, e->folder);
	if (!is_real_dir(old)) {
		free(old);
		old = xasprintf("%s/usr/share/cig/packages/%s", ROOT, name);
	}
	if (!is_real_dir(old) || !strcmp(old, newd)) {
		printf("  %s: no earlier recipe to compare (built before smoke kept them)\n", name);
	} else {
		char *argv[] = { "diff", "-ruN", old, newd, NULL };
		printf("  %s %s (installed) -> new:\n", name, e->version);
		fflush(stdout);
		if (run(argv, -1) == 0)
			puts("  the recipe is the same");
	}
	free(old); free(newr); free(newd);
}

/* never in cig's package pool, each computer makes its own: the kernel (its hardware, its root
 * partition, its keys) and the firmware (only the files it needs). scripts/publish-packages.sh */
static bool own_make(const char *name)
{
	return !strcmp(name, "linux") || !strcmp(name, "linux-firmware");
}

/* those of going that have no finished package move to here: they are made on this computer,
 * after the rest is in (a finished one, from a medium for example, is taken first) */
static void split_own(struct strv *going, struct strv *here, bool fetch)
{
	struct strv rest = { 0 };
	for (size_t i = 0; i < going->n; i++) {
		const char *n = going->v[i], *f = plan_file(n);
		if (own_make(n) && f && fetch)
			prebuilt_get(n, f);
		sv_push(own_make(n) && f && !is_file(f) ? here : &rest, n);
	}
	sv_free(going);
	*going = rest;
}

/* the packages an update puts in, in order: changed ones, and ones new to this system */
static void update_order(const struct strv *todo, bool compile, struct strv *going)
{
	struct strv order = { 0 };
	plan_order(todo, true, compile, &order);
	for (size_t i = 0; i < order.n; i++)
		if (sv_has(todo, order.v[i]) || !inv_get(order.v[i]))
			sv_push(going, order.v[i]);
	sv_free(&order);
}

/*
 * update: first cig's newest release (sync_repo), unless the recipes come from a checkout
 * (CIG_REPO) or --local. Then packages whose recipe is newer than the installed build (another
 * version or rel) are rebuilt, dependencies first, through the same questions as add. Newer
 * upstream releases are reported: applying one means updating the recipe (pin + signature
 * check), which smoke cannot do on the device yet.
 */
static int update(int argc, char **argv, bool check, enum compile compile, bool yes, bool local)
{
	struct strv names = { 0 }, todo = { 0 }, from = { 0 }, to = { 0 };
	if (!local && !repo_from_env && !*ROOT)
		sync_repo(check);
	if (!check && pending_any() && inv_sealed())
		take_over_all();
	for (int i = 0; i < argc; i++) {
		char *n = installed_name(argv[i]);
		if (!inv_get(n))
			die("%s is not installed", argv[i]);
		sv_push(&names, n);
		free(n);
	}
	if (!argc)
		for (size_t i = 0; i < inv_count(); i++)
			sv_push(&names, inv_at(i)->name);
	if (!local && !*ROOT)
		refresh_alpine(&names, check);
	/* the recipes of these and of everything they need, at once */
	plan_load(&names, compile != NO);
	if (argc) {   /* what they need is updated with them: a newer build expects the newer library */
		struct strv all = { 0 };
		plan_names(&all);
		for (size_t i = 0; i < all.n; i++)
			if (inv_get(all.v[i]) && !sv_has(&names, all.v[i]))
				sv_push(&names, all.v[i]);
		sv_free(&all);
	}

	/* 1. recipes that changed since the build that is installed */
	for (size_t i = 0; i < names.n; i++) {
		const char *v = plan_version(names.v[i]);
		if (!v) {
			warn("%s: no recipe (any more): it stays as it is and gets no updates", names.v[i]);
		} else if (strcmp(v, inv_get(names.v[i])->version)) {
			sv_push(&todo, names.v[i]);
			sv_push(&from, inv_get(names.v[i])->version);
			sv_push(&to, v);
		}
	}
	/* the order, from the new recipes: refused here if they are circular or incomplete */
	struct strv going = { 0 };
	update_order(&todo, compile != NO, &going);

	/* 2. upstream: newest stable releases (cigbuild latest checks several at a time) */
	struct strv lines = { 0 };
	if (!local) {
		info("checking upstream releases of %zu package(s)...", names.n);
		char **av = xmalloc((names.n + 3) * sizeof(*av));
		av[0] = (char *)CIGBUILD;
		av[1] = "latest";
		for (size_t i = 0; i < names.n; i++)
			av[i + 2] = names.v[i];
		av[names.n + 2] = NULL;
		char *out = capture(av);
		if (out) {
			char *save = NULL;
			for (char *l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
				sv_push(&lines, l);
		}
		free(out);
		free(av);
	}
	sv_sort(&lines);
	int newer = 0, unknown = 0;
	for (size_t i = 0; i < lines.n; i++) {
		char n[128], rv[128], up[128], how[16];
		if (sscanf(lines.v[i], "%127s %127s %127s %15s", n, rv, up, how) != 4)
			continue;
		if (!strcmp(how, "update")) {
			if (!newer++)
				puts("New upstream releases (the recipe has to be updated first: pin + signature check):");
			printf("  %-22s %s -> %s\n", n, rv, up);
		} else if (!strcmp(how, "unknown")) {
			unknown++;
		}
	}
	if (!newer && !local)
		puts("No newer upstream releases found.");
	if (unknown)
		printf("(%d package(s) could not be checked: offline, or the recipe needs upstream=)\n", unknown);
	sv_free(&lines);

	char *what = xstrdup("smoke update");
	for (int i = 0; i < argc; i++) {
		char *t = xasprintf("%s %s", what, argv[i]);
		free(what);
		what = t;
	}
	if (!todo.n) {
		puts("Every installed package matches its recipe.");
		if (!check) {
			pending_nothing_to_do(what);
			if (!pending_update())
				rollback_finished();
		}
		free(what);
		sv_free(&names); sv_free(&todo); sv_free(&from); sv_free(&to);
		return 0;
	}
	puts("Recipes newer than what is installed:");
	size_t libs = 0, ours = 0;   /* Alpine's libraries for its programs are many: counted */
	for (size_t i = 0; i < todo.n; i++)
		if (starts_with(todo.v[i], "alpine-app-"))
			libs++;
		else
			printf("  %-22s %s -> %s\n", todo.v[i], from.v[i], to.v[i]);
	for (size_t i = 0; i < going.n; i++) {
		if (!starts_with(going.v[i], "alpine-"))
			ours++;
		if (sv_has(&todo, going.v[i]))
			continue;
		if (starts_with(going.v[i], "alpine-app-"))
			libs++;
		else
			printf("  %-22s new, needed by them: %s\n", going.v[i], plan_version(going.v[i]));
	}
	if (libs)
		printf("  and %zu of the libraries that programs from Alpine bring along\n", libs);
	puts("-- what changed in them");
	for (size_t i = 0; i < todo.n; i++)
		recipe_diff(todo.v[i]);
	if (check) {
		sv_free(&names); sv_free(&todo); sv_free(&from); sv_free(&to);
		return 0;
	}

	/* 3. how, and whether */
	if (!ours)
		compile = NO;   /* only Alpine's, which are never compiled here */
	if (compile == ASK)
		compile = yes || ask_yn("Compile the updates on this device?", true) ? YES : NO;
	if (compile == YES && !*ROOT && !in_path("cc"))
		die("compiling needs the build tools: smoke add -p build-tools");
	use_prebuilt(compile == NO);
	struct strv here = { 0 }, tools = { 0 };
	bool cc = in_path("cc") || *ROOT;
	if (compile == NO) {
		struct strv look = { 0 };
		for (size_t i = 0; i < going.n; i++)
			sv_push(&look, going.v[i]);
		split_own(&look, &here, false);
		for (size_t i = 0; i < here.n; i++)
			printf("  %s: made on this computer, there is no finished package of it (%s)\n", here.v[i],
			       !strcmp(here.v[i], "linux") ? "compiled at the end: that takes a while"
			                                   : "a download of about 600 MB, only the files for this computer are kept");
		if (sv_has(&here, "linux") && !cc)
			puts("  build-tools: only to compile it, removed afterwards");
		sv_free(&look);
		sv_free(&here);
	}
	char *q = xasprintf("Update %zu package(s)?", todo.n);
	bool go = yes || ask_yn(q, false);
	free(q);
	if (!go) {
		puts("  nothing changed");
		sv_free(&names); sv_free(&todo); sv_free(&from); sv_free(&to);
		return 0;
	}

	/* 4. everything fetched, then dependencies first */
	struct strv left = { 0 }, unneeded = { 0 };
	if (compile == NO) {
		split_own(&going, &here, true);
		if (sv_has(&here, "linux") && !cc) {   /* had before anything changes, like the rest */
			struct strv bt = { 0 };
			sv_push(&bt, "build-tools");
			plan_more(&bt, false);
			plan_order(&bt, false, false, &tools);
			sv_free(&bt);
		}
		if (!fetch_all(&going, yes) || (tools.n && !fetch_all(&tools, yes))) {
			puts("  nothing changed");
			return 0;
		}
		/* again, with what the packages themselves say they need */
		sv_free(&going);
		sv_free(&here);
		update_order(&todo, false, &going);
		split_own(&going, &here, false);
		claims_check(&going);
	}
	orphans(&left);
	bool unfinished = pending_update();
	pending_begin(what);
	struct strv all = { 0 };   /* the kernel made here too */
	for (size_t i = 0; i < going.n + here.n; i++)
		sv_push(&all, i < going.n ? going.v[i] : here.v[i - going.n]);
	rollback_begin(what, &all, unfinished);
	sv_free(&all);
	free(what);
	for (size_t i = 0; i < going.n; i++) {
		claims_coming(&going, i + 1, compile == NO);
		install_pkg(going.v[i], inv_get(going.v[i]) ? "keep" : "dependency");
	}
	claims_coming(NULL, 0, false);
	/* on the updated system, and last: if one cannot be made the rest is in, and smoke update goes on here */
	if (here.n && tools.n)
		install_pkg("build-tools", "build");
	for (size_t i = 0; i < here.n; i++)
		install_pkg(here.v[i], "keep");
	pending_end();
	alpine_setup(&going);
	rollback_finished();
	info("%zu package(s) updated", todo.n);
	if (rollback_on())
		info("the versions before it are kept until the next update (smoke rollback goes back)");
	orphans(&unneeded);
	for (size_t i = 0; i < unneeded.n; i++)
		if (!sv_has(&left, unneeded.v[i]))
			info("%s is no longer needed by anything (smoke autoremove removes it)", unneeded.v[i]);
	sv_free(&left); sv_free(&unneeded); sv_free(&going); sv_free(&here); sv_free(&tools);
	sv_free(&names); sv_free(&todo); sv_free(&from); sv_free(&to);
	/* a package that was not rebuilt may still need a library version an update replaced
	 * (mesa needed libdisplay-info.so.2 after 0.4 brought .so.3): show it here, not at
	 * install time. Fix: declare the dependency in its recipe and bump its rel */
	puts("-- libraries");
	int bad = audit_libraries(NULL);
	if (bad) {
		fprintf(stderr, "!! smoke update: %d library problem(s) (above): a library no package provides, or one from a package not declared in depends=\n", bad);
		return 1;
	}
	return 0;
}

/* ---------------- hooks ---------------- */

static bool run_hook(const char *name)
{
	const struct inv_ent *e = inv_get(name);
	if (!e)
		die("%s is not installed", name);
	char *rel = xasprintf("/usr/pkg/%s/%s/.meta/INSTALL", name, e->folder);
	char *full = xasprintf("%s%s", ROOT, rel);
	bool ok = true;
	if (is_file(full)) {
		info("%s: setup", name);
		if (*ROOT) {
			char *argv[] = { "chroot", (char *)ROOT, "/bin/bash", "-c", ". \"$0\"; post_install", rel, NULL };
			ok = run(argv, -1) == 0;
		} else {
			char *argv[] = { "bash", "-c", ". \"$0\"; post_install", rel, NULL };
			ok = run(argv, -1) == 0;
			if (ok && !strcmp(name, "linux"))   /* on the EFI partition now: the one before is not needed */
				drop_stale(name);
		}
	}
	free(rel);
	free(full);
	return ok;
}

/* after a removal: BusyBox's setup puts its command links back where the removed package
 * had a program of its own (gawk's awk, xz, binutils' strings). Without it the command is
 * gone, and rc.init needs awk */
static void busybox_links(void)
{
	if (inv_get("busybox") && !run_hook("busybox"))
		warn("busybox: setup failed (run: smoke hooks busybox)");
}

static int hooks(int argc, char **argv)
{
	struct strv names = { 0 };
	int failed = 0;
	if (argc == 1 && !strcmp(argv[0], "--all")) {
		/* busybox first: its hook creates the command links the others use; then cig-base,
		 * whose hook makes the build user that Alpine's desktop programs need in theirs */
		static const char *const first[] = { "busybox", "cig-base" };
		for (size_t i = 0; i < 2; i++)
			if (inv_get(first[i]))
				sv_push(&names, first[i]);
		for (size_t i = 0; i < inv_count(); i++)
			if (strcmp(inv_at(i)->name, first[0]) && strcmp(inv_at(i)->name, first[1]))
				sv_push(&names, inv_at(i)->name);
	} else {
		for (int i = 0; i < argc; i++)
			sv_push(&names, argv[i]);
	}
	for (size_t i = 0; i < names.n; i++)
		if (!run_hook(names.v[i])) {
			warn("%s: setup failed", names.v[i]);
			failed = 1;
		}
	sv_free(&names);
	return failed;
}

/* ---------------- libre-meter ---------------- */

/* value of key= in a PKGINFO or recipe text (quotes removed), "" if missing; caller frees */
static char *text_value(const char *text, const char *key)
{
	size_t kl = strlen(key);
	for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		if (strncmp(l, key, kl) || l[kl] != '=')
			continue;
		const char *v = l + kl + 1;
		size_t len = strcspn(v, "\n");
		if (len && v[0] == '"') {
			v++;
			len--;
		}
		if (len && v[len - 1] == '"')
			len--;
		return xasprintf("%.*s", (int)len, v);
	}
	return xstrdup("");
}

/* the license of an installed package: its PKGINFO, or (packages built before license= was
 * recorded) its recipe */
static char *installed_license(const struct inv_ent *e)
{
	char *p = xasprintf("%s/%s/%s/.meta/PKGINFO", PKGROOT, e->name, e->folder), *t = read_file(p), *v;
	free(p);
	v = t ? text_value(t, "license") : xstrdup("");
	free(t);
	if (!*v) {
		free(v);
		p = recipe_path(e->name);
		t = read_file(p);
		free(p);
		v = t ? text_value(t, "license") : xstrdup("");
		free(t);
	}
	return v;
}

static int libre_cmd(void)
{
	struct libre l;
	inv_init();
	/* the index in linux-firmware's own folder: the /usr link is absolute, wrong under SMOKE_ROOT */
	const struct inv_ent *fwp = inv_get("linux-firmware");
	char *fwindex = fwp ? xasprintf("%s/linux-firmware/%s/share/cig/firmware.licenses", PKGROOT, fwp->folder)
	                    : xstrdup("");
	if (!libre_init(&l, CIG_REPO, is_file(fwindex) ? fwindex : NULL)) {
		free(fwindex);
		return 1;
	}
	for (size_t i = 0; i < inv_count(); i++) {
		char *lic = installed_license(inv_at(i));
		libre_add_package(&l, inv_at(i)->name, lic);
		free(lic);
	}
	/* built before its licences were recorded (an empty index = no firmware files: nothing to count) */
	if (fwp && !is_file(fwindex))
		libre_add_item(&l, "firmware", "linux-firmware", LIBRE_NONFREE,
		               "licences not recorded: rebuild linux-firmware (counted as non-free until then)");
	for (size_t i = 0; i < l.nfw; i++) {   /* the index lists exactly the installed files */
		char *path = xstrdup(l.fw[i]);
		path[strcspn(path, "\t")] = '\0';
		libre_add_firmware(&l, path);
		free(path);
	}
	const struct inv_ent *k = inv_get("linux");
	if (k) {
		char *lic = installed_license(k);
		libre_add_kernel(&l, "linux", lic);
		free(lic);
	}
	char *r = libre_report(&l);
	fputs(r, stdout);
	if (!k)
		puts("\n(no cig kernel package installed: the kernel is not counted)");
	free(r);
	libre_free(&l);
	free(fwindex);
	return 0;
}

/* ---------------- main ---------------- */

static void settings(void)
{
	char exe[PATH_MAX];
	const char *v;
	umask(022);   /* system files are world-readable, whatever the caller's umask is */
	ROOT = (v = getenv("SMOKE_ROOT")) ? v : "";
	PKGROOT = xasprintf("%s/usr/pkg", ROOT);
	INV = xasprintf("%s/INVENTORY", PKGROOT);
	CIG_VAR = (v = getenv("CIG_VAR")) ? v : "/var/cig";
	/* to cigbuild: this smoke can hand files from one package to another (pkg_depends) */
	if (setenv("SMOKE_HANDOVER", "1", 1) != 0 || setenv("CIG_VAR", CIG_VAR, 1) != 0)
		die("setenv: %s", strerror(errno));
	if ((v = getenv("CIG_REPO"))) {
		CIG_REPO = v;
		repo_from_env = true;
	} else {   /* recipes live next to the smoke binary */
		if (!realpath("/proc/self/exe", exe))
			die("cannot find myself: %s", strerror(errno));
		CIG_REPO = dir_name(exe);
	}
	CIGBUILD = (v = getenv("CIGBUILD")) ? v : xasprintf("%s/cigbuild", CIG_REPO);
}

/* a command that changes the system (and the audit, which must read every file) runs as root:
 * smoke asks doas itself, so nobody has to type "doas smoke" (doas.conf's persist: the password
 * once per terminal for five minutes). smoke is never setuid. It runs its own absolute path, and
 * passes on only the variables it reads that differ from the defaults (through env, so a doas
 * rule that permits only smoke still works when none is set) */
/* programs added or removed: pledge's links (/etc/pledge/bin, first in PATH) follow them, so every
 * user program starts under its profile or the default one (docs/pledge.md). The installer's
 * new system (ROOT) gets them from cig-base's setup and at every boot */
static void pledge_refresh(void)
{
	char *argv[] = { "/usr/bin/pledge", "-U", NULL };
	if (!*ROOT && !access(argv[0], X_OK) && is_file("/etc/pledge/default"))
		run(argv, -1);
	/* and mandoc's index of the manual pages (man warns about pages it lacks; rc.init makes
	 * one at boot when there is none) */
	char *mw[] = { "/usr/sbin/makewhatis", "/usr/share/man", NULL };
	if (!*ROOT && !access(mw[0], X_OK) && run(mw, -1) == 0)
		chmod("/usr/share/man/mandoc.db", 0644);   /* root's umask: users read it too */
}

/* smoke _as-builder <user> -- <command>...: (internal, for cigbuild) the command as the build
 * user: its own uid and group only, no_new_privs, HOME and the like set, umask 022. Afterwards
 * every process the build left behind as that user is killed, so nothing changes the build's
 * files while root packs them. That would end another build too, so one at a time: a second one
 * waits here. Exit status: the command's; 125 when it could not start */
static int as_builder(const char *user, char **cmd)
{
	struct passwd *pw = getpwnam(user);
	if (geteuid() != 0)
		die("_as-builder: needs root");
	if (!pw || pw->pw_uid == 0)
		die("_as-builder: %s is not a user other than root", user);
	uid_t uid = pw->pw_uid;
	gid_t gid = pw->pw_gid;
	char *lock = xasprintf("/run/smoke-builder.%u", (unsigned)uid);   /* let go when smoke ends */
	int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		die("cannot open %s: %s", lock, strerror(errno));
	if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
		fprintf(stderr, "==> another build is running: waiting for it to end\n");
		while (flock(fd, LOCK_EX) != 0)
			if (errno != EINTR)
				die("cannot lock %s: %s", lock, strerror(errno));
	}
	free(lock);
	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0)
		die("fork: %s", strerror(errno));
	if (pid == 0) {
		if (setgroups(1, &gid) != 0 || setgid(gid) != 0 || setuid(uid) != 0 || getuid() != uid ||
		    geteuid() != uid || setuid(0) == 0 || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
			fprintf(stderr, "smoke: cannot become %s: %s\n", user, strerror(errno));
			_exit(125);
		}
		umask(022);
		setenv("USER", user, 1);
		setenv("LOGNAME", user, 1);
		execvp(cmd[0], cmd);
		fprintf(stderr, "smoke: %s: %s\n", cmd[0], strerror(errno));
		_exit(125);
	}
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	/* whatever the build started and left running: kill(-1) as that user reaches only its own */
	pid_t k = fork();
	if (k == 0) {
		if (setgroups(1, &gid) == 0 && setgid(gid) == 0 && setuid(uid) == 0)
			kill(-1, SIGKILL);
		_exit(0);
	}
	if (k > 0)
		while (waitpid(k, NULL, 0) < 0 && errno == EINTR)
			;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
}

static _Noreturn void as_root(int argc, char **argv)
{
	static const char *const keep[] = { "CIG_VAR", "CIG_REPO", "CIGBUILD", "CIG_PKG_MIRROR" };
	static const char doas[] = "/usr/bin/doas";
	char exe[PATH_MAX];
	if (access(doas, X_OK))
		die("run as root (doas is not installed)");
	if (!realpath("/proc/self/exe", exe))
		die("cannot find myself: %s", strerror(errno));
	char **av = xmalloc(sizeof(*av) * ((size_t)argc + 8));
	int k = 0;
	av[k++] = (char *)doas;
	for (size_t i = 0; i < sizeof(keep) / sizeof(*keep); i++) {
		const char *v = getenv(keep[i]);
		if (!v || (!strcmp(keep[i], "CIG_VAR") && !strcmp(v, "/var/cig")))
			continue;
		if (k == 1)
			av[k++] = "/usr/bin/env";
		av[k++] = xasprintf("%s=%s", keep[i], v);
	}
	av[k++] = exe;
	for (int i = 1; i < argc; i++)
		av[k++] = argv[i];
	av[k] = NULL;
	fflush(stdout);
	execv(doas, av);
	die("%s: %s", doas, strerror(errno));
}

/* one command at a time changes the system: two would write the inventory and the same links over each
 * other. What this one starts (cigbuild, and its smoke) belongs to it. Another root (the installer,
 * tests) has only the one that made it */
static void one_at_a_time(void)
{
	if (*ROOT || getenv("SMOKE_LOCKED"))
		return;
	int fd = open("/run/smoke.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		die("cannot open /run/smoke.lock: %s", strerror(errno));
	if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
		fprintf(stderr, "==> another smoke is changing the system: waiting for it to end\n");
		while (flock(fd, LOCK_EX) != 0)
			if (errno != EINTR)
				die("cannot lock /run/smoke.lock: %s", strerror(errno));
	}
	setenv("SMOKE_LOCKED", "1", 1);   /* the file stays open, and locked, until smoke ends */
	inv_reload();
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "";
	int n = argc - 2;
	char **args = argv + 2;

	settings();
	if (!strcmp(cmd, "install") && !(n >= 2 && !strcmp(args[0], "--as")))
		cmd = "add";   /* smoke install <pkg>: the same as add */
	bool check_only = !strcmp(cmd, "update") && n > 0 && (!strcmp(args[0], "--check") || !strcmp(args[0], "-n"));
	static const char *const privileged[] = { "add", "install", "remove", "autoremove", "update", "rollback", "mark", "seal",
	                                          "hooks", "audit", "services", "sign", "boot-menu" };
	bool need_root = false;
	for (size_t i = 0; i < sizeof(privileged) / sizeof(*privileged); i++)
		need_root |= !strcmp(cmd, privileged[i]);
	if (!strcmp(cmd, "box")) {
		if (!box_args(n, args))
			usage();
		need_root = n > 0;
	}
	if (need_root && !check_only && geteuid() != 0 && !*ROOT)
		as_root(argc, argv);
	static const char *const changing[] = { "add", "install", "remove", "autoremove", "update", "rollback", "mark", "seal", "hooks", "sign" };
	for (size_t i = 0; i < sizeof(changing) / sizeof(*changing) && !check_only; i++)
		if (!strcmp(cmd, changing[i]))
			one_at_a_time();

	if (!strcmp(cmd, "add")) {
		enum compile compile = ASK;
		bool yes = false;
		for (; n > 0 && args[0][0] == '-'; n--, args++) {
			if (!strcmp(args[0], "-c") || !strcmp(args[0], "--compile"))
				compile = YES;
			else if (!strcmp(args[0], "-p") || !strcmp(args[0], "--prebuilt"))
				compile = NO;
			else if (!strcmp(args[0], "-y") || !strcmp(args[0], "--yes"))
				yes = true;
			else
				usage();
		}
		if (n < 1)
			usage();
		for (int i = 0; i < n; i++)
			add_pkg(args[i], compile, yes);
		/* on this system only: builds for another root (the installer) install their tools on
		 * the building one, which keeps them for the next package */
		if (!*ROOT && remove_build_deps())
			busybox_links();
		pending_end();
	} else if (!strcmp(cmd, "install")) {   /* internal: used by cigbuild (--as <reason>) */
		const char *reason = args[1];
		/* an INVENTORY field: anything else (a space) would make the file unreadable */
		if (strcmp(reason, "explicit") && strcmp(reason, "dependency") && strcmp(reason, "build") &&
		    strcmp(reason, "keep"))
			die("reason must be explicit, dependency, build or keep");
		n -= 2;
		args += 2;
		if (n < 1)
			usage();
		for (int i = 0; i < n; i++)
			install_pkg(args[i], reason);
	} else if (!strcmp(cmd, "remove")) {
		bool essential_too = n > 0 && !strcmp(args[0], "--essential");
		if (n - essential_too < 1)
			usage();
		for (int i = essential_too; i < n; i++)
			args[i] = installed_name(args[i]);
		bool menu = inv_get("limine") != NULL;
		remove_with_depends(args + essential_too, n - essential_too, essential_too);
		busybox_links();
		if (menu && !inv_get("limine"))   /* the firmware starts cig's kernel itself again */
			return boot_menu(false);
	} else if (!strcmp(cmd, "autoremove")) {
		size_t before = inv_count();
		if (pending_update())   /* a file may have moved to a package that only the rest of it needs */
			die("an update did not finish: smoke update first");
		if (pending_rollback())
			die("a rollback did not finish: smoke rollback first");
		autoremove(NULL);
		remove_build_deps();   /* a failed add leaves them */
		pending_forget();
		if (inv_count() != before)
			busybox_links();
	} else if (!strcmp(cmd, "update")) {
		enum compile compile = ASK;
		bool yes = false, check = false, local = false;
		for (; n > 0 && args[0][0] == '-'; n--, args++) {
			if (!strcmp(args[0], "-c") || !strcmp(args[0], "--compile"))
				compile = YES;
			else if (!strcmp(args[0], "-p") || !strcmp(args[0], "--prebuilt"))
				compile = NO;
			else if (!strcmp(args[0], "-y") || !strcmp(args[0], "--yes"))
				yes = true;
			else if (!strcmp(args[0], "-n") || !strcmp(args[0], "--check"))
				check = true;
			else if (!strcmp(args[0], "-l") || !strcmp(args[0], "--local"))
				local = true;
			else
				usage();
		}
		int st = update(n, args, check, compile, yes, local);
		if (!check && !*ROOT && remove_build_deps())
			busybox_links();
		if (!check) {
			services_refresh();
			pledge_refresh();
		}
		return st;
	} else if (!strcmp(cmd, "rollback")) {
		bool yes = n == 1 && (!strcmp(args[0], "-y") || !strcmp(args[0], "--yes"));
		if (n > yes)
			usage();
		if (!rollback(yes))
			return 0;
		busybox_links();
		services_refresh();
		pledge_refresh();
		puts("-- libraries");
		return audit_libraries(NULL) ? 1 : 0;   /* something added after the update may need its libraries */
	} else if (!strcmp(cmd, "_previous-kernel-entry") && n == 0) {   /* for cig-kernel-install */
		previous_kernel_entry();
		return boot_menu(false);
	} else if (!strcmp(cmd, "boot-menu") && n == 0) {
		return boot_menu(true);
	} else if (!strcmp(cmd, "box")) {
		return box_cmd(n, args);
	} else if (!strcmp(cmd, "list")) {
		if (n >= 1 && n <= 2 && (!strcmp(args[0], "-a") || !strcmp(args[0], "--all")))
			list_available(n == 2 ? args[1] : "");
		else if (n == 0)
			list_pkgs();
		else
			usage();
	} else if (!strcmp(cmd, "sign")) {
		return ima_cmd_sign(n, args);
	} else if (!strcmp(cmd, "search") && n == 1) {
		list_available(args[0]);
	} else if (!strcmp(cmd, "why") && n == 1) {
		why_pkg(installed_name(args[0]), "");
	} else if (!strcmp(cmd, "files") && n == 1) {
		files_pkg(installed_name(args[0]));
	} else if (!strcmp(cmd, "mark") && n == 2) {
		mark_pkg(args[0], args[1]);
	} else if (!strcmp(cmd, "audit") && n <= 1) {
		if (n == 1 && strcmp(args[0], "--quick"))
			usage();
		return audit(n == 1);
	} else if (!strcmp(cmd, "seal") && n == 0) {
		return seal_cmd();
	} else if (!strcmp(cmd, "hooks") && n >= 1) {
		int st = hooks(n, args);
		services_refresh();
		return st;
	} else if (!strcmp(cmd, "libre") && n == 0) {
		return libre_cmd();
	} else if (!strcmp(cmd, "services") && n <= 1) {
		if (n == 1 && strcmp(args[0], "--boot"))
			usage();
		return services_cmd(n == 1);
	} else if (!strcmp(cmd, "_as-builder") && n >= 3 && !strcmp(args[1], "--")) {   /* for cigbuild */
		return as_builder(args[0], args + 2);
	} else if (!strcmp(cmd, "_apart") && n == 2) {   /* for cigbuild alpine */
		return apart(args[0], args[1]);
	} else if (!strcmp(cmd, "installed") && n == 1) {   /* for cigbuild */
		return inv_get(args[0]) ? 0 : 1;
	} else {
		usage();
	}
	/* Layer 2 starts what add, install, remove or autoremove enabled */
	if (!strcmp(cmd, "add") || !strcmp(cmd, "install") || !strcmp(cmd, "remove") || !strcmp(cmd, "autoremove")) {
		services_refresh();
		pledge_refresh();
	}
	return 0;
}
