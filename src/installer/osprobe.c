/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * osprobe.c - which systems are on a disk. Every partition with a known filesystem is mounted
 * for a moment, read-only and without replaying a journal (that would write), and a few names in
 * it are looked at. What other systems wrote is only text here: nothing of it runs, links in it
 * never lead out of the partition, and only plain characters reach the screen.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "osprobe.h"
#include "sys.h"

/* a file below dir, its links resolved as if dir were / */
static int open_in(const char *dir, const char *path, int flags)
{
	int d = open(dir, O_PATH | O_DIRECTORY | O_CLOEXEC), fd;
	struct open_how how = { .flags = (unsigned long long)(flags | O_CLOEXEC),
	                        .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV };
	if (d < 0)
		return -1;
	fd = (int)syscall(SYS_openat2, d, path, &how, sizeof(how));
	close(d);
	return fd;
}

static bool in(const char *dir, const char *path)
{
	int fd = open_in(dir, path, O_PATH);
	if (fd >= 0)
		close(fd);
	return fd >= 0;
}

static size_t read_in(const char *dir, const char *path, char *buf, size_t n)
{
	int fd = open_in(dir, path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
	struct stat st;
	ssize_t r = fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? read(fd, buf, n - 1) : -1;
	if (fd >= 0)
		close(fd);
	buf[r > 0 ? r : 0] = '\0';
	return r > 0 ? (size_t)r : 0;
}

/* PRETTY_NAME (or NAME) without its quotes; false: neither is there */
bool probe_release(const char *text, char *out, size_t n)
{
	static const char *const keys[] = { "PRETTY_NAME=", "NAME=" };
	for (size_t k = 0; k < 2; k++)
		for (const char *l = text; l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
			if (strncmp(l, keys[k], strlen(keys[k])))
				continue;
			size_t o = 0;
			for (l += strlen(keys[k]); *l && *l != '\n' && o + 1 < n; l++)
				if (*l >= ' ' && *l < 127 && !strchr("\"'\\", *l))
					out[o++] = *l;
			while (o && out[o - 1] == ' ')
				o--;
			out[o] = '\0';
			if (o)
				return true;
		}
	return false;
}

/* the zone a system's /etc/localtime names: the link's own text, nothing is followed */
void probe_localtime(const char *dir, const char *path, char *out, size_t n)
{
	char to[128];
	int fd = open_in(dir, path, O_PATH | O_NOFOLLOW);
	ssize_t r = fd >= 0 ? readlinkat(fd, "", to, sizeof(to) - 1) : -1;
	if (fd >= 0)
		close(fd);
	to[r > 0 ? r : 0] = '\0';
	const char *z = strstr(to, "zoneinfo/");
	snprintf(out, n, "%s", z && strlen(z) - 9 < n ? z + 9 : "");
}

static bool is_efi_file(const char *name)
{
	size_t n = strlen(name);
	return n > 4 && !strcasecmp(name + n - 4, ".efi");
}

/* a boot loader by its usual name; other programs there are tools of the firmware's maker and the like */
static bool is_loader(const char *name)
{
	static const char *const known[] = { "bootmgfw.efi", "shimx64.efi", "grubx64.efi", "systemd-bootx64.efi", "refind_x64.efi",
	                                     "limine.efi", "BOOTX64.EFI", "elilo.efi", "vmlinuz.efi" };
	for (size_t i = 0; i < sizeof(known) / sizeof(*known); i++)
		if (!strcasecmp(name, known[i]))
			return true;
	return false;
}

/* does a folder of the ESP (or one below it) hold a program the firmware could start? known: a boot loader */
static bool has_loader(const char *dir, int depth, bool known)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	bool found = false;
	while (d && !found && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		found = known ? is_loader(e->d_name) : is_efi_file(e->d_name);
		if (!found && depth) {
			char *sub = xasprintf("%s/%s", dir, e->d_name);
			struct stat st;
			found = stat(sub, &st) == 0 && S_ISDIR(st.st_mode) && has_loader(sub, depth - 1, known);
			free(sub);
		}
	}
	if (d)
		closedir(d);
	return found;
}

/* whose boot files an ESP holds: every system has a folder of its own in EFI; EFI/BOOT is the one
 * the firmware falls back to, usually a copy of one of theirs. cig's folder: cig */
void probe_esp(const char *dir, struct part *p)
{
	char *efi = xasprintf("%s/EFI", dir), *list = xstrdup("");
	DIR *d = opendir(efi);
	struct dirent *e;
	bool fallback = false, cig = false;
	int others = 0, loaders = 0;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char *sub = xasprintf("%s/%s", efi, e->d_name), name[24];
		size_t o = 0;
		for (const char *c = e->d_name; *c && o + 1 < sizeof(name); c++)
			if (isalnum((unsigned char)*c) || strchr("-_. ", *c))
				name[o++] = *c;
		name[o] = '\0';
		if (!strcasecmp(name, "BOOT")) {
			char *f = xasprintf("%s/BOOTX64.EFI", sub);
			fallback = access(f, F_OK) == 0;
			free(f);
		} else if (!strcasecmp(name, "cig")) {
			cig = true;
		} else if (loaders += has_loader(sub, 2, true), has_loader(sub, 2, false) && ++others <= 4) {
			char *t = xasprintf("%s%s%s", list, *list ? ", " : "", !strcasecmp(name, "Microsoft") ? "Windows" : name);
			free(list);
			list = t;
		}
		free(sub);
	}
	if (d)
		closedir(d);
	/* loaders outside EFI/<name>: systemd-boot's kernels are in loader/ and EFI/Linux */
	p->other_loader = others > 0 || (fallback && !cig);
	p->lone_loader = fallback && !cig && !loaders;
	snprintf(p->os, sizeof(p->os), "%s%.40s%s", others || p->lone_loader || cig ? "starts " : "", *list ? list : p->lone_loader ? "another system" : "",
	         cig ? *list ? ", cig" : "cig" : "");
	free(list);
	free(efi);
}

static bool bitlocker(const char *dev)
{
	char b[11] = "";
	int fd = open(dev, O_RDONLY | O_CLOEXEC);
	bool yes = fd >= 0 && read(fd, b, sizeof(b)) == (ssize_t)sizeof(b) && !memcmp(b + 3, "-FVE-FS-", 8);
	if (fd >= 0)
		close(fd);
	return yes;
}

static void probe_part(const char *disk, struct part *p, const char *dir)
{
	static const struct { const char *fs, *type, *opt; } known[] = {
		{ "vfat", "vfat", "" }, { "ntfs", "ntfs3", "" }, { "ext4", "ext4", "noload" }, { "ext3", "ext4", "noload" },
		{ "ext2", "ext4", "" }, { "xfs", "xfs", "norecovery" }, { "btrfs", "btrfs", "rescue=nologreplay" },
		{ "f2fs", "f2fs", "norecovery" },
	};
	char dev[96], text[4096];
	size_t k = 0;
	part_dev(disk, p->num, dev, sizeof(dev));
	if (bitlocker(dev)) {
		snprintf(p->os, sizeof(p->os), "Windows, encrypted (BitLocker)");
		return;
	}
	if (!strcmp(p->fs, "crypto_LUKS")) {
		snprintf(p->os, sizeof(p->os), "encrypted (LUKS)");
		return;
	}
	while (k < sizeof(known) / sizeof(*known) && strcmp(known[k].fs, p->fs))
		k++;
	if (k == sizeof(known) / sizeof(*known))
		return;
	char *mod[] = { "modprobe", "-q", (char *)known[k].type, NULL };
	if (strcmp(known[k].type, "vfat") && strcmp(known[k].type, "ext4"))
		run(mod);
	int r;   /* busy for a moment (just being unmounted, or read by something else): tried again */
	for (int i = 0; (r = mount(dev, dir, known[k].type, MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, known[k].opt)) != 0 &&
	                errno == EBUSY && i < 5; i++)
		usleep(80000);
	if (r != 0)
		return;
	if (p->kind == K_ESP) {
		probe_esp(dir, p);
	} else if (!strcmp(p->fs, "ntfs")) {
		if (in(dir, "Windows/System32/ntoskrnl.exe"))
			snprintf(p->os, sizeof(p->os), "Windows");
	} else {
		/* btrfs: the system is often in a subvolume called @ or root */
		static const char *const rel[] = { "usr/lib/os-release", "etc/os-release", "@/usr/lib/os-release",
		                                   "@/etc/os-release", "root/usr/lib/os-release" };
		for (size_t i = 0; i < sizeof(rel) / sizeof(*rel) && !*p->os; i++)
			if (read_in(dir, rel[i], text, sizeof(text)) && probe_release(text, p->os, sizeof(p->os))) {
				char *lt = xasprintf("%.*setc/localtime", (int)(strstr(rel[i], strstr(rel[i], "usr/") ? "usr/" : "etc/") - rel[i]), rel[i]);
				probe_localtime(dir, lt, p->zone, sizeof(p->zone));
				free(lt);
			}
	}
	umount2(dir, MNT_DETACH);
}

void probe_layout(struct layout *l, const char *dir)
{
	mkdir(dir, 0700);
	for (int i = 0; i < l->norig; i++) {
		struct part *o = &l->orig[i];
		probe_part(l->disk, o, dir);
		for (int j = 0; j < l->n; j++)
			if (!l->p[j].isnew && l->p[j].num == o->num) {
				memcpy(l->p[j].os, o->os, sizeof(o->os));
				l->p[j].other_loader = o->other_loader;
				l->p[j].lone_loader = o->lone_loader;
			}
	}
	rmdir(dir);
}

char *probe_summary(const struct layout *l)
{
	char *out = xstrdup("");
	for (int esp = 0; esp < 2; esp++)   /* boot files only when no system was found: it may be encrypted */
		for (int i = 0; i < l->norig && !(esp && *out); i++) {
			const struct part *o = &l->orig[i];
			if (!*o->os || (o->kind == K_ESP) != esp || strstr(out, o->os))
				continue;
			char *t = xasprintf("%s%s%s", out, *out ? ", " : "", o->os);
			free(out);
			out = t;
		}
	return out;
}

const char *probe_zone(const struct layout *l, char *os, size_t n)
{
	*os = '\0';
	for (int i = 0; i < l->norig; i++)
		if (*l->orig[i].zone) {
			snprintf(os, n, "%s", l->orig[i].os);
			return l->orig[i].zone;
		}
	return NULL;
}

bool probe_others(const struct layout *l)
{
	for (int i = 0; i < l->norig; i++) {
		const struct part *o = &l->orig[i];
		if (o->other_loader || (*o->os && o->kind != K_ESP && strncmp(o->os, "cig", 3)))
			return true;
	}
	return false;
}
