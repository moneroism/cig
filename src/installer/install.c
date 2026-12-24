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
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "state.h"
#include "ui.h"
#include "wifi.h"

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

static void cleanup_mounts(void)
{
	static const char *sub[] = { "/dev/pts", "/dev", "/proc", "/sys", "/run", "/boot", "/home", "" };
	for (size_t i = 0; i < sizeof(sub) / sizeof(*sub); i++) {
		char *p = xasprintf("%s%s", TARGET, sub[i]);
		if (mounted(p)) {
			char *argv[] = { "umount", p, NULL };
			run(argv);
		}
		free(p);
	}
}

/* the last thing on screen must be the failure, never something that reads like success */
/* a copy of the log on the install medium's writable CIG-DATA partition (a USB stick): the
 * live system runs from RAM, and its log is gone after a reboot. The log holds no passwords
 * (they go to programs through stdin). Returns whether it was saved */
static bool log_to_medium(void)
{
	char *find[] = { "findfs", "LABEL=CIG-DATA", NULL }, *dev;
	if (!file_exists("/etc/cig/live") || !(dev = capture(find)) || !*dev)
		return false;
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
	cleanup_mounts();
	bool saved = log_to_medium();
	msg = xasprintf("!! INSTALLATION FAILED at: %s\n!! /dev/%s is NOT bootable. Full log: %s%s\n\n%s\n\n"
	                "Last lines of the log:\n%s", step_name, S->disk, LOG,
	                saved ? "\n!! A copy is on the medium's CIG-DATA partition: cig-install.log" : "", why,
	                tail ? tail : "");
	ui_msg("INSTALLATION FAILED", msg);
	ui_end();
	printf("\n!! INSTALLATION FAILED at: %s\n!! /dev/%s is NOT bootable. Full log: %s\n", step_name, S->disk, LOG);
	exit(1);
}

#define RUN(...) do { \
		char *argv_[] = { __VA_ARGS__, NULL }; \
		if (run(argv_) != 0) \
			fail("command failed: " #__VA_ARGS__); \
	} while (0)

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

/* does a dir hold anything but . and ..? */
static bool dir_has_entries(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *de;
	bool any = false;
	while (d && !any && (de = readdir(d)))
		any = strcmp(de->d_name, ".") && strcmp(de->d_name, "..");
	if (d)
		closedir(d);
	return any;
}

/* is the disk or one of its partitions held by device-mapper or md (an open LUKS container,
 * LVM, RAID)? Its mounts and swaps show up as /dev/dm-N or /dev/mdN, not as the disk */
static bool disk_held(const char *disk)
{
	char *p = xasprintf("/sys/block/%s", disk), *h = xasprintf("%s/holders", p);
	bool held = dir_has_entries(h);
	DIR *d = opendir(p);
	struct dirent *de;
	while (d && !held && (de = readdir(d))) {
		char *dev = xasprintf("/dev/%s", de->d_name);
		if (strcmp(de->d_name, disk) && on_disk(dev, disk)) {   /* a partition's folder */
			free(h);
			h = xasprintf("%s/%s/holders", p, de->d_name);
			held = dir_has_entries(h);
		}
		free(dev);
	}
	if (d)
		closedir(d);
	free(h);
	free(p);
	return held;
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

static void mkdirs(const char *p)
{
	char *argv[] = { "mkdir", "-p", (char *)p, NULL };
	if (run(argv) != 0)
		fail(xasprintf("cannot create %s", p));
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
 * EFI/BOOT/BOOTX64.EFI (some firmware finds nothing else). Not fatal. Load option:
 * attributes, file path list length, description (UCS-2), then the device path
 * HD(partition, GPT GUID)/File(\EFI\BOOT\BOOTX64.EFI)/End. */
#define EFI_GLOBAL "8be4df61-93ca-11d2-aa0d-00e098032b8c"
#define EFIVARS "/sys/firmware/efi/efivars"

static void put16(unsigned char **p, unsigned v) { *(*p)++ = v & 0xff; *(*p)++ = (v >> 8) & 0xff; }
static void put32(unsigned char **p, unsigned long v) { for (int i = 0; i < 4; i++) *(*p)++ = (v >> (8 * i)) & 0xff; }
static void put64(unsigned char **p, unsigned long long v) { for (int i = 0; i < 8; i++) *(*p)++ = (v >> (8 * i)) & 0xff; }
static void put_ucs2(unsigned char **p, const char *s) { do put16(p, (unsigned char)*s); while (*s++); }

/* the GUID as text (lower case), from the 16 bytes as stored */
static void guid_text(const unsigned char b[16], char out[37])
{
	snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
	         b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

/* "EE32C236-4DA2-..." -> the 16 bytes as stored (first three fields little-endian) */
static bool guid_bytes(const char *g, unsigned char out[16])
{
	static const int order[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
	unsigned char raw[16];
	int n = 0;
	for (const char *c = g; *c && n < 16; c++) {
		if (*c == '-')
			continue;
		unsigned v;
		if (sscanf(c, "%2x", &v) != 1)
			return false;
		raw[n++] = (unsigned char)v;
		c++;
	}
	if (n != 16)
		return false;
	for (int i = 0; i < 16; i++)
		out[i] = raw[order[i]];
	return true;
}

static bool write_var(const char *name, const unsigned char *data, size_t len)
{
	char *path = xasprintf(EFIVARS "/%s-" EFI_GLOBAL, name);
	FILE *f = fopen(path, "wb");
	bool ok = f && fwrite(data, 1, len, f) == len;   /* efivarfs wants one write */
	if (f && fclose(f) != 0)
		ok = false;
	free(path);
	return ok;
}

static bool was_dropped(int num, const int *dropped, int n)
{
	for (int i = 0; i < n; i++)
		if (dropped[i] == num)
			return true;
	return false;
}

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
	static const unsigned char desc[] = { 'c', 0, 'i', 0, 'g', 0, 0, 0 };
	char *now = disk_table(s->disk);
	for (int i = 0; i < 0x1000 && *ndropped < 64; i++) {
		if (i == keep)
			continue;
		char *v = xasprintf(EFIVARS "/Boot%04X-" EFI_GLOBAL, i), g[37];
		unsigned char buf[512];
		FILE *f = fopen(v, "rb");
		size_t n = f ? fread(buf, 1, sizeof(buf), f) : 0;
		if (f)
			fclose(f);
		/* efivarfs attributes (4), load option attributes (4), path length (2), description,
		 * then the first device path node: hard drive (type 4, subtype 1), GUID at +24 */
		if (n >= 10 + sizeof(desc) + 42 && !memcmp(buf + 10, desc, sizeof(desc)) &&
		    buf[18] == 4 && buf[19] == 1) {
			guid_text(buf + 18 + 24, g);
			bool mine = !memcmp(buf + 18 + 24, esp_guid, 16);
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

static void efi_boot_entry(struct state *s, const struct part *esp)
{
	unsigned char guid[16], buf[512], *p = buf, *fpl, order[256];
	char *d = xasprintf("/dev/%s", s->disk), *n = xasprintf("%d", esp->num), *uuid, name[16];
	char *argv[] = { "sfdisk", "--part-uuid", d, n, NULL };
	int num = -1;

	if (!file_exists(EFIVARS "/BootOrder-" EFI_GLOBAL) && !file_exists(EFIVARS)) {
		logf_("    ! no EFI variables: no boot entry (the fallback path is used)\n");
		return;
	}
	if (!file_exists(EFIVARS "/BootOrder-" EFI_GLOBAL)) {
		char *m[] = { "mount", "-t", "efivarfs", "efivarfs", EFIVARS, NULL };
		run(m);
	}
	uuid = capture(argv);
	free(d);
	free(n);
	if (!uuid || !guid_bytes(uuid, guid)) {
		logf_("    ! cannot read the ESP's partition GUID: no boot entry\n");
		free(uuid);
		return;
	}
	free(uuid);
	int dropped[64], ndropped = 0;
	for (int i = 0; i < 0x1000 && num < 0; i++) {   /* a free Boot#### */
		char *v = xasprintf(EFIVARS "/Boot%04X-" EFI_GLOBAL, i);
		if (!file_exists(v))
			num = i;
		free(v);
	}
	if (num < 0)
		return;

	put32(&p, 7);                       /* efivarfs: NV | BS | RT */
	put32(&p, 1);                       /* LOAD_OPTION_ACTIVE */
	unsigned char *lenpos = p;
	put16(&p, 0);                       /* FilePathListLength, filled in below */
	put_ucs2(&p, "cig");
	fpl = p;
	*p++ = 4; *p++ = 1; put16(&p, 42);  /* hard drive media device path */
	put32(&p, (unsigned long)esp->num);
	put64(&p, esp->pstart);
	put64(&p, esp->psize);
	memcpy(p, guid, 16);
	p += 16;
	*p++ = 2;                           /* GPT */
	*p++ = 2;                           /* signature is a GUID */
	const char *file = "\\EFI\\BOOT\\BOOTX64.EFI";
	*p++ = 4; *p++ = 4; put16(&p, (unsigned)(4 + 2 * (strlen(file) + 1)));
	put_ucs2(&p, file);
	*p++ = 0x7f; *p++ = 0xff; put16(&p, 4);   /* end of the device path */
	unsigned fl = (unsigned)(p - fpl);
	lenpos[0] = fl & 0xff;
	lenpos[1] = (fl >> 8) & 0xff;

	snprintf(name, sizeof(name), "Boot%04X", num);
	if (!write_var(name, buf, (size_t)(p - buf))) {
		logf_("    ! the firmware did not accept a boot entry (the fallback path is used)\n");
		return;
	}
	/* only now that the new entry exists: a failed write leaves the old ones */
	drop_old_entries(s, guid, num, dropped, &ndropped);
	/* first in BootOrder (attributes, then 16-bit entry numbers) */
	char *op = xasprintf(EFIVARS "/BootOrder-" EFI_GLOBAL);
	FILE *f = fopen(op, "rb");
	size_t olen = f ? fread(order, 1, sizeof(order), f) : 0;
	if (f)
		fclose(f);
	free(op);
	unsigned char nb[260], *q = nb;
	put32(&q, 7);
	put16(&q, (unsigned)num);
	for (size_t i = 4; i + 1 < olen && q - nb < (long)sizeof(nb) - 2; i += 2)
		if ((order[i] | order[i + 1] << 8) != num && !was_dropped(order[i] | order[i + 1] << 8, dropped, ndropped)) {
			*q++ = order[i];
			*q++ = order[i + 1];
		}
	if (!write_var("BootOrder", nb, (size_t)(q - nb)))
		logf_("    ! could not put the boot entry first in BootOrder\n");
	logf_("boot entry %s \"cig\" -> \\EFI\\BOOT\\BOOTX64.EFI on partition %d\n", name, esp->num);
}

/* ---------------- the network ---------------- */

/* the wpa_supplicant network block for the WiFi network chosen at the start, or NULL.
 * WPA2: the psk wpa_passphrase derives (the passphrase goes through stdin: never in a command
 * line or the log; in_target: the new system's wpa_passphrase). WPA3 (SAE) needs the passphrase
 * itself: sae_password, in a root-only file as with NetworkManager and iwd. Name and passphrase
 * as hex: the config parser can't take a '"' inside a quoted value. The caller wipes and frees it */
static char *wifi_block(struct state *s, bool in_target)
{
	char *in = xasprintf("%s\n", s->psk);
	char *chr[] = { "chroot", TARGET, "wpa_passphrase", s->ssid, NULL };
	char *live[] = { "wpa_passphrase", s->ssid, NULL };
	char *net = capture_input(in_target ? chr : live, in), *psk = net ? strstr(net, "\n\tpsk=") : NULL;
	memset(in, 0, strlen(in));
	free(in);
	if (psk && strspn(psk += 6, "0123456789abcdef") == 64 && (psk[64] == '\n' || !psk[64]))
		psk[64] = '\0';
	else
		psk = NULL;
	char *b = NULL;
	if (psk) {
		size_t n = strlen(s->ssid) * 2 + strlen(s->psk) * 2 + 256, k;
		b = xmalloc(n);
		k = (size_t)snprintf(b, n, "network={\n\tssid=");
		for (const unsigned char *c = (const unsigned char *)s->ssid; *c; c++)
			k += (size_t)snprintf(b + k, n - k, "%02x", *c);
		k += (size_t)snprintf(b + k, n - k, "\n\tpsk=%s\n\tsae_password=", psk);
		for (const unsigned char *c = (const unsigned char *)s->psk; *c; c++)
			k += (size_t)snprintf(b + k, n - k, "%02x", *c);
		snprintf(b + k, n - k, "\n\tkey_mgmt=WPA-PSK SAE\n\tieee80211w=1\n}\n");
	}
	if (net) {
		memset(net, 0, strlen(net));   /* #psk="<passphrase>" comes before psk= */
		free(net);
	}
	return b;
}

/* the WiFi network chosen at the start, for iwd: /var/lib/iwd/<network>.psk, root only */
static bool iwd_network(const struct state *s)
{
	char *name = iwd_file_name(s->ssid), *path = xasprintf(TARGET "/var/lib/iwd/%s", name);
	char *text = iwd_file_text(s->psk);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	bool ok = f && fputs(text, f) >= 0;
	if (f)
		ok = fclose(f) == 0 && ok;
	else if (fd >= 0)
		close(fd);
	memset(text, 0, strlen(text));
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

/* the live system online: a network cable (or a phone's USB tethering) first, then the WiFi network chosen for the new
 * system, until the packages can be reached. Before anything on the disk changes */
static void live_network(struct state *s)
{
	step("Connecting to the network");
	bool lease = false, up = wired_dhcp(s, "4", &lease);
	if (!up && *s->ssid && file_exists("/sys/class/net/wlan0")) {
		const char *conf = "/run/cig-install-wpa.conf";
		char *net = wifi_block(s, false);
		FILE *f = net ? fopen(conf, "w") : NULL;
		bool ok = f && chmod(conf, 0600) == 0;
		if (f) {
			fprintf(f, "ctrl_interface=/run/wpa_supplicant\n%s", net);
			ok = fclose(f) == 0 && ok;
		}
		if (net) {
			memset(net, 0, strlen(net));
			free(net);
		}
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
			if (run(ws) == 0 && dhcp("wlan0", "10")) {
				lease = true;
				up = sources_answer(s);
			}
		}
		unlink(conf);   /* wpa_supplicant has read it */
	}
	if (!up && lease)
		fail(s->compile_pkgs ? "the network gave an address, but the sources' sites do not answer (see the log).\n"
		                       "Check the connection, or use another network."
		                     : "cig's package pool did not answer with a verified index (see the log).\n"
		                       "Try again later, use another network, or choose to compile the packages here.");
	if (!up)
		fail(*s->ssid ? "no network: neither a network cable nor the WiFi network gave an address.\n"
		                "Packages come from the network (this medium carries none)."
		              : "no network: plug in a network cable or a phone with USB tethering on, or\n"
		                "choose a WiFi network (restart cig-install). Packages come from the network (this medium carries none).");
}

/* ---------------- the install ---------------- */

void do_install(struct state *s)
{
	char dev[96], *DEV_ESP = NULL, *DEV_ROOT = NULL, *DEV_HOME = NULL, *DEV_SWAP = NULL;
	const char *FS_ROOT = "", *FS_HOME = "";
	int N_ROOT = 0;
	S = s;
	run_tick = redraw;
	put_file(LOG, "", 0600);

	/* ---- the machine's hardware: the medium's cig-check (a temporary, removable package), quick
	 * and without questions, read only; its report goes into this log, a failure is no reason
	 * to stop ---- */
	if (file_exists("/usr/bin/cig-check") && !getenv("CIG_INSTALL_DEMO")) {
		step("Checking this machine's hardware (cig-check, read only)");
		char *argv[] = { "sh", "-c",
			"d=$(mktemp -d) || exit 1; cig-check --quick --no-ask --out \"$d\" > /dev/null 2>&1;"
			" cat \"$d\"/cig-check-*.log; rm -rf \"$d\"", NULL };
		if (run(argv) != 0)
			logf_("    ! cig-check did not finish (the install goes on)\n");
	}

	if (!medium_has_packages() && !getenv("CIG_INSTALL_DEMO"))
		live_network(s);

	/* ---- partitioning ---- */
	step("Partitioning /dev/%s", s->disk);
	cleanup_mounts();
	if (disk_in_use("/proc/mounts", s->disk))
		fail("the disk has mounted partitions; unmount them first");
	if (disk_in_use("/proc/swaps", s->disk))
		fail("the disk has a swap partition in use; swapoff it first");
	if (disk_held(s->disk))
		fail("the disk is in use by device-mapper or RAID (LUKS, LVM, md); close it first");
	if (layout_place(&s->lay))
		fail("the partition layout does not fit the disk");
	old_table = disk_table(s->disk);
	{
		char *script = table_script(&s->lay), *d = xasprintf("/dev/%s", s->disk);
		logf_("%s", script);
		char *wipe = s->lay.wipe ? "always" : "never";   /* kept partitions are never wiped */
		char *argv[] = { "sfdisk", "--wipe", wipe, "--wipe-partitions", wipe, d, NULL };
		if (run_input(argv, script) != 0)
			fail("sfdisk could not write the partition table");
		free(script);
		free(d);
		sleep(2);
		char *mdev[] = { "mdev", "-s", NULL };
		run(mdev);
	}

	/* ---- formatting ---- */
	step("Formatting");
	for (int i = 0; i < s->lay.n; i++) {
		struct part *p = &s->lay.p[i];
		part_dev(s->disk, p->num, dev, sizeof(dev));
		if (!strcmp(p->mount, "/")) {
			DEV_ROOT = xstrdup(dev);
			N_ROOT = p->num;
			FS_ROOT = eff_fs(p);
		} else if (!strcmp(p->mount, "/home")) {
			DEV_HOME = xstrdup(dev);
			FS_HOME = eff_fs(p);
		} else if (!strcmp(p->mount, "/boot")) {
			DEV_ESP = xstrdup(dev);
		} else if (!strcmp(p->mount, "swap")) {
			DEV_SWAP = xstrdup(dev);
		}
		if (p->format)
			make_fs(p->mkfs, dev, p->mount);
	}
	if (!DEV_ROOT || !DEV_ESP)
		fail("no / or /boot partition");

	/* unique IDs: labels are not unique when several cig disks are attached */
	char *U_ESP = fs_uuid(DEV_ESP), *U_ROOT = fs_uuid(DEV_ROOT);
	char *U_HOME = DEV_HOME ? fs_uuid(DEV_HOME) : NULL, *U_SWAP = DEV_SWAP ? fs_uuid(DEV_SWAP) : NULL;
	char *PU_ROOT;
	{
		char *d = xasprintf("/dev/%s", s->disk), *n = xasprintf("%d", N_ROOT);
		char *argv[] = { "sfdisk", "--part-uuid", d, n, NULL };
		PU_ROOT = capture(argv);
		free(d);
		free(n);
	}
	logf_("+ ids: esp=%s root=%s home=%s swap=%s root-partuuid=%s\n", U_ESP ? U_ESP : "",
	      U_ROOT ? U_ROOT : "", U_HOME ? U_HOME : "", U_SWAP ? U_SWAP : "", PU_ROOT ? PU_ROOT : "");
	if (!U_ESP || !U_ROOT || !PU_ROOT || !*PU_ROOT || (DEV_HOME && !U_HOME) || (DEV_SWAP && !U_SWAP))
		fail("could not read the partition IDs");

	/* ---- mounting, base layout ---- */
	step("Mounting");
	mkdirs(TARGET);
	RUN("mount", "-t", (char *)FS_ROOT, DEV_ROOT, TARGET);
	mkdirs(TARGET "/boot");
	mkdirs(TARGET "/home");
	RUN("mount", "-t", "vfat", DEV_ESP, TARGET "/boot");
	if (DEV_HOME)
		RUN("mount", "-t", (char *)FS_HOME, DEV_HOME, TARGET "/home");

	step("Base layout");
	{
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

		char *fstab = xasprintf(
			"# device                                   mount  type   options                                dump pass\n"
			"%-42s %-6s %-6s %-38s 0    1\n", xasprintf("UUID=%s", U_ROOT), "/", FS_ROOT, "defaults,noatime");
		if (DEV_HOME)
			fstab = xasprintf("%s%-42s %-6s %-6s %-38s 0    2\n", fstab, xasprintf("UUID=%s", U_HOME),
			                  "/home", FS_HOME, "defaults,noatime,nodev,nosuid");
		fstab = xasprintf("%s%-42s /boot  vfat   noauto,nodev,nosuid,noexec,umask=0077  0    0\n",
		                  fstab, xasprintf("UUID=%s", U_ESP));
		if (DEV_SWAP)
			fstab = xasprintf("%s%-42s %-6s %-6s %-38s 0    0\n", fstab, xasprintf("UUID=%s", U_SWAP),
			                  "none", "swap", "sw");
		fstab = xasprintf("%stmpfs                                      /tmp   tmpfs  "
		                  "nosuid,nodev,noexec,mode=1777          0    0\n", fstab);
		put_file(TARGET "/etc/fstab", fstab, 0644);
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
		if (s->lock_modules)
			put_file(TARGET "/etc/lock-modules", "", 0644);
		/* Layer 3: compiling gets its own filesystem (an image file, sparse, as large as the root
		 * filesystem may hold), which the policy exempts by its UUID: IMA cannot exempt a folder,
		 * and builds run programs nothing signed (rc.init mounts it, cig-base) */
		if (s->layer3) {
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
		/* the desktop that starts after logging in on tty1 (profile.d/cig-session.sh) */
		const struct comp *ses = session_comp(s);
		if (ses) {
			char *st = xasprintf("# The desktop started after logging in on tty1 (tty2 stays a console), by\n"
			                    "# /etc/profile.d/cig-session.sh: its command. Remove this file to turn it off.\n%s\n",
			                    ses->session);
			put_file(TARGET "/etc/cig/session", st, 0644);
			free(st);
		}
	}

	/* hardware choices for the builds below */
	RUN("cp", WORKDIR "/lsmod", TARGET "/etc/cig/lsmod.install");
	{
		char *list = xstrdup("");
		int count = 0;
		for (int i = 0; i < s->ndrv; i++) {
			if (!s->drvs[i].on)
				continue;
			char *copy = xstrdup(s->drvs[i].files), *sv = NULL;
			for (char *f = strtok_r(copy, " ", &sv); f; f = strtok_r(NULL, " ", &sv)) {
				char *needle = xasprintf("\n%s\n", f), *hay = xasprintf("\n%s", list);
				if (!strstr(hay, needle)) {
					char *longer = xasprintf("%s%s\n", list, f);
					free(list);
					list = longer;
					count++;
				}
				free(needle);
				free(hay);
			}
			free(copy);
		}
		put_file(TARGET "/etc/cig/firmware.list", list, 0644);
		logf_("firmware: %d file(s)\n", count);
	}

	/* ---- packages ---- */
	/* Everything is built on the target disk, in the new system's own /var/cig. Nothing
	 * is copied in bulk: cigbuild takes a source (or, for prebuilt, a package) from the
	 * install media only when a chosen package needs it (checked by smoke audit below). */
	/* a copy: CIG_VAR is set to the target below */
	const char *media_var = xstrdup(getenv("CIG_VAR") ? getenv("CIG_VAR") : "/var/cig");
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
	/* Layer 3: this machine's own signing key; the kernel compiled below trusts it alone */
	if (s->layer3) {
		step("Layer 3: making this machine's signing key");
		const char *key = TARGET "/etc/cig/ima/device.key";
		char *in = xasprintf("%s\n", s->l3pass);
		/* without a passphrase the lists end at the NULL, before the cipher and -pass */
		char *gen[] = { "openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:3072",
		                "-out", (char *)key, s->l3_mode == 2 ? NULL : "-aes-256-cbc", "-pass", "stdin", NULL };
		char *pub[] = { "openssl", "pkey", "-in", (char *)key, "-pubout", "-out", WORKDIR "/ima.pub",
		                s->l3_mode == 2 ? NULL : "-passin", "stdin", NULL };
		if (run_input(gen, in) != 0 || chmod(key, 0600) != 0 || run_input(pub, in) != 0)
			fail("Layer 3: the signing key could not be made");
		free(in);
		setenv("CIG_KERNEL_IMA_KEY", WORKDIR "/ima.pub", 1);
	}
	/* kernel and firmware are always made for this machine's selection */
	if (!s->generic_kernel) {
		char *f = cigbuild_pkgfile("linux", TARGET "/var/cig"), *root = xasprintf("PARTUUID=%s", PU_ROOT);
		unlink(f);
		step("Compiling the kernel for this machine (this takes a while)");
		setenv("CIG_KERNEL_PROFILE", "local", 1);
		setenv("CIG_KERNEL_LSMOD", WORKDIR "/lsmod", 1);
		setenv("CIG_ROOT", root, 1);
		setenv("CIG_KERNEL_IWD", comp_on(s, "iwd") ? "yes" : "no", 1);   /* its crypto interface */
		RUN(s->cigbuild, "build", "linux");
		unsetenv("CIG_KERNEL_IWD");
		unsetenv("CIG_KERNEL_PROFILE");
		unsetenv("CIG_KERNEL_LSMOD");
		unsetenv("CIG_ROOT");
		unsetenv("CIG_KERNEL_IMA_KEY");
		free(f);
		free(root);
	}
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
	if (!s->compile_pkgs)
		setenv("CIG_PKG_MIRROR", media_pkgs, 1);   /* only after kernel and firmware */

	step("Installing packages");
	setenv("SMOKE_ROOT", TARGET, 1);
	{
		char *all = xstrdup(s->base);
		for (int i = 0; i < s->ncomp; i++)
			if (s->comps[i].on)
				all = xasprintf("%s %s", all, s->comps[i].name);
		char *sv = NULL, *skipped = xstrdup("");
		size_t nbase = strlen(s->base);
		for (char *p = strtok_r(all, " ", &sv); p; p = strtok_r(NULL, " ", &sv)) {
			bool prebuilt = !s->compile_pkgs || !strcmp(p, "linux") || !strcmp(p, "linux-firmware");
			step("Installing packages: %s", p);
			if ((size_t)(p - all) < nbase) {   /* base packages: the system needs them */
				RUN(s->smoke, "add", prebuilt ? "-p" : "-c", "-y", p);
				continue;
			}
			/* an optional component that fails is skipped, never a failed install: builds
			 * can run for hours unattended (the final smoke audit still checks everything) */
			char *argv[] = { s->smoke, "add", prebuilt ? "-p" : "-c", "-y", p, NULL };
			if (run(argv) != 0) {
				logf_("    ! %s failed and was skipped\n", p);
				char *n = xasprintf("%s %s", skipped, p);
				free(skipped);
				skipped = n;
			}
		}
		if (*skipped)
			snprintf(s->warnings + strlen(s->warnings), sizeof(s->warnings) - strlen(s->warnings),
			         "Not installed (failed, see /var/log/cig-install.log):%s\n"
			         "Try again after the first boot: smoke add <name>\n", skipped);
		free(skipped);
	}
	unsetenv("CIG_SOURCE_MIRROR");
	unsetenv("CIG_PKG_MIRROR");

	/* packages from Alpine Linux (alpineui.c): checked against Alpine's signed index and
	 * unpacked into cig packages by cigbuild alpine, for the new system (its libraries decide
	 * what else is imported; the local recipes stay in its /var/cig/local), then installed.
	 * Optional like the components: one that fails is skipped */
	if (s->alpine && *s->alpine) {
		char *list = xstrdup(s->alpine), *sv = NULL, *skipped = xstrdup("");
		for (char *p = strtok_r(list, " ", &sv); p; p = strtok_r(NULL, " ", &sv)) {
			step("Packages from Alpine Linux: %s", p);
			char *n = xasprintf("alpine-%s", p);
			for (char *c = n; *c; c++)
				if (*c >= 'A' && *c <= 'Z')
					*c = (char)(*c - 'A' + 'a');
			char *imp[] = { s->cigbuild, "alpine", p, NULL }, *add[] = { s->smoke, "add", "-p", "-y", n, NULL };
			if (run(imp) != 0 || run(add) != 0) {
				logf_("    ! %s (Alpine) failed and was skipped\n", p);
				char *t = xasprintf("%s %s", skipped, p);
				free(skipped);
				skipped = t;
			}
			free(n);
		}
		if (*skipped)
			snprintf(s->warnings + strlen(s->warnings), sizeof(s->warnings) - strlen(s->warnings),
			         "Not installed from Alpine (see /var/log/cig-install.log):%s\n"
			         "Try again after the first boot: smoke add <name>\n", skipped);
		free(skipped);
		free(list);
	}

	/* build tools chosen: the medium's meson and Python (and what they need that the new system
	 * lacks) wait in its /var/cig/pkgs, not installed. smoke installs them for a build that needs
	 * them and removes them afterwards (remove_build_deps): the first such build need not
	 * compile Python. Not fatal: without them that build compiles them */
	bool build_tools = false;
	for (int i = 0; i < s->ncomp; i++)
		if (s->comps[i].on && !strcmp(s->comps[i].name, "build-tools"))
			build_tools = true;
	if (build_tools) {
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
	unsetenv("SMOKE_ROOT");

	/* later additions come from cig's package pool or are compiled (smoke add -p / -c): the
	 * medium's prebuilt packages are no longer kept on the new system (they were ~300 MiB). Its
	 * verified pool index stays in /var/cig/pool: an older one is refused from now on */
	RUN("sh", "-c", "rm -rf " TARGET "/var/cig/build/*");

	step("Running package setup inside the new system");
	RUN("mount", "--bind", "/dev", TARGET "/dev");
	{
		char *argv[] = { "mount", "-t", "devpts", "devpts", TARGET "/dev/pts", NULL };
		run(argv);
	}
	RUN("mount", "-t", "proc", "proc", TARGET "/proc");
	RUN("mount", "-t", "sysfs", "sysfs", TARGET "/sys");
	RUN("mount", "-t", "tmpfs", "tmpfs", TARGET "/run");
	{
		char *argv[] = { "env", "SMOKE_ROOT=" TARGET, s->smoke, "hooks", "--all", NULL };
		if (run(argv) != 0)
			logf_("    ! some package setup failed\n");
	}

	/* Layer 3: every installed program signed, then smoke signs what it installs from now on */
	if (s->layer3) {
		step("Layer 3: signing every installed program");
		char *in = xasprintf("%s\n", s->l3pass);
		char *argv[] = { "env", "SMOKE_ROOT=" TARGET, s->smoke, "sign", "--all", NULL };
		if (run_input(argv, in) != 0)
			fail("Layer 3: signing failed");
		free(in);
		put_file(TARGET "/etc/cig/ima/active",
		         "# Layer 3: smoke signs what it installs (src/smoke/ima.c). The kernel's policy:\n"
		         "# /etc/cig/ima/policy (rc.init).\n", 0644);
	}
	memset(s->l3pass, 0, sizeof(s->l3pass));

	step("UEFI boot entry");
	for (int i = 0; i < s->lay.n; i++)
		if (!strcmp(s->lay.p[i].mount, "/boot"))
			efi_boot_entry(s, &s->lay.p[i]);

	/* the new system must contain exactly what its inventory says, nothing more */
	step("Checking the new system (smoke audit)");
	RUN("env", "SMOKE_ROOT=" TARGET, s->smoke, "audit", "--quick");

	/* every user must be able to reach the system (a wrong umask once made /usr 0750) */
	{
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

	step("Users");
	RUN("chroot", TARGET, "adduser", "-D", "-s", "/bin/bash", "-h", xasprintf("/home/%s", s->user), s->user);
	{
		/* not "input": its members read every key typed on the machine (/dev/input/event*),
		 * and the compositors get their input through seatd */
		static const char *groups[] = { "wheel", "audio", "video", "users" };
		for (size_t i = 0; i < sizeof(groups) / sizeof(*groups); i++)
			RUN("chroot", TARGET, "addgroup", s->user, (char *)groups[i]);
		char *in = xasprintf("%s:%s\n", s->user, s->userpass);
		char *argv[] = { "chroot", TARGET, "chpasswd", "-c", "sha512", NULL };
		if (run_input(argv, in) != 0)
			fail("cannot set the user's password");
		memset(in, 0, strlen(in));
		free(in);
		if (!s->root_lock) {
			in = xasprintf("root:%s\n", s->rootpass);
			if (run_input(argv, in) != 0)
				fail("cannot set the root password");
			memset(in, 0, strlen(in));
			free(in);
		}
		char *ida[] = { "chroot", TARGET, "id", "-u", s->user, NULL }, *idg[] = { "chroot", TARGET, "id", "-g", s->user, NULL };
		char *uid = capture(ida), *gid = capture(idg);
		if (!uid || !gid)
			fail("cannot find the new user");
		char *home = xasprintf("%s/home/%s", TARGET, s->user), *own = xasprintf("%s:%s", uid, gid);
		RUN("chown", "-R", own, home);
		chmod(home, 0700);
	}

	step("Network");
	mkdirs(TARGET "/etc/service");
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
		RUN("ln", "-sfn", "/etc/sv/unbound", TARGET "/etc/service/unbound");
		put_file(TARGET "/etc/resolv.conf.static", "nameserver 127.0.0.1\nnameserver ::1\n", 0644);
		put_file(TARGET "/etc/resolv.conf", "nameserver 127.0.0.1\nnameserver ::1\n", 0644);
	}
	if (file_exists("/sys/class/net/eth0") && file_exists(TARGET "/etc/sv/udhcpc-eth0"))
		RUN("ln", "-sfn", "/etc/sv/udhcpc-eth0", TARGET "/etc/service/udhcpc-eth0");
	/* a phone's USB tethering: the new system uses it too */
	if (file_exists("/sys/class/net/usb0") && file_exists(TARGET "/etc/sv/udhcpc-usb0"))
		RUN("ln", "-sfn", "/etc/sv/udhcpc-usb0", TARGET "/etc/service/udhcpc-usb0");
	if (*used_if) {   /* the one the packages came through (a second card, a phone unplugged since) */
		char *sv = xasprintf("/etc/sv/udhcpc-%s", used_if), *in = xasprintf(TARGET "%s", sv);
		char *ln = xasprintf(TARGET "/etc/service/udhcpc-%s", used_if);
		if (file_exists(in))
			RUN("ln", "-sfn", sv, ln);
		else
			logf_("    ! no DHCP service for %s: the new system will not use it by itself\n", used_if);
		free(ln);
		free(in);
		free(sv);
	}
	/* iwd replaces wpa_supplicant (its setup switched that off): two would fight for the card */
	bool iwd = target_has("/usr/lib/iwd/iwd");
	if (file_exists("/sys/class/net/wlan0") && (iwd || target_has("/usr/sbin/wpa_supplicant")))
		RUN("ln", "-sfn", "/etc/sv/udhcpc-wlan0", TARGET "/etc/service/udhcpc-wlan0");
	if (iwd && *s->ssid && !iwd_network(s)) {
		logf_("    ! the WiFi network could not be set up\n");
		snprintf(s->warnings + strlen(s->warnings), sizeof(s->warnings) - strlen(s->warnings),
		         "The WiFi network \"%s\" could not be set up. After the first boot: iwctl\n", s->ssid);
	}
	/* a WiFi card and no network for it: said here, or the new system just seems to have no WiFi */
	if (!*s->ssid && file_exists("/sys/class/net/wlan0") && (iwd || target_has("/usr/sbin/wpa_supplicant")))
		snprintf(s->warnings + strlen(s->warnings), sizeof(s->warnings) - strlen(s->warnings),
		         "No WiFi network was chosen: the new system joins none by itself. After the first boot%s\n",
		         iwd ? ": iwctl" : ", as root:\n"
		               "  wpa_passphrase \"<network>\" >> /etc/wpa_supplicant/wpa_supplicant.conf\n"
		               "  (type the password, Enter), then: sv restart wpa_supplicant");
	if (file_exists("/sys/class/net/wlan0") && !iwd && target_has("/usr/sbin/wpa_supplicant")) {
		RUN("ln", "-sfn", "/etc/sv/wpa_supplicant", TARGET "/etc/service/wpa_supplicant");
		if (*s->ssid) {
			const char *conf = TARGET "/etc/wpa_supplicant/wpa_supplicant.conf";
			char *net = wifi_block(s, true);
			FILE *f = net ? fopen(conf, "a") : NULL;
			bool ok = f && chmod(conf, 0600) == 0;
			if (f) {
				fprintf(f, "\n%s", net);
				ok = fclose(f) == 0 && ok;
			}
			if (net) {
				memset(net, 0, strlen(net));
				free(net);
			}
			/* optional: a WiFi network that can't be set up is a warning, never a failed
			 * install (everything that boots the system is done by now) */
			if (!ok) {
				logf_("    ! the WiFi network could not be set up\n");
				snprintf(s->warnings + strlen(s->warnings), sizeof(s->warnings) - strlen(s->warnings),
				         "The WiFi network \"%s\" could not be set up. After the first boot, as root:\n"
				         "  wpa_passphrase \"<network>\" >> /etc/wpa_supplicant/wpa_supplicant.conf\n"
				         "  (type the password, Enter), then: sv restart wpa_supplicant\n", s->ssid);
			}
		}
	}

	step("Finishing");
	RUN("cp", (char *)LOG, TARGET "/var/log/cig-install.log");
	chmod(TARGET "/var/log/cig-install.log", 0600);
	sync();
	cleanup_mounts();
	run_tick = NULL;
}
