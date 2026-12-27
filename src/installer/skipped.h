/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* skipped.h - steps that were skipped. Required ones (disk, user, time zone) cannot be: the installer stays with
 * them. Other important ones are asked about once and listed before installing */
#ifndef CIG_SKIPPED_H
#define CIG_SKIPPED_H

#include "state.h"

/* the main menu's sections, and the WiFi question before them */
enum section { SEC_DISK, SEC_IDENTITY, SEC_TIME, SEC_COMPONENTS, SEC_ALPINE, SEC_HARDWARE, SEC_SECURITY, SEC_BUILD,
               SEC_LIBRE, SEC_WIFI };

/* a section was left: with Esc, or after its last question */
void skipped_left(struct state *s, enum section sec, bool esc);
/* a required step that is not done: what is missing; NULL: done, or not a required one */
const char *skipped_required(const struct state *s, enum section sec);
/* what is open there and was not accepted yet, as text (malloc); NULL: nothing to ask */
char *skipped_ask(struct state *s, enum section sec);
/* "continue anyway": not asked again, unless it is done in between and then undone */
void skipped_accept(struct state *s, enum section sec);
/* everything that is open, accepted or not, one line each with the prefix (malloc, may be "") */
char *skipped_list(struct state *s, const char *prefix);

#endif
