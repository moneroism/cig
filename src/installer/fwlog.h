/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* fwlog.h - which firmware files each driver loaded, from the kernel's log */
#ifndef FWLOG_H
#define FWLOG_H

#include "sys.h"

/* is word one of the space-separated words of list? */
bool word_in(const char *list, const char *word);

/* the drivers' files reduced to those the log says were loaded ("<driver> <device>: Loaded FW:
 * <name>, sha256: ..."). A loaded file no module names goes to the driver that loaded it:
 * iwlwifi names only the newest version it could use and loads an older one, and some drivers
 * name nothing. module_of(driver) returns its module's name (malloc) or NULL. Drivers may be
 * added to *dv (*n). log without such lines (or NULL): unknown, every driver keeps its list */
void fwlog_keep(struct drv **dv, int *n, const char *log, char *(*module_of)(const char *driver));

#endif
