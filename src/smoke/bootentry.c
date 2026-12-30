/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* bootentry.c - with rollback on, the kernel before the current one has an entry of its own in the
 * firmware's boot menu, for a new kernel that does not start. cig-kernel-install runs this while
 * the EFI partition is at /boot. Off again: the entry goes. Never fatal */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include "smoke.h"
#include "bootmenu.h"

/* the partition at /boot, from the kernel's own list of block devices */
bool boot_partition(struct efi_part *p)
{
	struct stat st, up;
	if (stat("/boot", &st) != 0 || stat("/", &up) != 0 || st.st_dev == up.st_dev)
		return false;
	char *dir = xasprintf("/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
	char *uf = xasprintf("%s/uevent", dir), *sf = xasprintf("%s/start", dir), *zf = xasprintf("%s/size", dir);
	char *bf = xasprintf("%s/../queue/logical_block_size", dir);
	char *u = read_file(uf), *s = read_file(sf), *z = read_file(zf), *b = read_file(bf);
	char *id = u ? strstr(u, "PARTUUID=") : NULL, *nr = u ? strstr(u, "PARTN=") : NULL;
	unsigned long long block = b ? strtoull(b, NULL, 10) / 512 : 0;   /* start and size count 512 bytes */
	bool ok = id && nr && s && z && block && efi_guid_bytes(id + strlen("PARTUUID="), p->guid);
	if (ok) {
		p->num = (unsigned)strtoul(nr + strlen("PARTN="), NULL, 10);
		p->start = strtoull(s, NULL, 10) / block;
		p->size = strtoull(z, NULL, 10) / block;
	}
	free(dir); free(uf); free(sf); free(zf); free(bf); free(u); free(s); free(z); free(b);
	return ok;
}

#define FIRST (-2)
/* BootOrder with num right after another entry (at the end, if that is not in it), FIRST, or without it */
static bool order(int num, int after, bool in)
{
	unsigned char old[516], out[520];
	size_t n = efi_read("BootOrder", old, sizeof(old)), k = 4;
	bool done = in && after == FIRST;
	if (n < 4 || n % 2 || n == sizeof(old))
		return false;
	memcpy(out, old, 4);
	if (done) {
		out[k++] = num & 0xff;
		out[k++] = (num >> 8) & 0xff;
	}
	for (size_t i = 4; i + 1 < n; i += 2) {
		int e = old[i] | old[i + 1] << 8;
		if (e == num)
			continue;
		out[k++] = old[i];
		out[k++] = old[i + 1];
		if (in && !done && e == after) {
			out[k++] = num & 0xff;
			out[k++] = (num >> 8) & 0xff;
			done = true;
		}
	}
	if (in && !done) {
		out[k++] = num & 0xff;
		out[k++] = (num >> 8) & 0xff;
	}
	return efi_write("BootOrder", out, k);
}

static bool in_order(int num)
{
	unsigned char o[516];
	size_t n = efi_read("BootOrder", o, sizeof(o));
	for (size_t i = 4; i + 1 < n; i += 2)
		if ((o[i] | o[i + 1] << 8) == num)
			return true;
	return false;
}

/* the firmware's variables can be read and written (mounted here when they are not: *mounted) */
static bool efivars_on(bool *mounted)
{
	*mounted = false;
	if (exists(EFIVARS "/BootOrder-" EFI_GLOBAL))
		return true;
	/* it fails with a kernel without efivarfs, or when its modules are already replaced */
	*mounted = is_real_dir(EFIVARS) && mount("efivarfs", EFIVARS, "efivarfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) == 0;
	return *mounted;
}

/* the number of the entry with this name (and for this partition, if one is given), -1: none */
static int find_entry(const char *desc, const unsigned char *part)
{
	for (int i = 0; i < 0x1000; i++) {
		unsigned char buf[1024], guid[16];
		char name[16];
		snprintf(name, sizeof(name), "Boot%04X", (unsigned)i);
		size_t n = efi_read(name, buf, sizeof(buf));
		if (n && efi_is_entry(buf, n, desc, guid) && (!part || !memcmp(guid, part, 16)))
			return i;
	}
	return -1;
}

bool efi_has_entry(const char *desc)
{
	bool mounted, has = efivars_on(&mounted) && find_entry(desc, NULL) >= 0;
	if (mounted)
		umount(EFIVARS);
	return has;
}

bool boot_entry(const char *desc, const char *file, const struct efi_part *esp, bool first, bool again)
{
	bool mounted, ok = false;
	if (!efivars_on(&mounted))
		return !file;
	int have = find_entry(desc, esp->guid);
	if (file && have < 0 && (have = efi_free_number()) >= 0) {
		unsigned char buf[512];
		char name[16];
		size_t n = efi_load_option(desc, file, esp, buf);
		snprintf(name, sizeof(name), "Boot%04X", (unsigned)have);
		ok = efi_write(name, buf, n) && order(have, first ? FIRST : find_entry(EFI_MAIN, esp->guid), true);
	} else if (!file && have >= 0) {
		char *v = xasprintf(EFIVARS "/Boot%04X-" EFI_GLOBAL, (unsigned)have);
		ok = order(have, -1, false) && unlink(v) == 0;
		free(v);
	} else {
		ok = !file || (have >= 0 && ((!again && in_order(have)) || order(have, first ? FIRST : find_entry(EFI_MAIN, esp->guid), true)));
	}
	if (mounted)
		umount(EFIVARS);
	return ok;
}

int previous_kernel_entry(void)
{
	struct efi_part esp = { 0 };
	bool want = rollback_on() && is_file("/boot/EFI/cig/vmlinuz-old.efi"), mounted;

	if (*ROOT || !is_real_dir(EFIVARS))   /* not a UEFI system: there is no menu */
		return 0;
	if (!boot_partition(&esp)) {
		if (want)
			warn("no boot entry for the previous kernel: /boot is not a partition of its own");
		return 0;
	}
	if (!efivars_on(&mounted)) {
		if (want)
			warn("no boot entry for the previous kernel: this kernel cannot show the firmware's settings (efivarfs)");
		return 0;
	}
	bool had = find_entry(EFI_PREVIOUS, esp.guid) >= 0;
	if (!boot_entry(EFI_PREVIOUS, want ? "\\EFI\\cig\\vmlinuz-old.efi" : NULL, &esp, false, false) && want)
		warn("the firmware did not accept a boot entry for the previous kernel (EFI/cig/vmlinuz-old.efi)");
	else if (want && !had)
		info("the previous kernel is in the firmware's boot menu: \"" EFI_PREVIOUS "\"");
	if (mounted)
		umount(EFIVARS);
	return 0;
}
