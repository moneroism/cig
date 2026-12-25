/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * learn.h - pledge -L (learn.c) and the profiles in /etc/pledge (profile.c). */
#ifndef LEARN_H
#define LEARN_H

#include <stddef.h>
#include <stdint.h>

/* runs cmd (exe: its file) handing every call outside stdio to us, inside the ceiling within
 * (promise bits: others fail with EPERM) and the unveils already given (unveiled: commit them
 * in the child); reports the promises (and
 * the paths, when its memory is readable) and writes them as a profile to out ("-": stdout).
 * user (root only): the program runs as that user, root reads its memory for the paths.
 * Returns the program's exit status, -1 when learning could not start. */
int pledge_learn(const char *exe, char **cmd, int dynamic, const char *preload, const char *out,
                 const char *user, uint64_t within, int unveiled);

#ifndef PLEDGE_PROFILES
#define PLEDGE_PROFILES "/etc/pledge"
/* pledge -U (root): links in /etc/pledge/bin for every program a profile may apply to (all of
 * /usr/bin the default takes, and each profile of its own); stale ones removed */
int profile_links(const char *pledge_bin, int verbose);

#endif

/* /etc/pledge/<name>: its promises (into promises), unveil lines (applied with unveil()), the
 * program to start (into program) and noauto. Returns the number of unveils, -1 on an error
 * (message in err), -2 when no profile applies (none of its own, no default, or skipped). The
 * program line, if any, goes into program. */
int profile_load(const char *name, char *promises, size_t psize, char *program, int *noauto,
                 char *err, size_t esize);
/* only root can change path: 0, else -1 (err) */
int profile_roots(const char *path, char *err, size_t esize);
/* no own profile and setuid (or with capabilities): the default one is not applied */
int profile_exempt(const char *name, const char *exe);

/* pledge -U (root): links in /etc/pledge/bin for every program a profile may apply to (all of
 * /usr/bin the default takes, and each profile of its own); stale ones removed */
int profile_links(const char *pledge_bin, int verbose);

#endif
