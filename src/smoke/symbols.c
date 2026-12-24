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
	size_t cap;
	const char **undef;        /* names it must find */
	size_t nundef;
	struct strv need, runpath;
	struct obj **all;          /* what is loaded with it, itself first */
	size_t nall;
	bool walked, whole;        /* whole: every library was found */
	const char **open;         /* undefined names not found among all */
	size_t nopen;
};

static struct obj **libs;     /* read once, kept */
static size_t nlibs;

static size_t hash(const char *s)
{
	size_t h = 5381;
	while (*s)
		h = h * 33 + (unsigned char)*s++;
	return h;
}

static bool defines(const struct obj *o, const char *s)
{
	if (!o->cap)
		return false;
	for (size_t i = hash(s) & (o->cap - 1); o->def[i]; i = (i + 1) & (o->cap - 1))
		if (!strcmp(o->def[i], s))
			return true;
	return false;
}

/* is [off, off+n) inside the file? */
static bool in_file(const struct obj *o, uint64_t off, uint64_t n)
{
	return off <= o->len && n <= o->len - off;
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
			size_t j = hash(name) & (o->cap - 1);
			while (o->def[j])
				j = (j + 1) & (o->cap - 1);
			o->def[j] = name;
		}
		return true;
	}
	return false;   /* static, or no section headers: nothing to say */
}

static void obj_free(struct obj *o)
{
	if (o->map)
		munmap((void *)o->map, o->len);
	free(o->path); free(o->def); free(o->undef); free(o->all); free(o->open);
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

/* the library name, needed by o in the program top: from its RUNPATH, the program's, /usr/lib */
static struct obj *library(const struct obj *o, const struct obj *top, const char *name)
{
	char *at = musl_itself(name) ? root_resolve("/usr/lib/libc.so") : NULL;
	const struct obj *who[] = { o, top };
	for (size_t w = 0; w < 2 && !at; w++)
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
	if (!at) {
		char *in = xasprintf("/usr/lib/%s", name);
		at = root_resolve(in);
		free(in);
	}
	if (!at)
		return NULL;
	for (size_t i = 0; i < nlibs; i++)
		if (!strcmp(libs[i]->path, at)) {
			free(at);
			return libs[i];
		}
	libs = xrealloc(libs, (nlibs + 1) * sizeof(*libs));
	libs[nlibs] = obj_read(at);
	free(at);
	return libs[nlibs++];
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
	for (size_t i = 0; i < o->nundef; i++) {
		bool found = false;
		for (size_t j = 0; j < o->nall && !found; j++)
			found = defines(o->all[j], o->undef[i]);
		if (!found)
			o->open[o->nopen++] = o->undef[i];
	}
}

/* the symbols the program at path (below ROOT) or one of its libraries would not find, as
 * "<symbol> (<file>)"; nothing for anything but a dynamic program, or when a library is missing */
void missing_symbols(const char *path, struct strv *out)
{
	struct obj *o = obj_read(path);
	if (o->program && o->cap) {
		load(o);
		for (size_t i = 0; i < o->nall && o->whole; i++) {
			struct obj *p = o->all[i];
			load(p);   /* a library's own: what is open there may come from the program's others */
			for (size_t k = 0; k < p->nopen; k++) {
				bool found = false;
				for (size_t j = 0; j < o->nall && !found; j++)
					found = defines(o->all[j], p->open[k]);
				if (!found) {
					char *s = i ? xasprintf("%s (for %s)", p->open[k], strrchr(p->path, '/') + 1) : xstrdup(p->open[k]);
					sv_push(out, s);
					free(s);
				}
			}
		}
	}
	obj_free(o);
}
