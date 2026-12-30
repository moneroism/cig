/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* symbols.c - would this program start? musl binds every symbol when a program starts: one that
 * neither the program nor any library it loads defines, and it is refused. A library can be there
 * under the right name and still lack a function (Alpine's mpv wants Vulkan's X11 functions,
 * cig's vulkan-loader is built without them). Only programs are checked: a plugin's missing
 * symbols may come from the program that loads it. */
#include <elf.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "smoke.h"

struct obj {
	char *path;                /* below ROOT, starting with / */
	const char *map;
	size_t len;
	bool program;
	const char **def;          /* defined names, a hash table */
	uint32_t *defh;            /* and their hashes: most other names differ there already */
	size_t cap;
	const char **undef;        /* names it must find */
	size_t nundef;
	const char **copies;       /* data it copies from a library: a definition of its own does not count */
	size_t ncopies;
	struct strv need, runpath;
	struct obj **all;          /* what is loaded with it, itself first */
	size_t nall;
	bool walked, whole;        /* whole: every library was found */
	const char **open;         /* undefined names not found among all */
	size_t nopen;
};

static struct obj **libs;     /* read once, kept */
static size_t nlibs;

static bool ends_with(const char *s, const char *end)
{
	size_t n = strlen(s), m = strlen(end);
	return n >= m && !strcmp(s + n - m, end);
}

static size_t hash(const char *s)
{
	size_t h = 5381;
	while (*s)
		h = h * 33 + (unsigned char)*s++;
	return h;
}

/* h: hash(s), worked out once for all libraries asked */
static bool defines(const struct obj *o, const char *s, size_t h)
{
	if (!o->cap)
		return false;
	for (size_t i = h & (o->cap - 1); o->def[i]; i = (i + 1) & (o->cap - 1))
		if (o->defh[i] == (uint32_t)h && !strcmp(o->def[i], s))
			return true;
	return false;
}

/* is [off, off+n) inside the file? */
static bool in_file(const struct obj *o, uint64_t off, uint64_t n)
{
	return off <= o->len && n <= o->len - off;
}

/* the program's copy relocations: the symbol's first value comes from another object */
static void read_copies(struct obj *o, const Elf64_Ehdr *eh, int dynsym, const Elf64_Shdr *sym, const Elf64_Shdr *str)
{
	for (int i = 0; i < eh->e_shnum; i++) {
		Elf64_Shdr sh;
		memcpy(&sh, o->map + eh->e_shoff + (size_t)i * sizeof(sh), sizeof(sh));
		if (sh.sh_type != SHT_RELA || (int)sh.sh_link != dynsym || !in_file(o, sh.sh_offset, sh.sh_size))
			continue;
		for (size_t k = 0; k < sh.sh_size / sizeof(Elf64_Rela); k++) {
			Elf64_Rela r;
			Elf64_Sym s;
			memcpy(&r, o->map + sh.sh_offset + k * sizeof(r), sizeof(r));
			if (ELF64_R_TYPE(r.r_info) != R_X86_64_COPY || ELF64_R_SYM(r.r_info) >= sym->sh_size / sizeof(s))
				continue;
			memcpy(&s, o->map + sym->sh_offset + ELF64_R_SYM(r.r_info) * sizeof(s), sizeof(s));
			if (s.st_name >= str->sh_size)
				continue;
			o->copies = xrealloc(o->copies, (o->ncopies + 1) * sizeof(*o->copies));
			o->copies[o->ncopies++] = o->map + str->sh_offset + s.st_name;
		}
	}
}

/* the dynamic symbols, by the section header that lists them (strip keeps it) */
static bool read_symbols(struct obj *o)
{
	Elf64_Ehdr eh;
	if (o->len < sizeof(eh))
		return false;
	memcpy(&eh, o->map, sizeof(eh));
	if (memcmp(eh.e_ident, ELFMAG, SELFMAG) || eh.e_ident[EI_CLASS] != ELFCLASS64 ||
	    eh.e_ident[EI_DATA] != ELFDATA2LSB || eh.e_phentsize != sizeof(Elf64_Phdr) ||
	    eh.e_shentsize != sizeof(Elf64_Shdr) || !in_file(o, eh.e_phoff, (uint64_t)eh.e_phnum * sizeof(Elf64_Phdr)) ||
	    !in_file(o, eh.e_shoff, (uint64_t)eh.e_shnum * sizeof(Elf64_Shdr)))
		return false;
	for (int i = 0; i < eh.e_phnum; i++) {
		Elf64_Phdr ph;
		memcpy(&ph, o->map + eh.e_phoff + (size_t)i * sizeof(ph), sizeof(ph));
		o->program |= ph.p_type == PT_INTERP;
	}
	for (int i = 0; i < eh.e_shnum; i++) {
		Elf64_Shdr sh, st;
		memcpy(&sh, o->map + eh.e_shoff + (size_t)i * sizeof(sh), sizeof(sh));
		if (sh.sh_type != SHT_DYNSYM)
			continue;
		if (sh.sh_link >= eh.e_shnum || !in_file(o, sh.sh_offset, sh.sh_size))
			return false;
		memcpy(&st, o->map + eh.e_shoff + (size_t)sh.sh_link * sizeof(st), sizeof(st));
		/* the names end inside the file: the table's last byte is a NUL */
		if (!st.sh_size || !in_file(o, st.sh_offset, st.sh_size) || o->map[st.sh_offset + st.sh_size - 1])
			return false;
		size_t n = sh.sh_size / sizeof(Elf64_Sym);
		for (o->cap = 16; o->cap < n * 2; )
			o->cap *= 2;
		o->def = xmalloc(o->cap * sizeof(*o->def));
		memset(o->def, 0, o->cap * sizeof(*o->def));
		o->defh = xmalloc(o->cap * sizeof(*o->defh));
		o->undef = xmalloc((n + 1) * sizeof(*o->undef));
		for (size_t k = 1; k < n; k++) {
			Elf64_Sym s;
			memcpy(&s, o->map + sh.sh_offset + k * sizeof(s), sizeof(s));
			if (s.st_name >= st.sh_size)
				return false;
			const char *name = o->map + st.sh_offset + s.st_name;
			if (!*name)
				continue;
			if (s.st_shndx == SHN_UNDEF) {
				if (ELF64_ST_BIND(s.st_info) == STB_GLOBAL)   /* a weak one may stay open */
					o->undef[o->nundef++] = name;
				continue;
			}
			size_t h = hash(name), j = h & (o->cap - 1);
			while (o->def[j])
				j = (j + 1) & (o->cap - 1);
			o->def[j] = name;
			o->defh[j] = (uint32_t)h;
		}
		read_copies(o, &eh, i, &sh, &st);
		return true;
	}
	return false;   /* static, or no section headers: nothing to say */
}

static void obj_free(struct obj *o)
{
	if (o->map)
		munmap((void *)o->map, o->len);
	free(o->path); free(o->def); free(o->defh); free(o->undef); free(o->copies); free(o->all); free(o->open);
	sv_free(&o->need); sv_free(&o->runpath);
	free(o);
}

static struct obj *obj_read(const char *path)
{
	char *full = xasprintf("%s%s", ROOT, path);
	int fd = open(full, O_RDONLY | O_CLOEXEC);
	struct stat st;
	struct obj *o = xmalloc(sizeof(*o));
	memset(o, 0, sizeof(*o));
	o->path = xstrdup(path);
	if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
		void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (m != MAP_FAILED) {
			o->map = m;
			o->len = (size_t)st.st_size;
		}
	}
	if (fd >= 0)
		close(fd);
	if (o->map && read_symbols(o))
		elf_needed(full, &o->need, &o->runpath);
	else
		o->cap = 0;
	free(full);
	return o;
}

/* the links followed so far: every program asks for the same libraries again. A hash table; full, it
 * takes no more. Links change between two checks (an update): each check starts anew */
#define SEEN 16384
static struct { char *in; struct obj *lib; } *seen;
static size_t nseen;

void symbols_forget_links(void)
{
	for (size_t i = 0; seen && i < SEEN; i++)
		free(seen[i].in);
	free(seen);
	seen = NULL;
	nseen = 0;
}

static size_t seen_at(const char *in)
{
	size_t i = hash(in) & (SEEN - 1);
	while (seen[i].in && strcmp(seen[i].in, in))
		i = (i + 1) & (SEEN - 1);
	return i;
}

/* the library name, needed by o in the program top: from its RUNPATH, the program's, /usr/lib
 * (or Alpine's folder) */
static struct obj *library(const struct obj *o, const struct obj *top, const char *name)
{
	char *at = NULL, *plain = musl_itself(name) ? xstrdup("/usr/lib/libc.so") : NULL;
	const struct obj *who[] = { o, top };
	for (size_t w = 0; w < 2 && !at && !plain; w++)
		for (size_t r = 0; r < who[w]->runpath.n && !at; r++) {
			const char *d = who[w]->runpath.v[r];
			char *dir = starts_with(d, "$ORIGIN")
			            ? xasprintf("%.*s%s", (int)(strrchr(who[w]->path, '/') - who[w]->path), who[w]->path,
			                        d + strlen("$ORIGIN"))
			            : xstrdup(d);
			char *in = xasprintf("%s/%s", dir, name);
			if (*in == '/')
				at = root_resolve(in);
			free(in); free(dir);
		}
	if (!at && !plain && strstr(o->path, "/lib/alpine/")) {   /* next to it (Mozilla's programs) */
		char *dir = dir_name(o->path), *in = xasprintf("%s/%s", dir, name);
		at = root_resolve(in);
		free(in); free(dir);
	}
	if (!at) {
		if (!plain)
			plain = *name == '/' ? xstrdup(name) : xasprintf("%s/%s", lib_folder(top->path), name);
		if (!seen) {
			seen = xmalloc(SEEN * sizeof(*seen));
			memset(seen, 0, SEEN * sizeof(*seen));
		}
		size_t i = seen_at(plain);
		if (seen[i].in) {
			free(plain);
			return seen[i].lib;
		}
		at = root_resolve(plain);
	}
	if (!at) {
		free(plain);
		return NULL;
	}
	struct obj *lib = NULL;
	for (size_t i = 0; i < nlibs && !lib; i++)
		if (!strcmp(libs[i]->path, at))
			lib = libs[i];
	if (!lib) {
		libs = xrealloc(libs, (nlibs + 1) * sizeof(*libs));
		lib = libs[nlibs++] = obj_read(at);
	}
	if (plain && nseen < SEEN / 2) {
		size_t i = seen_at(plain);
		seen[i].in = plain;
		seen[i].lib = lib;
		nseen++;
	} else {
		free(plain);
	}
	free(at);
	return lib;
}

/* does anything loaded with o, from the first-th on, define s? musl also takes open64 and the like
 * for open (programs built for its older versions) */
static bool found_in(const struct obj *o, const char *s, size_t first)
{
	size_t h = hash(s);
	for (size_t j = first; j < o->nall; j++)
		if (defines(o->all[j], s, h))
			return true;
	size_t n = strlen(s);
	if (n < 3 || strcmp(s + n - 2, "64"))
		return false;
	char *plain = xasprintf("%.*s", (int)n - 2, s);
	bool found = false;
	h = hash(plain);
	for (size_t j = first; j < o->nall && !found; j++)
		found = ends_with(o->all[j]->path, "/libc.so") && defines(o->all[j], plain, h);
	free(plain);
	return found;
}

/* everything loaded with o, and the names none of it defines */
static void load(struct obj *o)
{
	if (o->walked)
		return;
	o->walked = o->whole = true;
	o->all = xmalloc(sizeof(*o->all));
	o->all[o->nall++] = o;
	for (size_t i = 0; i < o->nall; i++) {
		struct obj *p = o->all[i];
		if (!p->cap)
			o->whole = false;   /* a library that cannot be read: nothing certain */
		for (size_t k = 0; k < p->need.n; k++) {
			struct obj *l = library(p, o, p->need.v[k]);
			bool have = false;
			if (!l) {
				o->whole = false;
				continue;
			}
			for (size_t j = 0; j < o->nall && !have; j++)
				have = o->all[j] == l;
			if (have)
				continue;
			o->all = xrealloc(o->all, (o->nall + 1) * sizeof(*o->all));
			o->all[o->nall++] = l;
		}
	}
	o->open = xmalloc((o->nundef + 1) * sizeof(*o->open));
	for (size_t i = 0; i < o->nundef; i++)
		if (!found_in(o, o->undef[i], 0))
			o->open[o->nopen++] = o->undef[i];
}

/* what the loader puts in front of every program (hardened_malloc) */
static void preloaded(struct obj *o)
{
	char *f = xasprintf("%s/etc/ld-musl-x86_64.preload", ROOT);
	struct strv lines = { 0 };
	read_lines(f, &lines);
	for (size_t i = 0; i < lines.n; i++) {
		struct strv w = { 0 };
		if (lines.v[i][0] != '#')
			sv_words(&w, lines.v[i]);
		for (size_t k = 0; k < w.n; k++) {
			char *there = w.v[k][0] == '/' ? root_resolve(w.v[k]) : NULL;
			if (there)   /* the loader skips one that is not there */
				sv_push(&o->need, w.v[k]);
			free(there);
		}
		sv_free(&w);
	}
	sv_free(&lines);
	free(f);
}

/* is everything loaded with p loaded with o too? Then what p found there, o finds */
static bool within(const struct obj *p, const struct obj *o)
{
	for (size_t i = 0; i < p->nall; i++) {
		bool have = false;
		for (size_t j = 0; j < o->nall && !have; j++)
			have = o->all[j] == p->all[i];
		if (!have)
			return false;
	}
	return true;
}

/* the symbols the program at path (below ROOT) or one of its libraries would not find, as
 * "<symbol> (<file>)"; nothing for anything but a dynamic program, or when a library is missing */
void missing_symbols(const char *path, struct strv *out)
{
	struct obj *o = obj_read(path);
	if (o->program && o->cap) {
		preloaded(o);
		load(o);
		for (size_t k = 0; k < o->ncopies && o->whole; k++)
			if (!found_in(o, o->copies[k], 1))
				sv_push(out, o->copies[k]);
		for (size_t i = 0; i < o->nall && o->whole; i++) {
			struct obj *p = o->all[i];
			load(p);   /* a library's own: what is open there may come from the program's others */
			bool same = within(p, o);   /* not if o's RUNPATH leads p to other libraries */
			const char **names = same ? p->open : p->undef;
			for (size_t k = 0; k < (same ? p->nopen : p->nundef); k++) {
				if (!found_in(o, names[k], 0)) {
					char *s = i ? xasprintf("%s (for %s)", names[k], strrchr(p->path, '/') + 1) : xstrdup(names[k]);
					sv_push(out, s);
					free(s);
				}
			}
		}
	}
	obj_free(o);
}
