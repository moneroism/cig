/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * glycin.c - "bwrap" for GNOME's image loading (docs/alpine.md). glycin decodes every image in a
 * process of its own, and file managers make previews in one; both start it with bubblewrap.
 * That needs user namespaces, which cig's kernel refuses. This reads the same command lines and
 * shuts the process in without them:
 *   - files: only what bubblewrap would have shown it, by Landlock; signals and abstract unix
 *     sockets stay inside
 *   - system calls: the caller's own filter, unchanged (--seccomp)
 *   - no sockets at all: bubblewrap's network namespace would not have had any
 *   - glycin's memory limit is already set when this starts
 * For these two only: any other use of bubblewrap is refused, not run without a sandbox.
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
/* gnome-desktop's previews: a new folder of this name is the program's /tmp, and the picture is in it */
#define PREVIEW "/tmp/gnome-desktop-thumbnailer-"
#define PICTURE "/tmp/gnome-desktop-file-to-thumbnail"
/* what an Alpine program knows of file types (mime.cache) and its settings' defaults: made by smoke,
 * root's, readable by everyone. Without it a preview fails with "Unknown image format" */
#define TYPES "/var/lib/alpine-apps"
#define N(a) (sizeof (a) / sizeof *(a))

/* how many values an option of bubblewrap takes, for those used here; -1: unknown */
static int values(const char *o)
{
    static const struct { const char *name; int n; } opt[] = {
        {"--unshare-all", 0}, {"--die-with-parent", 0}, {"--clearenv", 0},
        {"--chdir", 1}, {"--dev", 1}, {"--proc", 1}, {"--tmpfs", 1}, {"--seccomp", 1},
        {"--ro-bind", 2}, {"--ro-bind-try", 2}, {"--bind-try", 2}, {"--bind", 2}, {"--symlink", 2}, {"--setenv", 2},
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

/* arg with "/tmp/gnome-desktop-..." as it is outside: in the preview's own folder */
static char *outside(const char *arg, const char *dir)
{
    static const char tmp[] = "/tmp/gnome-desktop-";
    const char *at = strstr(arg, tmp);
    size_t l = strlen(arg) + strlen(dir) + 1;
    char *n = malloc(l);
    if (n) snprintf(n, l, "%.*s%s%s", at ? (int)(at - arg) : 0, arg, at ? dir : "", at ? at + 4 : arg);
    return n;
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
    const char *name, *dir = NULL, *picture = NULL;
    size_t len = 0;
    int i, fd = -1;

    for (i = 1; i < argc && !strncmp(argv[i], "--", 2); i += 1 + values(argv[i])) {
        const char *o = argv[i], *from = i + 1 < argc ? argv[i + 1] : "";
        int n = values(o);
        if (n < 0) return fail(o, "not an option an image loader is started with");
        if (i + n >= argc) return fail(o, "a value is missing");
        const char *to = n == 2 ? argv[i + 2] : "";
        if (!strcmp(o, "--seccomp")) fd = atoi(from);
        else if (!strcmp(o, "--clearenv")) clearenv();
        else if (!strcmp(o, "--setenv")) {
            if (setenv(from, to, 1) != 0) return fail(o, strerror(errno));
        } else if (n == 2 && strcmp(o, "--symlink") && access(from, F_OK) == 0) {
            if (!strcmp(o, "--bind") && !strcmp(to, "/tmp") && !strncmp(from, PREVIEW, sizeof PREVIEW - 1) &&
                !strchr(from + sizeof PREVIEW - 1, '/'))
                dir = from;
            else if (dir && !picture && !strcmp(o, "--ro-bind") && !strncmp(to, PICTURE, sizeof PICTURE - 1) &&
                     !strchr(to + sizeof PICTURE - 1, '/')) {
                /* the picture under its new name; gnome-desktop removes that with the folder */
                char *l = outside(to, dir);
                if (!l || symlink(from, l) != 0) {
                    int why = errno;
                    free(l);
                    return fail(to, strerror(why));
                }
                free(l);
                picture = from;
            } else if (strcmp(from, to)) return fail(o, "a folder under another name");
            const char *perm = !strncmp(o, "--bind", 6) ? "rwc" : !strcmp(from, "/usr") ? "rx" : "r";
            if (unveil(from, perm) < 0) return fail(from, strerror(errno));
        }
    }
    name = i < argc ? argv[i] : NULL;
    if (!name) return fail("command", "missing");
    /* glycin tries its sandbox first: a "no" would make it go without one */
    if (!strcmp(name, "/usr/bin/true") || !strcmp(name, "/bin/true")) return 0;
    if (name[0] != '/' || strstr(name, "/../") || !(strstr(name, LOADERS) || picture))
        return fail(name, "not an image loader, and there are no user namespaces for bubblewrap's sandbox");
    for (int k = i; picture && k < argc; k++)
        if (!(argv[k] = outside(argv[k], dir))) return fail("command", strerror(errno));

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
    if (picture && access(TYPES, F_OK) == 0 && unveil(TYPES, "r") < 0) return fail(TYPES, strerror(errno));
    for (size_t k = 0; k < N(dev); k++)
        if (unveil(dev[k], k < 3 ? "rw" : "r") < 0) return fail(dev[k], strerror(errno));
    if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) < 0 || chdir("/") < 0) return fail("start", strerror(errno));
    if (pledge_landlock_abi() < 0) return fail("Landlock", "the kernel has none");
    if (unveil_commit(1, 1, 0) < 0) return fail("Landlock", pledge_errmsg());   /* sets no_new_privs */
    if (filter(nosock, N(nosock)) != 0 || filter(prog, len / sizeof *prog) != 0)
        return fail("seccomp", strerror(errno));
    execv(name, argv + i);
    return 127;   /* the filter lets nothing be said about it but this */
}
