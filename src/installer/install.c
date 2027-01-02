/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* install.c - partition, format, build and install the chosen packages, users, network */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "state.h"
#include "../lib/efi.h"
#include "started.h"
#include "ui.h"
#include "fwlog.h"
#include "wifi.h"

#define ESP_FREE_MIB 48   /* a kept ESP: the kernel, twice while it is replaced */

static struct state *S;
static char step_name[256];

/* ---------------- steps, failure ---------------- */

static void redraw(void)
{
	ui_progress("Installing", step_name, LOG);
}

static void step(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void step(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(step_name, sizeof(step_name), fmt, ap);
	va_end(ap);
	logf_("==> %s\n", step_name);
	redraw();
}

static bool mounted(const char *path)
{
	char *m = read_text("/proc/mounts"), *pat = xasprintf(" %s ", path);
	bool yes = m && strstr(m, pat);
	free(m);
	free(pat);
	return yes;
}

/* another system's EFI/BOOT/BOOTX64.EFI on an ESP that cig shares: the firmware falls back to that
 * file, cig's kernel has to be there, and the other system starts through its own entry and folder.
 * It is kept next to it, only when cig's kernel is ready: until then that system starts as before.
 * The note in WORKDIR (the kept file's name): this install did it, and has not finished */
#define ESP_DIR TARGET "/boot/EFI"
#define LOADER ESP_DIR "/BOOT/BOOTX64.EFI"
#define LOADER_NOTE WORKDIR "/loader-kept"
#define ENTRY_NOTE WORKDIR "/boot-entry"
static bool keep_loader(void)
{
	char kept[256] = ESP_DIR "/BOOT/BOOTX64.before-cig.EFI";
	if (!file_exists(LOADER) || file_exists(ESP_DIR "/cig"))   /* none, or it is cig's own */
		return true;
	for (int i = 2; file_exists(kept); i++)   /* one kept earlier is never written over */
		snprintf(kept, sizeof(kept), ESP_DIR "/BOOT/BOOTX64.before-cig-%d.EFI", i);
	FILE *f = fopen(LOADER_NOTE, "w");
	bool ok = f && fputs(kept, f) >= 0;
	if (f)
		ok = fclose(f) == 0 && ok;
	if (!ok || rename(LOADER, kept) != 0) {
		unlink(LOADER_NOTE);
		return false;
	}
	logf_("the other system's EFI/BOOT/BOOTX64.EFI is kept as %s\n", strrchr(kept, '/') + 1);
	return true;
}

/* the install did not finish: the other system's file is the one the firmware finds again */
static void loader_back(void)
{
	if (!file_exists(LOADER_NOTE) || !mounted(TARGET "/boot"))
		return;
	char *kept = read_text(LOADER_NOTE);
	if (kept && *kept && file_exists(kept) && rename(kept, LOADER) == 0) {
		char *argv[] = { "rm", "-rf", ESP_DIR "/cig", NULL };   /* not there before (keep_loader) */
		run(argv);
		logf_("the other system's EFI/BOOT/BOOTX64.EFI is back in its place\n");
	}
	free(kept);
	unlink(LOADER_NOTE);
}

static bool was_dropped(int num, const int *dropped, int n)
{
	for (int i = 0; i < n; i++)
		if (dropped[i] == num)
			return true;
	return false;
}

/* ... and the entries it made in the firmware's boot menu go: those of cig on the ESP in the note */
static void entries_back(void)
{
	char *id = read_text(ENTRY_NOTE);
	unsigned char esp[16], guid[16], buf[512], order[516], nb[516];
	int dropped[64], n = 0;
	if (id && efi_guid_bytes(id, esp)) {
		for (int i = 0; i < 0x1000 && n < 64; i++) {
			char name[16], *v = xasprintf(EFIVARS "/Boot%04X-" EFI_GLOBAL, i);
			snprintf(name, sizeof(name), "Boot%04X", i);
			size_t len = efi_read(name, buf, sizeof(buf));
			if ((efi_is_entry(buf, len, EFI_MAIN, guid) || efi_is_entry(buf, len, EFI_MENU, guid)) &&
			    !memcmp(guid, esp, 16) && unlink(v) == 0)
				dropped[n++] = i;
			free(v);
		}
		size_t olen = n ? efi_read("BootOrder", order, sizeof(order)) : 0, o = 4;
		if (olen > 4 && olen < sizeof(order)) {
			memcpy(nb, order, 4);
			for (size_t i = 4; i + 1 < olen; i += 2)
				if (!was_dropped(order[i] | order[i + 1] << 8, dropped, n)) {
					nb[o++] = order[i];
					nb[o++] = order[i + 1];
				}
			if (o > 4 && !efi_write("BootOrder", nb, o))
				logf_("    ! could not write BootOrder\n");
		}
		logf_("%d boot entries of the install that did not finish are gone\n", n);
	}
	free(id);
	unlink(ENTRY_NOTE);
}

/* everything mounted at the new system or in it, the last one first: the user's own partitions too */
static void cleanup_mounts(void)
{
	char *m = read_text("/proc/mounts"), *at[256], *sv = NULL;
	int n = 0;
	for (char *l = m ? strtok_r(m, "\n", &sv) : NULL; l && n < 256; l = strtok_r(NULL, "\n", &sv)) {
		char *p = strchr(l, ' ');
		if (!p)
			continue;
		p[1 + strcspn(p + 1, " ")] = '\0';
		size_t t = strlen(TARGET);
		if (!strncmp(p + 1, TARGET, t) && (!p[1 + t] || p[1 + t] == '/'))
			at[n++] = p + 1;
	}
	while (n-- > 0)
		/* a command that was just stopped may hold it for another moment */
		for (int tries = 0; tries < 10; tries++) {
			char *argv[] = { "umount", at[n], NULL };
			if (run(argv) == 0)
				break;
			usleep(300000);
		}
	free(m);
}

void install_cleanup(void)
{
	entries_back();
	loader_back();
	cleanup_mounts();
}

/* the first entry of a folder, NULL: it has none */
static char *first_in(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *de = NULL;
	while (d && (de = readdir(d)) && (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")))
		;
	char *name = de ? xstrdup(de->d_name) : NULL;
	if (d)
		closedir(d);
	return name;
}

/* the /sys folder of the disk the live system runs from, NULL: not known. It sees that disk through
 * the kernel's check (dm-verity): "slaves" names the one below */
static char *live_disk(void)
{
	struct stat root;
	if (stat("/", &root) != 0)
		return NULL;
	char *r = xasprintf("/sys/dev/block/%u:%u", major(root.st_dev), minor(root.st_dev));
	char *below = xasprintf("%s/slaves", r), *name = first_in(below);
	if (name) {
		free(r);
		r = xasprintf("%s/%s", below, name);
	}
	char *disk = realpath(r, NULL);
	free(r); free(below); free(name);
	return disk;
}

/* is this device a partition of that disk? Any disk can have a partition with the medium's label */
static bool on_medium(const char *dev)
{
	struct stat st;
	if (stat(dev, &st) != 0 || !S_ISBLK(st.st_mode))
		return false;
	char *p = xasprintf("/sys/dev/block/%u:%u/..", major(st.st_rdev), minor(st.st_rdev));
	char *disk = live_disk(), *of = realpath(p, NULL);
	bool yes = disk && of && !strcmp(disk, of);
	free(p); free(disk); free(of);
	return yes;
}

/* a copy of the log on the install medium's writable CIG-DATA partition (a USB stick): the
 * live system runs from RAM, and its log is gone after a reboot. The log holds no passwords
 * (they go to programs through stdin). Returns whether it was saved */
static bool log_to_medium(void)
{
	char *find[] = { "findfs", "LABEL=CIG-DATA", NULL }, *dev = file_exists("/etc/cig/live") ? capture(find) : NULL;
	if (!dev || !*dev || !on_medium(dev)) {
		free(dev);
		return false;
	}
	const char *dir = "/run/cig-data";
	char *mk[] = { "mkdir", "-p", (char *)dir, NULL };
	char *mnt[] = { "mount", "-t", "vfat", dev, (char *)dir, NULL };
	char *cp[] = { "cp", (char *)LOG, "/run/cig-data/cig-install.log", NULL };
	char *sync_[] = { "sync", NULL };
	char *um[] = { "umount", (char *)dir, NULL };
	char *loop = NULL;
	bool ok = run(mk) == 0 && run(mnt) == 0;
	if (!ok) {
		/* the live system holds the whole stick (the ISO is mounted from it), so its partition
		 * cannot be opened on its own ("Resource busy"): a loop device at the partition's
		 * offset, as cig-check does (the FAT area lies after the ISO data) */
		const char *part = strrchr(dev, '/') ? strrchr(dev, '/') + 1 : dev;
		char *sys = xasprintf("/sys/class/block/%s", part), *start_f = xasprintf("%s/start", sys);
		char *real = realpath(sys, NULL), *start = read_text(start_f), *slash = real ? strrchr(real, '/') : NULL;
		if (slash && start && atoll(start) > 0) {
			*slash = '\0';   /* the disk's folder: .../block/sda/sda3 -> .../block/sda */
			char *disk = xasprintf("/dev/%s", strrchr(real, '/') + 1), *ofs = xasprintf("%lld", atoll(start) * 512);
			char *mp[] = { "modprobe", "loop", NULL }, *free_[] = { "losetup", "-f", NULL };
			run(mp);
			loop = capture(free_);
			char *ls[] = { "losetup", "-o", ofs, loop, disk, NULL };
			char *lmnt[] = { "mount", "-t", "vfat", loop, (char *)dir, NULL };
			if (loop && *loop && run(ls) == 0) {
				ok = run(lmnt) == 0;
			} else {
				free(loop);
				loop = NULL;
			}
			free(disk);
			free(ofs);
		}
		free(sys);
		free(start_f);
		free(real);
		free(start);
	}
	if (ok) {
		ok = run(cp) == 0 && run(sync_) == 0;
		ok = run(um) == 0 && ok;
	}
	if (loop) {
		char *ld[] = { "losetup", "-d", loop, NULL };
		run(ld);
		free(loop);
	}
	free(dev);
	return ok;
}

/* the last thing on screen must be the failure, never something that reads like success */
static _Noreturn void fail(const char *why)
{
	char *msg, *tail = NULL, *log = read_text(LOG);
	logf_("!! %s\n", why);
	if (log) {   /* the last lines of the log */
		int lines = 0;
		char *p = log + strlen(log);
		while (p > log && lines < 12)
			if (*--p == '\n')
				lines++;
		tail = p;
	}
	if (file_exists(TARGET "/var/log")) {
		char *dst = TARGET "/var/log/cig-install.log", *argv[] = { "cp", (char *)LOG, dst, NULL };
		if (run(argv) == 0)
			chmod(dst, 0600);
	}
	install_cleanup();
	bool saved = log_to_medium();
	/* the reason first: a small screen shows only the start */
	char *state = xasprintf(!*S->disk_changed ? "Nothing on /dev/%s was changed." : S->lay.wipe ? "/dev/%s is NOT bootable."
	                        : "cig is not installed. The files on the partitions of /dev/%s that stay are still there.", S->disk);
	msg = xasprintf("!! INSTALLATION FAILED at: %s\n\n%s\n\n%s Full log: %s%s\nAll settings are kept: change "
	                "what is needed and install again.\n\nLast lines of the log:\n%s", step_name, why, state, LOG,
	                saved ? "\nA copy is on the medium's CIG-DATA partition: cig-install.log" : "",
	                tail ? tail : "");
	ui_text("INSTALLATION FAILED", msg);
	exit(1);   /* the menu, or the end of --answers (install_apart in main.c) */
}

/* a command the install can't do without */
static void must_run(char *const argv[])
{
	int rc = run(argv);
	if (rc == 0)
		return;
	char *t = xstrdup("");
	for (int i = 0; argv[i]; i++)
		xappend(&t, " %s", argv[i]);
	fail(xasprintf("this command failed (exit status %d):%s", rc, t));
}

#define RUN(...) must_run((char *const[]){ __VA_ARGS__, NULL })

/* an optional step that did not work: for the last screen */
static void warning(struct state *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void warning(struct state *s, const char *fmt, ...)
{
	size_t n = strlen(s->warnings);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(s->warnings + n, sizeof(s->warnings) - n, fmt, ap);
	va_end(ap);
}

/* a program that reads a password ("<user>:" before it, or ""): never in a command line or the log */
static bool run_secret(char *const argv[], const char *before, const char *secret)
{
	char *in = xasprintf("%s%s\n", before, secret);
	bool ok = run_input(argv, in) == 0;
	explicit_bzero(in, strlen(in));
	free(in);
	return ok;
}

/* the new system starts this service at every boot */
static void start_at_boot(const char *service)
{
	char *to = xasprintf("/etc/sv/%s", service), *at = xasprintf(TARGET "/etc/service/%s", service);
	unlink(at);
	if (symlink(to, at) != 0)
		fail(xasprintf("cannot enable the service %s", service));
	logf_("starts at boot: %s\n", service);
	free(to);
	free(at);
}

/* is dev the disk itself or one of its partitions? (sda: sda, sda1, not sdab; nvme0n1:
 * nvme0n1, nvme0n1p1, not nvme0n12) */
static bool on_disk(const char *dev, const char *disk)
{
	size_t n = strlen(disk);
	const char *r;
	if (strncmp(dev, "/dev/", 5) || strncmp(dev + 5, disk, n))
		return false;
	r = dev + 5 + n;
	if (!*r)
		return true;
	if (n && isdigit((unsigned char)disk[n - 1])) {
		if (*r != 'p')
			return false;
		r++;
	}
	return *r && strspn(r, "0123456789") == strlen(r);
}

/* does a line of /proc/mounts or /proc/swaps (first field: the device) name the disk? */
static bool disk_in_use(const char *table, const char *disk)
{
	char *t = read_text(table), *save = NULL;
	bool used = false;
	for (char *l = t ? strtok_r(t, "\n", &save) : NULL; l && !used; l = strtok_r(NULL, "\n", &save)) {
		l[strcspn(l, " \t")] = '\0';
		used = on_disk(l, disk);
	}
	free(t);
	return used;
}

/* is the disk or one of its partitions held by device-mapper or md (an open LUKS container,
 * LVM, RAID)? Its mounts and swaps show up as /dev/dm-N or /dev/mdN, not as the disk */
static bool disk_held(const char *disk)
{
	char *p = xasprintf("/sys/block/%s", disk), *h = xasprintf("%s/holders", p);
	char *by = first_in(h);
	DIR *d = opendir(p);
	struct dirent *de;
	while (d && !by && (de = readdir(d))) {
		char *dev = xasprintf("/dev/%s", de->d_name);
		if (strcmp(de->d_name, disk) && on_disk(dev, disk)) {   /* a partition's folder */
			free(h);
			h = xasprintf("%s/%s/holders", p, de->d_name);
			by = first_in(h);
		}
		free(dev);
	}
	if (d)
		closedir(d);
	free(h);
	free(p);
	bool held = by;
	free(by);
	return held;
}

const char *disk_busy(const char *disk)
{
	if (disk_in_use("/proc/mounts", disk))
		return "it has mounted partitions; unmount them first";
	if (disk_in_use("/proc/swaps", disk))
		return "a swap partition on it is in use; swapoff it first";
	char *live = live_disk();
	bool own = live && !strcmp(strrchr(live, '/') + 1, disk);
	free(live);
	if (own)
		return "this system runs from it";
	if (disk_held(disk))
		return "device-mapper or RAID uses it (LUKS, LVM, md); close it first";
	/* anything else that holds the disk or a partition of it, also where /proc/mounts does not
	 * show it: the kernel gives it to nobody else then (sfdisk asks the same way) */
	char dev[96];
	snprintf(dev, sizeof(dev), "/dev/%s", disk);
	for (int i = 0; i < 15; i++) {   /* a program that only looks at the disk is done in a moment */
		int fd = open(dev, O_RDONLY | O_EXCL | O_CLOEXEC);
		if (fd >= 0)
			close(fd);
		if (fd >= 0 || errno != EBUSY)
			return NULL;
		usleep(100000);
	}
	return "another program or mount holds it (the stick this medium started from?)";
}

static void mkdirs(const char *p)
{
	char *argv[] = { "mkdir", "-p", (char *)p, NULL };
	if (run(argv) != 0)
		fail(xasprintf("cannot create %s", p));
}

/* a kept ESP must have room for the kernel, twice while it is replaced: known before anything
 * changes, not after hours of compiling */
static void check_kept_esp(const struct state *s)
{
	for (int i = 0; i < s->lay.n; i++) {
		const struct part *p = &s->lay.p[i];
		if (strcmp(p->mount, "/boot") || p->isnew || p->format)
			continue;
		char dev[96];
		struct statvfs vf;
		part_dev(s->disk, p->num, dev, sizeof(dev));
		mkdirs(TARGET);
		RUN("mount", "-t", "vfat", "-o", "ro", dev, TARGET);
		bool ok = statvfs(TARGET, &vf) == 0;
		unsigned long long mib = ok ? (unsigned long long)vf.f_bavail * vf.f_frsize >> 20 : 0;
		cleanup_mounts();
		if (mib < ESP_FREE_MIB)
			fail(xasprintf("the ESP that is kept (%s) has only %llu MiB free: the kernel needs %d MiB there.\n"
			               "Delete files on it, or format it (Disk) if no other system boots from it.",
			               dev, mib, ESP_FREE_MIB));
	}
}

/* a path inside the new system: its /usr links are absolute (/usr/pkg/...) and only
 * resolve there, never from the install media */
static bool target_has(const char *path)
{
	char *argv[] = { "chroot", TARGET, "test", "-e", (char *)path, NULL };
	return run(argv) == 0;
}

static void put_file(const char *path, const char *text, mode_t mode)
{
	FILE *f = fopen(path, "w");
	if (!f || fputs(text, f) == EOF || fclose(f) != 0)
		fail(xasprintf("cannot write %s: %s", path, strerror(errno)));
	if (chmod(path, mode) != 0)
		fail(xasprintf("cannot chmod %s", path));
}

static char *fs_uuid(const char *dev)
{
	char *argv[] = { "blkid", (char *)dev, NULL }, *out = capture(argv), *u, *uuid = NULL;
	if (out && (u = strstr(out, " UUID=\""))) {
		u += 7;
		uuid = xstrdup(u);
		uuid[strcspn(uuid, "\"")] = '\0';
	}
	free(out);
	return uuid;
}

static void make_fs(const char *fs, const char *dev, const char *mount)
{
	const char *label = !strcmp(mount, "/") ? "root" : !strcmp(mount, "/home") ? "home" :
	                    !strcmp(mount, "/boot") ? "ESP" : !strcmp(mount, "swap") ? "swap" : "data";
	if (!strcmp(fs, "vfat"))
		RUN("mkfs.vfat", "-F", "32", "-n", (char *)label, (char *)dev);
	else if (!strcmp(fs, "ext4"))
		RUN("mkfs.ext4", "-F", "-q", "-L", (char *)label, (char *)dev);
	else if (!strcmp(fs, "swap"))
		RUN("mkswap", "-L", (char *)label, (char *)dev);
	else
		fail(xasprintf("no mkfs for %s", fs));
}

/* a component made of Alpine's packages (Plasma): their recipes are written first, straight from
 * Alpine's servers, not from the medium's mirrors; true for any other component */
static bool import_set(const struct state *s, const char *name)
{
	for (int i = 0; i < s->ncomp; i++) {
		if (strcmp(s->comps[i].name, name) || !*s->comps[i].set)
			continue;
		char *what = xasprintf("set-%s", s->comps[i].set);
		char *argv[] = { "env", "-u", "CIG_SOURCE_MIRROR", "-u", "CIG_PKG_MIRROR", s->cigbuild, "alpine", what, NULL };
		bool ok = run(argv) == 0;
		free(what);
		return ok;
	}
	return true;
}

static char *cigbuild_pkgfile(const char *pkg, const char *cig_var)
{
	char *var = xasprintf("CIG_VAR=%s", cig_var);
	char *argv[] = { "env", var, S->cigbuild, "pkgfile", (char *)pkg, NULL }, *f = capture(argv);
	free(var);
	if (!f)
		fail(xasprintf("no package path for %s", pkg));
	return f;
}

/* ---------------- UEFI boot entry ---------------- */

/* Many laptops only boot internal disks through an NVRAM boot entry, not through the
 * fallback path alone: write one, as efibootmgr would, for the same file: the kernel lives at
 * EFI/BOOT/BOOTX64.EFI (some firmware finds nothing else). Not fatal (src/lib/efi.c). */

/* the disk's partition table (sfdisk -d, lower case: its uuid= lines are the partition GUIDs) */
static char *disk_table(const char *disk)
{
	char *d = xasprintf("/dev/%s", disk), *argv[] = { "sfdisk", "-d", d, NULL }, *t = capture(argv);
	free(d);
	for (char *c = t; c && *c; c++)
		*c = (char)tolower((unsigned char)*c);
	return t;
}

/* the target disk's table before partitioning: its old partitions' GUIDs */
static char *old_table;

/* entries an earlier cig install made ("cig", HD(...)/File(...)) that point at this ESP (a
 * reinstall) or at a partition of the target disk that partitioning removed: every reinstall
 * added one more. Entries of other systems and of other disks (another cig disk, attached or
 * not) stay; so does the new entry (keep). */
static void drop_old_entries(const struct state *s, const unsigned char esp_guid[16], int keep,
                             int *dropped, int *ndropped)
{
	char *now = disk_table(s->disk);
	for (int i = 0; i < 0x1000 && *ndropped < 64; i++) {
		if (i == keep)
			continue;
		char *v = xasprintf(EFIVARS "/Boot%04X-" EFI_GLOBAL, i), g[37], name[16];
		unsigned char buf[512], guid[16];
		snprintf(name, sizeof(name), "Boot%04X", i);
		size_t n = efi_read(name, buf, sizeof(buf));
		bool menu = efi_is_entry(buf, n, EFI_MENU, guid);
		if (menu || efi_is_entry(buf, n, EFI_MAIN, guid) || efi_is_entry(buf, n, EFI_PREVIOUS, guid)) {
			efi_guid_text(guid, g);
			bool mine = !memcmp(guid, esp_guid, 16) && !(menu && comp_on(s, "limine"));   /* the new menu's */
			bool gone = old_table && now && strstr(old_table, g) && !strstr(now, g);
			if ((mine || gone) && unlink(v) == 0) {
				dropped[(*ndropped)++] = i;
				logf_("removed the old boot entry Boot%04X (%s)\n", i, mine ? "this ESP" : "its partition is gone");
			}
		}
		free(v);
	}
	free(now);
}

static char *part_uuid(const char *disk, int num)   /* NULL: not readable (caller frees) */
{
	char *d = xasprintf("/dev/%s", disk), *n = xasprintf("%d", num);
	char *argv[] = { "sfdisk", "--part-uuid", d, n, NULL }, *u = capture(argv);
	free(d);
	free(n);
	return u;
}

static void efi_boot_entry(struct state *s, const struct part *esp)
{
	struct efi_part part = { .num = (unsigned)esp->num, .start = esp->pstart, .size = esp->psize };
	unsigned char buf[512], order[256];
	char *uuid, name[16];
	int num;

	if (!file_exists(EFIVARS "/BootOrder-" EFI_GLOBAL) && !file_exists(EFIVARS)) {
		logf_("    ! no EFI variables: no boot entry (the fallback path is used)\n");
		return;
	}
	if (!file_exists(EFIVARS "/BootOrder-" EFI_GLOBAL)) {
		char *m[] = { "mount", "-t", "efivarfs", "efivarfs", EFIVARS, NULL };
		run(m);
	}
	uuid = part_uuid(s->disk, esp->num);
	if (uuid)
		put_file(ENTRY_NOTE, uuid, 0600);
	if (!uuid || !efi_guid_bytes(uuid, part.guid)) {
		logf_("    ! cannot read the ESP's partition GUID: no boot entry\n");
		free(uuid);
		return;
	}
	free(uuid);
	/* an order that is there but cannot be read whole is not written again: other systems' entries are in it */
	size_t olen = efi_read("BootOrder", order, sizeof(order));
	if (file_exists(EFIVARS "/BootOrder-" EFI_GLOBAL) && (olen < 4 || olen == sizeof(order))) {
		logf_("    ! the firmware's BootOrder cannot be read: no boot entry (the fallback path is used)\n");
		return;
	}
	int dropped[64], ndropped = 0;
	num = efi_free_number();
	if (num < 0)
		return;

	size_t len = efi_load_option(EFI_MAIN, "\\EFI\\BOOT\\BOOTX64.EFI", &part, buf);
	snprintf(name, sizeof(name), "Boot%04X", num);
	if (!efi_write(name, buf, len)) {
		logf_("    ! the firmware did not accept a boot entry (the fallback path is used)\n");
		return;
	}
	/* only now that the new entry exists: a failed write leaves the old ones */
	drop_old_entries(s, part.guid, num, dropped, &ndropped);
	/* first in BootOrder (attributes, then 16-bit entry numbers), or last: the other system goes
	 * on starting by itself */
	unsigned char nb[264], *q = nb;
	const unsigned char attr[] = { 7, 0, 0, 0 }, own[] = { num & 0xff, (num >> 8) & 0xff };
	memcpy(q, attr, sizeof(attr));
	q += sizeof(attr);
	if (!s->boot_last) {
		memcpy(q, own, sizeof(own));
		q += sizeof(own);
	}
	for (size_t i = 4; i + 1 < olen && q - nb < (long)sizeof(nb) - 4; i += 2)
		if ((order[i] | order[i + 1] << 8) != num && !was_dropped(order[i] | order[i + 1] << 8, dropped, ndropped)) {
			*q++ = order[i];
			*q++ = order[i + 1];
		}
	if (s->boot_last) {
		memcpy(q, own, sizeof(own));
		q += sizeof(own);
	}
	if (!efi_write("BootOrder", nb, (size_t)(q - nb)))
		logf_("    ! could not put the boot entry first in BootOrder\n");
	logf_("boot entry %s \"cig\" -> \\EFI\\BOOT\\BOOTX64.EFI on partition %d\n", name, esp->num);
}

/* the menu's name of the system that the firmware starts, the first in its order that the menu has (NULL:
 * the menu has no other). An entry without a partition (the disk as a whole) says nothing */
static char *starts_now(const struct state *s, const char *conf)
{
	unsigned char order[256], buf[1024];
	size_t n = efi_read("BootOrder", order, sizeof(order));
	char *own = NULL, *found = NULL;
	for (int i = 0; i < s->lay.n && !own; i++)
		if (!strcmp(s->lay.p[i].mount, "/boot"))
			own = part_uuid(s->disk, s->lay.p[i].num);
	for (size_t i = 4; own && !found && i + 1 < n; i += 2) {
		char name[16];
		snprintf(name, sizeof(name), "Boot%04X", (unsigned)(order[i] | order[i + 1] << 8));
		found = started_entry(conf, buf, efi_read(name, buf, sizeof(buf)), own);
	}
	free(own);
	return found ? found : started_guess(conf, old_table);
}

/* the menu at the start (limine): smoke finds the systems and writes it, now and later; here only which
 * one starts by itself. Without it everything starts from the firmware's menu: a warning */
static void boot_menu(struct state *s)
{
	static const char conf[] = TARGET "/boot/EFI/cig/limine.conf", def[] = "\ndefault_entry: cig\n";
	char *argv[] = { "chroot", TARGET, "env", "-u", "SMOKE_ROOT", "smoke", "boot-menu", NULL };
	step("Boot menu");
	unlink(MENU_MADE);
	char *t = run(argv) == 0 && file_exists(TARGET "/boot/EFI/cig/limine.efi") ? read_text(conf) : NULL;
	if (!t) {
		warning(s, "The boot menu could not be set up (see /var/log/cig-install.log).\n");
		return;
	}
	char *at = strstr(t, def), *other = s->boot_last && at ? starts_now(s, t) : NULL;
	if (other) {
		char *n = xasprintf("%.*s\ndefault_entry: %s\n%s", (int)(at - t), t, other, at + strlen(def));
		put_file(conf, n, 0600);
		free(n);
		logf_("the menu starts %s by itself\n", other);
	}
	free(other);
	free(t);
	put_file(MENU_MADE, "", 0600);
}

/* ---------------- the network ---------------- */

/* how to join a WiFi network after the first boot, for the notes on the last screen */
static const char *wifi_later(bool iwd)
{
	return iwd ? ": iwctl" : ", as root:\n"
	       "  wpa_passphrase \"<network>\" >> /etc/wpa_supplicant/wpa_supplicant.conf\n"
	       "  (type the password, Enter), then: sv restart wpa_supplicant";
}

/* the wpa_supplicant network block for the WiFi network chosen at the start, or NULL. The
 * passphrase goes to wpa_passphrase through stdin: never in a command line or the log; in_target:
 * the new system's wpa_passphrase. The caller wipes and frees it */
static char *wifi_block(const struct state *s, bool in_target)
{
	char *in = xasprintf("%s\n", s->psk);
	char *chr[] = { "chroot", TARGET, "wpa_passphrase", (char *)s->ssid, NULL };
	char *live[] = { "wpa_passphrase", (char *)s->ssid, NULL };
	char *net = capture_input(in_target ? chr : live, in);
	explicit_bzero(in, strlen(in));
	free(in);
	char *b = wpa_block(s->ssid, s->psk, s->hidden, net);
	free(net);
	return b;
}

/* that block behind these lines at the end of the file, which is root's alone; wipes and frees it */
static bool write_block(const char *conf, const char *mode, const char *before, char *net)
{
	FILE *f = net ? fopen(conf, mode) : NULL;
	bool ok = f && chmod(conf, 0600) == 0;
	if (f) {
		fprintf(f, "%s%s", before, net);
		ok = fclose(f) == 0 && ok;
	}
	if (net)
		explicit_bzero(net, strlen(net));
	free(net);
	return ok;
}

/* the WiFi network chosen at the start, for iwd: /var/lib/iwd/<network>.psk, root only */
static bool iwd_network(const struct state *s)
{
	char *name = iwd_file_name(s->ssid), *path = xasprintf(TARGET "/var/lib/iwd/%s", name);
	char *text = iwd_file_text(s->psk);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	bool ok = f && fputs(text, f) >= 0 && (!s->hidden || fputs("\n[Settings]\nHidden=true\n", f) >= 0);
	if (f)
		ok = fclose(f) == 0 && ok;
	else if (fd >= 0)
		close(fd);
	explicit_bzero(text, strlen(text));
	free(text);
	free(path);
	free(name);
	return ok;
}

/* does the medium carry prebuilt packages (an offline medium)? A netinstall medium has none */
static bool medium_has_packages(void)
{
	DIR *d = opendir("/var/cig/pkgs");
	struct dirent *e;
	bool yes = false;
	while (d && !yes && (e = readdir(d)))
		yes = strstr(e->d_name, ".tar.gz") != NULL;
	if (d)
		closedir(d);
	return yes;
}

/* a DHCP lease on ifname (BusyBox udhcpc: its script writes /etc/resolv.conf, in RAM on the
 * live system); tries: discover attempts, 3 s apart */
static bool dhcp(const char *ifname, const char *tries)
{
	char *up[] = { "ip", "link", "set", (char *)ifname, "up", NULL };
	char *dh[] = { "udhcpc", "-i", (char *)ifname, "-n", "-q", "-t", (char *)tries, NULL };
	run(up);
	return run(dh) == 0;
}

bool needs_network(void)
{
	return !medium_has_packages() && !getenv("CIG_INSTALL_DEMO");
}

/* what the packages come from can be reached: a lease alone may be a network without internet.
 * Prebuilt packages: cig's package pool must answer with an index signed by a cig release key
 * (cigbuild pool). Compiled ones: a site many sources come from */
static bool sources_answer(const struct state *s)
{
	if (!s->compile_pkgs) {
		char *argv[] = { "env", "CIG_VAR=/run/cig-pool", (char *)s->cigbuild, "pool", NULL };
		return run(argv) == 0;
	}
	const char *const urls[] = { "https://cdn.kernel.org/pub/", "https://github.com/" };
	for (size_t i = 0; i < sizeof(urls) / sizeof(*urls); i++) {
		char *argv[] = { "curl", "-fsSI", "--proto", "=https", "-m", "20", "-o", "/dev/null", (char *)urls[i], NULL };
		if (run(argv) == 0)
			return true;
	}
	return false;
}

static char used_if[32];   /* the wired interface the packages came through */

/* a DHCP lease on the first wired interface that gives one; with s: the first one through which
 * the sources answer, *lease = there was an address at all */
static bool wired_dhcp(const struct state *s, const char *tries, bool *lease)
{
	char *ifs = wired_interfaces("/sys/class/net"), *sv = NULL;
	bool up = false;
	for (char *i = strtok_r(ifs, " ", &sv); i && !up; i = strtok_r(NULL, " ", &sv)) {
		if (!dhcp(i, tries))
			continue;
		*lease = true;
		up = !s || sources_answer(s);
		if (up) {
			snprintf(used_if, sizeof(used_if), "%s", i);
		} else {   /* its route would stay the default one */
			logf_("    ! %s has an address, but the packages cannot be reached through it\n", i);
			char *fl[] = { "ip", "addr", "flush", "dev", i, NULL };
			run(fl);
		}
	}
	free(ifs);
	return up;
}

bool cable_network(void)
{
	bool lease = false;
	return wired_dhcp(NULL, "2", &lease);
}

/* the WiFi network chosen for the new system, on the live one: an address on it? */
static bool wifi_network(const struct state *s)
{
	bool lease = false;
	if (!*s->ssid || !file_exists("/sys/class/net/wlan0"))
		return false;
	const char *conf = "/run/cig-install-wpa.conf";
	bool ok = write_block(conf, "w", "ctrl_interface=/run/wpa_supplicant\n", wifi_block(s, false));
	char *rf[] = { "rfkill", "unblock", "wifi", NULL };
	char *ws[] = { "wpa_supplicant", "-B", "-i", "wlan0", "-c", (char *)conf, NULL };
	/* one left running by an earlier attempt (another network, or the install failed
	 * after connecting) holds the control socket: a second one refuses to start */
	char *term[] = { "wpa_cli", "-p", "/run/wpa_supplicant", "-i", "wlan0", "terminate", NULL };
	if (file_exists("/run/wpa_supplicant/wlan0")) {
		run(term);
		sleep(1);
	}
	run(rf);   /* optional: not every system has rfkill or a block */
	if (ok) {
		char *up_[] = { "ip", "link", "set", "wlan0", "up", NULL };
		run(up_);
		lease = run(ws) == 0 && dhcp("wlan0", "10");
	}
	unlink(conf);   /* wpa_supplicant has read it */
	return lease;
}

bool live_online(const struct state *s)
{
	return cable_network() || wifi_network(s);
}

/* the live system online: a network cable (or a phone's USB tethering) first, then the WiFi network chosen for the new
 * system, until the packages can be reached. Before anything on the disk changes */
static void live_network(struct state *s)
{
	step("Connecting to the network");
	bool lease = false, up = wired_dhcp(s, "4", &lease);
	if (!up && wifi_network(s)) {
		lease = true;
		up = sources_answer(s);
	}
	if (!up && lease)
		fail(s->compile_pkgs ? "the network gave an address, but the sources' sites do not answer (see the log).\n"
		                       "Check the connection, or use another network."
		   : medium_has_packages() ? "the network gave an address, but the packages' server does not answer (see the log).\n"
		                             "Only GNOME, Plasma, Alpine's programs and b43-firmware need it, cig's packages are on this medium:\n"
		                             "leave those out (Components), try again later, or use another network."
		                     : "cig's package pool did not answer with a verified index (see the log).\n"
		                       "Try again later, use another network, or choose to compile the packages here.");
	if (!up)
		fail(*s->ssid ? "no network: neither a network cable nor the WiFi network gave an address.\n"
		                "What you chose comes from the network."
		              : "no network: plug in a network cable or a phone with USB tethering on, or\n"
		                "choose a WiFi network (restart cig-install). What you chose comes from the network.");
}

/* the first base package that neither the medium nor the pool has in this version, NULL: all there. The pool
 * may answer and still not have them: a test image before its release (2026-12-30: the disk was erased first) */
static char *base_missing(const struct state *s)
{
	char *index = s->compile_pkgs ? NULL : read_text("/run/cig-pool/pool/INDEX"), *missing = NULL, *sv = NULL;
	char *all = xstrdup(s->base);
	for (char *p = strtok_r(all, " ", &sv); p && !missing && !s->compile_pkgs; p = strtok_r(NULL, " ", &sv)) {
		if (!strcmp(p, "linux") || !strcmp(p, "linux-firmware"))   /* made for this machine, or on the medium */
			continue;
		char *f = cigbuild_pkgfile(p, "/run/cig-pool"), *name = strrchr(f, '/') ? strrchr(f, '/') + 1 : f;
		char *here = xasprintf("/var/cig/pkgs/%s", name), *line = xasprintf("\n%s ", name);
		if (!file_exists(here) && !(index && strstr(index, line)))
			missing = xstrdup(name);
		free(line);
		free(here);
		free(f);
	}
	free(all);
	free(index);
	return missing;
}

/* something chosen that only the network has, whatever the medium carries: Alpine's packages, Broadcom's files */
static bool wants_network(const struct state *s)
{
	bool yes = !medium_has_packages() || (s->alpine && *s->alpine);
	for (int i = 0; i < s->ncomp; i++)
		yes = yes || (comp_in(s, i) && (*s->comps[i].set || s->comps[i].ondevice));
	return yes;
}

/* ---------------- next to other systems ---------------- */

/* the device of a partition named cig-root that stays and is not the new system's, NULL: none. The
 * first on the disk itself (*here), else one on another disk (caller frees) */
char *other_cig(const struct state *s, bool *here)
{
	char dev[96];
	*here = false;
	for (int i = 0; i < s->lay.n; i++) {
		const struct part *p = &s->lay.p[i];
		if (!p->isnew && !strcmp(p->name, "cig-root") && strcmp(p->mount, "/")) {
			part_dev(s->disk, p->num, dev, sizeof(dev));
			*here = true;
			return xstrdup(dev);
		}
	}
	DIR *d = opendir("/sys/class/block");
	struct dirent *e;
	char *found = NULL;
	while (d && !found && (e = readdir(d))) {
		char *f = xasprintf("/sys/class/block/%s/uevent", e->d_name), *t = read_text(f);
		snprintf(dev, sizeof(dev), "/dev/%.80s", e->d_name);
		if (t && strstr(t, "PARTNAME=cig-root\n") && !on_disk(dev, s->disk))
			found = xstrdup(dev);
		free(t);
		free(f);
	}
	if (d)
		closedir(d);
	return found;
}

/* the partition table as it is, when the layout only adds partitions to it (nothing deleted or
 * formatted): such an install can be taken back. NULL otherwise */
char *install_table(const struct state *s)
{
	int kept = 0;
	for (int i = 0; i < s->lay.n; i++) {
		if (!s->lay.p[i].isnew && s->lay.p[i].format)
			return NULL;
		kept += !s->lay.p[i].isnew;
	}
	if (s->lay.wipe || !kept || kept != s->lay.norig)
		return NULL;
	char *d = xasprintf("/dev/%s", s->disk), *argv[] = { "sfdisk", "-d", d, NULL }, *t = capture(argv);
	free(d);
	return t;
}

/* that table is written again: cig's partitions are free space as before, so that the next try
 * finds it. The others are the same lines in both tables: they never move */
bool install_undo(struct state *s, const char *before)
{
	if (disk_busy(s->disk)) {
		logf_("    ! the disk is still in use: the new partitions stay\n");
		return false;
	}
	char *d = xasprintf("/dev/%s", s->disk);
	char *argv[] = { "sfdisk", "--wipe", "never", "--wipe-partitions", "never", d, NULL };
	logf_("==> Taking the new partitions back\n");
	bool ok = run_input(argv, before) == 0;
	free(d);
	if (!ok) {
		logf_("    ! the new partitions could not be removed\n");
		return false;
	}
	return true;
}

/* the disk as it is now is the one the layout belongs to: after an install that failed */
void disk_remember(struct state *s)
{
	free(s->lay.dump);
	s->lay.dump = disk_table(s->disk);
}

static int by_path(const void *a, const void *b)
{
	return strcmp((*(const struct part *const *)a)->mount, (*(const struct part *const *)b)->mount);
}

/* the partitions mounted at folders of the user's choice, a folder before those in it */
static int data_parts(const struct state *s, const struct part **out)
{
	int n = 0;
	for (int i = 0; i < s->lay.n; i++)
		if (mount_ok(s->lay.p[i].mount))
			out[n++] = &s->lay.p[i];
	qsort(out, (size_t)n, sizeof(*out), by_path);
	return n;
}

/* the swap file: real blocks from the start (one with holes is refused), root's alone */
static void make_swap_file(const struct state *s)
{
	const char *path = TARGET "/swapfile";
	step("Swap file (%uG)", s->swap_g);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	int err = fd < 0 ? errno : posix_fallocate(fd, 0, (off_t)s->swap_g << 30);
	if (fd >= 0)
		close(fd);
	if (err)
		fail(xasprintf("the swap file cannot be made: %s", strerror(err)));
	RUN("mkswap", (char *)path);
}

/* ---------------- the install ---------------- */

/* the machine's hardware: the medium's cig-check (a temporary, removable package), quick and without
 * questions, read only; its report goes into this log, a failure is no reason to stop */
static void check_hardware(void)
{
	if (!file_exists("/usr/bin/cig-check") || getenv("CIG_INSTALL_DEMO"))
		return;
	step("Checking this machine's hardware (cig-check, read only)");
	char *argv[] = { "sh", "-c",
		"d=$(mktemp -d) || exit 1; cig-check --quick --no-ask --out \"$d\" > /dev/null 2>&1;"
		" cat \"$d\"/cig-check-*.log; rm -rf \"$d\"", NULL };
	if (run(argv) != 0)
		logf_("    ! cig-check did not finish (the install goes on)\n");
}

/* all that is needed can be had: before anything on the disk changes */
static void check_packages(struct state *s)
{
	if (getenv("CIG_INSTALL_DEMO"))
		return;
	if (wants_network(s))
		live_network(s);
	else   /* all is on the medium: asking the pool for each package, without a network, takes minutes each */
		setenv("CIG_POOL_URL", "", 1);
	char *missing = base_missing(s);
	if (missing)
		fail(xasprintf("cig's package pool does not have %s, which this version needs: a test image, or a\n"
		               "medium older than the pool. Nothing on the disk was changed. Use the newest medium, or choose\n"
		               "to compile the packages here.", missing));
}

static void write_table(struct state *s)
{
	step("Partitioning /dev/%s", s->disk);
	cleanup_mounts();
	const char *busy = disk_busy(s->disk);
	if (busy)
		fail(xasprintf("the disk can't be used now: %s", busy));
	const char *place = layout_place(&s->lay);
	if (place)
		fail(xasprintf("the partition layout does not fit the disk: %s", place));
	check_kept_esp(s);
	old_table = disk_table(s->disk);
	/* hours may lie between the choice and now, and a stick or a USB disk may be another one */
	if (!getenv("CIG_INSTALL_DEMO") && strcasecmp(old_table ? old_table : "", s->lay.dump ? s->lay.dump : ""))
		fail("the partitions on the disk are not the ones that were there when you chose it (was a disk plugged in or out?).\n"
		     "Go to Disk again and look at what is on it now.");
	char *script = table_script(&s->lay), *d = xasprintf("/dev/%s", s->disk);
	logf_("%s", script);
	char *wipe = s->lay.wipe ? "always" : "never";   /* kept partitions are never wiped */
	*s->disk_changed = true;
	char *argv[] = { "sfdisk", "--wipe", wipe, "--wipe-partitions", wipe, d, NULL };
	if (run_input(argv, script) != 0) {
		char *now = disk_table(s->disk);   /* refused, or written and then failed? */
		*s->disk_changed = !old_table || !now || strcmp(old_table, now);
		fail("sfdisk could not write the partition table");
	}
	free(script);
	free(d);
	sleep(2);
	char *mdev[] = { "mdev", "-s", NULL };
	run(mdev);
}

/* the new system's own partitions: their devices ("": there is none), filesystems and UUIDs (labels are not
 * unique when several cig disks are attached) */
enum { ESP, ROOT, HOME, SWAP, NFS };
struct fs {
	char dev[96], *uuid;
	const char *type;
};

/* ... and the PARTUUID of / */
static char *make_filesystems(struct state *s, struct fs fs[NFS])
{
	static const char *const mounts[NFS] = { "/boot", "/", "/home", "swap" };
	char dev[96], *root = NULL;
	step("Formatting");
	for (int i = 0; i < s->lay.n; i++) {
		struct part *p = &s->lay.p[i];
		part_dev(s->disk, p->num, dev, sizeof(dev));
		if (p->format)
			make_fs(p->mkfs, dev, p->mount);
		for (int j = 0; j < NFS; j++)
			if (!strcmp(p->mount, mounts[j])) {
				memcpy(fs[j].dev, dev, sizeof(dev));
				fs[j].type = eff_fs(p);
				fs[j].uuid = fs_uuid(dev);
				if (j == ROOT)
					root = part_uuid(s->disk, p->num);
			}
	}
	if (!*fs[ROOT].dev || !*fs[ESP].dev)
		fail("no / or /boot partition");
	for (int j = 0; j < NFS; j++) {
		logf_("+ %s: %s UUID=%s\n", mounts[j], fs[j].dev, fs[j].uuid ? fs[j].uuid : "");
		if (*fs[j].dev && !fs[j].uuid)
			fail("could not read the partition IDs");
	}
	logf_("+ / is PARTUUID=%s\n", root ? root : "");
	if (!root || !*root)
		fail("could not read the partition IDs");
	return root;
}

static void mount_target(const struct state *s, const struct fs fs[NFS])
{
	step("Mounting");
	mkdirs(TARGET);
	RUN("mount", "-t", (char *)fs[ROOT].type, (char *)fs[ROOT].dev, TARGET);
	mkdirs(TARGET "/boot");
	mkdirs(TARGET "/home");
	RUN("mount", "-t", "vfat", (char *)fs[ESP].dev, TARGET "/boot");
	if (*fs[HOME].dev)
		RUN("mount", "-t", (char *)fs[HOME].type, (char *)fs[HOME].dev, TARGET "/home");
	/* now, not after hours of compiling */
	const char *t = TARGET "/boot/cig-test";
	int fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0)
		fail("the ESP cannot be written to (is it damaged, full or read-only?)");
	close(fd);
	unlink(t);
	if (s->swap_file)
		make_swap_file(s);
}

static void write_fstab(const struct state *s, const struct fs fs[NFS])
{
	char *fstab = xasprintf(
		"# device                                   mount  type   options                                dump pass\n"
		"UUID=%-37s %-6s %-6s %-38s 0    1\n", fs[ROOT].uuid, "/", fs[ROOT].type, "defaults,noatime");
	if (*fs[HOME].dev)
		xappend(&fstab, "UUID=%-37s %-6s %-6s %-38s 0    2\n", fs[HOME].uuid,
		        "/home", fs[HOME].type, "defaults,noatime,nodev,nosuid");
	xappend(&fstab, "UUID=%-37s /boot  vfat   noauto,nodev,nosuid,noexec,umask=0077  0    0\n", fs[ESP].uuid);
	if (*fs[SWAP].dev)
		xappend(&fstab, "UUID=%-37s %-6s %-6s %-38s 0    0\n", fs[SWAP].uuid, "none", "swap", "sw");
	if (s->swap_file)
		xappend(&fstab, "%-42s %-6s %-6s %-38s 0    0\n", "/swapfile", "none", "swap", "sw");
	const struct part *data[MAX_PARTS];
	for (int i = 0, n = data_parts(s, data); i < n; i++) {   /* for files, not for programs (Layer 1) */
		char dev[96];
		part_dev(s->disk, data[i]->num, dev, sizeof(dev));
		char *u = fs_uuid(dev), *at = xasprintf(TARGET "%s", data[i]->mount);
		if (!u)
			fail(xasprintf("could not read the ID of %s", dev));
		mkdirs(at);
		xappend(&fstab, "UUID=%-37s %-6s %-6s %-38s 0    2\n", u, data[i]->mount,
		        eff_fs(data[i]), "defaults,noatime,nodev,nosuid,noexec");
		free(u);
		free(at);
	}
	xappend(&fstab, "tmpfs                                      /tmp   tmpfs  "
	        "nosuid,nodev,noexec,mode=1777          0    0\n");
	put_file(TARGET "/etc/fstab", fstab, 0644);
	free(fstab);
}

static void base_layout(const struct state *s)
{
	step("Base layout");
	static const char *dirs[] = { "usr/bin", "usr/lib", "usr/sbin", "etc/cig", "var/log", "var/tmp",
	                              "dev", "proc", "sys", "run", "tmp", "root", "mnt" };
	for (size_t i = 0; i < sizeof(dirs) / sizeof(*dirs); i++) {
		char *p = xasprintf("%s/%s", TARGET, dirs[i]);
		mkdirs(p);
		free(p);
	}
	if (symlink("usr/bin", TARGET "/bin") || symlink("usr/lib", TARGET "/lib") ||
	    symlink("usr/sbin", TARGET "/sbin"))
		fail("cannot create /bin, /lib, /sbin");
	chmod(TARGET "/tmp", 01777);
	chmod(TARGET "/var/tmp", 01777);
	chmod(TARGET "/root", 0750);
	put_file(TARGET "/etc/passwd", "root:x:0:0:root:/root:/bin/bash\n"
	                               "nobody:x:65534:65534:nobody:/:/bin/false\n", 0644);
	put_file(TARGET "/etc/group", "root:x:0:\ntty:x:5:\nwheel:x:10:\naudio:x:11:\nvideo:x:12:\n"
	                              "input:x:24:\nusers:x:100:\nnogroup:x:65534:\n", 0644);
	put_file(TARGET "/etc/shadow", "root:!:20000:0:99999:7:::\nnobody:!:20000:0:99999:7:::\n", 0600);
	char *t = xasprintf("%s\n", s->host);
	put_file(TARGET "/etc/hostname", t, 0644);
	free(t);
	t = xasprintf("127.0.0.1 localhost %s\n::1       localhost %s\n", s->host, s->host);
	put_file(TARGET "/etc/hosts", t, 0644);
	free(t);
	put_file(TARGET "/etc/resolv.conf", "", 0644);
	t = xasprintf("/usr/share/zoneinfo/%s", s->zone);   /* package tzdata */
	if (symlink(t, TARGET "/etc/localtime"))
		fail("cannot set the time zone");
	free(t);
}

/* Layer 3: compiling gets its own filesystem (an image file, sparse, as large as the root filesystem may
 * hold), which the policy exempts by its UUID: IMA cannot exempt a folder, and builds run programs nothing
 * signed (rc.init mounts it, cig-base) */
static void layer3_policy(const struct state *s)
{
	struct statvfs vf;
	const char *img = TARGET "/var/cig/build.img";
	mkdirs(TARGET "/var/cig/build");   /* its mount point */
	int fd = open(img, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0 || statvfs(TARGET, &vf) != 0 || ftruncate(fd, (off_t)vf.f_blocks * (off_t)vf.f_frsize) != 0)
		fail("Layer 3: cannot create /var/cig/build.img");
	close(fd);
	RUN("mkfs.ext4", "-q", "-F", "-L", "cig-build", (char *)img);
	char *ub = fs_uuid(img);
	if (!ub)
		fail("Layer 3: no UUID for /var/cig/build.img");
	mkdirs(TARGET "/etc/cig/ima");
	chmod(TARGET "/etc/cig/ima", 0700);
	char *pol = xasprintf("dont_appraise fsuuid=%s\n"
	                      "appraise func=BPRM_CHECK appraise_type=imasig\n"
	                      "appraise func=MMAP_CHECK mask=MAY_EXEC appraise_type=imasig\n", ub);
	put_file(TARGET "/etc/cig/ima/policy", pol, 0600);
	put_file(TARGET "/etc/cig/ima/mode", s->l3_mode == 0 ? "always\n" : s->l3_mode == 1 ? "boot\n" : "none\n",
	         0600);
	logf_("Layer 3: build filesystem %s, passphrase %s\n", ub,
	      s->l3_mode == 0 ? "at every change" : s->l3_mode == 1 ? "once per boot" : "none");
	free(pol);
	free(ub);
}

/* what the new system's own scripts read in /etc/cig, and the firmware the build below selects */
static void write_choices(const struct state *s)
{
	/* the kernel goes to EFI/BOOT/BOOTX64.EFI: kernels built before cig-kernel-install
	 * made that its only path still need this switch */
	put_file(TARGET "/etc/cig/efi-fallback", "", 0644);
	/* the security choices: read by rc.init at every boot */
	if (s->noexec)
		put_file(TARGET "/etc/cig/noexec",
		         "# Layer 1: only installed programs run (rc.init). Remove this file and reboot to turn it off.\n",
		         0644);
	if (s->listed_services)
		put_file(TARGET "/etc/cig/listed-services",
		         "# Layer 2: only services from installed packages start, smoke audit at boot (rc.init).\n"
		         "# Remove this file and reboot to turn it off.\n",
		         0644);
	if (s->readonly)
		put_file(TARGET "/etc/cig/readonly",
		         "# Only smoke changes /usr (rc.init). Remove this file and reboot to turn it off.\n", 0644);
	if (s->lock_modules)
		put_file(TARGET "/etc/lock-modules", "", 0644);
	if (s->layer3)
		layer3_policy(s);
	/* the desktop that starts after logging in on tty1 (profile.d/zz-cig-session.sh) */
	const struct comp *ses = session_comp(s);
	if (ses) {
		char *st = xasprintf("# The desktop started after logging in on tty1 (tty2 stays a console), by\n"
		                    "# /etc/profile.d/zz-cig-session.sh: its command. Remove this file to turn it off.\n%s\n",
		                    ses->session);
		put_file(TARGET "/etc/cig/session", st, 0644);
		free(st);
	}

	char *list = xstrdup("\n");   /* one file to a line, a line feed before the first as well */
	int count = 0;
	for (int i = 0; i < s->ndrv; i++) {
		char *copy = xstrdup(s->drvs[i].on ? s->drvs[i].files : ""), *sv = NULL;
		for (char *f = strtok_r(copy, " ", &sv); f; f = strtok_r(NULL, " ", &sv)) {
			if (!listed(list, f)) {
				xappend(&list, "%s\n", f);
				count++;
			}
		}
		free(copy);
	}
	put_file(TARGET "/etc/cig/firmware.list", list + 1, 0644);
	free(list);
	logf_("firmware: %d file(s)\n", count);
}

/* Layer 3: this machine's own signing key; the kernel compiled below trusts it alone */
static void layer3_key(const struct state *s)
{
	step("Layer 3: making this machine's signing key");
	const char *key = TARGET "/etc/cig/ima/device.key";
	/* without a passphrase the lists end at the NULL, before the cipher and -pass */
	char *gen[] = { "openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:3072",
	                "-out", (char *)key, s->l3_mode == 2 ? NULL : "-aes-256-cbc", "-pass", "stdin", NULL };
	char *pub[] = { "openssl", "pkey", "-in", (char *)key, "-pubout", "-out", WORKDIR "/ima.pub",
	                s->l3_mode == 2 ? NULL : "-passin", "stdin", NULL };
	if (!run_secret(gen, "", s->l3pass) || chmod(key, 0600) != 0 || !run_secret(pub, "", s->l3pass))
		fail("Layer 3: the signing key could not be made");
	setenv("CIG_KERNEL_IMA_KEY", WORKDIR "/ima.pub", 1);
}

/* the kernel and the firmware are always made for this machine's selection */
static void make_kernel(const struct state *s, const char *root_id)
{
	char *f = cigbuild_pkgfile("linux", TARGET "/var/cig"), *root = xasprintf("PARTUUID=%s", root_id);
	unlink(f);
	step("Compiling the kernel for this machine (this takes a while)");
	setenv("CIG_KERNEL_PROFILE", "local", 1);
	setenv("CIG_KERNEL_LSMOD", WORKDIR "/lsmod", 1);
	setenv("CIG_ROOT", root, 1);
	setenv("CIG_KERNEL_IWD", comp_on(s, "iwd") ? "yes" : "no", 1);   /* its crypto interface */
	setenv("CIG_KERNEL_WIREGUARD", comp_on(s, "wireguard-tools") ? "yes" : "no", 1);
	setenv("CIG_KERNEL_BLUETOOTH", comp_on(s, "bluez") ? "yes" : "no", 1);
	setenv("CIG_KERNEL_FUSE", comp_on(s, "flatpak-portals") ? "yes" : "no", 1);
	RUN(s->cigbuild, "build", "linux");
	unsetenv("CIG_KERNEL_IWD");
	unsetenv("CIG_KERNEL_PROFILE");
	unsetenv("CIG_KERNEL_LSMOD");
	unsetenv("CIG_ROOT");
	unsetenv("CIG_KERNEL_IMA_KEY");
	free(f);
	free(root);
}

static void select_firmware(const struct state *s)
{
	char *f = cigbuild_pkgfile("linux-firmware", TARGET "/var/cig");
	unlink(f);
	free(f);
	step("Selecting firmware");
	setenv("CIG_FIRMWARE_LIST", TARGET "/etc/cig/firmware.list", 1);
	/* from the live system's firmware (the medium's, all of linux-firmware, zstd-compressed)
	 * instead of downloading the whole linux-firmware archive for a few files */
	if (file_exists("/etc/cig/live") && file_exists("/usr/share/cig/firmware.licenses"))
		setenv("CIG_FIRMWARE_TREE", "/usr/lib/firmware", 1);
	RUN(s->cigbuild, "build", "linux-firmware");
	unsetenv("CIG_FIRMWARE_LIST");
	unsetenv("CIG_FIRMWARE_TREE");
}

/* installs these components (" a b"); returns those that failed. One that fails is skipped, never a failed
 * install: builds can run for hours unattended (the smoke audit at the end still checks everything) */
static char *add_components(const struct state *s, char *names, bool again)
{
	char *skipped = xstrdup(""), *sv = NULL;
	for (char *p = strtok_r(names, " ", &sv); p; p = strtok_r(NULL, " ", &sv)) {
		char *argv[] = { s->smoke, "add", s->compile_pkgs ? "-c" : "-p", "-y", p, NULL };
		step("Installing packages: %s%s", p, again ? ", second try" : "");
		if (import_set(s, p) && run(argv) == 0)
			continue;
		logf_("    ! %s failed %sand was skipped\n", p, again ? "again " : "");
		xappend(&skipped, " %s", p);
	}
	return skipped;
}

static void install_packages(struct state *s)
{
	char *base = xstrdup(s->base), *names = xstrdup(""), *sv = NULL;
	step("Installing packages");
	for (char *p = strtok_r(base, " ", &sv); p; p = strtok_r(NULL, " ", &sv)) {   /* the system needs them */
		bool made = !strcmp(p, "linux") || !strcmp(p, "linux-firmware");
		step("Installing packages: %s", p);
		RUN(s->smoke, "add", made || !s->compile_pkgs ? "-p" : "-c", "-y", p);
	}
	/* what is made of Alpine's packages last: a library that cig has (curl) is there by then and is
	 * used; the other way round Alpine's came first and what only that needed stayed */
	for (int set = 0; set < 2; set++)
		for (int i = 0; i < s->ncomp; i++)
			if (s->comps[i].on && !*s->comps[i].set == !set)
				xappend(&names, " %s", s->comps[i].name);
	char *skipped = add_components(s, names, false);
	if (*skipped) {   /* once more, when all else is there: the network, or the pool while it was being renewed */
		char *failed = skipped;
		/* its list of packages counts as old: fetched anew (not deleted: an older one than it is refused) */
		const struct timespec old[2] = { { 0 }, { 0 } };
		utimensat(AT_FDCWD, TARGET "/var/cig/pool/INDEX", old, 0);
		skipped = add_components(s, failed, true);
		free(failed);
	}
	if (*skipped)
		warning(s, "Not installed (failed, see /var/log/cig-install.log%s):%s\n"
		        "Try again after the first boot: smoke add <name>\n",
		        log_to_medium() ? ", also on the medium's CIG-DATA partition" : "", skipped);
	free(skipped);
	free(names);
	free(base);
}

/* packages from Alpine Linux (alpineui.c): checked against Alpine's signed index and unpacked into cig
 * packages by cigbuild alpine, for the new system (its libraries decide what else is imported; the local
 * recipes stay in its /var/cig/local), then installed. Optional like the components: one that fails is skipped */
static void alpine_packages(struct state *s)
{
	char *list = xstrdup(s->alpine ? s->alpine : ""), *sv = NULL, *skipped = xstrdup("");
	for (char *p = strtok_r(list, " ", &sv); p; p = strtok_r(NULL, " ", &sv)) {
		step("Packages from Alpine Linux: %s", p);
		char *n = xasprintf("alpine-%s", p);
		for (char *c = n; *c; c++)
			if (*c >= 'A' && *c <= 'Z')
				*c = (char)(*c - 'A' + 'a');
		char *imp[] = { s->cigbuild, "alpine", p, NULL }, *add[] = { s->smoke, "add", "-p", "-y", n, NULL };
		if (run(imp) != 0 || run(add) != 0) {
			logf_("    ! %s (Alpine) failed and was skipped\n", p);
			xappend(&skipped, " %s", p);
		}
		free(n);
	}
	if (*skipped)
		warning(s, "Not installed from Alpine (see /var/log/cig-install.log):%s\n"
		        "Try again after the first boot: smoke add <name>\n", skipped);
	free(skipped);
	free(list);
}

/* build tools chosen: the medium's meson and Python (and what they need that the new system lacks) wait in
 * its /var/cig/pkgs, not installed. smoke installs them for a build that needs them and removes them
 * afterwards (remove_build_deps): the first such build need not compile Python. Not fatal: without them that
 * build compiles them */
static void keep_build_tools(const struct state *s, const char *media_var)
{
	char *list = pkg_closure(s->share, "meson"), *sv = NULL;
	int n = 0;
	for (char *p = strtok_r(list, "\n", &sv); p; p = strtok_r(NULL, "\n", &sv)) {
		char *inst[] = { s->smoke, "installed", p, NULL };
		if (run(inst) == 0)
			continue;
		char *var = xasprintf("CIG_VAR=%s", media_var);
		char *argv[] = { "env", var, s->cigbuild, "pkgfile", p, NULL }, *f = capture(argv);
		free(var);
		char *sum = f ? xasprintf("%s.sha256", f) : NULL;
		if (f && file_exists(f) && file_exists(sum)) {
			char *cp[] = { "cp", f, sum, TARGET "/var/cig/pkgs/", NULL };
			if (run(cp) == 0)
				n++;
		} else {
			logf_("    no package of %s on the medium to keep\n", p);
		}
		free(f);
		free(sum);
	}
	logf_("build tools: %d package(s) kept in /var/cig/pkgs for builds (meson, Python)\n", n);
	free(list);
}

/* the packages' own setup, in the new system: also what puts the kernel in its place */
static void set_up_packages(struct state *s)
{
	step("Running package setup inside the new system");
	RUN("mount", "--bind", "/dev", TARGET "/dev");
	char *pts[] = { "mount", "-t", "devpts", "devpts", TARGET "/dev/pts", NULL };
	run(pts);
	RUN("mount", "-t", "proc", "proc", TARGET "/proc");
	RUN("mount", "-t", "sysfs", "sysfs", TARGET "/sys");
	RUN("mount", "-t", "tmpfs", "tmpfs", TARGET "/run");
	if (!keep_loader())   /* the kernel's setup below takes its place */
		fail("the other system's EFI/BOOT/BOOTX64.EFI on the shared ESP cannot be kept (is the ESP damaged or read-only?)");
	char *hooks[] = { "env", "SMOKE_ROOT=" TARGET, s->smoke, "hooks", "--all", NULL }, *before = read_text(LOG);
	size_t at = before ? strlen(before) : 0;
	free(before);
	if (run(hooks) != 0) {
		logf_("    ! some package setup failed\n");
		char *log = read_text(LOG), *names = setup_failed(log && strlen(log) >= at ? log + at : log);
		warning(s, "Setup failed (see /var/log/cig-install.log): %s\n"
		        "Try again after the first boot, as root: smoke hooks %s\n",
		        *names ? names : "some package", *names ? names : "--all");
		free(names);
		free(log);
	}

	/* a system without its kernel on the ESP does not start (a full ESP, for example): not a
	 * warning at the end */
	char *there[] = { "chroot", TARGET, "sh", "-c",
		"for k in /usr/lib/modules/*/vmlinuz; do cmp -s \"$k\" /boot/EFI/BOOT/BOOTX64.EFI && exit 0; done; exit 1", NULL };
	if (run(there) != 0)
		fail("the kernel is not on the ESP (EFI/BOOT/BOOTX64.EFI): see the log for why it could not be put there");

	/* Layer 3: every installed program signed, then smoke signs what it installs from now on */
	if (s->layer3) {
		step("Layer 3: signing every installed program");
		char *sign[] = { "env", "SMOKE_ROOT=" TARGET, s->smoke, "sign", "--all", NULL };
		if (!run_secret(sign, "", s->l3pass))
			fail("Layer 3: signing failed");
		put_file(TARGET "/etc/cig/ima/active",
		         "# Layer 3: smoke signs what it installs (src/smoke/ima.c). The kernel's policy:\n"
		         "# /etc/cig/ima/policy (rc.init).\n", 0644);
	}
	explicit_bzero(s->l3pass, sizeof(s->l3pass));
}

static void check_system(const struct state *s)
{
	/* the new system must contain exactly what its inventory says, nothing more */
	step("Checking the new system (smoke audit)");
	RUN("env", "SMOKE_ROOT=" TARGET, s->smoke, "audit", "--quick");

	/* every user must be able to reach the system (a wrong umask once made /usr 0750) */
	static const char *dirs[] = { "", "/usr", "/usr/bin", "/usr/lib", "/usr/sbin", "/usr/share",
	                              "/usr/pkg", "/etc", "/var", NULL };
	for (int i = 0; dirs[i]; i++) {
		struct stat st;
		char *p = xasprintf("%s%s", TARGET, dirs[i]);
		if (stat(p, &st) == 0 && (st.st_mode & 0005) != 0005)
			fail(xasprintf("%s is not readable for all users (mode %o)", *dirs[i] ? dirs[i] : "/",
			               st.st_mode & 07777));
		free(p);
	}
}

static void add_user(struct state *s)
{
	step("Users");
	char *folder = xasprintf("/home/%s", s->user);
	RUN("chroot", TARGET, "adduser", "-D", "-s", "/bin/bash", "-h", folder, s->user);
	free(folder);
	/* not "input": its members read every key typed on the machine (/dev/input/event*),
	 * and the compositors get their input through seatd */
	static const char *groups[] = { "wheel", "audio", "video", "users" };
	for (size_t i = 0; i < sizeof(groups) / sizeof(*groups); i++)
		RUN("chroot", TARGET, "addgroup", s->user, (char *)groups[i]);
	char *argv[] = { "chroot", TARGET, "chpasswd", "-c", "sha512", NULL }, *who = xasprintf("%s:", s->user);
	if (!run_secret(argv, who, s->userpass))
		fail("cannot set the user's password");
	free(who);
	if (!s->root_lock && !run_secret(argv, "root:", s->rootpass))
		fail("cannot set the root password");
	char *ida[] = { "chroot", TARGET, "id", "-u", s->user, NULL }, *idg[] = { "chroot", TARGET, "id", "-g", s->user, NULL };
	char *uid = capture(ida), *gid = capture(idg);
	if (!uid || !gid)
		fail("cannot find the new user");
	char *home = xasprintf("%s/home/%s", TARGET, s->user), *own = xasprintf("%s:%s", uid, gid);
	RUN("chown", "-R", own, home);
	chmod(home, 0700);
	/* a data partition that was just made belongs to the user; one that was there keeps its owners */
	const struct part *data[MAX_PARTS];
	int nd = data_parts(s, data);
	for (int i = 0; i < nd; i++) {   /* a folder before those in it, which are made on its partition */
		char dev[96], *at = xasprintf(TARGET "%s", data[i]->mount);
		part_dev(s->disk, data[i]->num, dev, sizeof(dev));
		mkdirs(at);
		RUN("mount", "-t", (char *)eff_fs(data[i]), dev, at);
		if (data[i]->format)
			RUN("chown", own, at);
		free(at);
	}
	while (nd-- > 0) {
		char *at = xasprintf(TARGET "%s", data[nd]->mount);
		RUN("umount", at);
		free(at);
	}
	free(uid); free(gid); free(home); free(own);
}

/* the WiFi network chosen at the start, for wpa_supplicant: behind its own settings */
static bool wpa_network(const struct state *s)
{
	return write_block(TARGET "/etc/wpa_supplicant/wpa_supplicant.conf", "a", "\n", wifi_block(s, true));
}

static void set_up_network(struct state *s)
{
	step("Network");
	mkdirs(TARGET "/etc/service");
	for (int i = 0; i < s->ncomp; i++)   /* chosen services that wait for the user's word */
		if (comp_in(s, i) && s->comps[i].ask_start && s->comps[i].start)
			start_at_boot(s->comps[i].name);
	if (s->dns != DNS_DHCP && target_has("/usr/sbin/unbound")) {   /* the local validating resolver answers all DNS */
		if (s->dns == DNS_TLS) {   /* unbound.conf includes every unbound.conf.d file; without one it recurses */
			mkdirs(TARGET "/etc/unbound/unbound.conf.d");
			put_file(TARGET "/etc/unbound/unbound.conf.d/forward-tls.conf",
			         "# DNS over TLS (written by cig-install): unbound forwards every query, encrypted, to\n"
			         "# these servers and still checks DNSSEC itself. Remove this file (and restart unbound:\n"
			         "# sv restart unbound) to have unbound ask the root servers directly instead.\n"
			         "server:\n"
			         "    tls-cert-bundle: \"/etc/ssl/certs/ca-certificates.crt\"\n"
			         "forward-zone:\n"
			         "    name: \".\"\n"
			         "    forward-tls-upstream: yes\n"
			         "    forward-addr: 9.9.9.9@853#dns.quad9.net\n"
			         "    forward-addr: 149.112.112.112@853#dns.quad9.net\n"
			         "    forward-addr: 2620:fe::fe@853#dns.quad9.net\n"
			         "    forward-addr: 1.1.1.1@853#cloudflare-dns.com\n"
			         "    forward-addr: 1.0.0.1@853#cloudflare-dns.com\n"
			         "    forward-addr: 2606:4700:4700::1111@853#cloudflare-dns.com\n", 0644);
		}
		start_at_boot("unbound");
		put_file(TARGET "/etc/resolv.conf.static", "nameserver 127.0.0.1\nnameserver ::1\n", 0644);
		put_file(TARGET "/etc/resolv.conf", "nameserver 127.0.0.1\nnameserver ::1\n", 0644);
	}
	if (file_exists("/sys/class/net/eth0") && file_exists(TARGET "/etc/sv/udhcpc-eth0"))
		start_at_boot("udhcpc-eth0");
	/* a phone's USB tethering: the new system uses it too */
	if (file_exists("/sys/class/net/usb0") && file_exists(TARGET "/etc/sv/udhcpc-usb0"))
		start_at_boot("udhcpc-usb0");
	if (*used_if) {   /* the one the packages came through (a second card, a phone unplugged since) */
		char *sv = xasprintf("udhcpc-%s", used_if), *in = xasprintf(TARGET "/etc/sv/%s", sv);
		if (file_exists(in))
			start_at_boot(sv);
		else
			logf_("    ! no DHCP service for %s: the new system will not use it by itself\n", used_if);
		free(in);
		free(sv);
	}
	/* iwd replaces wpa_supplicant (its setup switched that off): two would fight for the card */
	bool iwd = target_has("/usr/lib/iwd/iwd"), card = file_exists("/sys/class/net/wlan0");
	bool wpa = !iwd && card && target_has("/usr/sbin/wpa_supplicant");
	if (wpa)
		start_at_boot("wpa_supplicant");
	if (wpa || (iwd && card))
		start_at_boot("udhcpc-wlan0");
	/* a WiFi network that can't be set up is a warning, never a failed install (everything that boots the
	 * system is done by now). A WiFi card and no network for it: said here, or the new system just seems to
	 * have no WiFi */
	if (*s->ssid && (iwd || wpa) && !(iwd ? iwd_network(s) : wpa_network(s))) {
		logf_("    ! the WiFi network could not be set up\n");
		warning(s, "The WiFi network \"%s\" could not be set up. After the first boot%s\n", s->ssid, wifi_later(iwd));
	} else if (!*s->ssid && (wpa || (iwd && card))) {
		warning(s, "No WiFi network was chosen: the new system joins none by itself. After the first boot%s\n",
		        wifi_later(iwd));
	}
}

void do_install(struct state *s)
{
	struct fs fs[NFS] = { 0 };
	S = s;
	run_tick = redraw;
	unlink(MENU_MADE);
	char *old = xasprintf("%s.old", LOG);   /* the log of an earlier try stays, once */
	rename(LOG, old);
	free(old);
	put_file(LOG, "", 0600);

	check_hardware();
	check_packages(s);
	write_table(s);
	char *root_id = make_filesystems(s, fs);
	mount_target(s, fs);
	base_layout(s);
	write_fstab(s, fs);
	write_choices(s);

	/* Everything is built on the target disk, in the new system's own /var/cig. Nothing
	 * is copied in bulk: cigbuild takes a source (or, for prebuilt, a package) from the
	 * install media only when a chosen package needs it (checked by smoke audit below).
	 * media_var is a copy: CIG_VAR is set to the target here */
	char *media_var = xstrdup(getenv("CIG_VAR") ? getenv("CIG_VAR") : "/var/cig");
	char *media_sources = xasprintf("%s/sources", media_var), *media_pkgs = xasprintf("%s/pkgs", media_var);
	char *media_generic = xasprintf("%s/generic", media_var);
	setenv("CIG_VAR", TARGET "/var/cig", 1);
	mkdirs(TARGET "/var/cig/sources");
	mkdirs(TARGET "/var/cig/pkgs");
	mkdirs(TARGET "/var/cig/build");
	mkdirs(TARGET "/var/cig/logs");
	setenv("CIG_SOURCE_MIRROR", media_sources, 1);
	step("Preparing packages (%s)", s->compile_pkgs ? "compile" : "prebuilt");
	if (s->generic_kernel) {   /* the media's generic kernel (only looked up when chosen) */
		char *media_linux = cigbuild_pkgfile("linux", media_generic);
		/* a plain copy: root's, whoever owned the file on the medium */
		RUN("cp", media_linux, TARGET "/var/cig/pkgs/");
		free(media_linux);
	}
	if (s->layer3)
		layer3_key(s);
	if (!s->generic_kernel)
		make_kernel(s, root_id);
	select_firmware(s);
	if (!s->compile_pkgs)
		setenv("CIG_PKG_MIRROR", media_pkgs, 1);   /* only after kernel and firmware */

	setenv("SMOKE_ROOT", TARGET, 1);
	install_packages(s);
	unsetenv("CIG_SOURCE_MIRROR");
	alpine_packages(s);
	unsetenv("CIG_PKG_MIRROR");   /* until here: such a program may need one of cig's too (fish, btop: gcc-libs) */
	if (comp_on(s, "build-tools"))
		keep_build_tools(s, media_var);
	unsetenv("SMOKE_ROOT");

	/* later additions come from cig's package pool or are compiled (smoke add -p / -c): the
	 * medium's prebuilt packages are no longer kept on the new system (they were ~300 MiB). Its
	 * verified pool index stays in /var/cig/pool: an older one is refused from now on */
	RUN("sh", "-c", "rm -rf " TARGET "/var/cig/build/*");

	if (s->rollback) {   /* cig-tools' own file with the one setting changed */
		char *conf = read_text(TARGET "/etc/smoke/smoke.conf"), *at = conf ? strstr(conf, "\nrollback=no\n") : NULL;
		char *n = at ? xasprintf("%.*s\nrollback=yes\n%s", (int)(at - conf), conf, at + strlen("\nrollback=no\n"))
		             : xstrdup("rollback=yes\n");
		mkdirs(TARGET "/etc/smoke");
		put_file(TARGET "/etc/smoke/smoke.conf", n, 0644);
		free(conf);
		free(n);
	}

	set_up_packages(s);

	step("UEFI boot entry");
	for (int i = 0; i < s->lay.n; i++)
		if (!strcmp(s->lay.p[i].mount, "/boot"))
			efi_boot_entry(s, &s->lay.p[i]);

	if (comp_on(s, "limine"))
		boot_menu(s);

	check_system(s);
	add_user(s);
	set_up_network(s);

	step("Finishing");
	char *cp[] = { "cp", (char *)LOG, TARGET "/var/log/cig-install.log", NULL };
	if (run(cp) != 0)   /* the system is complete: a log that does not fit is no reason to undo it */
		logf_("    ! the log could not be copied to the new system\n");
	chmod(TARGET "/var/log/cig-install.log", 0600);
	sync();
	*s->installed = true;   /* from here on nothing is taken back */
	unlink(LOADER_NOTE);   /* it stays kept: cig's kernel is in its place */
	unlink(ENTRY_NOTE);
	cleanup_mounts();
	run_tick = NULL;
	for (int i = 0; i < NFS; i++)
		free(fs[i].uuid);
	free(root_id); free(media_var); free(media_sources); free(media_pkgs); free(media_generic);
}
