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
#include "../efi/efi.h"

/* the partition at /boot, from the kernel's own list of block devices */
static bool boot_partition(struct efi_part *p)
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

/* BootOrder with num right after the main entry (at the end, if that is not in it) or without it */
static bool order(int num, int after, bool in)
{
	unsigned char old[516], out[520];
	size_t n = efi_read("BootOrder", old, sizeof(old)), k = 4;
	bool done = false;
	if (n < 4 || n % 2 || n == sizeof(old))
		return false;
	memcpy(out, old, 4);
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

int previous_kernel_entry(void)
{
	struct efi_part esp = { 0 };
	bool want = rollback_on() && is_file("/boot/EFI/cig/vmlinuz-old.efi"), mounted = false;
	int have = -1, first = -1;
	char name[16];

	if (*ROOT || !is_real_dir(EFIVARS))   /* not a UEFI system: there is no menu */
		return 0;
	if (!boot_partition(&esp)) {
		if (want)
			warn("no boot entry for the previous kernel: /boot is not a partition of its own");
		return 0;
	}
	if (!exists(EFIVARS "/BootOrder-" EFI_GLOBAL)) {
		if (mount("efivarfs", EFIVARS, "efivarfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) != 0) {
			/* a kernel without efivarfs, or its modules are already replaced */
			if (want)
				warn("no boot entry for the previous kernel: this kernel cannot show the firmware's settings (efivarfs)");
			return 0;
		}
		mounted = true;
	}
	for (int i = 0; i < 0x1000; i++) {
		unsigned char buf[512], guid[16];
		snprintf(name, sizeof(name), "Boot%04X", (unsigned)i);
		size_t n = efi_read(name, buf, sizeof(buf));
		if (!n)
			continue;
		if (efi_is_entry(buf, n, EFI_MAIN, guid) && !memcmp(guid, esp.guid, 16))
			first = i;
		if (efi_is_entry(buf, n, EFI_PREVIOUS, guid) && !memcmp(guid, esp.guid, 16))
			have = i;
	}
	if (want && have < 0 && (have = efi_free_number()) >= 0) {
		unsigned char buf[512];
		size_t n = efi_load_option(EFI_PREVIOUS, "\\EFI\\cig\\vmlinuz-old.efi", &esp, buf);
		snprintf(name, sizeof(name), "Boot%04X", (unsigned)have);
		if (!efi_write(name, buf, n) || !order(have, first, true))
			warn("the firmware did not accept a boot entry for the previous kernel (EFI/cig/vmlinuz-old.efi)");
		else
			info("the previous kernel is in the firmware's boot menu: \"" EFI_PREVIOUS "\"");
	} else if (!want && have >= 0) {
		char *v = xasprintf(EFIVARS "/Boot%04X-" EFI_GLOBAL, (unsigned)have);
		if (order(have, -1, false))
			unlink(v);
		free(v);
	}
	if (mounted)
		umount(EFIVARS);
	return 0;
}
