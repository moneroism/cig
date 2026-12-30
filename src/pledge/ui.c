/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * pledge-ui (pledge -i) - the profiles in /etc/pledge and the processes under a filter, in a
 * TUI (ncurses). Processes: every one this user may see, with its seccomp state and whether a
 * profile starts it. Profiles: turn them on and off (the link in /etc/pledge/bin), edit their
 * promises and unveiled paths, make new ones, learn one (pledge -L). Changing needs root;
 * started by a user it only shows. A change applies at the program's next start: a running
 * process keeps its filter. */
#define _XOPEN_SOURCE_EXTENDED
#include <ctype.h>
#include <curses.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "pledge.h"
#include "learn.h"

#ifndef PLEDGE_BIN
#define PLEDGE_BIN "/usr/bin/pledge"
#endif
#define BINDIR PLEDGE_PROFILES "/bin"

static int can_change;           /* root */
static char status[256];

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status, sizeof status, fmt, ap);
    va_end(ap);
}

/* ---- processes ------------------------------------------------------------------------------ */

struct proc { int pid, seccomp; uid_t uid; char name[64], user[32]; int profile; };
static struct proc *procs;
static int nprocs, filtered_only;

static int has_profile(const char *name)
{
    char l[PATH_MAX];
    snprintf(l, sizeof l, "%s/%s", BINDIR, name);
    struct stat st;
    return lstat(l, &st) == 0;
}

static void scan_procs(void)
{
    free(procs);
    procs = NULL;
    nprocs = 0;
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    int cap = 0;
    while ((e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char f[64], l[256];
        snprintf(f, sizeof f, "/proc/%.32s/status", e->d_name);
        FILE *s = fopen(f, "re");
        if (!s) continue;
        struct proc p = {.pid = atoi(e->d_name), .uid = (uid_t)-1};
        int kthread = 0;
        while (fgets(l, sizeof l, s)) {
            if (!strncmp(l, "Name:", 5)) sscanf(l + 5, " %63[^\n]", p.name);
            else if (!strncmp(l, "Uid:", 4)) p.uid = (uid_t)strtoul(l + 4, NULL, 10);
            else if (!strncmp(l, "Seccomp:", 8)) p.seccomp = atoi(l + 8);
            else if (!strncmp(l, "PPid:", 5)) kthread = atoi(l + 5) == 2;
        }
        fclose(s);
        if (kthread || p.pid == 2) continue;
        /* the program's file name: comm is cut at 15 characters */
        char exe[PATH_MAX];
        snprintf(f, sizeof f, "/proc/%.32s/exe", e->d_name);
        ssize_t n = readlink(f, exe, sizeof exe - 1);
        if (n > 0) { exe[n] = 0; snprintf(p.name, sizeof p.name, "%s", strrchr(exe, '/') + 1); }
        struct passwd *pw = getpwuid(p.uid);
        snprintf(p.user, sizeof p.user, "%s", pw ? pw->pw_name : "?");
        p.profile = has_profile(p.name);
        if (filtered_only && p.seccomp != 2) continue;
        if (nprocs == cap) {
            cap = cap ? cap * 2 : 128;
            struct proc *np = realloc(procs, (size_t)cap * sizeof *np);
            if (!np) break;
            procs = np;
        }
        procs[nprocs++] = p;
    }
    closedir(d);
}

/* ---- profiles ------------------------------------------------------------------------------- */

struct prof { char name[64], promises[512]; int enabled; };
static struct prof *profs;
static int nprofs;

static int cmp_prof(const void *a, const void *b)      /* the default first */
{
    const char *x = ((const struct prof *)a)->name, *y = ((const struct prof *)b)->name;
    return !strcmp(x, "default") ? -1 : !strcmp(y, "default") ? 1 : strcmp(x, y);
}

static void scan_profs(void)
{
    free(profs);
    profs = NULL;
    nprofs = 0;
    DIR *d = opendir(PLEDGE_PROFILES);
    if (!d) return;
    struct dirent *e;
    int cap = 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 64) continue;
        char f[PATH_MAX], l[1024];
        snprintf(f, sizeof f, "%s/%s", PLEDGE_PROFILES, e->d_name);
        struct stat st;
        if (stat(f, &st) < 0 || !S_ISREG(st.st_mode)) continue;
        struct prof p = {0};
        snprintf(p.name, sizeof p.name, "%s", e->d_name);
        FILE *s = fopen(f, "re");
        if (s) {
            p.enabled = 1;
            while (fgets(l, sizeof l, s))
                if (!strcmp(l, "off\n") || !strcmp(l, "off")) p.enabled = 0;
                else if (!strncmp(l, "promises", 8)) {
                    l[strcspn(l, "\n")] = 0;
                    snprintf(p.promises, sizeof p.promises, "%.511s", l[8] ? l + 9 : "");
                }
            fclose(s);
        }
        if (nprofs == cap) {
            cap = cap ? cap * 2 : 32;
            struct prof *np = realloc(profs, (size_t)cap * sizeof *np);
            if (!np) break;
            profs = np;
        }
        profs[nprofs++] = p;
    }
    closedir(d);
    qsort(profs, (size_t)nprofs, sizeof *profs, cmp_prof);
}

/* 0755 whatever the umask (027 on cig): a user who cannot enter /etc/pledge/bin gets the
 * program from /usr/bin instead, unconfined */
static int ensure_dirs(void)
{
    if (mkdir(PLEDGE_PROFILES, 0755) < 0 && errno != EEXIST) return -1;
    if (mkdir(BINDIR, 0755) < 0 && errno != EEXIST) return -1;
    return chmod(PLEDGE_PROFILES, 0755) < 0 || chmod(BINDIR, 0755) < 0 ? -1 : 0;
}

/* pledge -U: the links in /etc/pledge/bin made again from the profiles */
static int run_links(void)
{
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open("/dev/null", O_WRONLY);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); }
        execl(PLEDGE_BIN, PLEDGE_BIN, "-U", (char *)NULL);
        _exit(127);
    }
    int st = 0;
    if (pid < 0) return -1;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

/* on and off is a line "off" in the profile; the links follow */
static int set_enabled(const char *name, int on)
{
    char file[PATH_MAX], tmp[PATH_MAX], l[PATH_MAX + 64];
    snprintf(file, sizeof file, "%s/%s", PLEDGE_PROFILES, name);
    snprintf(tmp, sizeof tmp, "%s/.%s.tmp", PLEDGE_PROFILES, name);
    FILE *in = fopen(file, "re"), *out;
    if (!in) return -1;
    if (!(out = fopen(tmp, "we"))) { fclose(in); return -1; }
    fchmod(fileno(out), 0644);
    while (fgets(l, sizeof l, in)) if (strcmp(l, "off\n") && strcmp(l, "off")) fputs(l, out);
    if (!on) fputs("off\n", out);
    fclose(in);
    if (fclose(out) != 0 || rename(tmp, file) < 0) { unlink(tmp); return -1; }
    return run_links();
}

/* ---- one profile, for editing ------------------------------------------------------------- */

#define MAXUV 128
#define MAXCOMMENTS 16
struct edit {
    char name[64], program[PATH_MAX];
    uint64_t set;
    int noauto, nuv, ncomments, dirty, off;
    char umask[8];
    char skip[4096];                   /* the default profile's skip lines, joined */
    char perms[MAXUV][8], path[MAXUV][PATH_MAX];
    char comment[MAXCOMMENTS][256];
};
static struct edit ed;

static int load_edit(const char *file, const char *name)
{
    memset(&ed, 0, sizeof ed);
    snprintf(ed.name, sizeof ed.name, "%s", name);
    ed.set = PBIT(P_STDIO);
    FILE *f = fopen(file, "re");
    if (!f) return errno == ENOENT ? 0 : -1;
    char l[PATH_MAX + 64];
    while (fgets(l, sizeof l, f)) {
        l[strcspn(l, "\n")] = 0;
        char *s = l;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#') {
            if (ed.ncomments < MAXCOMMENTS) snprintf(ed.comment[ed.ncomments++], 256, "%.255s", s);
        } else if (!strncmp(s, "promises", 8)) {
            uint64_t set;
            if (pledge_parse(s[8] ? s + 9 : "", &set) == 0) ed.set = set;
            else say("%s: %s (left out)", name, pledge_errmsg());
        } else if (!strncmp(s, "unveil ", 7) && ed.nuv < MAXUV) {
            if (sscanf(s + 7, "%7s %4095[^\n]", ed.perms[ed.nuv], ed.path[ed.nuv]) == 2) ed.nuv++;
        } else if (!strncmp(s, "program ", 8)) {
            snprintf(ed.program, sizeof ed.program, "%s", s + 8);
        } else if (!strcmp(s, "noauto")) {
            ed.noauto = 1;
        } else if (!strncmp(s, "umask ", 6)) {
            snprintf(ed.umask, sizeof ed.umask, "%.7s", s + 6);
        } else if (!strcmp(s, "off")) {
            ed.off = 1;
        } else if (!strncmp(s, "skip ", 5)) {
            size_t n = strlen(ed.skip);
            snprintf(ed.skip + n, sizeof ed.skip - n, "%s%s", n ? " " : "", s + 5);
        }
    }
    fclose(f);
    return 0;
}

static int save_edit(void)
{
    char file[PATH_MAX], tmp[PATH_MAX];
    if (ensure_dirs() < 0) return -1;
    snprintf(file, sizeof file, "%s/%s", PLEDGE_PROFILES, ed.name);
    snprintf(tmp, sizeof tmp, "%s/.%s.tmp", PLEDGE_PROFILES, ed.name);
    FILE *f = fopen(tmp, "we");
    if (!f) return -1;
    fchmod(fileno(f), 0644);
    for (int i = 0; i < ed.ncomments; i++) fprintf(f, "%s\n", ed.comment[i]);
    fprintf(f, "promises");
    for (int b = 0; b < 64; b++) if (ed.set & PBIT(b) && pledge_name(b)) fprintf(f, " %s", pledge_name(b));
    fprintf(f, "\n");
    if (ed.program[0]) fprintf(f, "program %s\n", ed.program);
    if (ed.noauto) fprintf(f, "noauto\n");
    if (ed.umask[0]) fprintf(f, "umask %s\n", ed.umask);
    if (ed.off) fprintf(f, "off\n");
    if (ed.skip[0]) fprintf(f, "skip %s\n", ed.skip);
    for (int i = 0; i < ed.nuv; i++) fprintf(f, "unveil %s %s\n", ed.perms[i], ed.path[i]);
    if (fclose(f) != 0 || rename(tmp, file) < 0) { unlink(tmp); return -1; }
    ed.dirty = 0;
    return run_links();
}

/* ---- drawing -------------------------------------------------------------------------------- */

static const struct { const char *name, *what; } about[] = {
    {"stdio", "open files and sockets, memory, time, signals, pipes"},
    {"rpath", "read files and folders"},
    {"wpath", "write existing files"},
    {"cpath", "create and remove files and folders"},
    {"dpath", "make device nodes"},
    {"tmppath", "the same as cpath here"},
    {"inet", "network sockets (IPv4, IPv6)"},
    {"unix", "unix sockets (Wayland, PipeWire, D-Bus)"},
    {"dns", "name lookups only: TCP to port 53"},
    {"getpw", "read passwd and group"},
    {"proc", "fork, process groups, priorities, signals to others"},
    {"exec", "start other programs (they get these promises too)"},
    {"id", "change user and group"},
    {"tty", "terminal settings"},
    {"fattr", "chmod, utimes"},
    {"chown", "chown"},
    {"flock", "file locks"},
    {"prot_exec", "executable memory: JITs, dlopen()"},
    {"settime", "set the clock"},
    {"route", "network configuration: netlink, interface reads"},
    {"wroute", "change interfaces (ioctls)"},
    {"bpf", "packet sockets"},
    {"drm", "the graphics card"},
    {"vt", "virtual terminals, taking input devices back"},
    {"sandbox", "new namespaces and mounts, for bubblewrap"},
};
#define NABOUT (int)(sizeof about / sizeof about[0])

static int view;    /* 0 processes, 1 profiles, 2 editing */
static int sel, top;

static void frame(const char *keys)
{
    erase();
    attron(A_REVERSE);
    mvhline(0, 0, ' ', COLS);
    mvprintw(0, 1, "pledge -i");
    const char *tabs[] = {"Processes", "Profiles"};
    int x = 12;
    for (int t = 0; t < 2; t++) {
        if ((view == 2 ? 1 : view) == t) attroff(A_REVERSE);
        mvprintw(0, x, " %s ", tabs[t]);
        attron(A_REVERSE);
        x += (int)strlen(tabs[t]) + 3;
    }
    if (!can_change) mvprintw(0, COLS - 37 > x ? COLS - 37 : x, "read-only: doas pledge -i to change");
    attroff(A_REVERSE);
    mvprintw(LINES - 2, 1, "%.*s", COLS - 2, status);
    attron(A_REVERSE);
    mvhline(LINES - 1, 0, ' ', COLS);
    mvprintw(LINES - 1, 1, "%.*s", COLS - 2, keys);
    attroff(A_REVERSE);
}

static void clamp(int n, int rows)
{
    if (sel >= n) sel = n - 1;
    if (sel < 0) sel = 0;
    if (sel < top) top = sel;
    if (sel >= top + rows) top = sel - rows + 1;
    if (top < 0) top = 0;
}

static void draw_procs(void)
{
    frame("Tab profiles  f filtered only  Enter its profile  n new profile  r refresh  q quit");
    int rows = LINES - 5;
    clamp(nprocs, rows);
    attron(A_BOLD);
    mvprintw(1, 1, "%7s  %-10s %-9s %-8s %s", "PID", "USER", "SECCOMP", "PROFILE", "PROGRAM");
    attroff(A_BOLD);
    for (int i = top; i < nprocs && i < top + rows; i++) {
        const struct proc *p = &procs[i];
        if (i == sel) attron(A_REVERSE);
        mvprintw(2 + i - top, 1, "%7d  %-10.10s %-9s %-8s %.*s", p->pid, p->user,
                 p->seccomp == 2 ? "filter" : p->seccomp == 1 ? "strict" : "-",
                 p->profile ? "on" : "-", COLS - 40, p->name);
        if (i == sel) attroff(A_REVERSE);
    }
    if (!nprocs) mvprintw(3, 3, filtered_only ? "no process under a filter" : "no processes");
}

static void draw_profs(void)
{
    frame("Tab processes  Space on/off  Enter edit  n new  l learn  d delete  u links  q quit");
    int rows = LINES - 5;
    clamp(nprofs, rows);
    attron(A_BOLD);
    mvprintw(1, 1, "%-4s %-20s %s", "ON", "PROFILE", "PROMISES");
    attroff(A_BOLD);
    for (int i = top; i < nprofs && i < top + rows; i++) {
        if (i == sel) attron(A_REVERSE);
        mvprintw(2 + i - top, 1, "[%c]  %-20.20s %.*s", profs[i].enabled ? 'x' : ' ', profs[i].name,
                 COLS - 28, profs[i].promises);
        if (i == sel) attroff(A_REVERSE);
    }
    if (!nprofs) mvprintw(3, 3, "no profiles in %s: n makes one, l learns one", PLEDGE_PROFILES);
}

/* editing: the promises, then the unveiled paths, then "add a path" */
static int edit_rows(void) { return NABOUT + ed.nuv + 1 + 2; }

static void draw_edit(void)
{
    char keys[200];
    snprintf(keys, sizeof keys, "Space toggle  a add path  e edit path  d remove path  s save  Esc back%s",
             ed.dirty ? "  (changed)" : "");
    frame(keys);
    int rows = LINES - 5, n = edit_rows();
    clamp(n, rows);
    attron(A_BOLD);
    mvprintw(1, 1, "profile %s: runs %s%s", ed.name, ed.program[0] ? ed.program : "/usr/bin/",
             ed.program[0] ? "" : ed.name);
    attroff(A_BOLD);
    for (int i = top; i < n && i < top + rows; i++) {
        int y = 2 + i - top;
        if (i == sel) attron(A_REVERSE);
        if (i < NABOUT) {
            uint64_t set;
            int on = pledge_parse(about[i].name, &set) == 0 && (ed.set & set) == set && set;
            mvprintw(y, 1, "[%c] %-10s %.*s", on ? 'x' : ' ', about[i].name, COLS - 17, about[i].what);
        } else if (i == NABOUT) {
            mvprintw(y, 1, "[%c] noauto     no automatic unveils (the program, /usr)", ed.noauto ? 'x' : ' ');
        } else if (i == NABOUT + 1 && !strcmp(ed.name, "default")) {
            mvprintw(y, 1, "skip: %.*s", COLS - 8, ed.skip[0] ? ed.skip : "(none; e edits)");
        } else if (i == NABOUT + 1) {
            mvprintw(y, 1, "--- unveiled paths (nothing else is reachable when there is one) ---");
        } else if (i < NABOUT + 2 + ed.nuv) {
            int u = i - NABOUT - 2;
            mvprintw(y, 3, "%-5s %.*s", ed.perms[u], COLS - 10, ed.path[u]);
        } else {
            mvprintw(y, 3, "+ add a path");
        }
        if (i == sel) attroff(A_REVERSE);
    }
}

/* a line of input on the status row; 0: entered, -1: Esc */
static int ask(const char *q, char *buf, size_t size)
{
    size_t len = strlen(buf);
    curs_set(1);
    for (;;) {
        move(LINES - 2, 0);
        clrtoeol();
        mvprintw(LINES - 2, 1, "%s %s", q, buf);
        refresh();
        int c = getch();
        if (c == 27) { curs_set(0); return -1; }
        if (c == '\n' || c == KEY_ENTER) { curs_set(0); return 0; }
        if ((c == KEY_BACKSPACE || c == 127 || c == 8) && len) buf[--len] = 0;
        else if (c >= 32 && c < 127 && len + 1 < size) { buf[len++] = (char)c; buf[len] = 0; }
    }
}

static int yes(const char *q)
{
    char b[8] = "";
    return ask(q, b, sizeof b) == 0 && (b[0] == 'y' || b[0] == 'Y');
}

static int valid_name(const char *n)
{
    if (!*n || *n == '.' || strlen(n) >= 64) return 0;
    for (const char *c = n; *c; c++) if (!isalnum((unsigned char)*c) && !strchr("._+-", *c)) return 0;
    return 1;
}

static int need_root(void)
{
    if (!can_change) say("changing needs root: doas pledge -i");
    return can_change;
}

static void open_edit(const char *name)
{
    char f[PATH_MAX];
    snprintf(f, sizeof f, "%s/%s", PLEDGE_PROFILES, name);
    if (load_edit(f, name) < 0) { say("%s: %s", f, strerror(errno)); return; }
    view = 2;
    sel = top = 0;
}

/* runs pledge -L for the profile name; the result is opened for editing, not saved yet */
static void learn(const char *name)
{
    char cmd[1024], out[PATH_MAX];
    snprintf(cmd, sizeof cmd, "%s", name);
    if (ask("command to learn from (it runs now; quit it when done):", cmd, sizeof cmd) < 0 || !*cmd) return;
    if (ensure_dirs() < 0) { say("%s: %s", PLEDGE_PROFILES, strerror(errno)); return; }
    snprintf(out, sizeof out, "%s/.%s.learned", PLEDGE_PROFILES, name);
    char *argv[64], *p = cmd;
    int n = 0;
    const char *user = getenv("DOAS_USER");
    argv[n++] = (char *)PLEDGE_BIN;
    argv[n++] = (char *)"-L";
    argv[n++] = (char *)"-o";
    argv[n++] = out;
    if (user && *user) { argv[n++] = (char *)"-u"; argv[n++] = (char *)user; }
    argv[n++] = (char *)"--";
    while (*p && n < 62) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        argv[n++] = p;
        while (*p && *p != ' ') p++;
    }
    argv[n] = NULL;
    def_prog_mode();
    endwin();
    printf("pledge: learning %s%s%s; the program runs now\n", name, user ? " as " : "", user ? user : "");
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) { execv(PLEDGE_BIN, argv); _exit(127); }
    int st = 0;
    if (pid > 0) while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    printf("press Enter to go back");
    fflush(stdout);
    int c;
    while ((c = getchar()) != '\n' && c != EOF) {}
    reset_prog_mode();
    refresh();
    if (access(out, R_OK) < 0) { say("learning wrote nothing"); return; }
    /* the learned lines, into the profile (kept: its program and comments) */
    char f[PATH_MAX];
    snprintf(f, sizeof f, "%s/%s", PLEDGE_PROFILES, name);
    static struct edit old;
    int had = load_edit(f, name) == 0 && access(f, F_OK) == 0;
    old = ed;
    load_edit(out, name);
    unlink(out);
    if (had) { memcpy(ed.program, old.program, sizeof ed.program); ed.noauto = old.noauto; }
    ed.dirty = 1;
    view = 2;
    sel = top = 0;
    say("learned: check it, then s saves");
}

/* ---- keys ----------------------------------------------------------------------------------- */

static void key_procs(int c)
{
    if (c == 'f') { filtered_only = !filtered_only; scan_procs(); sel = 0; }
    else if (c == 'r') scan_procs();
    else if ((c == '\n' || c == KEY_ENTER || c == 'n') && nprocs) {
        const char *name = procs[sel].name;
        if (c == 'n' && !need_root()) return;
        /* a process may call itself anything, ../passwd too */
        if (!valid_name(name)) { say("not a program name: %s", name); return; }
        char f[PATH_MAX];
        snprintf(f, sizeof f, "%s/%s", PLEDGE_PROFILES, name);
        if (access(f, F_OK) == 0 || c == 'n') open_edit(name);
        else say("%s has no profile: n makes one", name);
    }
}

static void key_profs(int c)
{
    if (c == 'r') { scan_profs(); return; }
    if (c == 'u') {
        if (!need_root()) return;
        say(run_links() < 0 ? "pledge -U failed" : "links in %s made again", BINDIR);
        return;
    }
    if (c == 'n' || c == 'l') {
        if (!need_root()) return;
        char name[64] = "";
        if (ask("program name (in /usr/bin):", name, sizeof name) < 0) return;
        if (!valid_name(name)) { say("not a program name: %s", name); return; }
        if (c == 'l') learn(name); else open_edit(name);
        return;
    }
    if (!nprofs) return;
    struct prof *p = &profs[sel];
    if (c == ' ') {
        if (!need_root()) return;
        if (set_enabled(p->name, !p->enabled) < 0) say("%s: %s", p->name, strerror(errno));
        else say("%s %s: from its next start", p->name, p->enabled ? "off" : "on");
        scan_profs();
    } else if (c == '\n' || c == KEY_ENTER) {
        open_edit(p->name);
    } else if (c == 'd') {
        if (!need_root()) return;
        char q[128];
        snprintf(q, sizeof q, "delete the profile %s? (y/n)", p->name);
        if (!yes(q)) return;
        char f[PATH_MAX];
        snprintf(f, sizeof f, "%s/%s", PLEDGE_PROFILES, p->name);
        if (unlink(f) < 0 || run_links() < 0) say("%s: %s", f, strerror(errno));
        else say("%s deleted", p->name);
        scan_profs();
    }
}

static void key_edit(int c)
{
    int uv = sel - NABOUT - 2;
    if (c == 27 || c == 'q') {
        if (ed.dirty && can_change && !yes("not saved: leave anyway? (y/n)")) return;
        view = 1;
        sel = top = 0;
        scan_profs();
        return;
    }
    if (!strchr(" aeds", c) || !need_root()) return;
    if (c == 's') {
        if (save_edit() < 0) say("saving %s: %s", ed.name, strerror(errno));
        else say("%s saved: from its next start%s", ed.name, ed.off ? " (it is off)" : "");
    } else if (c == ' ' && sel < NABOUT) {
        uint64_t set;
        if (pledge_parse(about[sel].name, &set) == 0 && set) { ed.set ^= set; ed.dirty = 1; }
    } else if (c == ' ' && sel == NABOUT) {
        ed.noauto = !ed.noauto;
        ed.dirty = 1;
    } else if ((c == 'e' || c == ' ') && sel == NABOUT + 1 && !strcmp(ed.name, "default")) {
        char line[sizeof ed.skip];
        snprintf(line, sizeof line, "%s", ed.skip);
        if (ask("programs the default never applies to (names, * patterns):", line, sizeof line) < 0) return;
        snprintf(ed.skip, sizeof ed.skip, "%s", line);
        ed.dirty = 1;
    } else if (c == 'd' && uv >= 0 && uv < ed.nuv) {
        memmove(ed.perms[uv], ed.perms[uv + 1], (size_t)(ed.nuv - uv - 1) * sizeof ed.perms[0]);
        memmove(ed.path[uv], ed.path[uv + 1], (size_t)(ed.nuv - uv - 1) * sizeof ed.path[0]);
        ed.nuv--;
        ed.dirty = 1;
    } else if (c == 'a' || (c == 'e' && uv >= 0 && uv < ed.nuv) || (c == ' ' && uv == ed.nuv)) {
        int at = c == 'e' ? uv : ed.nuv;
        if (at >= MAXUV) { say("too many paths"); return; }
        char line[PATH_MAX + 8] = "";
        if (c == 'e') snprintf(line, sizeof line, "%s %s", ed.perms[at], ed.path[at]);
        if (ask("perms (r w x c, - for none) and path (/... or ~/...):", line, sizeof line) < 0) return;
        char perms[8], path[PATH_MAX];
        if (sscanf(line, "%7s %4095[^\n]", perms, path) != 2 || strspn(perms, "rwxc-") != strlen(perms) ||
            (path[0] != '/' && path[0] != '~')) {
            say("not understood: %s", line);
            return;
        }
        snprintf(ed.perms[at], sizeof ed.perms[at], "%s", perms);
        snprintf(ed.path[at], sizeof ed.path[at], "%s", path);
        if (at == ed.nuv) ed.nuv++;
        ed.dirty = 1;
    }
}

int main(void)
{
    setlocale(LC_ALL, "");
    can_change = geteuid() == 0;
    if (!isatty(0) || !isatty(1)) { fprintf(stderr, "pledge -i: needs a terminal\n"); return 1; }
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    set_escdelay(25);
    curs_set(0);
    scan_procs();
    scan_profs();
    say("a profile applies at the program's next start; a running process keeps its filter");
    for (;;) {
        if (view == 0) draw_procs(); else if (view == 1) draw_profs(); else draw_edit();
        refresh();
        int c = getch();
        int n = view == 0 ? nprocs : view == 1 ? nprofs : edit_rows();
        if (c == KEY_RESIZE) continue;
        status[0] = 0;
        if (c == KEY_UP || c == 'k') { sel--; continue; }
        if (c == KEY_DOWN || c == 'j') { sel++; continue; }
        if (c == KEY_PPAGE) { sel -= LINES - 5; continue; }
        if (c == KEY_NPAGE) { sel += LINES - 5; continue; }
        if (c == KEY_HOME) { sel = 0; continue; }
        if (c == KEY_END) { sel = n - 1; continue; }
        if (view != 2 && c == 'q') break;
        if (view != 2 && c == '\t') { view = !view; sel = top = 0; if (view) scan_profs(); else scan_procs(); continue; }
        if (view == 0) key_procs(c); else if (view == 1) key_profs(c); else key_edit(c);
    }
    endwin();
    return 0;
}
