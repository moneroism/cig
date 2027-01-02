/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * cig-modload - load the drivers for device modaliases (rc.init at boot, mdev on hotplug).
 *   cig-modload <modalias>...    every driver, except Bluetooth while bluez is not installed
 *   cig-modload --bluetooth      the Bluetooth drivers of the devices present (bluez's service)
 *   cig-modload -n ...           only print the module files, in the order they would be loaded
 *
 * Without bluez nothing can use a Bluetooth controller, but its drivers would still load (about
 * 1.5 MB of kernel memory). Installing bluez later needs no setting: its service loads them when
 * it starts, and from then on boot and hotplug load them too.
 *
 * BusyBox modprobe does the same for one name, but reads the whole module index (1.4 MB) for
 * each, found or not: at boot that was most of rc.init's time. Here it is read once.
 *
 * The index (modules.dep.bb, written by BusyBox depmod) has a block per module: its file and its
 * aliases on the first line, the modules it needs on the second, then an empty line. Aliases are
 * globs with "_" for "-". As with modprobe, /etc/modules/<name> holds a module's options, or the
 * word blacklist; <name> is the module's name or the modalias, with "_" for "-".
 */
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

struct module {
    char *file, *name, *needs;
    char **alias;
    size_t aliases;
    int bluetooth;   /* needs the bluetooth module */
    int done;
};

static struct module *mods;
static size_t nmods;
static char **devs;
static size_t ndevs;
static char moddir[512];
static int dry;

static void *grow(void *p, size_t n, size_t size)   /* room for one more: doubled at powers of 2 */
{
    if (n & (n - 1)) return p;
    p = realloc(p, (n ? n * 2 : 1) * size);
    if (!p) { perror("cig-modload"); exit(1); }
    return p;
}

static char *copy(const char *s)
{
    char *p = strdup(s);
    if (!p) { perror("cig-modload"); exit(1); }
    return p;
}

static char *underscores(char *s)
{
    for (char *p = s; *p; p++) if (*p == '-') *p = '_';
    return s;
}

static char *module_name(const char *file)
{
    const char *base = strrchr(file, '/');
    char *n = copy(base ? base + 1 : file), *dot = strstr(n, ".ko");
    if (dot) *dot = 0;
    return underscores(n);
}

static int has_word(const char *list, const char *word)
{
    size_t l = strlen(word);
    for (const char *p = list; (p = strstr(p, word)); p += l)
        if ((p == list || p[-1] == ' ') && (!p[l] || p[l] == ' ')) return 1;
    return 0;
}

static int read_index(void)
{
    char path[600], *line = NULL;
    size_t cap = 0;
    ssize_t len;
    int second = 0;
    snprintf(path, sizeof path, "%s/modules.dep.bb", moddir);
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    while ((len = getline(&line, &cap, f)) >= 0) {
        if (len && line[len - 1] == '\n') line[len - 1] = 0;
        if (second) {
            struct module *m = &mods[nmods - 1];
            m->needs = copy(line);
            m->bluetooth = has_word(line, "bluetooth");
            second = 0;
            continue;
        }
        if (!*line) continue;
        mods = grow(mods, nmods, sizeof *mods);
        struct module *m = &mods[nmods++];
        memset(m, 0, sizeof *m);
        char *save, *t = strtok_r(line, " ", &save);
        if (!t) { nmods--; continue; }
        m->file = copy(t);
        m->name = module_name(t);
        while ((t = strtok_r(NULL, " ", &save))) {
            if (!strncmp(t, "symbol:", 7)) continue;
            m->alias = grow(m->alias, m->aliases, sizeof *m->alias);
            m->alias[m->aliases++] = copy(t);
        }
        second = 1;
    }
    int bad = ferror(f) || !feof(f) || second || !nmods;   /* an empty one is damaged too */
    free(line);
    fclose(f);
    if (bad) errno = EIO;
    return bad ? -1 : 0;
}

static void add_device(const char *s)
{
    if (!*s) return;
    char *d = underscores(copy(s));
    for (size_t i = 0; i < ndevs; i++) if (!strcmp(devs[i], d)) { free(d); return; }
    devs = grow(devs, ndevs, sizeof *devs);
    devs[ndevs++] = d;
}

static int seen(const char *path, const struct stat *st, int type, struct FTW *at)
{
    (void)st;
    if (type != FTW_F || strcmp(path + at->base, "modalias")) return 0;
    char b[4096];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return 0;
    b[n] = 0;
    b[strcspn(b, "\n")] = 0;
    add_device(b);
    return 0;
}

static int matches(const struct module *m, const char *dev)
{
    if (!strcmp(m->name, dev)) return 1;
    for (size_t i = 0; i < m->aliases; i++) if (!fnmatch(m->alias[i], dev, 0)) return 1;
    return 0;
}

/* /etc/modules/<name> in one line; NULL: no such file */
static char *options(const char *name)
{
    static char b[4096];
    char path[600];
    const char *dir = getenv("CIG_MODOPTS");   /* for the test */
    if (strchr(name, '/')) return NULL;
    if (snprintf(path, sizeof path, "%s/%s", dir ? dir : "/etc/modules", name) >= (int)sizeof path) return NULL;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    ssize_t n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n < 0 || n == (ssize_t)sizeof b - 1) {   /* it may say blacklist: better not loaded */
        fprintf(stderr, "cig-modload: %s: unreadable or too long: %s is not loaded\n", path, name);
        return strcpy(b, "blacklist");
    }
    b[n] = 0;
    for (char *p = b; *p; p++) if (*p == '\n') *p = ' ';
    return b;
}

static void load(struct module *m, const char *asked)   /* asked: the name or modalias it is for */
{
    if (m->done) return;
    const char *o = options(m->name);
    if (!o) o = options(asked);
    if (o && strstr(o, "blacklist")) return;   /* maybe only for this modalias: another may load it */
    m->done = 1;
    if (m->needs && *m->needs) {
        char *list = copy(m->needs), *save;
        for (char *t = strtok_r(list, " ", &save); t; t = strtok_r(NULL, " ", &save))
            for (size_t i = 0; i < nmods; i++)
                if (!strcmp(mods[i].name, t)) { load(&mods[i], t); break; }
        free(list);
    }
    o = options(m->name);   /* again: those of the modules above are in its buffer now */
    if (!o) o = options(asked);
    if (dry) { printf("%s%s%s\n", m->file, o ? " " : "", o ? o : ""); return; }

    char path[1024];
    snprintf(path, sizeof path, "/sys/module/%s", m->name);
    if (!access(path, F_OK)) return;
    snprintf(path, sizeof path, "%s/%s", moddir, m->file);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { fprintf(stderr, "cig-modload: %s: %s\n", path, strerror(errno)); return; }
    /* ENODEV: not for this machine after all; EEXIST: loaded meanwhile by a hotplug event */
    if (syscall(SYS_finit_module, fd, o ? o : "", 0) && errno != ENODEV && errno != EEXIST && errno != EBUSY)
        fprintf(stderr, "cig-modload: %s: %s\n", m->file, strerror(errno));
    close(fd);
}

/* no usable index (depmod failed): BusyBox modprobe looks through the modules itself, slowly */
static int modprobe(const char *name)
{
    pid_t p = fork();
    if (p == 0) {
        int fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (fd >= 0) dup2(fd, 2);
        execl("/usr/bin/modprobe", "modprobe", "-q", name, (char *)NULL);
        execlp("modprobe", "modprobe", "-q", name, (char *)NULL);
        _exit(127);
    }
    int st = -1;
    return p < 0 || waitpid(p, &st, 0) != p || st;
}

int main(int argc, char **argv)
{
    int only = 0;
    const char *e = getenv("CIG_MODDIR");
    struct utsname u;
    if (e) snprintf(moddir, sizeof moddir, "%s", e);
    else if (!uname(&u)) snprintf(moddir, sizeof moddir, "/usr/lib/modules/%s", u.release);
    e = getenv("CIG_BLUETOOTHD");
    int bluez = !access(e ? e : "/usr/lib/bluetooth/bluetoothd", X_OK);

    int i = 1;
    if (i < argc && !strcmp(argv[i], "-n")) { dry = 1; i++; }
    if (i < argc && !strcmp(argv[i], "--bluetooth")) { only = 1; i++; }
    if (!only && i == argc) { fputs("usage: cig-modload [-n] <modalias>... | --bluetooth\n", stderr); return 2; }
    for (; i < argc; i++) add_device(argv[i]);
    if (only && !ndevs) nftw("/sys/devices", seen, 32, FTW_PHYS);
    if (read_index()) {
        fprintf(stderr, "cig-modload: %s/modules.dep.bb: %s\n", moddir, strerror(errno));
        if (dry) return 1;
        if (only) modprobe("bluetooth");
        for (size_t d = 0; d < ndevs; d++) modprobe(devs[d]);
        return 1;
    }

    if (only)
        for (size_t m = 0; m < nmods; m++) if (!strcmp(mods[m].name, "bluetooth")) load(&mods[m], "bluetooth");
    char *hit = malloc(nmods + 1);
    if (!hit) { perror("cig-modload"); return 1; }
    for (size_t d = 0; d < ndevs; d++) {
        int bt = 0;
        for (size_t m = 0; m < nmods; m++) {
            hit[m] = (char)matches(&mods[m], devs[d]);
            if (hit[m] && mods[m].bluetooth) bt = 1;
        }
        if (only ? !bt : bt && !bluez) continue;   /* a Bluetooth device */
        for (size_t m = 0; m < nmods; m++) if (hit[m]) load(&mods[m], devs[d]);
    }
    free(hit);
    return 0;
}
