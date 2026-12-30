/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * learn.c - pledge -L: run a program with stdio only, hand every other call to this process
 * (seccomp user notification), and tell which promises would have allowed them. Learning
 * happens inside a ceiling: a call the ceiling's promises allow is let through, any other
 * one fails (EPERM). The default ceiling is every promise: what no promise allows (ptrace,
 * mounts, modules, namespaces, other socket families, ...) is refused while learning too.
 * Unveiled paths (-v) hold during learning as well.
 * With the right to read the program's memory (root: kernel.yama.ptrace_scope is 2 on cig),
 * the paths it used are collected too. The result can be written as a profile (-o). */
#include <errno.h>
#include <grp.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "pledge.h"
#include "learn.h"

/* ---- what was seen ---------------------------------------------------------------------------- */

#define MAXSETS 512
static uint64_t sets[MAXSETS];        /* the distinct candidate sets, one per kind of call */
static int nsets;
#define MAXNONE 64
static int none[MAXNONE];             /* calls refused: no promise in the ceiling allows them */
static int nnone;
static uint64_t ceiling;
static int recording;                 /* a dynamic program: from pledge.so's word on */

#define MAXPATHS 1024
static struct seen { char *path; char perms[5]; } paths[MAXPATHS];
static int npaths, paths_ok = -1;     /* -1: not tried, 0: memory not readable, 1: read */

static void add_set(uint64_t m)
{
    for (int i = 0; i < nsets; i++) if (sets[i] == m) return;
    if (nsets < MAXSETS) sets[nsets++] = m;
}

static void add_none(int nr)
{
    for (int i = 0; i < nnone; i++) if (none[i] == nr) return;
    if (nnone < MAXNONE) none[nnone++] = nr;
}

static void add_perm(char *p, char c)
{
    if (!strchr(p, c) && strlen(p) < 4) { size_t l = strlen(p); p[l] = c; p[l + 1] = 0; }
}

static void add_path(const char *path, char perm)
{
    /* through links (/lib, /bin -> /usr): where Landlock will find it */
    char real[PATH_MAX];
    if (realpath(path, real)) path = real;
    if (!strncmp(path, "/usr/", 5) || !strcmp(path, "/usr")) return;   /* unveiled by itself */
    for (int i = 0; i < npaths; i++)
        if (!strcmp(paths[i].path, path)) { add_perm(paths[i].perms, perm); return; }
    if (npaths >= MAXPATHS || !(paths[npaths].path = strdup(path))) return;
    paths[npaths].perms[0] = 0;
    add_perm(paths[npaths++].perms, perm);
}

/* ---- paths, from the program's memory ------------------------------------------------------- */

static int read_str(pid_t pid, uint64_t addr, char *out, size_t size)
{
    char f[64];
    snprintf(f, sizeof f, "/proc/%d/mem", (int)pid);
    int fd = open(f, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = pread(fd, out, size - 1, (off_t)addr);
    close(fd);
    if (n <= 0) return -1;
    out[n] = 0;
    return memchr(out, 0, (size_t)n) ? 0 : -1;
}

/* a path as the program meant it: relative ones against its cwd or the folder dirfd names */
static int full_path(pid_t pid, int dirfd, const char *p, char *out)
{
    if (p[0] == '/') { snprintf(out, PATH_MAX, "%s", p); return 0; }
    char l[64], base[PATH_MAX];
    if (dirfd == -100 /* AT_FDCWD */) snprintf(l, sizeof l, "/proc/%d/cwd", (int)pid);
    else snprintf(l, sizeof l, "/proc/%d/fd/%d", (int)pid, dirfd);
    ssize_t n = readlink(l, base, sizeof base - 1);
    if (n <= 0) return -1;
    base[n] = 0;
    if (!*p) { snprintf(out, PATH_MAX, "%s", base); return 0; }
    if (snprintf(out, PATH_MAX, "%s/%s", strcmp(base, "/") ? base : "", p) >= PATH_MAX) return -1;
    return 0;
}

/* the folder a path is in; a creation is allowed on the folder (unveil "c") */
static void parent(const char *p, char *out)
{
    snprintf(out, PATH_MAX, "%s", p);
    char *s = strrchr(out, '/');
    if (s == out) out[1] = 0; else if (s) *s = 0;
}

/* which argument holds a path (and which one the folder), and what it does */
struct pathcall { int nr, dirfd, arg; char perm; };
/* only what Landlock checks: opening (reading a folder too), creating and removing,
 * truncating, executing. stat, access, readlink and chdir reach every path anyway */
static const struct pathcall pcalls[] = {
    {SYS_open, -1, 0, 0}, {SYS_openat, 0, 1, 0}, {SYS_creat, -1, 0, 'c'},
    {SYS_truncate, -1, 0, 'w'},
    {SYS_mkdir, -1, 0, 'c'}, {SYS_mkdirat, 0, 1, 'c'}, {SYS_rmdir, -1, 0, 'c'},
    {SYS_unlink, -1, 0, 'c'}, {SYS_unlinkat, 0, 1, 'c'}, {SYS_rename, -1, 0, 'c'},
    {SYS_renameat, 0, 1, 'c'}, {SYS_renameat2, 0, 1, 'c'}, {SYS_link, -1, 1, 'c'},
    {SYS_linkat, 2, 3, 'c'}, {SYS_symlink, -1, 1, 'c'}, {SYS_symlinkat, 1, 2, 'c'},
    {SYS_mknod, -1, 0, 'c'}, {SYS_mknodat, 0, 1, 'c'}, {SYS_execve, -1, 0, 'x'},
    {SYS_execveat, 0, 1, 'x'},
};

static void note_path(pid_t pid, int nr, const uint64_t a[6])
{
    const struct pathcall *pc = NULL;
    for (size_t i = 0; i < sizeof pcalls / sizeof pcalls[0]; i++)
        if (pcalls[i].nr == nr) { pc = &pcalls[i]; break; }
    if (!pc || paths_ok == 0) return;
    char s[PATH_MAX], full[PATH_MAX], dir[PATH_MAX];
    if (read_str(pid, a[pc->arg], s, sizeof s) < 0) {
        if (paths_ok < 0) paths_ok = 0;
        return;
    }
    paths_ok = 1;
    if (full_path(pid, pc->dirfd < 0 ? -100 : (int)a[pc->dirfd], s, full) < 0) return;
    /* this process's own /proc entry: the next one will have another number */
    char me[32];
    int ml = snprintf(me, sizeof me, "/proc/%d/", (int)pid);
    if (!strncmp(full, me, (size_t)ml)) {
        char t[PATH_MAX];
        snprintf(t, sizeof t, "/proc/self/%s", full + ml);
        snprintf(full, sizeof full, "%s", t);
    }
    char perm = pc->perm;
    if (!perm) {   /* open/openat: by their flags */
        uint32_t fl = (uint32_t)a[nr == SYS_open ? 1 : 2];
        /* O_CREAT of a file that is there (the call has not run yet): writing it */
        int creates = fl & 020000000 /* O_TMPFILE */ || (fl & O_CREAT && access(full, F_OK) < 0);
        perm = creates ? 'c' : (fl & O_ACCMODE) != O_RDONLY || fl & O_TRUNC ? 'w' : 'r';
    }
    if (perm == 'c') {     /* creating: on the folder; the file itself may not exist next time */
        parent(full, dir);
        add_path(dir, 'r');
        add_path(dir, 'w');
        add_path(dir, 'c');
    } else {
        add_path(full, perm);
        if (perm == 'w') add_path(full, 'r');
    }
}

/* ---- the supervisor ------------------------------------------------------------------------- */

static int recv_fd(int sock)
{
    char c, cbuf[CMSG_SPACE(sizeof(int))];
    struct iovec io = {&c, 1};
    struct msghdr m = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = sizeof cbuf};
    if (recvmsg(sock, &m, MSG_CMSG_CLOEXEC) != 1) return -1;
    struct cmsghdr *cm = CMSG_FIRSTHDR(&m);
    if (!cm || cm->cmsg_type != SCM_RIGHTS) return -1;
    int fd;
    memcpy(&fd, CMSG_DATA(cm), sizeof fd);
    return fd;
}

/* the requests through variables: musl's ioctl() takes an int, glibc's an unsigned long, and
 * these numbers do not fit in an int */
static unsigned long notif_recv = SECCOMP_IOCTL_NOTIF_RECV, notif_send = SECCOMP_IOCTL_NOTIF_SEND;

static void supervise(int listener, int sock)
{
    struct seccomp_notif req;
    struct seccomp_notif_resp resp;
    for (;;) {
        /* the word first: it was written before any call that follows it */
        struct pollfd w[2] = {{sock, POLLIN, 0}, {listener, POLLIN, 0}};
        if (poll(sock >= 0 ? w : w + 1, sock >= 0 ? 2 : 1, -1) < 0) { if (errno == EINTR) continue; return; }
        if (sock >= 0 && w[0].revents) {
            char c;
            if (w[0].revents & POLLIN && read(sock, &c, 1) == 1) recording = 1;
            else { close(sock); sock = -1; }
            continue;
        }
        struct pollfd p = w[1];
        if (p.revents & POLLIN) {
            memset(&req, 0, sizeof req);
            if (ioctl(listener, notif_recv, &req) < 0) {
                if (errno == EINTR || errno == ENOENT) continue;
                return;
            }
            uint64_t a[6];
            for (int i = 0; i < 6; i++) a[i] = req.data.args[i];
            uint64_t m = pledge_candidates(req.data.nr, a) & ceiling;
            memset(&resp, 0, sizeof resp);
            resp.id = req.id;
            if (!recording && !m && pledge_loader_call(req.data.nr, a)) {
                resp.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;   /* the loader, as under pledge */
            } else if (m) {
                if (recording) { add_set(m); note_path((pid_t)req.pid, req.data.nr, a); }
                resp.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
            } else {             /* outside the ceiling: it does not happen */
                add_none(req.data.nr);
                resp.error = -EPERM;
            }
            ioctl(listener, notif_send, &resp);   /* ENOENT: it died meanwhile */
        } else if (p.revents & (POLLHUP | POLLERR | POLLNVAL)) {
            return;   /* no process uses the filter any more */
        }
    }
}

/* the promises to suggest, least powerful first. dns is never suggested: its limit (TCP to
 * port 53) is Landlock's, which learning cannot see; inet covers it */
static const char *const prefer[] = {
    "stdio", "rpath", "wpath", "cpath", "fattr", "flock", "unix", "getpw", "tty", "inet",
    "chown", "proc", "id", "dpath", "route", "wroute", "drm", "vt", "bpf", "prot_exec", "exec", "sandbox",
    "settime",
};

static int bit_of(const char *name)
{
    for (int b = 0; b < 64; b++) if (pledge_name(b) && !strcmp(pledge_name(b), name)) return b;
    return -1;
}

static uint64_t choose(void)
{
    uint64_t chosen = PBIT(P_STDIO), allowed = 0;
    for (size_t k = 0; k < sizeof prefer / sizeof prefer[0]; k++)
        if (bit_of(prefer[k]) >= 0) allowed |= PBIT(bit_of(prefer[k]));
    /* a kind of call that only one promise allows decides it */
    for (int i = 0; i < nsets; i++) {
        uint64_t m = sets[i] & allowed;
        if (m && !(m & (m - 1))) chosen |= m;
    }
    for (int i = 0; i < nsets; i++) {
        if (sets[i] & chosen) continue;
        for (size_t k = 0; k < sizeof prefer / sizeof prefer[0]; k++) {
            int b = bit_of(prefer[k]);
            if (b >= 0 && sets[i] & PBIT(b)) { chosen |= PBIT(b); break; }
        }
    }
    return chosen;
}

static int cmp_path(const void *a, const void *b)
{
    return strcmp(((const struct seen *)a)->path, ((const struct seen *)b)->path);
}

/* a folder with many entries seen becomes one unveil; a path under an unveiled folder goes */
static void tidy(void)
{
    for (int i = 0; i < npaths; i++) {
        char dir[PATH_MAX];
        parent(paths[i].path, dir);
        if (!strcmp(dir, "/")) continue;
        int n = 0;
        for (int j = 0; j < npaths; j++) {
            char d2[PATH_MAX];
            parent(paths[j].path, d2);
            if (!strcmp(d2, dir)) n++;
        }
        if (n >= 4)
            for (int j = 0; j < npaths; j++) {
                char d2[PATH_MAX];
                parent(paths[j].path, d2);
                if (!strcmp(d2, dir))
                    for (const char *c = paths[j].perms; *c; c++) add_path(dir, *c);
            }
    }
    qsort(paths, (size_t)npaths, sizeof paths[0], cmp_path);
    for (int i = 0; i < npaths; i++) {
        for (int j = 0; j < npaths; j++) {
            size_t l = strlen(paths[j].path);
            if (i == j || strncmp(paths[i].path, paths[j].path, l) ||
                (paths[i].path[l] != '/' && strcmp(paths[j].path, "/"))) continue;
            int covered = 1;     /* under j, and j allows everything i needs */
            for (const char *c = paths[i].perms; *c; c++) if (!strchr(paths[j].perms, *c)) covered = 0;
            if (covered) { paths[i].perms[0] = 0; break; }
        }
    }
}

/* the program chose its file names: one with a line break would write lines of the profile itself */
static int one_line(const char *s)
{
    for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127) return 0;
    return 1;
}

static void write_profile(FILE *f, char **cmd, uint64_t chosen)
{
    time_t t = time(NULL);
    char when[32];
    strftime(when, sizeof when, "%Y-%m-%d", localtime(&t));
    fprintf(f, "# learned by pledge -L on %s from:", when);
    for (char **a = cmd; *a; a++) fprintf(f, " %s", one_line(*a) ? *a : "...");
    fprintf(f, "\n# check it: a program asks for more on paths it did not take while learning\n");
    fprintf(f, "promises");
    for (int b = 0; b < 64; b++) if (chosen & PBIT(b) && pledge_name(b)) fprintf(f, " %s", pledge_name(b));
    fprintf(f, "\n");
    const char *home = getenv("HOME");
    size_t hl = home && strcmp(home, "/") ? strlen(home) : 0;
    for (int i = 0; i < npaths; i++) {
        if (!paths[i].perms[0]) continue;
        if (!one_line(paths[i].path)) { fprintf(f, "# a path with control characters in its name: left out\n"); continue; }
        char perms[5] = "";
        for (const char *o = "rwxc"; *o; o++) if (strchr(paths[i].perms, *o)) add_perm(perms, *o);
        const char *p = paths[i].path;
        if (hl && !strncmp(p, home, hl) && (p[hl] == '/' || !p[hl])) fprintf(f, "unveil %s ~%s\n", perms, p + hl);
        else fprintf(f, "unveil %s %s\n", perms, p);
    }
}

int pledge_learn(const char *exe, char **cmd, int dynamic, const char *preload, const char *out,
                 const char *user, uint64_t within, int unveiled)
{
    ceiling = within;
    struct passwd *pw = NULL;
    if (user) {   /* root learns (and reads the memory: the paths); the program runs as user */
        if (getuid() != 0) { fprintf(stderr, "pledge: -u needs root\n"); return -1; }
        if (!(pw = getpwnam(user))) { fprintf(stderr, "pledge: %s: no such user\n", user); return -1; }
        setenv("HOME", pw->pw_dir, 1);
        setenv("USER", pw->pw_name, 1);
        setenv("LOGNAME", pw->pw_name, 1);
    }
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        close(sv[0]);
        if (unveiled && unveil_commit(0, 0, 0) < 0) {
            fprintf(stderr, "pledge: %s\n", pledge_errmsg());
            _exit(127);
        }
        if (pw && (initgroups(pw->pw_name, pw->pw_gid) < 0 || setgid(pw->pw_gid) < 0 ||
                   setuid(pw->pw_uid) < 0 || chdir(pw->pw_dir) < 0)) {
            fprintf(stderr, "pledge: %s: %s\n", user, strerror(errno));
            _exit(127);
        }
        if (dynamic) {   /* pledge.so tells when the loader is done (through the socket) */
            char fd[16], *old = getenv("LD_PRELOAD"), pre[4096];
            snprintf(fd, sizeof fd, "%d", sv[1]);
            snprintf(pre, sizeof pre, "%s%s%s", preload, old && *old ? ":" : "", old ? old : "");
            if (fcntl(sv[1], F_SETFD, 0) < 0 || setenv("LD_PRELOAD", pre, 1) < 0 ||
                setenv("CIG_PLEDGE_LEARN", fd, 1) < 0)
                _exit(127);
        }
        /* from exec on: stdio, everything else through us (the ceiling decides) */
        if (pledge_install_learn(PBIT(P_STDIO), exe, sv[1]) < 0) {
            fprintf(stderr, "pledge: %s\n", pledge_errmsg());
            _exit(127);
        }
        execv(exe, cmd);
        fprintf(stderr, "pledge: %s: %s\n", exe, strerror(errno));
        _exit(127);
    }
    close(sv[1]);
    /* ^C goes to the program; the report comes when it has ended */
    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    recording = !dynamic;
    int listener = recv_fd(sv[0]);
    if (listener >= 0) supervise(listener, sv[0]);
    else close(sv[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (listener < 0) {
        fprintf(stderr, "pledge: learning did not start (exit status %d)\n",
                WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
        return -1;
    }
    close(listener);

    uint64_t chosen = choose();
    tidy();
    fprintf(stderr, "pledge: learned from %s:\n  promises:", exe);
    for (int b = 0; b < 64; b++) if (chosen & PBIT(b) && pledge_name(b)) fprintf(stderr, " %s", pledge_name(b));
    fprintf(stderr, "\n");
    if (nnone) {
        fprintf(stderr, "  refused while learning (no promise in the ceiling allows them):");
        for (int i = 0; i < nnone; i++) fprintf(stderr, " %d", none[i]);
        fprintf(stderr, " (x86_64 system call numbers)\n");
    }
    if (paths_ok == 0)
        fprintf(stderr, "  paths: not learned (reading the program's memory needs root here:\n"
                        "  kernel.yama.ptrace_scope); add unveil lines by hand\n");
    if (out) {
        FILE *f = strcmp(out, "-") ? fopen(out, "w") : stdout;
        if (!f) { fprintf(stderr, "pledge: %s: %s\n", out, strerror(errno)); return -1; }
        if (f != stdout) fchmod(fileno(f), 0644);   /* the users it applies to read it */
        write_profile(f, cmd, chosen);
        if (f != stdout && fclose(f) != 0) return -1;
        if (f != stdout) fprintf(stderr, "  written to %s\n", out);
    } else {
        write_profile(stderr, cmd, chosen);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}
