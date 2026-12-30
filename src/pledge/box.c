/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * box.c - pledge -B <name>: a program in a box (docs/box.md). It believes it has the whole home
 * folder: HOME is ~/.boxes/<name>, and it may do there what it likes. Landlock keeps the real
 * home, other boxes and everything else not listed here out of reach. Its temporary and runtime
 * folders are its own too. From the real home it sees
 *   - what /etc/box/default and /etc/box/<name> unveil (~/Shared), linked to the same place in the box
 *   - the files and folders its user names on its command line
 * The box is entered once: what a boxed program starts is in the same box.
 *
 * Everything made in the box folder is made without following links: the program that ran there
 * before may have left some that lead out. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pledge.h"
#include "box.h"
#include "learn.h"

#define N(a) (sizeof (a) / sizeof *(a))

static char *err;
static size_t esize;
/* the folders boxed programs write to: a link in one of them may be a trap (named()) */
static char *shares[64];
static size_t nshares;
/* the links show() made or found, as they are in the box: "Shared", "Documents/tax" */
static char *shown[64];
static size_t nshown;

static int fail(const char *what, const char *why)
{
    snprintf(err, esize, "box: %s: %s", what, why);
    return -1;
}

/* the folder name in the folder dir (made when missing), opened; it must be the user's own */
static int folder(int dir, const char *name)
{
    struct stat st;
    if (mkdirat(dir, name, 0700) < 0 && errno != EEXIST) return -1;
    int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, &st) < 0 || st.st_uid != getuid() || st.st_mode & 022) {
        close(fd);
        errno = EPERM;
        return -1;
    }
    return fd;
}

/* the folder path below dir, each part as folder() does; dir stays open */
static int folders(int dir, const char *path)
{
    char part[NAME_MAX + 1];
    int fd = dup(dir);
    while (fd >= 0 && *path) {
        size_t l = strcspn(path, "/");
        if (l > NAME_MAX) { close(fd); errno = ENAMETOOLONG; return -1; }
        if (l) {
            snprintf(part, sizeof part, "%.*s", (int)l, path);
            if (!strcmp(part, "..")) { close(fd); errno = EINVAL; return -1; }
            int n = folder(fd, part);
            int e = errno;
            close(fd);
            errno = e;
            fd = n;
        }
        path += l;
        while (*path == '/') path++;
    }
    return fd;
}

/* is path the folder, or in it? */
static int in(const char *path, const char *dir)
{
    size_t l = strlen(dir);
    while (l && dir[l - 1] == '/') l--;
    return !strncmp(path, dir, l) && (path[l] == '/' || !path[l]);
}

/* ~/rel (the real one) at the same place in the box, by a link */
static void show(int box, const char *home, const char *rel)
{
    char up[PATH_MAX], to[PATH_MAX], now[PATH_MAX];
    snprintf(up, sizeof up, "%s", rel);
    char *name = strrchr(up, '/');
    if (name) *name++ = 0; else name = up;
    int d = name == up ? dup(box) : folders(box, up);
    if (d < 0) return;
    if (nshown < N(shown) && (shown[nshown] = strdup(rel))) nshown++;
    if (snprintf(to, sizeof to, "%s/%s", home, rel) < (int)sizeof to) {
        ssize_t l = readlinkat(d, name, now, sizeof now - 1);
        if (l >= 0) now[l] = 0;
        if (l < 0 || strcmp(now, to)) {
            /* an old link or an empty folder makes room; anything the program keeps there stays */
            if (l >= 0) unlinkat(d, name, 0); else unlinkat(d, name, AT_REMOVEDIR);
            if (symlinkat(to, d, name) < 0)
                fprintf(stderr, "pledge: box: ~/%s stays the box's own: it is not empty\n", rel);
        }
    }
    close(d);
}

/* the links of shares that have ended go. The ones there are stand in ~/.boxes/.<name>.links, where
 * no boxed program can write. Only a link that is still the one show() made is taken away */
static void ended(int boxes, int box, const char *home, const char *name)
{
    char file[NAME_MAX + 1], rel[PATH_MAX], to[PATH_MAX], now[PATH_MAX];
    size_t same = 0, lines = 0;
    struct stat st;
    if (snprintf(file, sizeof file, ".%s.links", name) >= (int)sizeof file) return;
    int fd = openat(boxes, file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "r");
    while (f && fgets(rel, sizeof rel, f)) {
        rel[strcspn(rel, "\n")] = 0;
        size_t i = 0;
        lines++;
        while (i < nshown && strcmp(shown[i], rel)) i++;
        if (i < nshown) { same++; continue; }
        if (!*rel || fstatat(box, rel, &st, AT_SYMLINK_NOFOLLOW) < 0 || !S_ISLNK(st.st_mode)) continue;
        snprintf(now, sizeof now, "%s", rel);
        char *last = strrchr(now, '/');
        if (last) *last = 0;
        int d = last ? folders(box, now) : dup(box);
        last = last ? rel + (last - now) + 1 : rel;
        ssize_t l = d < 0 ? -1 : readlinkat(d, last, now, sizeof now - 1);
        if (l >= 0) {
            now[l] = 0;
            if (snprintf(to, sizeof to, "%s/%s", home, rel) < (int)sizeof to && !strcmp(now, to)) unlinkat(d, last, 0);
        }
        if (d >= 0) close(d);
    }
    if (f) fclose(f);
    if (same == nshown && lines == nshown) return;
    fd = openat(boxes, file, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    for (size_t i = 0; fd >= 0 && i < nshown; i++) dprintf(fd, "%s\n", shown[i]);
    if (fd >= 0) close(fd);
}

/* one file of /etc/box. *on: 1 on, 0 off, unchanged when it says neither. With box < 0 only that
 * is read. 0, or -1 (err) */
static int settings(const char *name, const char *home, int box, int *on)
{
    char file[PATH_MAX], line[PATH_MAX + 64], perms[8], path[PATH_MAX], full[PATH_MAX];
    snprintf(file, sizeof file, "%s/%s", BOX_SETTINGS, name);
    FILE *f = fopen(file, "re");
    if (!f) return errno == ENOENT ? 0 : fail(file, strerror(errno));
    if (profile_roots(BOX_SETTINGS, err, esize) < 0 || profile_roots(file, err, esize) < 0) { fclose(f); return -1; }
    for (int n = 1; fgets(line, sizeof line, f); n++) {
        line[strcspn(line, "\n")] = 0;
        char *s = line + strspn(line, " \t");
        if (!*s || *s == '#') continue;
        if (!strcmp(s, "on") || !strcmp(s, "off")) { *on = !s[2]; continue; }
        int home_path = 0;
        if (strncmp(s, "unveil ", 7) || sscanf(s + 7, "%7s %4095[^\n]", perms, path) != 2 ||
            !((home_path = !strncmp(path, "~/", 2)) || path[0] == '/') || strstr(path, "/../")) {
            snprintf(err, esize, "%s line %d: not understood: %s", file, n, s);
            fclose(f);
            return -1;
        }
        if (box < 0) continue;
        if (home_path) {
            char *e = path + strlen(path);
            while (e > path + 3 && e[-1] == '/') *--e = 0;
            snprintf(full, sizeof full, "%s/%s", home, path + 2);
            for (char *p = full + strlen(home) + 1; strchr(perms, 'c') && p; ) {
                if ((p = strchr(p, '/'))) *p = 0;
                int no = mkdir(full, 0700) < 0 && errno != EEXIST;
                if (p) *p++ = '/';
                if (!no) continue;
                fail(full, strerror(errno));
                fclose(f);
                return -1;
            }
        } else snprintf(full, sizeof full, "%s", path);
        if (access(full, F_OK) < 0) continue;          /* missing now: out of reach */
        if (unveil(full, perms) < 0) { snprintf(err, esize, "%s line %d: %s", file, n, pledge_errmsg()); fclose(f); return -1; }
        if (strpbrk(perms, "wc") && nshares < N(shares) && (shares[nshares] = realpath(full, NULL))) nshares++;
        if (home_path) show(box, home, path + 2);
    }
    fclose(f);
    return 0;
}

/* "file:///a%20b" as a path; anything else as it is */
static void plain(const char *arg, char *out)
{
    size_t o = 0;
    if (strncmp(arg, "file://", 7)) { snprintf(out, PATH_MAX, "%s", arg); return; }
    for (arg += 7; *arg && *arg != '?' && *arg != '#' && o < PATH_MAX - 1; arg++) {
        unsigned c;
        if (*arg == '%' && strspn(arg + 1, "0123456789abcdefABCDEF") >= 2 && sscanf(arg + 1, "%2x", &c) == 1) {
            out[o++] = (char)c;
            arg += 2;
        } else out[o++] = *arg;
    }
    out[o] = 0;
}

/* does the way to path go through a folder boxed programs write to, and out of it again? Then one
 * of them may have made the link: "photo.jpg" in ~/Shared that leads to a key in ~/.ssh */
static int trap(const char *path, const char *real, const char *boxes)
{
    char p[PATH_MAX], r[PATH_MAX];
    snprintf(p, sizeof p, "%s", path);
    for (char *e = p; (e = strchr(e + 1, '/')); *e = '/') {
        *e = 0;
        if (!realpath(p, r)) continue;
        if (in(r, boxes) && !in(real, boxes)) return 1;
        for (size_t i = 0; i < nshares; i++)
            if (in(r, shares[i]) && !in(real, shares[i])) return 1;
    }
    return 0;
}

/* what the user names on the command line: the program may read and change that, and only that.
 * Never the home folder itself, what it is in, or other boxes */
static int named(char **args, const char *home, const char *boxes)
{
    char p[PATH_MAX], real[PATH_MAX];
    struct stat st;
    for (; *args; args++) {
        plain(*args, p);
        if (!*p || *p == '-' || !realpath(p, real) || stat(real, &st) < 0) continue;
        if (in(home, real) || in(real, boxes) || in(real, "/usr") || in(real, "/proc") || in(real, "/dev")) continue;
        if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) continue;
        if (trap(p, real, boxes)) {
            fprintf(stderr, "pledge: box: %s is a link out of a folder that boxed programs write to: not opened\n", p);
            continue;
        }
        if (unveil(real, S_ISDIR(st.st_mode) ? "rwc" : "rw") < 0) return fail(real, pledge_errmsg());
    }
    return 0;
}

/* a path of its own in the environment: libwayland and PipeWire take whole paths, so the program
 * finds their sockets though its runtime folder is another one */
static int whole(const char *var, const char *def, const char *run)
{
    char p[PATH_MAX];
    const char *v = getenv(var);
    if (!v || !*v) v = def;
    if (!v || *v == '/') return 0;
    snprintf(p, sizeof p, "%s/%s", run, v);
    return setenv(var, p, 1);
}

int box_enter(const char *name, int on, char **args, char *errbuf, size_t errsize)
{
    static const struct { const char *path, *perms; } sees[] = {
        {"/usr", "rx"}, {"/etc", "r"}, {"/proc", "r"}, {"/sys", "r"},
        {"/var/lib/alpine-apps", "r"}, {"/var/cache/fontconfig", "r"},
        {"/dev/null", "rw"}, {"/dev/zero", "rw"}, {"/dev/full", "rw"}, {"/dev/random", "r"}, {"/dev/urandom", "r"},
        {"/dev/shm", "rwc"}, {"/dev/dri", "rw"}, {"/dev/snd", "rw"},
    };
    static const char *const gone[] = {"XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "OLDPWD",
                                       "SWAYSOCK", "I3SOCK", "SSH_AUTH_SOCK", "GPG_AGENT_INFO"};
    char home[PATH_MAX], boxes[PATH_MAX], own[PATH_MAX], tmp[PATH_MAX], run[PATH_MAX], pulse[PATH_MAX];
    err = errbuf;
    esize = errsize;

    if (!*name || *name == '.' || strchr(name, '/') || !strcmp(name, "default")) return fail(name, "not a name for a box");
    if (getuid() == 0 || getenv(BOX_ENV)) return 0;      /* root's; or already in one */
    struct passwd *pw = getpwuid(getuid());
    if (!pw || !pw->pw_dir || !realpath(pw->pw_dir, home) || !home[1]) return fail("home folder", "none");
    if (settings("default", home, -1, &on) < 0 || settings(name, home, -1, &on) < 0) return -1;
    if (!on) return 0;
    if (box_names(args) < 0) return fail("command line", strerror(errno));

    if (snprintf(boxes, sizeof boxes, "%s/%s", home, BOX_FOLDER) >= (int)sizeof boxes ||
        snprintf(own, sizeof own, "%s/%s", boxes, name) >= (int)sizeof own) return fail(name, "path too long");
    struct stat st;
    int new_ = lstat(own, &st) < 0;
    int h = open(home, O_RDONLY | O_DIRECTORY | O_CLOEXEC), b = h < 0 ? -1 : folder(h, BOX_FOLDER), box = b < 0 ? -1 : folder(b, name);
    if (box < 0) return fail(own, strerror(errno));

    /* temporary files: in memory and gone at the next start of the machine, but not in the
     * /tmp everyone shares */
    char mine[64];
    snprintf(mine, sizeof mine, "box-%u", (unsigned)getuid());
    int t = open("/tmp", O_RDONLY | O_DIRECTORY | O_CLOEXEC), tu = t < 0 ? -1 : folder(t, mine), tb = tu < 0 ? -1 : folder(tu, name);
    if (tb < 0) return fail("/tmp", strerror(errno));
    snprintf(tmp, sizeof tmp, "/tmp/%s/%s", mine, name);
    const char *r = getenv("XDG_RUNTIME_DIR");
    if (r && *r == '/') {
        int d = open(r, O_RDONLY | O_DIRECTORY | O_CLOEXEC), rb = d < 0 ? -1 : folder(d, "box"), rn = rb < 0 ? -1 : folder(rb, name);
        if (rn < 0) return fail(r, strerror(errno));
        snprintf(run, sizeof run, "%s/box/%s", r, name);
        snprintf(pulse, sizeof pulse, "%s/pulse", r);
        if (whole("WAYLAND_DISPLAY", "wayland-0", r) < 0 || whole("PIPEWIRE_REMOTE", "pipewire-0", r) < 0 ||
            (!getenv("PULSE_SERVER") && setenv("PULSE_RUNTIME_PATH", pulse, 1) < 0) ||
            setenv("XDG_RUNTIME_DIR", run, 1) < 0) return fail("setenv", strerror(errno));
        if (unveil(run, "rwc") < 0) return fail(run, pledge_errmsg());
        close(d); close(rb); close(rn);
    }

    for (size_t i = 0; i < N(sees); i++)
        if (access(sees[i].path, F_OK) == 0 && unveil(sees[i].path, sees[i].perms) < 0) return fail(sees[i].path, pledge_errmsg());
    if (unveil(own, "rwc") < 0 || unveil(tmp, "rwc") < 0) return fail(own, pledge_errmsg());
    if (settings("default", home, box, &on) < 0 || settings(name, home, box, &on) < 0 || named(args, home, boxes) < 0) return -1;
    ended(b, box, home, name);

    /* a new box has what a home folder usually has: some programs complain without */
    static const char *const usual[] = {"Documents", "Music", "Pictures", "Videos"};
    if (new_) for (size_t i = 0; i < N(usual); i++) close(folder(box, usual[i]));

    /* downloads into the folder every box shares: in the box nobody would look for them */
    int c = fstatat(box, "Shared", &st, 0) == 0 ? folder(box, ".config") : -1;
    int u = c < 0 ? -1 : openat(c, "user-dirs.dirs", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (u >= 0) dprintf(u, "XDG_DOWNLOAD_DIR=\"$HOME/Shared\"\n");

    for (size_t i = 0; i < N(gone); i++) unsetenv(gone[i]);
    if (setenv("HOME", own, 1) < 0 || setenv("TMPDIR", tmp, 1) < 0 || setenv(BOX_ENV, name, 1) < 0)
        return fail("setenv", strerror(errno));
    /* the folder it is started in, if it may see that; else its home. A name on the command
     * line that is relative has to keep its meaning, so the caller makes those whole first */
    if (chdir(own) < 0) return fail(own, strerror(errno));
    int fds[] = {h, b, box, t, tu, tb, c, u};
    for (size_t i = 0; i < N(fds); i++) if (fds[i] >= 0) close(fds[i]);
    return 1;
}

/* names on the command line that are files here, as whole paths: the box starts in its own home */
int box_names(char **args)
{
    char cwd[PATH_MAX], p[2 * PATH_MAX];
    if (!getcwd(cwd, sizeof cwd)) return 0;
    /* the way the shell came here, links and all, when it is still this folder */
    const char *pwd = getenv("PWD");
    struct stat w, here;
    if (pwd && *pwd == '/' && stat(pwd, &w) == 0 && stat(".", &here) == 0 && w.st_dev == here.st_dev && w.st_ino == here.st_ino)
        snprintf(cwd, sizeof cwd, "%s", pwd);
    for (; *args; args++) {
        if (!**args || **args == '-' || **args == '/' || strstr(*args, "://") || access(*args, F_OK) < 0) continue;
        snprintf(p, sizeof p, "%s/%s", cwd, *args);     /* not realpath(): trap() has to see the links */
        if (!(*args = strdup(p))) return -1;
    }
    return 0;
}
