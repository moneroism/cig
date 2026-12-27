/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* started.h - which system of the boot menu the firmware starts now */
#ifndef STARTED_H
#define STARTED_H

#include <stddef.h>

/* conf: limine.conf; opt: a boot entry as efivarfs gives it; own: the PARTUUID of cig's ESP (boot():
 * in limine.conf). The name of the menu's entry for the same system, never the new cig, or NULL
 * (caller frees) */
char *started_entry(const char *conf, const unsigned char *opt, size_t n, const char *own);
/* the first entry that is not the new cig and, if there is one, on the disk with this partition table
 * (sfdisk's text, or NULL): when the firmware's entries say nothing (caller frees) */
char *started_guess(const char *conf, const char *table);

#endif
