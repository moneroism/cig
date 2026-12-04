/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * profile.c - the profiles in /etc/pledge. A link /etc/pledge/bin/<name> -> pledge (first in
 * PATH) starts <name> under the profile /etc/pledge/<name>, or /etc/pledge/default when it has
 * none (pledge -a: the same for a command given to it, as launchers do):
 *   promises stdio rpath inet dns
 *   unveil r /etc/ssl                 (perms r w x c; ~ = the home of the user running it)
 *   program /usr/bin/<name>           (the default; then /usr/sbin/<name>)
 *   noauto                            (no automatic unveils, as pledge -n)
 *   skip doas su smoke ...            (default only: programs it never applies to)
 * Only root's: a profile (or the folder) another user can change is refused. */
#include <errno.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pledge.h"
#include "learn.h"

static int roots(const char *path, char *err, size_t esize)
{
    struct stat st;
    if (stat(path, &st) < 0) { snprintf(err, esize, "%s: %s", path, strerror(errno)); return -1; }
    if (st.st_uid != 0 || st.st_mode & 022) {
        snprintf(err, esize, "%s: not root's alone (owner and mode): refused", path);
        return -1;
    }
    return 0;
}

/* skip lines of the default profile: is name among them? */
static int skipped(const char *s, const char *name)
{
    size_t n = strlen(name);
    while (*s) {
        while (*s == ' ' || *s == '\t') s++;
        size_t l = strcspn(s, " \t");
        if (l == n && !strncmp(s, name, n)) return 1;
        s += l;
    }
    return 0;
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
    if (access(file, F_OK) < 0) {     /* none of its own: the default, unless it skips name */
        snprintf(file, sizeof file, "%s/default", PLEDGE_PROFILES);
        if (access(file, F_OK) < 0) return -2;
        dflt = 1;
    }
    if (roots(PLEDGE_PROFILES, err, esize) < 0 || roots(file, err, esize) < 0) return -1;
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
        } else if (dflt && !strncmp(s, "skip ", 5)) {
            if (skipped(s + 5, name)) { fclose(f); return -2; }
        } else {
            goto bad;
        }
    }
    fclose(f);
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
