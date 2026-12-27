/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* t_menu.c - smoke's part of limine.conf (menu_text in src/smoke/bootmenu.c): the file may have been
 * changed by hand, or by anything that writes to the EFI partition */
#include "../../src/smoke/bootmenu.c"
#include "fuzz.h"

/* smoke's root (main.c): a folder that does not exist, so nothing on the host is read or written */
const char *ROOT = "/nonexistent-cig-fuzz", *PKGROOT = "/nonexistent-cig-fuzz/usr/pkg",
           *INV = "/nonexistent-cig-fuzz/usr/pkg/INVENTORY", *CIG_VAR = "/nonexistent-cig-fuzz/var",
           *CIG_REPO = "/nonexistent-cig-fuzz/repo", *CIGBUILD = "/nonexistent-cig-fuzz/cigbuild";

/* main.c's questions: nobody answers them here */
bool ask_yn(const char *q, bool def)
{
	(void)q;
	return def;
}

const char *fuzz_dict[] = { BEGIN, END, HEAD, "/cig\n", "/Windows\n", "    path: boot():/EFI/BOOT/BOOTX64.EFI\n", "    protocol: efi\n",
	"    path: guid(x):/EFI/ubuntu/shimx64.efi\n", "    entry: Windows Boot Manager\n", "/", "\n", " ", "\t", NULL };
size_t fuzz_max_len = 8192;

void fuzz_one(const uint8_t *data, size_t len)
{
	char *names[] = { "cig", "Windows", "Ubuntu" }, *where[] = { "boot():/EFI/BOOT/BOOTX64.EFI", "guid(y):/w", "guid(x):/EFI/ubuntu/shimx64.efi" };
	struct strv t = { 0 }, p = { 0 };
	char *old = malloc(len + 1);
	memcpy(old, data, len);
	old[len] = '\0';
	for (int i = 0; i < 3; i++) {
		sv_push(&t, names[i]);
		sv_push(&p, where[i]);
	}
	char *one = menu_text(old, &t, &p, len % 2 ? "Windows Boot Manager" : NULL);
	if (one) {   /* written again it stays the same: nothing grows with every kernel */
		char *two = menu_text(one, &t, &p, len % 2 ? "Windows Boot Manager" : NULL);
		if (!two || strcmp(one, two))
			abort();
		free(two);
	}
	free(one);
	free(old);
	sv_free(&t);
	sv_free(&p);
}
