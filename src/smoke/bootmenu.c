/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * bootmenu.c - the menu of the package limine: cig and the other systems of this computer. They are
 * found by their boot loaders on the EFI partitions of the built-in disks, looked at read-only; an
 * entry starts a system's own loader, so its updates never matter here. Done again with every new
 * kernel (cig-kernel-install) and by `smoke boot-menu`.
 *   EFI/cig/limine.efi, limine.conf    on cig's EFI partition; the kernel stays EFI/BOOT/BOOTX64.EFI,
 *                                      which the firmware starts when it does not take the menu's entry
 * In limine.conf only the part between the two marks is smoke's, and a name changed there stays.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include "smoke.h"
#include "bootmenu.h"

#define BEGIN "# --- systems found by smoke: written again with every new kernel (names may be changed) ---\n"
#define END "# --- end of the systems found by smoke ---\n"
#define HEAD "# limine.conf - the menu at the start of the computer (docs/dual-boot.md)\n" \
	"# timeout: seconds, or no. default_entry: the name of the system that starts by itself\n" \
	"timeout: 5\n" \
	"default_entry: cig\n" \
	"editor_enabled: no\n\n"

/* the entry of a folder with this name in any case, as it is written on the disk: Limine compares long
 * names exactly. NULL: none, or a name with characters that mean something in limine.conf */
static char *child(const char *dir, const char *want)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char *out = NULL;
	while (d && !out && (e = readdir(d)))
		if (!strcasecmp(e->d_name, want))
			out = xstrdup(e->d_name);
	if (d)
		closedir(d);
	return out;
}

static bool plain(const char *name)
{
	size_t n = strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+- ");
	return n && n <= 40 && !name[n] && *name != '.' && *name != ' ';
}

/* a file below dir, given as names in any case: its path as on the disk, or NULL */
static char *below(const char *dir, const char *const *names, size_t n)
{
	char *path = xstrdup("");
	for (size_t i = 0; i < n; i++) {
		char *at = xasprintf("%s%s", dir, path), *c = child(at, names[i]);
		char *next = c ? xasprintf("%s/%s", path, c) : NULL;
		free(at);
		free(c);
		free(path);
		if (!next)
			return NULL;
		path = next;
	}
	char *full = xasprintf("%s%s", dir, path);
	bool ok = is_file(full);
	free(full);
	if (!ok) {
		free(path);
		return NULL;
	}
	return path;
}

static void add(struct strv *titles, struct strv *paths, const char *title, const char *where, char *path)
{
	if (!path)
		return;
	char *t = xstrdup(title), *p = xasprintf("%s:%s", where, path);
	for (int i = 2; sv_has(titles, t); i++) {
		free(t);
		t = xasprintf("%s (%d)", title, i);
	}
	sv_push(titles, t);
	sv_push(paths, p);
	free(t);
	free(p);
	free(path);
}

/* the systems that start from the EFI partition mounted at dir; where: Limine's name for it. own: cig's */
void menu_scan(const char *dir, const char *where, bool own, struct strv *titles, struct strv *paths)
{
	static const char *const loaders[] = { "shimx64.efi", "grubx64.efi", "systemd-bootx64.efi", "refind_x64.efi",
	                                       "limine.efi", "BOOTX64.EFI" };
	char *efi = child(dir, "EFI"), *top = xasprintf("%s/%s", dir, efi ? efi : "EFI");
	struct strv names = { 0 };
	size_t before = titles->n;
	DIR *d = opendir(top);
	struct dirent *e;
	bool cig = false;
	while (d && (e = readdir(d)))
		if (plain(e->d_name))
			sv_push(&names, e->d_name);
	if (d)
		closedir(d);
	sv_sort(&names);
	for (size_t i = 0; i < names.n; i++) {
		const char *n = names.v[i];
		if (!strcasecmp(n, "cig"))
			cig = true;
		if (!strcasecmp(n, "cig") || !strcasecmp(n, "BOOT"))
			continue;
		if (!strcasecmp(n, "Microsoft")) {
			const char *const w[] = { "EFI", n, "Boot", "bootmgfw.efi" };
			add(titles, paths, "Windows", where, below(dir, w, 4));
			continue;
		}
		char *f = NULL, *t = !strcasecmp(n, "systemd") ? xstrdup("Linux (systemd-boot)") : xstrdup(n);
		for (size_t l = 0; !f && l < sizeof(loaders) / sizeof(*loaders); l++) {
			const char *const w[] = { "EFI", n, loaders[l] };
			f = below(dir, w, 3);
		}
		*t = (char)toupper((unsigned char)*t);
		add(titles, paths, t, where, f);
		free(t);
	}
	/* the file the firmware falls back to: usually a copy of one of those, else all there is */
	if (!own && (cig || titles->n == before)) {
		const char *const w[] = { "EFI", "BOOT", "BOOTX64.EFI" };
		add(titles, paths, cig ? "Another cig" : "Another system", where, below(dir, w, 3));
	}
	sv_free(&names);
	free(top);
	free(efi);
}

/* the name of the entry with this line ("path: ...", "entry: ...") in the file now: changed by hand? NULL: none */
static char *old_name(const char *part, const char *end, const char *key, const char *what)
{
	const char *title = NULL;
	size_t tl = 0, kl = strlen(key);
	for (const char *l = part; l && l < end; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		size_t n = strcspn(l, "\n"), s = strspn(l, " \t");
		if (*l == '/' && n > 1 && n < 80) {
			title = l + 1;
			tl = n - 1;
		} else if (title && n - s == kl + strlen(what) && !strncmp(l + s, key, kl) &&
		           !strncmp(l + s + kl, what, strlen(what))) {
			return xasprintf("%.*s", (int)tl, title);
		}
	}
	return NULL;
}

/* limine.conf with the systems found now. old: the file as it is, or NULL. entry: the firmware's entry of
 * a Windows that has to be started by the firmware itself, or NULL. NULL: the marks are gone, it is the user's */
char *menu_text(const char *old, const struct strv *titles, const struct strv *paths, const char *entry)
{
	const char *b = old ? strstr(old, BEGIN) : NULL, *e = b ? strstr(b, END) : NULL;
	if (old && !e)
		return NULL;
	char *out = b ? xasprintf("%.*s", (int)(b - old), old) : xstrdup(HEAD), *n = xasprintf("%s%s", out, BEGIN);
	free(out);
	out = n;
	for (size_t i = 0; i < titles->n; i++) {
		bool fw = entry && !strcmp(titles->v[i], "Windows");
		char *t = b ? old_name(b, e, fw ? "entry: " : "path: ", fw ? entry : paths->v[i]) : NULL;
		/* it changes between the two with BitLocker: a changed name goes along */
		if (b && !t && !strcmp(titles->v[i], "Windows"))
			t = old_name(b, e, fw ? "path: " : "entry: ", fw ? paths->v[i] : EFI_WINDOWS);
		const char *title = t ? t : titles->v[i];
		if (fw)
			n = xasprintf("%s/%s\n    protocol: efi_boot_entry\n    entry: %s\n    # encrypted (BitLocker): the firmware starts it, "
			              "or Windows asks for its recovery key\n", out, title, entry);
		else
			n = xasprintf("%s/%s\n    protocol: efi\n    path: %s\n", out, title, paths->v[i]);
		free(out);
		free(t);
		out = n;
	}
	n = xasprintf("%s%s%s", out, END, e ? e + strlen(END) : "");
	free(out);
	return n;
}

/* ---------------- this computer ---------------- */

static bool at(const char *dev, off_t off, const char *want)
{
	char buf[16] = "";
	int fd = open(dev, O_RDONLY | O_CLOEXEC);
	bool ok = fd >= 0 && pread(fd, buf, strlen(want), off) == (ssize_t)strlen(want) && !memcmp(buf, want, strlen(want));
	if (fd >= 0)
		close(fd);
	return ok;
}

/* every FAT partition of the built-in disks: not of sticks and cards, which come and go */
static void scan_disks(const char *own_guid, struct strv *titles, struct strv *paths, bool *locked)
{
	char tmp[] = "/run/smoke-esp.XXXXXX";
	struct strv names = { 0 };
	DIR *d = opendir("/sys/class/block");
	struct dirent *e;
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.')
			sv_push(&names, e->d_name);
	if (d)
		closedir(d);
	sv_sort(&names);
	if (!mkdtemp(tmp)) {
		sv_free(&names);
		return;
	}
	for (size_t i = 0; i < names.n; i++) {
		char *sys = xasprintf("/sys/class/block/%s", names.v[i]), *dev = xasprintf("/dev/%s", names.v[i]);
		char *link = read_link(sys), *pf = xasprintf("%s/partition", sys), *rf = xasprintf("%s/../removable", sys);
		char *uf = xasprintf("%s/uevent", sys), *removable = read_file(rf), *u = exists(pf) ? read_file(uf) : NULL;
		char *id = u ? strstr(u, "PARTUUID=") : NULL;
		if (id && link && !strstr(link, "/usb") && !(removable && *removable == '1')) {
			id += strlen("PARTUUID=");
			id[strcspn(id, "\n")] = '\0';
			*locked |= at(dev, 3, "-FVE-FS-");
			bool fat = at(dev, 82, "FAT32") || at(dev, 54, "FAT1");
			unsigned long f = MS_NOSUID | MS_NODEV | MS_NOEXEC;
			if (fat && strlen(id) == 36 && strcasecmp(id, own_guid) &&
			    (mount(dev, tmp, "vfat", f | MS_RDONLY, NULL) == 0 ||
			     (errno == EBUSY && mount(dev, tmp, "vfat", f, NULL) == 0))) {   /* in use, writable: only read here */
				char *where = xasprintf("guid(%s)", id);
				menu_scan(tmp, where, false, titles, paths);
				free(where);
				umount2(tmp, MNT_DETACH);
			}
		}
		free(sys); free(dev); free(link); free(pf); free(rf); free(uf); free(removable); free(u);
	}
	rmdir(tmp);
	sv_free(&names);
}

/* with /boot mounted. say: `smoke boot-menu`, which tells what it did and puts the menu first again */
static int write_menu(bool say)
{
	static const char src[] = "/usr/share/limine/BOOTX64.EFI", efi[] = "/boot/EFI/cig/limine.efi", conf[] = "/boot/EFI/cig/limine.conf";
	struct efi_part esp = { 0 };
	char guid[37], *old, *text;
	if (!boot_partition(&esp)) {
		if (is_file(src))
			warn("no boot menu: /boot is not a partition of its own");
		return is_file(src);
	}
	if (!is_file(src)) {   /* limine was removed: the firmware starts the kernel again; limine.conf stays */
		if (is_file(efi)) {
			boot_entry(EFI_MENU, NULL, &esp, true, false);
			unlink(efi);
			info("the boot menu is gone (package limine): cig starts directly");
		} else if (say) {
			puts("There is no boot menu: it comes with the package limine (smoke add limine).");
		}
		return 0;
	}
	struct strv titles = { 0 }, paths = { 0 };
	bool locked = false;
	add(&titles, &paths, "cig", "boot()", xstrdup("/EFI/BOOT/BOOTX64.EFI"));
	if (is_file("/boot/EFI/cig/vmlinuz-old.efi"))
		add(&titles, &paths, "cig, the kernel before this one", "boot()", xstrdup("/EFI/cig/vmlinuz-old.efi"));
	menu_scan("/boot", "boot()", true, &titles, &paths);
	efi_guid_text(esp.guid, guid);
	scan_disks(guid, &titles, &paths, &locked);

	mkdir_p("/boot/EFI/cig");
	if (!same_content(src, efi)) {
		char *n = xasprintf("%s.new", efi);
		copy_file(src, n);
		if (rename(n, efi) != 0)
			die("cannot write %s: %s", efi, strerror(errno));
		free(n);
	}
	old = read_file(conf);
	text = menu_text(old, &titles, &paths, locked && efi_has_entry(EFI_WINDOWS) ? EFI_WINDOWS : NULL);
	if (!text)
		warn("%s has no part of smoke's any more: it stays as it is", conf);
	else if (!old || strcmp(old, text))
		write_file(conf, text);
	bool entry = boot_entry(EFI_MENU, "\\EFI\\cig\\limine.efi", &esp, true, say);
	if (!entry)
		warn("the firmware did not take an entry for the boot menu: cig starts without it");
	if (say) {
		puts(text ? "The boot menu shows:" : "Systems found (the menu shows what limine.conf says):");
		for (size_t i = 0; i < titles.n; i++)
			printf("  %-36s %s\n", titles.v[i], paths.v[i]);
	}
	free(old);
	free(text);
	sv_free(&titles);
	sv_free(&paths);
	return say && !entry;   /* asked for the menu (the installer too): it will not show */
}

int boot_menu(bool say)
{
	struct stat st, up;
	if (*ROOT)
		return 0;
	bool there = stat("/boot", &st) == 0 && stat("/", &up) == 0 && st.st_dev != up.st_dev;
	char *m[] = { "mount", "/boot", NULL }, *un[] = { "umount", "/boot", NULL };
	if (!there && run(m, -1) != 0)
		die("the EFI partition cannot be mounted at /boot");
	int r = write_menu(say);
	sync();
	if (!there)
		run(un, -1);
	return r;
}
