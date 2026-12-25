/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * box.h - pledge -B: a program in a home folder of its own (box.c, docs/box.md) */
#ifndef BOX_H
#define BOX_H

#include <stddef.h>

#ifndef BOX_SETTINGS
#define BOX_SETTINGS "/etc/box"
#endif
#define BOX_FOLDER ".boxes"        /* in the real home */
#define BOX_ENV "CIG_BOX"          /* set in a box: its name */

/* sets up the box name (environment, folders, unveils; the caller commits them). on: what holds
 * when /etc/box says nothing. args: the program's arguments, NULL at the end.
 * 1: do it; 0: no box (turned off, root, already in one); -1: err says why */
int box_enter(const char *name, int on, char **args, char *err, size_t esize);
int box_names(char **args);

#endif
