/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* audit.c - check the system against the inventory */
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "smoke.h"

static int problems;

static void flag(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void flag(const char *fmt, ...)
{
	va_list ap;
	fputs("  ", stdout);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	problems++;
}

/* a small string -> string hash table (open addressing) */
struct map {
	char **k, **v;
	size_t cap, n;
};

static uint64_t hash(const char *s)
{
	uint64_t h = 1469598103934665603ULL;
	while (*s)
		h = (h ^ (unsigned char)*s++) * 1099511628211ULL;
	return h;
}

static void map_put(struct map *m, const char *k, const char *v)
{
	if ((m->n + 1) * 2 > m->cap) {
		struct map g = { 0 };
		g.cap = m->cap ? m->cap * 2 : 1024;
		g.k = calloc(g.cap, sizeof(char *));
		g.v = calloc(g.cap, sizeof(char *));
		if (!g.k || !g.v)
			die("out of memory");
		for (size_t i = 0; i < m->cap; i++)
			if (m->k[i]) {
				size_t j = hash(m->k[i]) & (g.cap - 1);
				while (g.k[j])
					j = (j + 1) & (g.cap - 1);
				g.k[j] = m->k[i];
				g.v[j] = m->v[i];
				g.n++;
			}
		free(m->k);
		free(m->v);
		*m = g;
	}
	size_t j = hash(k) & (m->cap - 1);
	while (m->k[j] && strcmp(m->k[j], k))
		j = (j + 1) & (m->cap - 1);
	if (m->k[j]) {
		free(m->v[j]);
	} else {
		m->k[j] = xstrdup(k);
		m->n++;
	}
	m->v[j] = xstrdup(v);
}

static void map_free(struct map *m)
{
	for (size_t i = 0; i < m->cap; i++) {
		free(m->k[i]);
		free(m->v[i]);
	}
	free(m->k);
	free(m->v);
	memset(m, 0, sizeof(*m));
}

static const char *map_get(const struct map *m, const char *k)
{
	if (!m->cap)
		return NULL;
	size_t j = hash(k) & (m->cap - 1);
	while (m->k[j]) {
		if (!strcmp(m->k[j], k))
			return m->v[j];
		j = (j + 1) & (m->cap - 1);
	}
	return NULL;
}

/* every file and link below dir (not dirs), skipping skip; paths start with "/" relative to ROOT */
static void walk(const char *dir, const char *skip, struct strv *out, bool links_only_regular)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	size_t rootlen = strlen(ROOT);
	if (!d)
		return;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char *p = xasprintf("%s/%s", dir, e->d_name);
		if (skip && !strcmp(p, skip)) {
			free(p);
			continue;
		}
		if (is_real_dir(p))
			walk(p, skip, out, links_only_regular);
		else if (is_link(p) ? !links_only_regular : is_file(p))
			sv_push(out, p + rootlen);
		free(p);
	}
	closedir(d);
}

/* lexically clean an absolute path: //, /./ and /../ */
static char *clean_path(const char *p)
{
	struct strv parts = { 0 }, keep = { 0 };
	char *copy = xstrdup(p), *save = NULL, *out;
	size_t len = 2;
	for (char *c = strtok_r(copy, "/", &save); c; c = strtok_r(NULL, "/", &save)) {
		if (!strcmp(c, "."))
			continue;
		if (!strcmp(c, "..")) {
			if (keep.n)
				free(keep.v[--keep.n]);
			continue;
		}
		sv_push(&keep, c);
	}
	for (size_t i = 0; i < keep.n; i++)
		len += strlen(keep.v[i]) + 1;
	out = xmalloc(len);
	out[0] = '\0';
	for (size_t i = 0; i < keep.n; i++) {
		strcat(out, "/");
		strcat(out, keep.v[i]);
	}
	if (!keep.n)
		strcpy(out, "/");
	sv_free(&keep);
	sv_free(&parts);
	free(copy);
	return out;
}

/* the file an absolute path leads to inside $ROOT (malloc), NULL if there is none. Every link on
 * the way, folders too, is followed inside $ROOT (an absolute target means $ROOT/...): while cig
 * is being installed, the running system's /usr is another one. Max 40 links, as the kernel */
char *root_resolve(const char *abs)
{
	char *at = xstrdup(""), *rest = xstrdup(abs);
	for (int links = 0; *rest;) {
		size_t skip = strspn(rest, "/"), l = strcspn(rest + skip, "/");
		char *c = xasprintf("%.*s", (int)l, rest + skip), *more = xstrdup(rest + skip + l);
		free(rest);
		rest = more;
		if (!strcmp(c, "..")) {
			char *up = strrchr(at, '/');
			if (up)
				*up = '\0';
		} else if (*c && strcmp(c, ".")) {
			char *next = xasprintf("%s/%s", at, c), *full = xasprintf("%s%s", ROOT, next), *t = read_link(full);
			bool there = t ? ++links <= 40 : exists(full);
			if (there && t) {
				more = xasprintf("%s/%s", t, rest);
				free(rest);
				rest = more;
				if (*t == '/')
					*at = '\0';
			}
			free(full);
			if (!there || t) {
				free(next);
			} else {
				free(at);
				at = next;
			}
			free(t);
			if (!there) {
				free(c); free(at); free(rest);
				return NULL;
			}
		}
		free(c);
	}
	free(rest);
	if (!*at) {
		free(at);
		at = xstrdup("/");
	}
	return at;
}

static bool root_exists(const char *abs)
{
	char *p = root_resolve(abs);
	free(p);
	return p != NULL;
}

/* the libraries an ELF file needs (DT_NEEDED), and where else it looks for them
 * (DT_RUNPATH, DT_RPATH: perl finds libperl.so in its CORE folder that way); 64-bit
 * little-endian only (what cig builds), anything else is skipped */
void elf_needed(const char *path, struct strv *out, struct strv *runpath)
{
	Elf64_Ehdr eh;
	Elf64_Phdr ph[64];
	FILE *f = fopen(path, "rb");
	uint64_t dynoff = 0, dynsz = 0, strtab = 0, strsz = 0, stroff = 0;
	uint64_t need[256], rp[8];
	int nneed = 0, nrp = 0;
	char *str = NULL;

	if (!f)
		return;
	if (fread(&eh, 1, sizeof(eh), f) != sizeof(eh) || memcmp(eh.e_ident, ELFMAG, SELFMAG) ||
	    eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_ident[EI_DATA] != ELFDATA2LSB ||
	    eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum == 0 || eh.e_phnum > 64 ||
	    fseek(f, (long)eh.e_phoff, SEEK_SET) != 0 || fread(ph, sizeof(*ph), eh.e_phnum, f) != eh.e_phnum)
		goto done;
	for (int i = 0; i < eh.e_phnum; i++)
		if (ph[i].p_type == PT_DYNAMIC) {
			dynoff = ph[i].p_offset;
			dynsz = ph[i].p_filesz;
		}
	if (!dynsz || fseek(f, (long)dynoff, SEEK_SET) != 0)
		goto done;
	for (uint64_t n = 0; n < dynsz / sizeof(Elf64_Dyn); n++) {
		Elf64_Dyn d;
		if (fread(&d, sizeof(d), 1, f) != 1 || d.d_tag == DT_NULL)
			break;
		if (d.d_tag == DT_NEEDED && nneed < 256)
			need[nneed++] = d.d_un.d_val;
		else if ((d.d_tag == DT_RUNPATH || d.d_tag == DT_RPATH) && nrp < 8)
			rp[nrp++] = d.d_un.d_val;
		else if (d.d_tag == DT_STRTAB)
			strtab = d.d_un.d_ptr;
		else if (d.d_tag == DT_STRSZ)
			strsz = d.d_un.d_val;
	}
	for (int i = 0; i < eh.e_phnum; i++)   /* the string table's address -> file offset */
		if (ph[i].p_type == PT_LOAD && strtab >= ph[i].p_vaddr && strtab < ph[i].p_vaddr + ph[i].p_filesz)
			stroff = strtab - ph[i].p_vaddr + ph[i].p_offset;
	/* libLLVM's names are several MB: only more than the file holds is refused */
	if (!nneed || !stroff || !strsz || fseek(f, 0, SEEK_END) != 0 || ftell(f) < 0 ||
	    strsz > (uint64_t)ftell(f) || fseek(f, (long)stroff, SEEK_SET) != 0)
		goto done;
	str = xmalloc(strsz + 1);
	if (fread(str, 1, strsz, f) != strsz)
		goto done;
	str[strsz] = '\0';
	for (int i = 0; i < nneed; i++)
		if (need[i] < strsz)
			sv_push(out, str + need[i]);
	for (int i = 0; i < nrp; i++) {   /* colon-separated folders */
		if (rp[i] >= strsz)
			continue;
		char *list = xstrdup(str + rp[i]), *sv = NULL;
		for (char *d = strtok_r(list, ":", &sv); d; d = strtok_r(NULL, ":", &sv))
			sv_push(runpath, d);
		free(list);
	}
done:
	free(str);
	fclose(f);
}

/* is want name itself, or in the depends of name, followed through the inventory? */
static bool depends_on(const char *name, const char *want)
{
	struct strv todo = { 0 }, seen = { 0 };
	bool found = false;
	sv_push(&todo, name);
	while (todo.n && !found) {
		char *p = todo.v[--todo.n];
		bool dup = false;
		for (size_t i = 0; i < seen.n && !dup; i++)
			dup = !strcmp(seen.v[i], p);
		if (dup) {
			free(p);
			continue;
		}
		found = !strcmp(p, want);
		const struct inv_ent *e = inv_get(p);
		if (e && !found) {
			char *d = xstrdup(e->depends), *save = NULL;
			for (char *w = strtok_r(d, ",", &save); w; w = strtok_r(NULL, ",", &save))
				if (strcmp(w, "-"))
					sv_push(&todo, w);
			free(d);
		}
		sv_push(&seen, p);
		free(p);
	}
	sv_free(&todo);
	sv_free(&seen);
	return found;
}

/* Some of Alpine's packages need each other. cigbuild takes such a circle apart: they no longer
 * name one another, the program they came with names them all (alpine_uncircle in lib/alpine.sh).
 * True if every program that brought name in brought want too: it cannot be missing then */
static bool comes_with(const char *name, const char *want)
{
	bool any = false;
	if (!starts_with(name, "alpine-app-") || !starts_with(want, "alpine-app-"))
		return false;
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		if (strcmp(e->reason, "explicit") || !depends_on(e->name, name))
			continue;
		if (!depends_on(e->name, want))
			return false;
		any = true;
	}
	return any;
}

/* a name musl's loader takes as itself (ldso/dynlink.c, "reserved"): lib + c, pthread, rt, m,
 * dl, util or xnet, then a dot. Programs built elsewhere for musl (Alpine's) need
 * libc.musl-x86_64.so.1, which is no file on cig */
bool musl_itself(const char *name)
{
	static const char *const reserved[] = { "c.", "pthread.", "rt.", "m.", "dl.", "util.", "xnet." };
	if (!starts_with(name, "lib"))
		return false;
	for (size_t i = 0; i < sizeof(reserved) / sizeof(*reserved); i++)
		if (starts_with(name + 3, reserved[i]))
			return true;
	return false;
}

/* every program and library must find the libraries it needs on this system
 * (e.g. a library built against gcc's libstdc++ on a system without gcc, or one still
 * linked to a library version an update replaced); returns the number of problems. only: this
 * package, just installed: on a new system musl may come after it */
int audit_libraries(const char *only)
{
	int before = problems;
	symbols_forget_links();
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		if (only && strcmp(only, e->name))
			continue;
		char *D = xasprintf("%s/%s/%s", PKGROOT, e->name, e->folder), *meta = xasprintf("%s/.meta", D);
		struct strv files = { 0 };
		walk(D, meta, &files, true);
		for (size_t j = 0; j < files.n; j++) {
			struct strv need = { 0 }, runpath = { 0 };
			char *full = xasprintf("%s%s", ROOT, files.v[j]);
			elf_needed(full, &need, &runpath);
			for (size_t k = 0; k < need.n; k++) {
				char *lib = xasprintf("%s/%s", lib_folder(files.v[j]), need.v[k]);
				bool found = root_exists(lib) || (musl_itself(need.v[k]) && (inv_get("musl") || only));
				if (found) {
					/* from a package it declares (or musl, under everything): otherwise it works
					 * only while something else installs that library (scripts/check-deps.sh) */
					char *at = xasprintf("%s%s", ROOT, lib), *from = link_owner(at);
					if (from && !musl_itself(need.v[k]) && !depends_on(e->name, from) &&
					    !comes_with(e->name, from))
						flag("%s links %s from %s, which %s does not depend on", files.v[j], need.v[k],
						     from, e->name);
					free(from);
					free(at);
				}
				if (!found && strstr(files.v[j], "/lib/alpine/")) {   /* next to it (Mozilla's programs) */
					char *dir = dir_name(files.v[j]), *in = xasprintf("%s/%s", dir, need.v[k]);
					found = root_exists(in);
					free(in);
					free(dir);
				}
				for (size_t r = 0; r < runpath.n && !found; r++) {
					/* $ORIGIN: the folder of the file inside its package */
					char *dir = starts_with(runpath.v[r], "$ORIGIN")
					            ? xasprintf("%.*s%s", (int)(strrchr(files.v[j], '/') - files.v[j]), files.v[j],
					                        runpath.v[r] + strlen("$ORIGIN"))
					            : xstrdup(runpath.v[r]);
					char *in = xasprintf("%s/%s", dir, need.v[k]);
					found = *dir == '/' && root_exists(in);
					free(in);
					free(dir);
				}
				if (!found)
					flag("%s needs %s, which no installed package provides", files.v[j], need.v[k]);
				free(lib);
			}
			if (need.n) {
				struct strv miss = { 0 };
				missing_symbols(files.v[j], &miss);
				if (miss.n)
					flag("%s does not start: its libraries lack %s%s", files.v[j], miss.v[0],
					     miss.n > 1 ? " and others" : "");
				sv_free(&miss);
			}
			sv_free(&need);
			sv_free(&runpath);
			free(full);
		}
		sv_free(&files);
		free(meta);
		free(D);
	}
	return problems - before;
}

int audit(bool quick)
{
	struct map owner = { 0 }, copypat = { 0 }, folder = { 0 };
	struct strv ign = { 0 }, usr = { 0 };
	char *ignf = xasprintf("%s/etc/smoke/audit.ignore", ROOT);

	bool tty = isatty(2);   /* the progress line only on a terminal (rc.init logs the boot audit) */
	problems = 0;
	printf("smoke audit%s\n", quick ? " (quick: package checksums skipped)" : "");
	puts("-- inventory");
	if (!exists(INV)) {
		puts("  no inventory at /usr/pkg/INVENTORY");
		free(ignf);
		return 1;
	}
	if (!inv_sealed())
		flag("INVENTORY was changed outside smoke (checksum mismatch; smoke seal shows the change and accepts it)");
	if (pending_show())
		flag("a change to the system did not finish");
	for (size_t i = 0; i < inv_count(); i++)
		map_put(&folder, inv_at(i)->name, inv_at(i)->folder);
	{
		struct strv l = { 0 };
		read_lines(ignf, &l);
		for (size_t i = 0; i < l.n; i++)
			if (l.v[i][0] != '#')
				sv_push(&ign, l.v[i]);
		sv_free(&l);
	}

	puts("-- package folders");
	{
		DIR *d = opendir(PKGROOT);
		struct dirent *e;
		while (d && (e = readdir(d))) {
			if (e->d_name[0] == '.')
				continue;
			char *pd = xasprintf("%s/%s", PKGROOT, e->d_name);
			if (!is_real_dir(pd)) {
				free(pd);
				continue;
			}
			const char *f = map_get(&folder, e->d_name);
			if (!f) {
				flag("/usr/pkg/%s is not in the inventory (installed outside smoke?)", e->d_name);
			} else {
				DIR *b = opendir(pd);
				struct dirent *be;
				while (b && (be = readdir(b))) {
					if (be->d_name[0] == '.')
						continue;
					char *bd = xasprintf("%s/%s", pd, be->d_name);
					if (is_real_dir(bd) && strcmp(be->d_name, f) && !rollback_keeps(e->d_name, be->d_name))
						flag("/usr/pkg/%s/%s: stale build folder", e->d_name, be->d_name);
					free(bd);
				}
				if (b)
					closedir(b);
			}
			free(pd);
		}
		if (d)
			closedir(d);
	}
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		char *D = xasprintf("%s/%s/%s", PKGROOT, e->name, e->folder);
		if (!is_real_dir(D)) {
			flag("%s is in the inventory but its folder is missing", e->name);
			free(D);
			continue;
		}
		/* file -> owner index, and each package's copy_files patterns */
		struct strv files = { 0 }, sums = { 0 };
		char *ff = xasprintf("%s/.meta/FILES", D), *lp = xasprintf("%s/.meta/LAYOUT", D);
		char *layout = read_file(lp), *cp = layout ? strstr(layout, "copy_files=\"") : NULL;
		read_lines(ff, &files);
		for (size_t j = 0; j < files.n; j++)
			map_put(&owner, files.v[j], e->name);
		if (cp) {
			cp += strlen("copy_files=\"");
			cp[strcspn(cp, "\"")] = '\0';
		}
		map_put(&copypat, e->name, cp ? cp : "");
		if (!quick) {
			char *sf = xasprintf("%s/.meta/SUMS", D), hex[65];
			if (tty)
				fprintf(stderr, "\r   checking package files: %zu/%zu %.40s\033[K", i + 1, inv_count(), e->name);
			read_lines(sf, &sums);
			for (size_t j = 0; j < sums.n; j++) {
				const char *l = sums.v[j], *rel = strstr(l, "  ");
				if (!rel)
					continue;
				rel += 2;
				char *full = xasprintf("%s/%s", D, rel);
				errno = 0;
				if (!sha256_file(full, hex)) {
					/* a file kept from users (dbus's launch helper is 0110) is not modified */
					if (errno == EACCES)
						flag("%s: unreadable file (audit as root to check it): %s", e->name, rel);
					else if (errno == ENOENT)
						flag("%s: missing file: %s", e->name, rel);
					else
						flag("%s: cannot read file: %s (%s)", e->name, rel, strerror(errno));
				} else if (strncmp(hex, l, 64)) {
					flag("%s: modified file: %s", e->name, rel);
				}
				free(full);
			}
			free(sf);
			/* nothing in the package folder that the package does not list (FILES); link_dirs
			 * folders are exempt: the system writes there (depmod: modules.dep.bb) */
			char *ld = layout ? strstr(layout, "link_dirs=\"") : NULL, *ldirs;
			ldirs = ld ? xasprintf("%.*s", (int)strcspn(ld + 11, "\""), ld + 11) : xstrdup("");
			struct map mine = { 0 };
			struct strv found = { 0 };
			char *meta = xasprintf("%s/.meta", D);
			size_t pre = strlen(D) - strlen(ROOT) + 1;   /* "/usr/pkg/<name>/<folder>/" */
			for (size_t j = 0; j < files.n; j++)
				if (starts_with(files.v[j], "usr/"))
					map_put(&mine, files.v[j] + 4, "");
			walk(D, meta, &found, false);
			for (size_t j = 0; j < found.n; j++) {
				char *u = xasprintf("usr/%s", found.v[j] + pre);
				if (!map_get(&mine, found.v[j] + pre) && !(*ldirs && matches_any(u, ldirs)))
					flag("%s: file not in the package: %s", e->name, found.v[j] + pre);
				free(u);
			}
			free(ldirs);
			map_free(&mine);
			sv_free(&found);
			free(meta);
		}
		sv_free(&files); sv_free(&sums);
		free(ff); free(lp); free(layout); free(D);
	}
	if (!quick && tty)
		fputs("\r\033[K", stderr);

	puts("-- /usr");
	{
		char *u = xasprintf("%s/usr", ROOT), *skip = xasprintf("%s/usr/pkg", ROOT);
		walk(u, skip, &usr, false);
		sv_sort(&usr);
		free(u); free(skip);
	}
	for (size_t i = 0; i < usr.n; i++) {
		const char *p = usr.v[i];
		char *full = xasprintf("%s%s", ROOT, p);
		/* mandoc's index of the manual pages, made by makewhatis after every change */
		if (sv_has(&ign, p) || !strcmp(p, "/usr/share/man/mandoc.db")) {
			free(full);
			continue;
		}
		if (is_link(full)) {
			/* a package's link must point at that package's own file */
			const char *own = map_get(&owner, p + 1);
			if (own && !matches_any(p + 1, map_get(&copypat, own))) {
				char *want = xasprintf("/usr/pkg/%s/%s/%s", own, map_get(&folder, own), p + 5);
				char *t = read_link(full);
				if (t && strcmp(t, want))
					flag("%s -> %s (%s installs a link to %s)", p, t, own, want);
				free(t);
				free(want);
			}
			/* follow links that stay in /usr (outside /usr/pkg), max 8 hops */
			char *real = xstrdup(p);
			for (int hop = 0; hop < 8; hop++) {
				char *rf = xasprintf("%s%s", ROOT, real), *t;
				bool follow = starts_with(real, "/usr/") && !starts_with(real, "/usr/pkg/") &&
				              (t = read_link(rf)) != NULL;
				free(rf);
				if (!follow)
					break;
				char *d = dir_name(real), *joined = t[0] == '/' ? xstrdup(t) : xasprintf("%s/%s", d, t);
				free(real);
				real = clean_path(joined);
				free(joined); free(d); free(t);
			}
			char *rr = xasprintf("%s%s", ROOT, real);
			if (starts_with(real, "/usr/pkg/")) {
				const char *s = real + strlen("/usr/pkg/");
				char *n = xstrdup(s);
				n[strcspn(n, "/")] = '\0';
				if (!map_get(&folder, n))
					flag("%s -> %s (package not in inventory)", p, real);
				free(n);
			}
			/* a link that leads nowhere in Alpine's own package (icon sizes, dictionaries) is no damage */
			if (!root_exists(real) && !(starts_with(p, "/usr/lib/alpine/") && is_link(rr)))
				flag("%s -> %s (broken link)", p, real);
			free(rr);
			free(real);
		} else {
			const char *n = map_get(&owner, p + 1);
			if (!n)
				flag("%s: not managed by any package", p);
			else if (!matches_any(p + 1, map_get(&copypat, n)))
				flag("%s: real file where %s installs a link (replaced?)", p, n);
		}
		free(full);
	}

	/* the other way round: what a package has in /usr is there (a folder that is one link: that link) */
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		char *meta = xasprintf("%s/%s/%s/.meta", PKGROOT, e->name, e->folder);
		char *ff = xasprintf("%s/FILES", meta), *lp = xasprintf("%s/LAYOUT", meta), *layout = read_file(lp);
		char *globs = layout ? meta_field(layout, "link_dirs") : NULL, *last = NULL;
		struct strv files = { 0 };
		read_lines(ff, &files);
		for (size_t j = 0; j < files.n; j++) {
			if (!starts_with(files.v[j], "usr/"))
				continue;
			char *top = globs && *globs ? link_dir_top(files.v[j], globs) : NULL;
			char *p = xasprintf("/%s", top ? top : files.v[j]), *full = xasprintf("%s%s", ROOT, p);
			if (!(last && !strcmp(last, p)) && !exists(full) && !is_link(full) && !sv_has(&ign, p))
				flag("%s: missing (it belongs to %s; smoke add %s puts it back)", p, e->name, e->name);
			free(last);
			last = p;
			free(top); free(full);
		}
		sv_free(&files);
		free(last); free(meta); free(ff); free(lp); free(layout); free(globs);
	}

	puts("-- libraries");
	audit_libraries(NULL);

	puts("-- /etc (changed configuration, for information)");
	for (size_t i = 0; i < inv_count(); i++) {
		const struct inv_ent *e = inv_at(i);
		char *base = xasprintf("%s/%s/%s/.meta/root", PKGROOT, e->name, e->folder);
		char *etc = xasprintf("%s/etc", base);
		struct strv files = { 0 };
		if (is_real_dir(etc)) {
			walk(etc, NULL, &files, true);
			sv_sort(&files);
			for (size_t j = 0; j < files.n; j++) {
				/* walk() strips $ROOT; the part after .meta/root is the live path */
				char *pf = xasprintf("%s%s", ROOT, files.v[j]);
				const char *rel = strstr(pf, "/.meta/root/") + strlen("/.meta/root/");
				char *live = xasprintf("%s/%s", ROOT, rel);
				if (!exists(live))
					printf("  /%s (%s): missing\n", rel, e->name);
				else if (!same_content(pf, live))
					printf("  /%s (%s): changed\n", rel, e->name);
				free(live); free(pf);
			}
		}
		sv_free(&files);
		free(etc); free(base);
	}

	puts("-- orphans");
	for (size_t i = 0; i < inv_count(); i++) {
		struct strv users = { 0 };
		if (strcmp(inv_at(i)->reason, "dependency"))
			continue;
		needed_by(inv_at(i)->name, &users);
		if (!users.n)
			printf("  %s (nothing needs it; smoke autoremove)\n", inv_at(i)->name);
		sv_free(&users);
	}

	sv_free(&ign); sv_free(&usr);
	map_free(&owner); map_free(&copypat); map_free(&folder);
	free(ignf);
	if (problems == 0) {
		puts("audit: clean");
		return 0;
	}
	printf("audit: %d problem(s)\n", problems);
	return 1;
}
