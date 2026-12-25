/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * glycin.c - "bwrap" for glycin, the image loading of GNOME's libraries (docs/alpine.md). glycin
 * decodes every image in a process of its own, started with bubblewrap. That needs user
 * namespaces, which cig's kernel refuses. This reads the same command line and shuts the loader
 * in without them:
 *   - files: only what bubblewrap would have shown it, by Landlock; signals and abstract unix
 *     sockets stay inside
 *   - system calls: glycin's own filter, unchanged (--seccomp)
 *   - no sockets at all: bubblewrap's network namespace would not have had any
 *   - glycin's memory limit is already set when this starts
 * For image loaders only: any other use of bubblewrap is refused, not run without a sandbox.
 * Installed as the only file of its folder, /usr/lib/cig/glycin/bwrap, which the start scripts of
 * Alpine's desktop programs put last in PATH. */
#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "pledge.h"

#define LOADERS "/libexec/glycin-loaders/"
#define N(a) (sizeof (a) / sizeof *(a))

/* how many values an option of bubblewrap takes, for those glycin uses; -1: unknown */
static int values(const char *o)
{
    static const struct { const char *name; int n; } opt[] = {
        {"--unshare-all", 0}, {"--die-with-parent", 0}, {"--clearenv", 0},
        {"--chdir", 1}, {"--dev", 1}, {"--tmpfs", 1}, {"--seccomp", 1},
        {"--ro-bind", 2}, {"--ro-bind-try", 2}, {"--bind-try", 2}, {"--symlink", 2}, {"--setenv", 2},
    };
    for (size_t i = 0; i < N(opt); i++)
        if (!strcmp(o, opt[i].name)) return opt[i].n;
    return -1;
}

static int fail(const char *what, const char *why)
{
    fprintf(stderr, "bwrap (cig's, for image loaders): %s: %s\n", what, why);
    return 1;
}

static int filter(const struct sock_filter *f, size_t n)
{
    struct sock_fprog p = {(unsigned short)n, (struct sock_filter *)f};
    return (int)syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &p);
}

int main(int argc, char **argv)
{
    static const char *const dev[] = {"/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom"};
    static struct sock_filter prog[BPF_MAXINSNS + 1];
    static const struct sock_filter nosock[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socket, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_connect, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const char *name = NULL;
    char *env[64];
    size_t nenv = 0, len = 0;
    int i, fd = -1;

    for (i = 1; i < argc && !strncmp(argv[i], "--", 2); i += 1 + values(argv[i])) {
        const char *o = argv[i];
        int n = values(o);
        if (n < 0) return fail(o, "not an option glycin uses");
        if (i + n >= argc) return fail(o, "a value is missing");
        if (!strcmp(o, "--seccomp")) fd = atoi(argv[i + 1]);
        else if (!strcmp(o, "--setenv")) {
            size_t k = 0;
            while (k < nenv && (strncmp(env[k], argv[i + 1], strlen(argv[i + 1])) || env[k][strlen(argv[i + 1])] != '='))
                k++;
            size_t l = strlen(argv[i + 1]) + strlen(argv[i + 2]) + 2;
            if (k == N(env) - 1 || !(env[k] = malloc(l))) return fail(o, "too many");
            snprintf(env[k], l, "%s=%s", argv[i + 1], argv[i + 2]);
            if (k == nenv) nenv++;
        } else if (n == 2 && strcmp(o, "--symlink") && access(argv[i + 1], F_OK) == 0) {
            const char *perm = !strcmp(o, "--bind-try") ? "rwc" : !strcmp(argv[i + 1], "/usr") ? "rx" : "r";
            if (strcmp(argv[i + 1], argv[i + 2])) return fail(o, "a folder under another name");
            if (unveil(argv[i + 1], perm) < 0) return fail(argv[i + 1], strerror(errno));
        }
    }
    env[nenv] = NULL;
    name = i < argc ? argv[i] : NULL;
    if (!name) return fail("command", "missing");
    /* glycin tries its sandbox first: a "no" would make it go without one */
    if (!strcmp(name, "/usr/bin/true") || !strcmp(name, "/bin/true")) return 0;
    if (name[0] != '/' || !strstr(name, LOADERS) || strstr(name, "/../"))
        return fail(name, "not an image loader, and there are no user namespaces for bubblewrap's sandbox");

    if (fd < 3) return fail("--seccomp", "missing");
    if (lseek(fd, 0, SEEK_SET) < 0) return fail("--seccomp", strerror(errno));
    for (ssize_t r; len < sizeof prog; len += (size_t)r) {
        r = read(fd, (char *)prog + len, sizeof prog - len);
        if (r < 0) return fail("--seccomp", strerror(errno));
        if (!r) break;
    }
    close(fd);
    if (!len || len % sizeof *prog || len == sizeof prog) return fail("--seccomp", "not a filter");

    if (unveil(name, "rx") < 0) return fail(name, strerror(errno));
    for (size_t k = 0; k < N(dev); k++)
        if (unveil(dev[k], k < 3 ? "rw" : "r") < 0) return fail(dev[k], strerror(errno));
    if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) < 0 || chdir("/") < 0) return fail("start", strerror(errno));
    if (pledge_landlock_abi() < 0) return fail("Landlock", "the kernel has none");
    if (unveil_commit(1, 1, 0) < 0) return fail("Landlock", pledge_errmsg());   /* sets no_new_privs */
    if (filter(nosock, N(nosock)) != 0 || filter(prog, len / sizeof *prog) != 0)
        return fail("seccomp", strerror(errno));
    execve(name, argv + i, env);
    return 127;   /* the filter lets nothing be said about it but this */
}
