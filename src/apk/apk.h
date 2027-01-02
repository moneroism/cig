/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* apk.h - Alpine's package list, for smoke's search and the installer: an APKINDEX as cigbuild alpine
 * fetched and checked it (lib/alpine.sh) */
#ifndef APK_H
#define APK_H

#include <stdbool.h>

struct apk {
	char *name, *version, *what;   /* into the text */
	long size;                           /* installed, in bytes; -1: not known */
};

/* the next record with a name; *text (changed: cut into its parts) moves behind it. false: no more */
bool apk_next(char **text, struct apk *a);
/* a part of another package (documentation, headers, completions, ...): cig offers none of them */
bool apk_part(const char *name);
/* "1.5 MiB", "12 KiB", "": not known (malloc) */
char *apk_size(long size);

#endif
