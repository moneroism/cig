/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * pledge.so - loaded by the pledge command into a dynamically linked program (LD_PRELOAD):
 * once the loader has opened the libraries, before main(), the filter narrows to the
 * promises in CIG_PLEDGE. Both variables are removed first. With CIG_PLEDGE_LEARN (pledge -L),
 * it only tells pledge that main() is near. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pledge.h"

#ifndef PLEDGE_PRELOAD
#define PLEDGE_PRELOAD "/usr/lib/cig/pledge.so"
#endif

static void say(const char *a, const char *b)
{
    if (write(2, a, strlen(a)) < 0 || write(2, b, strlen(b)) < 0 || write(2, "\n", 1) < 0) return;
}

/* pledge -d: name the refused call and its arguments, then die like the filter would */
static void refused(int sig, siginfo_t *si, void *ctx)
{
    const greg_t *r = ((ucontext_t *)ctx)->uc_mcontext.gregs;
    char b[200];
    int n = snprintf(b, sizeof b, "pledge: refused system call %d (%#llx, %#llx, %#llx, %#llx)\n",
                     si->si_syscall, (unsigned long long)r[REG_RDI], (unsigned long long)r[REG_RSI],
                     (unsigned long long)r[REG_RDX], (unsigned long long)r[REG_R10]);
    if (n > 0 && write(2, b, (size_t)n) < 0) n = 0;
    _exit(128 + SIGSYS);
}

/* takes a variable out of environ, by hand: a program may define its own getenv and unsetenv
 * (bash does), and they are the ones a library calls. The value stays valid. */
extern char **environ;
static char *take(const char *name, char ***slot)
{
    size_t l = strlen(name);
    char *val = NULL, **e = environ, **o = environ;
    if (!e) return NULL;
    for (; *e; e++) {
        if (!strncmp(*e, name, l) && (*e)[l] == '=') {
            if (!val) val = *e + l + 1;
            continue;
        }
        *o++ = *e;
    }
    *o = NULL;
    if (slot) *slot = o;     /* a free place at the end, when something was taken */
    return val;
}

__attribute__((constructor)) static void pledge_preload(void)
{
    static char rest[4096];
    char **free_slot = NULL, *p = take("CIG_PLEDGE", NULL);
    /* pledge -L: the loader is done, main() is near: tell the supervisor, which records from
     * now on (its filter has been in place since exec) */
    const char *learn = take("CIG_PLEDGE_LEARN", NULL);
    if (learn) {
        int fd = atoi(learn);
        if (write(fd, "M", 1) < 0) {}
        close(fd);
    }
    if (!p) return;
    uint64_t set;
    int bad = pledge_parse(p, &set) < 0;
    if (take("CIG_PLEDGE_DEBUG", NULL)) {
        struct sigaction sa = {0};
        sa.sa_sigaction = refused;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGSYS, &sa, NULL);
        set |= PBIT(P_DEBUG);
    }
    /* LD_PRELOAD loses pledge.so, keeps what else was there */
    const char *pre = take("LD_PRELOAD", &free_slot);
    size_t l = strlen(PLEDGE_PRELOAD);
    if (pre && free_slot) {
        if (strncmp(pre, PLEDGE_PRELOAD, l)) snprintf(rest, sizeof rest, "LD_PRELOAD=%s", pre);
        else if (pre[l] == ':' && pre[l + 1]) snprintf(rest, sizeof rest, "LD_PRELOAD=%s", pre + l + 1);
        if (rest[0]) { free_slot[0] = rest; free_slot[1] = NULL; }
    }
    if (bad || pledge_install(set, NULL) < 0) {
        say("pledge.so: ", pledge_errmsg());
        _exit(127);
    }
}
