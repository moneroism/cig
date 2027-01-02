/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* efi.h - UEFI boot entries through efivarfs, as efibootmgr writes them (the installer: "cig";
 * smoke: "cig previous kernel") */
#ifndef CIG_EFI_H
#define CIG_EFI_H

#include <stdbool.h>
#include <stddef.h>

#define EFI_GLOBAL "8be4df61-93ca-11d2-aa0d-00e098032b8c"
#define EFIVARS "/sys/firmware/efi/efivars"
#define EFI_MAIN "cig"
#define EFI_PREVIOUS "cig previous kernel"
#define EFI_MENU "cig boot menu"         /* the package limine (src/smoke/bootmenu.c) */
#define EFI_WINDOWS "Windows Boot Manager"

struct efi_part {               /* the EFI partition: start and size in the disk's sectors */
	unsigned num;
	unsigned long long start, size;
	unsigned char guid[16];
};

void efi_guid_text(const unsigned char b[16], char out[37]);
bool efi_guid_bytes(const char *g, unsigned char out[16]);
/* a Boot#### variable, attributes first; returns its length. out: 512 bytes */
size_t efi_load_option(const char *desc, const char *file, const struct efi_part *esp, unsigned char *out);
/* does this variable (n bytes, attributes first) have this description, and which partition? */
bool efi_is_entry(const unsigned char *buf, size_t n, const char *desc, unsigned char guid[16]);
size_t efi_read(const char *name, unsigned char *buf, size_t size);   /* 0: not there */
bool efi_write(const char *name, const unsigned char *data, size_t len);
int efi_free_number(void);      /* an unused Boot####, -1: none */

#endif
