/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* alpineui.h - packages from Alpine Linux in the installer (docs/alpine.md): chosen from
 * well-known ones or from Alpine's checked index; install.c imports and installs them after cig's own packages */
#ifndef ALPINEUI_H
#define ALPINEUI_H

#include <stdbool.h>

#include "state.h"

bool alpine_keys(const struct state *s);      /* a trusted Alpine key on this medium */
bool alpine_name_ok(const char *name);        /* what an Alpine package name may contain */
struct program { char *group, *name, *desc; };
int alpine_popular(const struct state *s, struct program **out);   /* well-known ones, by category */
int alpine_all(const struct state *s, struct program **out);       /* everything: fetched once; -1: not to be had */
bool alpine_chosen(const struct state *s, const char *name);
void alpine_choose(struct state *s, const char *name, bool on);
char *alpine_value(const struct state *s);    /* for the main menu */

#endif
