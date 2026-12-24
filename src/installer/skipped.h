/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* skipped.h - important steps that were skipped: asked about once, listed before installing */
#ifndef CIG_SKIPPED_H
#define CIG_SKIPPED_H

#include "state.h"

/* the main menu's sections, and the WiFi question before them */
enum section { SEC_DISK, SEC_IDENTITY, SEC_COMPONENTS, SEC_ALPINE, SEC_HARDWARE, SEC_SECURITY, SEC_BUILD,
               SEC_LIBRE, SEC_WIFI };

/* a section was left: with Esc, or after its last question */
void skipped_left(struct state *s, enum section sec, bool esc);
/* what is open there and was not accepted yet, as text (malloc); NULL: nothing to ask */
char *skipped_ask(struct state *s, enum section sec);
/* "continue anyway": not asked again, unless it is done in between and then undone */
void skipped_accept(struct state *s, enum section sec);
/* everything that is open, accepted or not, one line each with the prefix (malloc, may be "") */
char *skipped_list(struct state *s, const char *prefix);

#endif
