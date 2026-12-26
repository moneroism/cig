/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * pledge - run a program under OpenBSD-style promises and unveiled paths (docs/pledge.md).
 *   pledge [-p promises] [-v perms:path]... [-n] [-V] [-d] -- command [argument...]
 *   pledge -l
 * A dynamically linked program's loader opens its libraries before main(): until then the
 * filter also allows read-only opens, and pledge.so (LD_PRELOAD) narrows it to the promises
 * before main() runs. A static program gets the promises right away. */
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pledge.h"
#include "learn.h"
#include "box.h"

#ifndef PLEDGE_PRELOAD
#define PLEDGE_PRELOAD "/usr/lib/cig/pledge.so"
#endif
#ifndef PLEDGE_UI
#define PLEDGE_UI "/usr/lib/cig/pledge-ui"
#endif

extern char **environ;

static _Noreturn void die(const char *what, const char *why)
{
    fprintf(stderr, "pledge: %s%s%s\n", what, why ? ": " : "", why ? why : "");
    exit(127);
}

static _Noreturn void usage(void)
{
    fprintf(stderr,
            "usage: pledge [-p promises] [-v perms:path]... [-n] [-V] [-d] -- command [argument...]\n"
            "       pledge -L [-p ceiling] [-v perms:path]... [-o profile] [-u user] -- command...\n"
            "       pledge -l     (the promises and the system calls they allow)\n"
            "       pledge -a -- command [argument...]   (its profile, or the default one)\n"
            "       pledge -B name -- command [argument...]   (in a home folder of its own; -b: only if\n"
            "                                                  " BOX_SETTINGS "/<name> says on)\n"
            "       pledge -i     (profiles and pledged processes)\n"
            "       pledge -U     (root: the links in " PLEDGE_PROFILES "/bin, made again)\n"
            "  -p  OpenBSD promises, e.g. \"stdio rpath inet dns\"\n"
            "  -v  unveil: perms from r w x c (- for none), e.g. -v r:/etc -v rwc:/var/lib/x\n"
            "  -n  no automatic unveils (otherwise: rx for the command and its interpreters,\n"
            "      r for /usr, where every package's files are; rx with exec)\n"
            "  -V  tell what is applied\n"
            "  -d  a refused call is named with its arguments (dynamically linked programs)\n"
            "  -L  learn: run the command inside a ceiling (-p, -v; default: every promise), tell\n"
            "      the promises (and, as root, the paths) it needed; -o <file> writes a profile;\n"
            "      -u <user>: root learns, the command runs as that user\n"
            "  -i  the profiles and the pledged processes (a TUI)\n"
            "Started as <name> (a link in " PLEDGE_PROFILES "/bin), it runs /usr/bin/<name> under\n"
            "the profile " PLEDGE_PROFILES "/<name>. See pledge(1) and pledge(5).\n");
    exit(127);
}

/* the command as execvp would find it */
static int find(const char *cmd, char *out)
{
    if (strchr(cmd, '/')) {
        if (strlen(cmd) >= PATH_MAX) return -1;
        strcpy(out, cmd);
        return access(out, X_OK);
    }
    const char *path = getenv("PATH");
    if (!path || !*path) path = "/usr/bin:/usr/sbin";
    while (*path) {
        size_t n = strcspn(path, ":");
        if (n + strlen(cmd) + 2 <= PATH_MAX) {
            snprintf(out, PATH_MAX, "%.*s/%s", (int)n, path, cmd);
            if (access(out, X_OK) == 0) return 0;
        }
        path += n;
        if (*path == ':') path++;
    }
    errno = ENOENT;
    return -1;
}

/* the interpreter of a script ("#!") or the loader of an ELF program (PT_INTERP); 0 = none */
static int interpreter(const char *file, char *out, int *elf_dynamic)
{
    int fd = open(file, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    unsigned char buf[256];
    ssize_t n = pread(fd, buf, sizeof buf - 1, 0);
    int found = 0;
    if (n > 2 && buf[0] == '#' && buf[1] == '!') {
        buf[n] = 0;
        char *s = (char *)buf + 2;
        while (*s == ' ' || *s == '\t') s++;
        size_t l = strcspn(s, " \t\n");
        if (l && l < PATH_MAX) { memcpy(out, s, l); out[l] = 0; found = 1; }
    } else if (n >= (ssize_t)sizeof(Elf64_Ehdr) && !memcmp(buf, ELFMAG, SELFMAG) &&
               buf[EI_CLASS] == ELFCLASS64) {
        Elf64_Ehdr eh;
        memcpy(&eh, buf, sizeof eh);
        for (int i = 0; i < eh.e_phnum && i < 64; i++) {
            Elf64_Phdr ph;
            if (pread(fd, &ph, sizeof ph, (off_t)(eh.e_phoff + (uint64_t)i * eh.e_phentsize)) != sizeof ph)
                break;
            if (ph.p_type != PT_INTERP || ph.p_filesz == 0 || ph.p_filesz >= PATH_MAX) continue;
            if (pread(fd, out, ph.p_filesz, (off_t)ph.p_offset) != (ssize_t)ph.p_filesz) break;
            out[ph.p_filesz] = 0;
            *elf_dynamic = 1;
            found = 1;
            break;
        }
    }
    close(fd);
    return found;
}

/* the program a profile starts: its program line, a path given to pledge -a, or the name in
 * /usr/bin, then /usr/sbin. A path that leads to pledge itself (a link in /etc/pledge/bin,
 * found through PATH and started by its full path, as gcc's collect2 does with ld) means the
 * name in /usr/bin too */
static void program_for(const char *name, const char *given, char *exe)
{
    char self[PATH_MAX], real[PATH_MAX];
    if (!realpath("/proc/self/exe", self)) die("/proc/self/exe", strerror(errno));
    if (!exe[0]) {
        if (given && strchr(given, '/') && (!realpath(given, real) || strcmp(real, self)))
            snprintf(exe, PATH_MAX, "%s", given);
        else {
            snprintf(exe, PATH_MAX, "/usr/bin/%s", name);
            if (access(exe, X_OK) < 0) snprintf(exe, PATH_MAX, "/usr/sbin/%s", name);
        }
    }
    if (!realpath(exe, real)) die(exe, strerror(errno));
    if (!strcmp(self, real)) die(exe, "is pledge itself (set program in the profile)");
}

static const char *base(const char *p)
{
    const char *n = strrchr(p, '/') ? strrchr(p, '/') + 1 : p;
    while (*n == '-') n++;                 /* a login shell's "-sh" */
    return n;
}

int main(int argc, char **argv)
{
    const char *promises = NULL, *box = NULL, *learn_out = NULL, *learn_user = NULL;
    int noauto = 0, verbose = 0, debug = 0, learn = 0, automatic = 0, unveils = 0, boxed = 0, box_on = 0, i;
    static char exe[PATH_MAX], interp[PATH_MAX], loader[PATH_MAX];
    static char prom[4096], err[PATH_MAX + 128];

    /* started through a link in /etc/pledge/bin: the profile of that name (or the default) */
    if (strcmp(base(argv[0]), "pledge")) {
        i = 0;
        automatic = 1;
        goto profile;
    }

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) { i++; break; }
        if (a[0] != '-') break;
        if (!strcmp(a, "-l")) { pledge_list(); return 0; }
        else if (!strcmp(a, "-i")) {
            execv(PLEDGE_UI, argv);
            die(PLEDGE_UI, strerror(errno));
        }
        else if (!strcmp(a, "-a")) automatic = 1;
        else if ((!strcmp(a, "-B") || !strcmp(a, "-b")) && i + 1 < argc) { box_on = a[1] == 'B'; box = argv[++i]; }
        else if (!strcmp(a, "-U")) {
            if (getuid() != 0) die("-U", "needs root");
            char self[PATH_MAX];
            if (!realpath("/proc/self/exe", self)) die("/proc/self/exe", strerror(errno));
            return profile_links(strncmp(self, "/usr/pkg/", 9) ? self : "/usr/bin/pledge", 1) < 0;
        }
        else if (!strcmp(a, "-n")) noauto = 1;
        else if (!strcmp(a, "-V")) verbose = 1;
        else if (!strcmp(a, "-d")) debug = 1;
        else if (!strcmp(a, "-L")) learn = 1;
        else if (!strcmp(a, "-o") && i + 1 < argc) learn_out = argv[++i];
        else if (!strcmp(a, "-u") && i + 1 < argc) learn_user = argv[++i];
        else if (!strcmp(a, "-p") && i + 1 < argc) promises = argv[++i];
        else if (!strcmp(a, "-v") && i + 1 < argc) {
            char *spec = argv[++i], *colon = strchr(spec, ':');
            if (!colon || colon == spec || !colon[1]) die("-v wants perms:path, e.g. r:/etc", NULL);
            *colon = 0;
            if (unveil(colon + 1, strcmp(spec, "-") ? spec : "") < 0) die(pledge_errmsg(), NULL);
            unveils++;
        } else usage();
    }
    if (i >= argc) usage();

profile:
    /* pledge -a (launchers) and the links: the command's own profile, or the default one */
    if (automatic) {
        if (promises || unveils || learn || box) die("-a takes the profile: no -p, -v or -L with it", NULL);
        const char *name = base(argv[i]);
        unveils = profile_load(name, prom, sizeof prom, exe, &noauto, err, sizeof err);
        if (unveils == -1) die(err, NULL);
        program_for(name, argv[i], exe);
        if (unveils >= 0 && profile_exempt(name, exe)) unveils = -2;
        /* its real path as argv[0]: programs that find their files from it (gcc's cc1,
         * interpreters' libraries) would look next to the link in /etc/pledge/bin */
        argv[i] = exe;
        if (unveils == -2) {       /* no profile applies: as it is */
            execv(exe, argv + i);
            die(exe, strerror(errno));
        }
        promises = prom;
        goto run;
    }
    if (find(argv[i], exe) < 0) die(argv[i], strerror(errno));
    if (box) {
        if (promises || unveils || learn || noauto) die("-B goes alone", NULL);
        if (box_names(argv + i + 1) < 0) die("out of memory", NULL);
        boxed = box_enter(box, box_on, argv + i + 1, err, sizeof err);
        if (boxed < 0) die(err, NULL);
        if (boxed && unveil_commit(1, 1, 0) < 0) die(pledge_errmsg(), NULL);
        if (verbose) fprintf(stderr, "pledge: box %s%s\n", box, boxed ? "" : ": none (off, root, or already in one)");
        execve(exe, argv + i, environ);
        die(exe, strerror(errno));
    }
    if (learn) {
        /* the ceiling: -p's promises, or all of them but sandbox (namespaces only when named) */
        uint64_t within = 0;
        for (int b = 0; b < 64; b++) if (pledge_name(b) && b != P_SANDBOX) within |= PBIT(b);
        if (promises && pledge_parse(promises, &within) < 0) die(pledge_errmsg(), NULL);
        within |= PBIT(P_STDIO);
        int dyn = 0;
        if (interpreter(exe, interp, &dyn) > 0 && !dyn && interpreter(interp, loader, &dyn) <= 0) dyn = 0;
        if (unveils && !noauto) {
            const char *rx[] = {exe, interp[0] ? interp : NULL, loader[0] ? loader : NULL};
            for (size_t k = 0; k < 3; k++)
                if (rx[k] && unveil(rx[k], "rx") < 0) die(pledge_errmsg(), NULL);
            if (unveil("/usr", within & PBIT(P_EXEC) ? "rx" : "r") < 0) die(pledge_errmsg(), NULL);
        }
        int fd = open(PLEDGE_PRELOAD, O_RDONLY | O_CLOEXEC);
        if (dyn && fd < 0) die(PLEDGE_PRELOAD, strerror(errno));
        if (fd >= 0) close(fd);
        int st = pledge_learn(exe, argv + i, dyn, PLEDGE_PRELOAD, learn_out, learn_user, within, unveils > 0);
        return st < 0 ? 127 : st;
    }
    if (learn_out || learn_user) die("-o and -u go with -L", NULL);

run:;
    int dynamic = 0, has_interp = interpreter(exe, interp, &dynamic) > 0;
    if (has_interp && !dynamic && interpreter(interp, loader, &dynamic) <= 0) loader[0] = 0;

    uint64_t set = 0;
    if (promises && pledge_parse(promises, &set) < 0) die(pledge_errmsg(), NULL);

    /* with exec, the commands in /usr may be started too */
    if (unveils && !noauto) {
        const char *rx[] = {exe, has_interp ? interp : NULL, loader[0] ? loader : NULL};
        for (size_t k = 0; k < 3; k++)
            if (rx[k] && unveil(rx[k], "rx") < 0) die(pledge_errmsg(), NULL);
        if (unveil("/usr", set & PBIT(P_EXEC) ? "rx" : "r") < 0) die(pledge_errmsg(), NULL);
    }
    int abi = pledge_landlock_abi();
    if (unveil_commit(promises && !(set & PBIT(P_PROC)), promises && !(set & PBIT(P_UNIX)),
                      promises && (set & PBIT(P_DNS)) && !(set & PBIT(P_INET))) < 0)
        die(pledge_errmsg(), NULL);

    if (promises) {
        uint64_t first = set;
        if (dynamic) {
            /* the loader first, then pledge.so's filter with the promises alone */
            /* opened, not access(): Landlock checks opens only. Unreadable, glibc would run
             * the program without it (musl refuses to start) */
            int fd = open(PLEDGE_PRELOAD, O_RDONLY | O_CLOEXEC);
            if (fd < 0) die(PLEDGE_PRELOAD, strerror(errno));
            close(fd);
            char *old = getenv("LD_PRELOAD"), *pre;
            size_t l = strlen(PLEDGE_PRELOAD) + (old ? strlen(old) + 1 : 0) + 1;
            if (!(pre = malloc(l))) die("out of memory", NULL);
            snprintf(pre, l, "%s%s%s", PLEDGE_PRELOAD, old && *old ? ":" : "", old ? old : "");
            if (setenv("LD_PRELOAD", pre, 1) < 0 || setenv("CIG_PLEDGE", promises, 1) < 0 ||
                (debug && setenv("CIG_PLEDGE_DEBUG", "1", 1) < 0))
                die("setenv", strerror(errno));
            first |= PBIT(P_STDIO) | PBIT(P_LOADER);
            /* both filters trap: of two answers the stricter wins, a kill would hide the trap */
            if (debug) first |= PBIT(P_DEBUG);
        }
        if (verbose)
            fprintf(stderr, "pledge: %s (%s), promises \"%s\"%s, %d filter instructions\n", exe,
                    dynamic ? "dynamic: pledge.so applies them before main" : "static",
                    promises, set & PBIT(P_EXEC) ? "" : ", no exec after this one",
                    pledge_filter_size(set));
        if (pledge_install(first, set & PBIT(P_EXEC) ? NULL : exe) < 0) die(pledge_errmsg(), NULL);
    }
    if (verbose)
        fprintf(stderr, "pledge: Landlock ABI %d, %d unveil(s)%s\n", abi, unveils,
                unveils && !noauto ? " + automatic" : "");
    execve(exe, argv + i, environ);
    die(exe, strerror(errno));
}
