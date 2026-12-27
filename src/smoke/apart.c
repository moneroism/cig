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
 *     where they are the whole string: the rest of the path is put to it later (GEGL). The same
 *     in strings of two bytes a character, which Qt's programs have (QStringLiteral).
 *     And before "/bin/<name>", a program the package brings itself: Plasma starts its parts so,
 *     and only programs that were asked for have a command in /usr/bin.
 * The same for a package's own data in *.gresource, GNOME's packed scripts (the shell's helpers).
 *   - KDE's and GNOME's portals no longer know the option "persist_mode": an app that was allowed to see
 *     the screen once could see it again without a question, as the box for it is ticked in their dialogs.
 * Nothing after "/usr" may change: compilers let "lib" be the end of "/usr/lib" (GTK does). */
#define _GNU_SOURCE   /* memmem */
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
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

/* the character at p: one byte, or two in Qt's strings (wide 2); -1 at the end and for any that a
 * path here does not have */
static int at(const char *p, const char *end, size_t wide)
{
	if ((size_t)(end - p) < wide || (wide == 2 && p[1]))
		return -1;
	return (unsigned char)*p;
}

/* does "/usr/share/<name>" (or "/usr/bin/<name>": what) at p, before end, name something in top's own? */
static bool own_data(const char *top, const char *what, const char *p, const char *end, size_t wide)
{
	char name[256];
	size_t n = 0;
	int c;
	p += strlen(what) * wide;
	while ((c = at(p, end, wide)) > ' ' && c < 127 && !strchr("/:;\"'%*", c) && n < sizeof(name) - 1) {
		name[n++] = (char)c;
		p += wide;
	}
	name[n] = '\0';
	if (!n || c < 0 || *name == '.' || (c && !strchr("/:;\"'", c)))
		return false;
	char *d = xasprintf("%s%s%s", top, strcmp(what, "/usr/sbin/") ? what + strlen("/usr") : "/bin/", name);
	struct stat st;
	bool own = lstat(d, &st) == 0;
	free(d);
	return own;
}

/* is p, before end, the whole path of the password helper that cig has itself, setgid shadow
 * (packages/plasma)? Alpine's copy never is: with it no password would be right */
static bool own_helper(const char *p, const char *end)
{
	static const char own[] = "/usr/sbin/unix_chkpwd";
	return (size_t)(end - p) >= sizeof(own) && !memcmp(p, own, sizeof(own));
}

/* "/usr" becomes "/lib" at every what in m that own_data() agrees to (top); wide 2: in the strings
 * of Qt's programs (QStringLiteral), two bytes a character */
static void move(char *m, size_t len, const char *what, size_t l, const char *top, size_t wide)
{
	char pat[32] = { 0 };
	for (size_t i = 0; i < l; i++)
		pat[i * wide] = what[i];
	for (char *p = m, *end = m + len; (p = memmem(p, (size_t)(end - p), pat, l * wide)); p += wide) {
		if ((size_t)(p - m) % wide || (wide == 1 && own_helper(p, end)))
			continue;
		if (what[l - 1] ? !top || own_data(top, what, p, end, wide)
		                : p >= m + wide && !p[-1] && !p[-(ptrdiff_t)wide])   /* with its end: a whole string */
			for (size_t i = 0; i < 4; i++)
				p[i * wide] = "/lib"[i];
	}
}

/* every string from in m becomes to, of the same length; wide 2: Qt's strings, two bytes a character */
static void rename_option(char *m, size_t len, const char *from, const char *to, size_t wide)
{
	char a[64] = { 0 }, b[64] = { 0 };
	size_t l = strlen(from);
	for (size_t i = 0; i < l; i++) {
		a[wide * i] = from[i];
		b[wide * i] = to[i];
	}
	for (char *p = m; (p = memmem(p, (size_t)(m + len - p), a, wide * l)); p += wide * l)
		memcpy(p, b, wide * l);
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
	const char *ext = strrchr(path, '.');
	bool packed = !elf && S_ISREG(st.st_mode) && ext && !strcmp(ext, ".gresource") && len >= sizeof(eh) && !memcmp(&eh, "GVariant", 8);
	if (!elf && !packed)
		return;
	if (!(st.st_mode & S_IWUSR) && chmod(path, (st.st_mode & 07777) | S_IWUSR) != 0)
		die("cannot change %s: %s", path, strerror(errno));
	fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	char *m = fd < 0 ? MAP_FAILED : mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED)
		die("cannot change %s: %s", path, strerror(errno));
	close(fd);
	if (elf && eh.e_phentsize == sizeof(Elf64_Phdr) && eh.e_phoff <= len &&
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
	if (packed)
		move(m, len, "/usr/share/", 11, top, 1);
	for (size_t wide = 1; elf && wide <= 2; wide++) {
		move(m, len, "/usr/lib/", 9, NULL, wide);
		move(m, len, "/usr/libexec/", 13, NULL, wide);
		move(m, len, "/usr/share/", 11, top, wide);
		move(m, len, "/usr/bin/", 9, top, wide);
		move(m, len, "/usr/sbin/", 10, top, wide);
		move(m, len, "/usr/lib", 9, NULL, wide);
		move(m, len, "/usr/libexec", 13, NULL, wide);
	}
	const char *base = strrchr(path, '/');   /* lib/alpine.sh looks whether it is done */
	if (base && !strcmp(base, "/xdg-desktop-portal-kde"))
		rename_option(m, len, "persist_mode", "persist_none", 2);
	if (base && !strcmp(base, "/xdg-desktop-portal-gnome"))
		rename_option(m, len, "persist_mode", "persist_none", 1);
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
