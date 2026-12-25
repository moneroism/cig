/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* apart.c - Alpine's desktop programs keep their own libraries in /usr/lib/alpine (docs/alpine.md).
 * smoke _apart <dir> <loader> (internal, for lib/alpine.sh, as the build user): in every ELF file
 * below dir
 *   - a program's loader /lib/ld-musl-x86_64.so.1 becomes <loader>, a path in that folder: musl
 *     takes its library list from <folder>/etc/ld-musl-x86_64.path then, so nothing has to be
 *     set in the environment, where programs of cig's own started from it would see it;
 *   - "/usr" becomes "/lib" before "/lib/", "/libexec/" and "/share/<name>": /usr/lib/lib,
 *     /usr/lib/libexec and /usr/lib/share are links into /usr/lib/alpine. RPATHs, plugin
 *     folders, helpers (WebKit's processes), and of share only what the package brings itself:
 *     the others (fonts, zoneinfo, ...) stay the system's. "/usr/lib" and "/usr/libexec" also
 *     where they are the whole string: the rest of the path is put to it later (GEGL).
 * Nothing after "/usr" may change: compilers let "lib" be the end of "/usr/lib" (GTK does). */
#define _GNU_SOURCE   /* memmem */
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "smoke.h"

/* the folder a program or library at path finds its libraries in */
const char *lib_folder(const char *path)
{
	return strstr(path, "/lib/alpine/") ? "/usr/lib/alpine/lib" : "/usr/lib";
}

/* does "/usr/share/<name>" at p, before end, name something in top's own share? */
static bool own_data(const char *top, const char *p, const char *end)
{
	const char *n = p + sizeof("/usr/share/") - 1, *e = n;
	while (e < end && e - n < 255 && *e > ' ' && *e < 127 && !strchr("/:;\"'%*", *e))
		e++;
	if (e == n || e >= end || *n == '.' || (e[0] && !strchr("/:;\"'", e[0])))
		return false;
	char *d = xasprintf("%s/share/%.*s", top, (int)(e - n), n);
	struct stat st;
	bool own = lstat(d, &st) == 0;
	free(d);
	return own;
}

/* "/usr" becomes "/lib" at every what in m that own_data() agrees to (top) */
static void move(char *m, size_t len, const char *what, size_t l, const char *top)
{
	for (char *p = m, *end = m + len; (p = memmem(p, (size_t)(end - p), what, l)); p += l)
		if (what[l - 1] ? !top || own_data(top, p, end) : p > m && !p[-1])   /* with its end: a whole string */
			memcpy(p, "/lib", 4);
}

static void one_file(const char *top, const char *path, const char *loader)
{
	static const char theirs[] = "/lib/ld-musl-x86_64.so.1";
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0 || fstat(fd, &st) != 0)
		die("cannot read %s: %s", path, strerror(errno));
	size_t len = (size_t)st.st_size;
	Elf64_Ehdr eh;
	bool elf = S_ISREG(st.st_mode) && len >= sizeof(eh) && read(fd, &eh, sizeof(eh)) == (ssize_t)sizeof(eh) &&
	           !memcmp(eh.e_ident, ELFMAG, SELFMAG) && eh.e_ident[EI_CLASS] == ELFCLASS64 &&
	           eh.e_ident[EI_DATA] == ELFDATA2LSB;
	close(fd);
	if (!elf)
		return;
	if (!(st.st_mode & S_IWUSR) && chmod(path, (st.st_mode & 07777) | S_IWUSR) != 0)
		die("cannot change %s: %s", path, strerror(errno));
	fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	char *m = fd < 0 ? MAP_FAILED : mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED)
		die("cannot change %s: %s", path, strerror(errno));
	close(fd);
	if (eh.e_phentsize == sizeof(Elf64_Phdr) && eh.e_phoff <= len &&
	    (uint64_t)eh.e_phnum * sizeof(Elf64_Phdr) <= len - eh.e_phoff)
		for (int i = 0; i < eh.e_phnum; i++) {
			Elf64_Phdr ph;
			memcpy(&ph, m + eh.e_phoff + (size_t)i * sizeof(ph), sizeof(ph));
			if (ph.p_type != PT_INTERP)
				continue;
			char done[sizeof(theirs)] = { 0 };   /* already so: a file with two names (unzip, zipinfo) */
			memcpy(done, loader, strlen(loader));
			if (ph.p_filesz != sizeof(theirs) || ph.p_offset > len || ph.p_filesz > len - ph.p_offset ||
			    (memcmp(m + ph.p_offset, theirs, sizeof(theirs)) && memcmp(m + ph.p_offset, done, sizeof(done))))
				die("%s: not a program for musl's loader", path);
			memcpy(m + ph.p_offset, done, sizeof(done));
		}
	move(m, len, "/usr/lib/", 9, NULL);
	move(m, len, "/usr/libexec/", 13, NULL);
	move(m, len, "/usr/share/", 11, top);
	move(m, len, "/usr/lib", 9, NULL);
	move(m, len, "/usr/libexec", 13, NULL);
	if (munmap(m, len) != 0)
		die("cannot write %s: %s", path, strerror(errno));
	if (!(st.st_mode & S_IWUSR) && chmod(path, st.st_mode & 07777) != 0)
		die("cannot change %s: %s", path, strerror(errno));
}

static int below(const char *top, const char *dir, const char *loader)
{
	struct dirent *e;
	if (strlen(loader) >= sizeof("/lib/ld-musl-x86_64.so.1"))
		die("_apart: the loader's path is too long: %s", loader);
	DIR *d = opendir(dir);
	if (!d)
		die("cannot read %s: %s", dir, strerror(errno));
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char *p = xasprintf("%s/%s", dir, e->d_name);
		if (is_real_dir(p))
			below(top, p, loader);
		else if (!is_link(p) && is_file(p))
			one_file(top, p, loader);
		free(p);
	}
	closedir(d);
	return 0;
}

int apart(const char *dir, const char *loader)
{
	return below(dir, dir, loader);
}
