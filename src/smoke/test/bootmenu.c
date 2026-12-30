/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* bootmenu.c - the boot menu from made-up EFI partitions: bootmenu <empty folder>. Run by bootmenu.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../bootmenu.h"

const char *ROOT = "", *PKGROOT = "", *INV = "", *CIG_VAR = "", *CIG_REPO = "", *CIGBUILD = "";
bool ask_yn(const char *q, bool def) { return def; }
bool rollback_on(void) { return false; }
static int bad;

static void file(const char *base, const char *path)
{
	char *f = xasprintf("%s/%s", base, path), *d = dir_name(f);
	mkdir_p(d);
	write_file(f, "x");
	free(d);
	free(f);
}

static void is(const char *what, const char *got, const char *want)
{
	if (got ? !want || strcmp(got, want) : want != NULL) {
		printf("FAIL %s: got\n%s\nwanted\n%s\n", what, got ? got : "(nothing)", want ? want : "(nothing)");
		bad++;
	}
}

static void scan(const char *what, const char *dir, bool own, const char *want)
{
	struct strv t = { 0 }, p = { 0 };
	menu_scan(dir, own ? "boot()" : "guid(G)", own, &t, &p);
	char *out = xstrdup("");
	for (size_t i = 0; i < t.n; i++) {
		char *n = xasprintf("%s%s|%s\n", out, t.v[i], p.v[i]);
		free(out);
		out = n;
	}
	is(what, out, want);
	free(out);
	sv_free(&t);
	sv_free(&p);
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;
	char *a = xasprintf("%s/a", argv[1]), *b = xasprintf("%s/b", argv[1]), *c = xasprintf("%s/c", argv[1]), *d = xasprintf("%s/d", argv[1]);
	mkdir_p(d);
	scan("an empty partition", d, false, "");
	/* names in any case, given back as they are on the disk; tools and firmware updates are no systems */
	file(a, "efi/Microsoft/BOOT/BootMgfw.EFI");
	file(a, "efi/Boot/bootx64.efi");
	file(a, "efi/fedora/shimx64.efi");
	file(a, "efi/fedora/grubx64.efi");
	file(a, "efi/systemd/systemd-bootx64.efi");
	file(a, "efi/HP/fwupdx64.efi");
	file(a, "efi/empty/readme.txt");
	scan("Windows and two Linuxes", a, false, "Windows|guid(G):/efi/Microsoft/BOOT/BootMgfw.EFI\nFedora|guid(G):/efi/fedora/shimx64.efi\n"
	     "Linux (systemd-boot)|guid(G):/efi/systemd/systemd-bootx64.efi\n");
	/* only the fallback file; and another cig */
	file(b, "EFI/BOOT/BOOTX64.EFI");
	scan("only the fallback file", b, false, "Another system|guid(G):/EFI/BOOT/BOOTX64.EFI\n");
	file(b, "EFI/cig/vmlinuz-old.efi");
	scan("another cig", b, false, "Another cig|guid(G):/EFI/BOOT/BOOTX64.EFI\n");
	/* cig's own partition, shared; names that would be lines or options of limine.conf are left out */
	file(c, "EFI/BOOT/BOOTX64.EFI");
	file(c, "EFI/cig/limine.efi");
	file(c, "EFI/limine/BOOTX64.EFI");
	file(c, "EFI/x\n    path: evil/grubx64.efi");
	file(c, "EFI/${ARCH}/grubx64.efi");
	file(c, "EFI/a#b/grubx64.efi");
	scan("cig's own, shared", c, true, "Limine|boot():/EFI/limine/BOOTX64.EFI\n");

	struct strv t = { 0 }, p = { 0 };
	sv_push(&t, "cig");
	sv_push(&p, "boot():/EFI/BOOT/BOOTX64.EFI");
	sv_push(&t, "Windows");
	sv_push(&p, "guid(G):/EFI/Microsoft/Boot/bootmgfw.efi");
	char *one = menu_text(NULL, &t, &p, NULL);
	if (!strstr(one, "\ndefault_entry: cig\n") || !strstr(one, "\n/Windows\n    protocol: efi\n    path: guid(G):/EFI/Microsoft/Boot/bootmgfw.efi\n")) {
		printf("FAIL a new file:\n%s", one);
		bad++;
	}
	char *again = menu_text(one, &t, &p, NULL);
	is("written twice is the same", again, one);
	/* changed by hand: before, between and after the marks */
	char *w = strstr(one, "/Windows\n"), *hand = xasprintf("# mine\n%.*s/Games\n%s/My own\n    protocol: efi\n    path: boot():/x.efi\n",
	                                                         (int)(w - one), one, w + strlen("/Windows\n"));
	again = menu_text(hand, &t, &p, NULL);
	is("a changed name, lines before and an entry after stay", again, hand);
	/* encrypted: the firmware starts it; the name stays from then on too */
	char *lock = menu_text(one, &t, &p, EFI_WINDOWS);
	if (!strstr(lock, "/Windows\n    protocol: efi_boot_entry\n    entry: Windows Boot Manager\n") || strstr(lock, "bootmgfw")) {
		printf("FAIL an encrypted Windows:\n%s", lock);
		bad++;
	}
	w = strstr(lock, "/Windows\n");
	hand = xasprintf("%.*s/Work\n%s", (int)(w - lock), lock, w + strlen("/Windows\n"));
	is("its changed name stays", menu_text(hand, &t, &p, EFI_WINDOWS), hand);
	/* BitLocker switched off and on: the changed name goes along */
	char *open_ = menu_text(hand, &t, &p, NULL);
	if (!strstr(open_, "/Work\n    protocol: efi\n    path: guid(G):")) {
		printf("FAIL a changed name after BitLocker was switched off:\n%s", open_);
		bad++;
	}
	is("and back", menu_text(open_, &t, &p, EFI_WINDOWS), hand);
	is("a file without the marks is the user's", menu_text("timeout: 3\n/cig\n", &t, &p, NULL), NULL);
	printf("boot menu: %s\n", bad ? "FAILED" : "all checks pass");
	return bad != 0;
}
