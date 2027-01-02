/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* bootmenu.h - the boot menu's parts that bootentry.c and the test share */
#ifndef BOOTMENU_H
#define BOOTMENU_H

#include <stdbool.h>

#include "smoke.h"
#include "../lib/efi.h"

/* bootentry.c */
bool boot_partition(struct efi_part *p);
bool efi_has_entry(const char *desc);
/* the entry with this name for a file of this EFI partition: made (first: before all others) when it is
 * not there; one that is there stays in its place, or is moved to it (again). file NULL: removed */
bool boot_entry(const char *desc, const char *file, const struct efi_part *esp, bool first, bool again);

/* bootmenu.c */
void menu_scan(const char *dir, const char *where, bool own, struct strv *titles, struct strv *paths);
char *menu_text(const char *old, const struct strv *titles, const struct strv *paths, const char *entry);

#endif
