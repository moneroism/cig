/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* mem.h - memory and strings for smoke, the installer and the libre-meter: without memory the program
 * says so and ends, so no caller has to check */
#ifndef MEM_H
#define MEM_H

#include <stddef.h>

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void xappend(char **s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));   /* more text behind *s (NULL: none yet) */

#endif
