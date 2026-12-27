/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* started_test.c - which menu entry a firmware's boot entry stands for; damaged ones stand for none */
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../efi/efi.h"
#include "../started.h"
#include "../sys.h"

char *xasprintf(const char *fmt, ...)
{
	va_list ap;
	char *s = NULL;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0)
		exit(1);
	va_end(ap);
	return s;
}
char *xstrdup(const char *s) { return xasprintf("%s", s); }

#define A "743f08d4-4970-498d-92c6-2cca26fc8b7b"   /* Windows and Ubuntu */
#define B "4ef8893f-a313-4b77-b0aa-17cc38408767"   /* another cig, another disk */
#define C "00112233-4455-6677-8899-aabbccddeeff"   /* cig's own, a Debian on it too */
#define N "ffffffff-4455-6677-8899-aabbccddeeff"   /* in no menu */

static const char conf[] =
	"timeout: 5\ndefault_entry: cig\n\n/cig\n    protocol: efi\n    path: boot():/EFI/BOOT/BOOTX64.EFI\n"
	"/cig, the kernel before this one\n    protocol: efi\n    path: boot():/EFI/cig/vmlinuz-old.efi\n"
	"/Debian\n    protocol: efi\n    path: boot():/EFI/debian/shimx64.efi\n"
	"/Another cig\n    protocol: efi\n    path: guid(" B "):/EFI/BOOT/BOOTX64.EFI\n"
	"/My Ubuntu\n    protocol: efi\n    path: guid(" A "):/EFI/ubuntu/shimx64.efi\n"
	"/Windows\n    protocol: efi\n    path: guid(" A "):/EFI/Microsoft/Boot/bootmgfw.efi\n";
static const char locked[] =
	"/cig\n    path: boot():/EFI/BOOT/BOOTX64.EFI\n/Windows\n    protocol: efi_boot_entry\n    entry: Windows Boot Manager\n";

static int bad;

static size_t option(const char *desc, const char *guid, const char *file, unsigned char *out)
{
	struct efi_part p = { .num = 1, .start = 2048, .size = 1 << 20 };
	efi_guid_bytes(guid, p.guid);
	return efi_load_option(desc, file, &p, out);
}

static void check(const char *what, char *got, const char *want)
{
	if (!got != !want || (got && strcmp(got, want)))
		bad = 1, printf("FAIL %s: %s, not %s\n", what, got ? got : "none", want ? want : "none");
	free(got);
}

static void is(const char *in, const char *desc, const char *guid, const char *file, const char *want)
{
	unsigned char b[1024];
	size_t n = option(desc, guid, file, b);
	check(desc, started_entry(in, b, n, C), want);
}

int main(void)
{
	is(conf, "Windows Boot Manager", A, "\\EFI\\MICROSOFT\\BOOT\\BOOTMGFW.EFI", "Windows");
	is(conf, "ubuntu", A, "\\EFI\\ubuntu\\shimx64.efi", "My Ubuntu");
	is(conf, "ubuntu without shim", A, "\\EFI\\ubuntu\\grubx64.efi", "My Ubuntu");
	is(conf, "a system the menu has not", A, "\\EFI\\arch\\grubx64.efi", NULL);
	is(conf, "cig on the other disk", B, "\\EFI\\BOOT\\BOOTX64.EFI", "Another cig");
	is(conf, "its menu", B, "\\EFI\\cig\\limine.efi", NULL);
	is(conf, "debian next to cig", C, "\\EFI\\debian\\grubx64.efi", "Debian");
	is(conf, "the new cig's menu", C, "\\EFI\\cig\\limine.efi", NULL);
	is(conf, "the shared ESP's own file, now cig's", C, "\\EFI\\BOOT\\BOOTX64.EFI", "Debian");
	is(conf, "a partition alone", A, "", "My Ubuntu");
	is(conf, "a disk that is not here", N, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi", NULL);
	is(locked, "Windows Boot Manager", A, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi", "Windows");
	is(locked, "ubuntu", A, "\\EFI\\ubuntu\\shimx64.efi", NULL);
	is("", "nothing", A, "\\EFI\\ubuntu\\shimx64.efi", NULL);

	unsigned char b[1024], c[1024];
	size_t n = option("ubuntu", A, "\\EFI\\ubuntu\\shimx64.efi", b);
	memcpy(c, b, n);
	c[4] = 0;
	check("an entry that is off", started_entry(conf, c, n, C), NULL);
	/* cut short anywhere, or with any byte changed: read within its bounds (the sanitizers and a buffer of
	 * just that size), and only a name of the menu comes out */
	for (size_t i = 0; i <= n; i++) {
		unsigned char *cut = malloc(i ? i : 1);
		memcpy(cut, b, i);
		free(started_entry(conf, cut, i, C));
		free(cut);
	}
	for (size_t i = 0; i < n; i++)
		for (int v = 0; v < 256; v += 15) {
			memcpy(c, b, n);
			c[i] = (unsigned char)v;
			char *g = started_entry(conf, c, n, C);
			char *line = g ? xasprintf("\n/%s\n", g) : NULL;
			if (line && !strstr(conf, line))
				bad = 1, printf("FAIL byte %zu = %d: %s\n", i, v, g);
			free(line);
			free(g);
		}

	check("guess: on this disk", started_guess(conf, "/dev/sda1 : uuid=743F08D4-4970-498D-92C6-2CCA26FC8B7B"), "Debian");
	const char *late = strstr(conf, "/Another cig");
	check("guess: on this disk, after another disk's", started_guess(late, "uuid=743F08D4-4970-498D-92C6-2CCA26FC8B7B"), "My Ubuntu");
	check("guess: nothing known", started_guess(late, NULL), "Another cig");
	check("guess: only cig", started_guess("/cig\n    path: boot():/EFI/BOOT/BOOTX64.EFI\n", NULL), NULL);
	if (!bad)
		puts("the system that starts now: found by the firmware's entry, damaged entries stand for none");
	return bad;
}
