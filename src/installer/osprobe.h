/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* osprobe.h - which systems are on a disk, found by looking at its partitions read-only */
#ifndef OSPROBE_H
#define OSPROBE_H

#include <stdbool.h>
#include <stddef.h>

#include "disk.h"

/* fills os, other_loader and lone_loader of every existing partition; dir: an empty folder of
 * its own to mount them at, one after the other. Nothing on the disk is changed */
void probe_layout(struct layout *l, const char *dir);
/* the systems on the disk, "Windows, Void Linux" ("" = none found; caller frees) */
char *probe_summary(const struct layout *l);
/* the time zone of a system on the disk (its name in os), NULL: none found. Only text from there: check it */
const char *probe_zone(const struct layout *l, char *os, size_t n);
/* another system than cig is on it (or starts from it) */
bool probe_others(const struct layout *l);

/* for the tests: an ESP's folder, and a system's name from its os-release text */
void probe_esp(const char *dir, struct part *p);
bool probe_release(const char *text, char *out, size_t n);
void probe_localtime(const char *dir, const char *path, char *out, size_t n);

#endif
