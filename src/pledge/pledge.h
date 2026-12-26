/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * pledge.h - OpenBSD's pledge(2) and unveil(2) on Linux, as far as Linux allows: promises become
 * a seccomp filter, unveiled paths a Landlock ruleset. The differences: docs/pledge.md. */
#ifndef PLEDGE_H
#define PLEDGE_H

#include <stdint.h>

/* OpenBSD's calls. pledge(): execpromises must be NULL (a Linux filter stays after exec).
 * unveil(): collected; they take effect with unveil(NULL, NULL) or the next pledge(). */
int pledge(const char *promises, const char *execpromises);
int unveil(const char *path, const char *permissions);

/* for the pledge command and pledge.so */
enum {
    P_STDIO, P_RPATH, P_WPATH, P_CPATH, P_DPATH, P_TMPPATH, P_INET, P_UNIX, P_DNS, P_GETPW,
    P_PROC, P_EXEC, P_ID, P_TTY, P_FATTR, P_CHOWN, P_FLOCK, P_PROT_EXEC, P_SETTIME, P_UNVEIL,
    P_ERROR,
    /* OpenBSD's names with their Linux meaning (route, wroute, bpf, drm); vt and sandbox are Linux's own */
    P_ROUTE, P_WROUTE, P_BPF, P_DRM, P_VT, P_SANDBOX,
    /* internal, never named in promises */
    P_LOADER,     /* a dynamic program's loader: read-only opens, mapping libraries */
    P_SECCOMP,    /* unused: seccomp and Landlock calls are always allowed (they narrow) */
    P_EXECPTR,    /* the one execve of the pledge command */
    P_DEBUG,      /* pledge -d: a refused call raises SIGSYS (pledge.so tells which) */
    P_ALWAYS
};
#define PBIT(p) (UINT64_C(1) << (p))

int pledge_parse(const char *promises, uint64_t *set);
int pledge_install(uint64_t set, const void *execptr);
int unveil_commit(int scope_signals, int scope_abstract_unix, int dns_only);
int pledge_landlock_abi(void);
const char *pledge_errmsg(void);
void pledge_list(void);
int pledge_filter_size(uint64_t set);    /* instructions, -1: does not fit */

/* learning (pledge -L): calls outside the set wait for a supervisor (seccomp user
 * notification), which is handed the filter's listener through sock (left open) */
int pledge_install_learn(uint64_t set, const void *execptr, int sock);
/* the promises whose rules would allow this call (bits); 0: none would */
uint64_t pledge_candidates(int nr, const uint64_t args[6]);
const char *pledge_name(int bit);       /* NULL: not a promise one can name */
/* what a dynamic program's loader may do before pledge.so: read-only opens, mapping files */
int pledge_loader_call(int nr, const uint64_t args[6]);

#endif
