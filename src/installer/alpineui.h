/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* alpineui.h - packages from Alpine Linux in the installer (docs/alpine.md): chosen by a search
 * in Alpine's checked index; install.c imports and installs them after cig's own packages */
#ifndef ALPINEUI_H
#define ALPINEUI_H

#include <stdbool.h>

#include "state.h"

bool alpine_keys(const struct state *s);      /* a trusted Alpine key on this medium */
bool alpine_name_ok(const char *name);        /* what an Alpine package name may contain */
void alpine_screen(struct state *s);
char *alpine_value(const struct state *s);    /* for the main menu */

#endif
