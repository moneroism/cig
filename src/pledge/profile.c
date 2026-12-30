/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * profile.c - the profiles in /etc/pledge. A link /etc/pledge/bin/<name> -> pledge (first in
 * PATH) starts <name> under the profile /etc/pledge/<name>, or /etc/pledge/default when it has
 * none (pledge -a: the same for a command given to it, as launchers do):
 *   promises stdio rpath inet dns
 *   unveil r /etc/ssl                 (perms r w x c; ~ = the home of the user running it)
 *   program /usr/bin/<name>           (the default; then /usr/sbin/<name>)
 *   noauto                            (no automatic unveils, as pledge -n)
 *   umask 022                         (when root starts it: what it installs, others may read)
 *   skip doas su smoke cig-*          (default only: programs it never applies to; desktops, file
 *                                      managers and terminals are known by their menu entries)
 *   off                               (turned off; the default applies instead)
 * Only root's: a profile (or the folder) another user can change is refused. */
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "pledge.h"
#include "learn.h"

#ifndef PROFILE_OWNER         /* the test has its own */
#define PROFILE_OWNER 0
#endif

int profile_roots(const char *path, char *err, size_t esize)
{
    struct stat st;
    if (stat(path, &st) < 0) { snprintf(err, esize, "%s: %s", path, strerror(errno)); return -1; }
    if (st.st_uid != PROFILE_OWNER || st.st_mode & 022) {
        snprintf(err, esize, "%s: not root's alone (owner and mode): refused", path);
        return -1;
    }
    return 0;
}

/* skip lines of the default profile: does a name or pattern there match name? */
static int skipped(const char *s, const char *name)
{
    char w[128];
    while (*s) {
        while (*s == ' ' || *s == '\t') s++;
        size_t l = strcspn(s, " \t");
        if (!l) break;
        snprintf(w, sizeof w, "%.*s", (int)(l < sizeof w ? l : sizeof w - 1), s);
        if (!fnmatch(w, name, 0)) return 1;
        s += l;
    }
    return 0;
}

#ifndef PROFILE_SHARE         /* the test has its own */
#define PROFILE_SHARE "/usr/share", "/usr/lib/alpine/share"
#endif

static char **others;       /* the programs that start others, by their desktop entries */
static size_t nothers;

/* those of a folder of entries: with any, all (login sessions); else those whose Categories say file
 * manager or terminal */
static void entries_of(const char *dir, int any)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n < 9 || strcmp(e->d_name + n - 8, ".desktop")) continue;
        char f[PATH_MAX], line[4096], name[256] = "";
        snprintf(f, sizeof f, "%s/%s", dir, e->d_name);
        FILE *x = fopen(f, "re");
        if (!x) continue;
        int starts = any, here = 0;
        while (fgets(line, sizeof line, x)) {
            line[strcspn(line, "\n")] = 0;
            if (*line == '[') here = !strcmp(line, "[Desktop Entry]");
            if (!here) continue;
            if (!strncmp(line, "Exec=", 5)) {
                char *c = line + 5, *b;
                c += strspn(c, " \"");
                c[strcspn(c, " \"")] = 0;
                b = strrchr(c, '/');
                snprintf(name, sizeof name, "%s", b ? b + 1 : c);
            } else if (!strncmp(line, "Categories=", 11)) {
                char c[4200];
                snprintf(c, sizeof c, ";%s;", line + 11);
                if (strstr(c, ";FileManager;") || strstr(c, ";TerminalEmulator;")) starts = 1;
            }
        }
        fclose(x);
        if (!*name || !starts) continue;
        char **more = realloc(others, (nothers + 1) * sizeof *others);
        if (more) others = more;
        if (!more || !(others[nothers] = strdup(name))) abort();     /* never a wrong "no" */
        nothers++;
    }
    if (d) closedir(d);
}

/* a desktop, a file manager or a terminal: what it starts would inherit the default profile, and
 * lose doas or be killed (Hyprland by another name than the skip line's, Firefox from Dolphin).
 * The entries are read once: pledge -U asks for every program in /usr/bin */
static int starts_others(const char *name)
{
    static const char *share[] = { PROFILE_SHARE };
    static int read_;
    for (size_t i = 0; !read_ && i < sizeof share / sizeof *share; i++) {
        char d[PATH_MAX];
        snprintf(d, sizeof d, "%s/wayland-sessions", share[i]);
        entries_of(d, 1);
        snprintf(d, sizeof d, "%s/applications", share[i]);
        entries_of(d, 0);
    }
    read_ = 1;
    for (size_t i = 0; i < nothers; i++) if (!strcmp(others[i], name)) return 1;
    return 0;
}

/* missing, or turned off (a line "off"): 1 */
static int is_off(const char *file)
{
    FILE *f = fopen(file, "re");
    if (!f) return 1;
    char l[256];
    int off = 0;
    while (!off && fgets(l, sizeof l, f)) off = !strcmp(l, "off\n") || !strcmp(l, "off");
    fclose(f);
    return off;
}

int profile_load(const char *name, char *promises, size_t psize, char *program, int *noauto,
                 char *err, size_t esize)
{
    char file[PATH_MAX], line[PATH_MAX + 64];
    if (!*name || strchr(name, '/') || name[0] == '.' || !strcmp(name, "default")) {
        snprintf(err, esize, "%s: not a profile name", name);
        return -1;
    }
    snprintf(file, sizeof file, "%s/%s", PLEDGE_PROFILES, name);
    int dflt = 0;
    if (is_off(file)) {
        /* none of its own (or it is off): the default, never for root (its tools need
         * mounts, modules, ...), unless a skip line names the program */
        snprintf(file, sizeof file, "%s/default", PLEDGE_PROFILES);
        if (getuid() == 0 || is_off(file)) return -2;
        dflt = 1;
    }
    if (profile_roots(PLEDGE_PROFILES, err, esize) < 0 || profile_roots(file, err, esize) < 0) return -1;
    FILE *f = fopen(file, "re");
    if (!f) { snprintf(err, esize, "%s: %s", file, strerror(errno)); return -1; }
    const char *home = NULL;
    struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_dir && *pw->pw_dir) home = pw->pw_dir;
    int unveils = 0, n = 0, have_promises = 0;
    promises[0] = program[0] = 0;
    *noauto = 0;
    while (fgets(line, sizeof line, f)) {
        n++;
        line[strcspn(line, "\n")] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (!*s || *s == '#') continue;
        if (!strncmp(s, "promises ", 9) || !strcmp(s, "promises")) {
            snprintf(promises, psize, "%s", s[8] ? s + 9 : "");
            have_promises = 1;
        } else if (!strncmp(s, "unveil ", 7)) {
            char perms[8], path[PATH_MAX], full[PATH_MAX];
            if (sscanf(s + 7, "%7s %4095[^\n]", perms, path) != 2) goto bad;
            if (path[0] == '~' && (path[1] == '/' || !path[1])) {
                if (!home) continue;          /* no home: nothing to unveil there */
                snprintf(full, sizeof full, "%s%s", home, path + 1);
            } else if (path[0] == '/') {
                snprintf(full, sizeof full, "%s", path);
            } else goto bad;
            if (access(full, F_OK) < 0) continue;   /* missing now: stays out of reach */
            if (unveil(full, strcmp(perms, "-") ? perms : "") < 0) {
                snprintf(err, esize, "%s line %d: %s", file, n, pledge_errmsg());
                fclose(f);
                return -1;
            }
            unveils++;
        } else if (!strncmp(s, "program ", 8) && s[8] == '/') {
            snprintf(program, PATH_MAX, "%s", s + 8);
        } else if (!strcmp(s, "noauto")) {
            *noauto = 1;
        } else if (!strncmp(s, "umask ", 6)) {
            char *e;
            unsigned long m = strtoul(s + 6, &e, 8);
            if (e == s + 6 || *e || m > 0777) goto bad;
            if (getuid() == 0) umask((mode_t)m);     /* a user's own stays */
        } else if (!strcmp(s, "off")) {
        } else if (dflt && !strncmp(s, "skip ", 5)) {
            if (skipped(s + 5, name)) { fclose(f); return -2; }
        } else {
            goto bad;
        }
    }
    fclose(f);
    if (dflt && starts_others(name)) return -2;
    if (!have_promises) {
        snprintf(err, esize, "%s: no promises line", file);
        return -1;
    }
    if (dflt) program[0] = 0;        /* the default's program line means nothing */
    return unveils;
bad:
    snprintf(err, esize, "%s line %d: not understood: %s", file, n, line);
    fclose(f);
    return -1;
}

/* ---- the links ------------------------------------------------------------------------------ */

static int set_id(const char *p)        /* setuid, setgid or file capabilities */
{
    struct stat st;
    if (stat(p, &st) < 0 || !S_ISREG(st.st_mode)) return 1;
    if (st.st_mode & 06000) return 1;
    return getxattr(p, "security.capability", NULL, 0) >= 0;
}

/* a setuid program gains nothing under a filter (no_new_privs): the default profile leaves it
 * alone, by whatever name or launcher it is started. One of its own still applies */
int profile_exempt(const char *name, const char *exe)
{
    char file[PATH_MAX];
    snprintf(file, sizeof file, "%s/%s", PLEDGE_PROFILES, name);
    return is_off(file) && set_id(exe);
}

static int in_skip(const char *skips, const char *name)
{
    char w[128];
    const char *s = skips;
    while (*s) {
        while (*s == ' ' || *s == '\t' || *s == '\n') s++;
        size_t l = strcspn(s, " \t\n");
        if (!l) break;
        snprintf(w, sizeof w, "%.*s", (int)(l < sizeof w ? l : sizeof w - 1), s);
        if (!fnmatch(w, name, 0)) return 1;
        s += l;
    }
    return 0;
}

int profile_links(const char *pledge_bin, int verbose)
{
    char bindir[512], f[PATH_MAX], l[PATH_MAX];
    snprintf(bindir, sizeof bindir, "%s/bin", PLEDGE_PROFILES);
    if ((mkdir(PLEDGE_PROFILES, 0755) < 0 && errno != EEXIST) ||
        (mkdir(bindir, 0755) < 0 && errno != EEXIST) ||
        chmod(PLEDGE_PROFILES, 0755) < 0 || chmod(bindir, 0755) < 0) {
        fprintf(stderr, "pledge: %s: %s\n", bindir, strerror(errno));
        return -1;
    }
    /* the default's skip lines; without a default (or off), only programs with a profile */
    static char skips[8192];
    skips[0] = 0;
    snprintf(f, sizeof f, "%s/default", PLEDGE_PROFILES);
    int dflt = !is_off(f);
    if (dflt) {
        FILE *d = fopen(f, "re");
        char line[1024];
        while (d && fgets(line, sizeof line, d))
            if (!strncmp(line, "skip ", 5) && strlen(skips) + strlen(line) < sizeof skips)
                strcat(skips, line + 4);
        if (d) fclose(d);
    }
    int made = 0, gone = 0;
    /* wanted: every program in /usr/bin the default may take (not setuid or with
     * capabilities, not a BusyBox applet, not skipped), and every profile of its own */
    DIR *u = opendir("/usr/bin");
    struct dirent *e;
    while (dflt && u && (e = readdir(u))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "pledge")) continue;
        snprintf(f, sizeof f, "/usr/bin/%s", e->d_name);
        char real[PATH_MAX];
        if (!realpath(f, real) || access(real, X_OK) < 0 || set_id(real)) continue;
        const char *b = strrchr(real, '/') + 1;
        if (!strcmp(b, "busybox") || !strcmp(b, "pledge") || in_skip(skips, e->d_name) ||
            starts_others(e->d_name)) continue;
        snprintf(l, sizeof l, "%s/%s", bindir, e->d_name);
        if (symlink(pledge_bin, l) == 0) made++;
    }
    if (u) closedir(u);
    DIR *p = opendir(PLEDGE_PROFILES);
    while (p && (e = readdir(p))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "default") || !strcmp(e->d_name, "bin")) continue;
        snprintf(f, sizeof f, "%s/%s", PLEDGE_PROFILES, e->d_name);
        snprintf(l, sizeof l, "%s/%s", bindir, e->d_name);
        if (!is_off(f) && symlink(pledge_bin, l) == 0) made++;
    }
    if (p) closedir(p);
    /* links nothing applies to any more go */
    DIR *b = opendir(bindir);
    while (b && (e = readdir(b))) {
        if (e->d_name[0] == '.') continue;
        snprintf(f, sizeof f, "%s/%s", PLEDGE_PROFILES, e->d_name);
        snprintf(l, sizeof l, "/usr/bin/%s", e->d_name);
        char real[PATH_MAX];
        int keep = !is_off(f) ||
                   (dflt && realpath(l, real) && !set_id(real) && !in_skip(skips, e->d_name) &&
                    !starts_others(e->d_name) &&
                    strcmp(strrchr(real, '/') + 1, "busybox"));
        if (!keep && unlinkat(dirfd(b), e->d_name, 0) == 0) gone++;
    }
    if (b) closedir(b);
    if (verbose && (made || gone)) printf("pledge: %d link(s) made, %d removed (%s)\n", made, gone, bindir);
    return 0;
}
