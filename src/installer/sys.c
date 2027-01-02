/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* sys.c - commands, the install log, components (recipes) and hardware */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fwlog.h"
#include "sys.h"

const char *LOG = "/var/log/cig-install.log";
void (*run_tick)(void);
bool (*run_stop)(void);

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p) {
		fputs("out of memory\n", stderr);
		exit(1);
	}
	return p;
}

char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	return memcpy(xmalloc(n), s, n);
}

char *xasprintf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	char *s = xmalloc((size_t)(n < 0 ? 0 : n) + 1);
	va_start(ap, fmt);
	vsnprintf(s, (size_t)(n < 0 ? 0 : n) + 1, fmt, ap);
	va_end(ap);
	return s;
}

void xappend(char **s, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	size_t old = strlen(*s), more = n < 0 ? 0 : (size_t)n;
	char *t = xmalloc(old + more + 1);
	memcpy(t, *s, old + 1);
	va_start(ap, fmt);
	vsnprintf(t + old, more + 1, fmt, ap);
	va_end(ap);
	free(*s);
	*s = t;
}

/* the log, root's alone from its first line on */
static FILE *open_log(void)
{
	int fd = open(LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "a") : NULL;
	if (fd >= 0 && !f)
		close(fd);
	return f;
}

void logf_(const char *fmt, ...)
{
	va_list ap;
	FILE *f = open_log();
	if (!f)
		return;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fclose(f);
}

bool file_exists(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0;
}

char *read_text(const char *p)
{
	FILE *f = fopen(p, "rb");
	size_t len = 0, cap = 4096, n;
	char *buf;
	if (!f)
		return NULL;
	buf = xmalloc(cap);
	while ((n = fread(buf + len, 1, cap - len - 1, f)) > 0) {
		len += n;
		if (cap - len - 1 == 0) {
			char *r = realloc(buf, cap *= 2);
			if (!r)
				exit(1);
			buf = r;
		}
	}
	if (ferror(f)) {   /* half a partition table is worse than none */
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);
	buf[len] = '\0';
	return buf;
}

/* one installer at a time: a second one, on another console, would write to the same disks.
 * Held until the last process of this one ends */
bool lock_installer(void)
{
	int fd = open("/run/cig-install.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	return fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0;
}

static void log_argv(char *const argv[])
{
	FILE *f = open_log();
	if (!f)
		return;
	fputs("+", f);
	for (int i = 0; argv[i]; i++)
		fprintf(f, " %s", argv[i]);
	fputc('\n', f);
	fclose(f);
}

/* fork + exec with stdout/stderr into the log (or a pipe), stdin from a pipe */
static int spawn(char *const argv[], const char *input, int out_fd)
{
	int in[2] = { -1, -1 }, logfd, st;
	pid_t pid;
	log_argv(argv);
	if (input && pipe(in) != 0)
		return 127;
	logfd = open(LOG, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
	if ((pid = fork()) < 0)
		return 127;
	bool own = run_stop != NULL, stopped = false;
	if (pid == 0) {
		if (own)
			setpgid(0, 0);
		signal(SIGPIPE, SIG_DFL);   /* ignored in the installer itself (main.c) */
		if (input) {
			dup2(in[0], 0);
			close(in[1]);
		} else {
			int nul = open("/dev/null", O_RDONLY);
			if (nul >= 0)
				dup2(nul, 0);
		}
		if (out_fd >= 0)   /* captured output, even when the log cannot be opened */
			dup2(out_fd, 1);
		else if (logfd >= 0)
			dup2(logfd, 1);
		if (logfd >= 0)
			dup2(logfd, 2);
		execvp(argv[0], argv);
		_exit(127);
	}
	if (own)
		setpgid(pid, pid);   /* here too: whichever of the two comes first */
	if (logfd >= 0)
		close(logfd);
	if (input) {
		close(in[0]);
		for (size_t off = 0, len = strlen(input); off < len; ) {
			ssize_t w = write(in[1], input + off, len - off);
			if (w <= 0)
				break;
			off += (size_t)w;
		}
		close(in[1]);
	}
	if (out_fd >= 0)
		close(out_fd);
	for (int waited = 0;;) {   /* poll, so the progress screen can follow the log */
		pid_t r = waitpid(pid, &st, WNOHANG);
		if (r == pid)
			break;
		if (r < 0 && errno != EINTR)
			return 127;
		usleep(50000);
		if (own && !stopped && run_stop()) {   /* the program and what it started (curl) */
			stopped = true;
			kill(-pid, SIGTERM);
		}
		if ((waited += 50) >= 1000) {
			waited = 0;
			if (run_tick)
				run_tick();
		}
	}
	return stopped ? RUN_STOPPED : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

int run(char *const argv[])
{
	return spawn(argv, NULL, -1);
}

int run_input(char *const argv[], const char *input)
{
	return spawn(argv, input, -1);
}

char *capture(char *const argv[])
{
	return capture_input(argv, NULL);
}

char *capture_input(char *const argv[], const char *input)
{
	/* small outputs only (sfdisk -d, blkid): a temporary file is simplest */
	char tmpl[] = "/tmp/cig-install-XXXXXX";
	int t = mkstemp(tmpl);
	if (t < 0)
		return NULL;
	int rc = spawn(argv, input, t);
	char *out = rc == 0 ? read_text(tmpl) : NULL;
	unlink(tmpl);
	if (out) {
		size_t n = strlen(out);
		while (n && out[n - 1] == '\n')
			out[--n] = '\0';
	}
	return out;
}

/* ---------------- components ---------------- */

/* value of `key=` in a recipe, quotes removed ("" if missing): a quoted value runs to its
 * closing quote (it may span lines: the break and the next line's indent become one space), an
 * unquoted one to the first blank; a comment after it is not part of it */
void recipe_value(const char *text, const char *key, char *out, size_t n)
{
	size_t kl = strlen(key);
	out[0] = '\0';
	for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		if (strncmp(l, key, kl) || l[kl] != '=')
			continue;
		const char *v = l + kl + 1;
		size_t len;
		if (*v == '"') {
			v++;
			len = strcspn(v, "\"");
		} else {
			len = strcspn(v, " \t\n");
		}
		size_t o = 0;
		for (size_t i = 0; i < len && o + 1 < n; i++) {
			if (v[i] != '\n') {
				out[o++] = v[i];
				continue;
			}
			out[o++] = ' ';
			while (i + 1 < len && (v[i + 1] == ' ' || v[i + 1] == '\t' || v[i + 1] == '\n'))
				i++;
		}
		out[o] = '\0';
		return;
	}
}

/* the named packages (space-separated) and every runtime dependency their recipes name, as a
 * "\n"-separated list starting with "\n" */
char *pkg_closure(const char *share, const char *names)
{
	char *todo = xasprintf("\n%s", names), *done = xstrdup("\n");
	for (char *c = todo; *c; c++)
		if (*c == ' ')
			*c = '\n';
	char *t = xasprintf("%s\n", todo);
	free(todo);
	todo = t;
	for (char *p = todo + 1; *p;) {
		size_t l = strcspn(p, "\n");
		char *name = xasprintf("%.*s", (int)l, p), *needle = xasprintf("\n%s\n", name);
		p += l + (p[l] == '\n');
		if (!l || strstr(done, needle)) {
			free(name);
			free(needle);
			continue;
		}
		free(needle);
		t = xasprintf("%s%s\n", done, name);
		free(done);
		done = t;
		char *rp = xasprintf("%s/packages/%s/recipe", share, name), *text = read_text(rp), dep[1024];
		free(rp);
		if (text) {
			recipe_value(text, "depends", dep, sizeof(dep));
			char *sv = NULL;
			for (char *w = strtok_r(dep, " \t", &sv); w; w = strtok_r(NULL, " \t", &sv)) {
				size_t off = (size_t)(p - todo);   /* todo moves when it grows */
				t = xasprintf("%s%s\n", todo, w);
				free(todo);
				todo = t;
				p = todo + off;
			}
			free(text);
		}
		free(name);
	}
	free(todo);
	return done;
}

/* installed KiB of the packages in a "\n"-list (the medium's pkgs/sizes, from build-media);
 * *unknown counts those without a size */
long pkg_size(const char *list, int *unknown)
{
	char *path = xasprintf("%s/pkgs/sizes", getenv("CIG_VAR") ? getenv("CIG_VAR") : "/var/cig");
	char *sizes = read_text(path);
	free(path);
	long kib = 0;
	*unknown = 0;
	for (const char *p = list + (*list == '\n'); *p;) {
		size_t l = strcspn(p, "\n");
		if (l) {
			char *needle = xasprintf("\n%.*s ", (int)l, p), *hay = sizes ? xasprintf("\n%s", sizes) : NULL;
			const char *hit = hay ? strstr(hay, needle) : NULL;
			if (hit)
				kib += atol(hit + strlen(needle));
			else
				(*unknown)++;
			free(needle);
			free(hay);
		}
		p += l + (p[l] == '\n');
	}
	free(sizes);
	return kib;
}

/* "12 MiB", "640 KiB" (">=" in front when some sizes are unknown); NULL if none is known */
char *size_text(long kib, int unknown, int n)
{
	if (unknown == n)
		return NULL;
	const char *ge = unknown ? ">= " : "";
	return kib >= 10240 ? xasprintf("%s%ld MiB", ge, (kib + 512) / 1024)
	     : kib >= 1024 ? xasprintf("%s%.1f MiB", ge, (double)kib / 1024)
	                   : xasprintf("%s%ld KiB", ge, kib);
}

static int group_order(const char *g)
{
	static const char *order[] = { "desktop", "wayland", "terminal", "fonts", "graphics", "editors",
	                               "tools", "development", "network", "privacy", "sound", "security", "build" };
	int n = (int)(sizeof(order) / sizeof(*order));
	for (int i = 0; i < n; i++)
		if (!strcmp(g, order[i]))
			return i;
	return n;   /* categories not listed here come last */
}

static int cmp_comp(const void *a, const void *b)
{
	const struct comp *x = a, *y = b;
	int d = group_order(x->group) - group_order(y->group);
	if (d)
		return d;
	if (x->ask_start != y->ask_start)   /* Tor and I2P first in their category */
		return x->ask_start ? -1 : 1;
	return strcmp(x->name, y->name);
}

int load_components(const char *share, struct comp **out, char **base)
{
	char *dir = xasprintf("%s/packages", share);
	DIR *d = opendir(dir);
	struct dirent *e;
	struct comp *c = NULL;
	int n = 0, cap = 0;
	char *b = xstrdup("");
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char *rp = xasprintf("%s/%s/recipe", dir, e->d_name), *text = read_text(rp), g[32], def[8];
		free(rp);
		if (!text)
			continue;
		recipe_value(text, "group", g, sizeof(g));
		recipe_value(text, "default", def, sizeof(def));
		if (!strcmp(g, "base")) {
			char *nb = xasprintf("%s%s%s", b, *b ? " " : "", e->d_name);
			free(b);
			b = nb;
		} else if (*g) {
			if (n == cap) {
				cap = cap ? cap * 2 : 32;
				struct comp *r = realloc(c, (size_t)cap * sizeof(*c));
				if (!r)
					exit(1);
				c = r;
			}
			memset(&c[n], 0, sizeof(c[n]));
			snprintf(c[n].name, sizeof(c[n].name), "%.63s", e->d_name);   /* recipe names are short */
			snprintf(c[n].group, sizeof(c[n].group), "%s", g);
			c[n].on = !strcmp(def, "on");
			recipe_value(text, "session", c[n].session, sizeof(c[n].session));
			recipe_value(text, "notice", c[n].notice, sizeof(c[n].notice));
			recipe_value(text, "instead", c[n].instead, sizeof(c[n].instead));
			char start[8];
			recipe_value(text, "autostart", start, sizeof(start));
			c[n].ask_start = !strcmp(start, "ask");
			char dep[1024];
			recipe_value(text, "depends", dep, sizeof(dep));
			const char *set = strstr(dep, "alpine-set-");
			if (set)
				snprintf(c[n].set, sizeof(c[n].set), "%.*s", (int)strcspn(set + 11, " \t"), set + 11);
			/* description: the first comment line of the recipe, "# name - what it is" */
			if (text[0] == '#') {
				const char *s = text + 1 + strspn(text + 1, " "), *dash = strstr(s, " - ");
				if (dash && dash < s + strcspn(s, "\n"))
					s = dash + 3;
				snprintf(c[n].desc, sizeof(c[n].desc), "%.*s", (int)strcspn(s, "\n"), s);
			}
			/* whether its upstream signs it: a signature, signed checksum file or signed tag
			 * for a source (signature= other than "-"); else the source is only pinned */
			char sig[512], *save = NULL;
			bool signed_up = false;
			recipe_value(text, "signature", sig, sizeof(sig));
			for (char *w = strtok_r(sig, " \t", &save); w && !signed_up; w = strtok_r(NULL, " \t", &save))
				signed_up = strcmp(w, "-") != 0;
			if (set) {   /* said as for the featured packages from Alpine */
				char old[sizeof(c[n].desc)];
				snprintf(old, sizeof(old), "%s", c[n].desc);
				snprintf(c[n].desc, sizeof(c[n].desc), "   alpine  %.180s", old);
			} else if (!signed_up) {
				size_t l = strlen(c[n].desc);
				snprintf(c[n].desc + l, sizeof(c[n].desc) - l, "%s(unsigned upstream)", l ? " " : "");
			}
			n++;
		}
		free(text);
	}
	if (d)
		closedir(d);
	free(dir);
	if (n > 1)
		qsort(c, (size_t)n, sizeof(*c), cmp_comp);
	/* the size each component adds: itself and the dependencies the base does not have */
	char *bl = pkg_closure(share, b);
	for (int i = 0; i < n; i++) {
		char *cl = pkg_closure(share, c[i].name), *add = xstrdup("\n");
		c[i].needs = xmalloc((size_t)n * sizeof(bool));
		for (int j = 0; j < n; j++) {
			char *needle = xasprintf("\n%s\n", c[j].name);
			c[i].needs[j] = j != i && strstr(cl, needle);
			free(needle);
		}
		int count = 0, unknown;
		for (char *p = cl + 1; *p;) {
			size_t l = strcspn(p, "\n");
			char *needle = xasprintf("\n%.*s\n", (int)l, p);
			if (!strstr(bl, needle)) {
				char *t = xasprintf("%s%.*s\n", add, (int)l, p);
				free(add);
				add = t;
				count++;
			}
			free(needle);
			p += l + (p[l] == '\n');
		}
		long kib = pkg_size(add, &unknown);
		char *st = size_text(kib, unknown, count);
		if (st && !*c[i].set) {   /* in front: a long description is cut at the screen's edge */
			char old[sizeof(c[i].desc)];
			snprintf(old, sizeof(old), "%s", c[i].desc);
			snprintf(c[i].desc, sizeof(c[i].desc), "%7.12s  %.170s", st, old);
		}
		free(st);
		free(add);
		free(cl);
	}
	free(bl);
	*out = c;
	*base = b;
	return n;
}

/* ---------------- hardware ---------------- */

/* firmware= entries in a module's .modinfo (NUL-separated strings in the file) */
static char *module_firmware(const char *ko)
{
	char *out = xstrdup("");
	FILE *f = fopen(ko, "rb");
	if (!f)
		return out;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	rewind(f);
	if (size <= 0 || size > (64L << 20)) {
		fclose(f);
		return out;
	}
	char *buf = xmalloc((size_t)size + 1);
	size_t got = fread(buf, 1, (size_t)size, f);
	fclose(f);
	buf[got] = '\0';
	for (size_t i = 0; i + 9 < got; i++) {
		if ((i == 0 || buf[i - 1] == '\0') && !memcmp(buf + i, "firmware=", 9)) {
			const char *fw = buf + i + 9;
			if (strncmp(fw, "intel-ucode/", 12) && strncmp(fw, "amd-ucode/", 10) && *fw &&
			    !word_in(out, fw)) {   /* never CPU microcode */
				char *n = xasprintf("%s%s%s", out, *out ? " " : "", fw);
				free(out);
				out = n;
			}
		}
	}
	free(buf);
	return out;
}

/* find <name>.ko below dir, with - and _ treated alike */
static char *find_module(const char *dir, const char *name)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char *found = NULL;
	while (d && !found && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char *p = xasprintf("%s/%s", dir, e->d_name);
		struct stat st;
		if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
			found = find_module(p, name);
		} else {
			size_t l = strlen(e->d_name);
			if (l > 3 && !strcmp(e->d_name + l - 3, ".ko") && l - 3 == strlen(name)) {
				bool same = true;
				for (size_t i = 0; i < l - 3 && same; i++) {
					char a = e->d_name[i] == '-' ? '_' : e->d_name[i];
					char b = name[i] == '-' ? '_' : name[i];
					same = a == b;
				}
				if (same)
					found = xstrdup(p);
			}
		}
		free(p);
	}
	if (d)
		closedir(d);
	return found;
}

/* the module of a driver: /sys/bus/<bus>/drivers/<driver>/module links to it (rtw_8821ce ->
 * rtw88_8821ce); NULL when there is none (built in) */
static char *driver_module(const char *driver)
{
	DIR *d = opendir("/sys/bus");
	struct dirent *e;
	char *mod = NULL;
	while (d && !mod && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char *p = xasprintf("/sys/bus/%s/drivers/%s/module", e->d_name, driver), t[512];
		ssize_t l = readlink(p, t, sizeof(t) - 1);
		free(p);
		if (l > 0) {
			t[l] = '\0';
			mod = xstrdup(strrchr(t, '/') ? strrchr(t, '/') + 1 : t);
		}
	}
	if (d)
		closedir(d);
	return mod;
}

/* the wired network interfaces, " eth0 usb0" by name (malloc): network cards with a cable and
 * phones sharing their connection over USB (usb0); not WiFi, loopback or virtual ones */
char *wired_interfaces(const char *sysnet)
{
	struct dirent **e = NULL;
	int n = scandir(sysnet, &e, NULL, alphasort);
	char *out = xstrdup("");
	for (int i = 0; i < n; i++) {
		char *dev = xasprintf("%s/%s/device", sysnet, e[i]->d_name);
		char *phy = xasprintf("%s/%s/phy80211", sysnet, e[i]->d_name);
		char *tp = xasprintf("%s/%s/type", sysnet, e[i]->d_name), *type = read_text(tp);
		if (e[i]->d_name[0] != '.' && file_exists(dev) && !file_exists(phy) && type && atoi(type) == 1) {
			char *t = xasprintf("%s %s", out, e[i]->d_name);
			free(out);
			out = t;
		}
		free(type);
		free(tp);
		free(phy);
		free(dev);
		free(e[i]);
	}
	free(e);
	return out;
}

int detect_hardware(struct drv **out, const char *lsmod_out)
{
	struct utsname u;
	char *mods = read_text("/proc/modules"), *save = NULL, *kdir;
	struct drv *dv = NULL;
	int n = 0, cap = 0;
	FILE *ls = lsmod_out ? fopen(lsmod_out, "w") : NULL;
	*out = NULL;
	if (ls)   /* the same format as lsmod: the kernel build reads it */
		fputs("Module                  Size  Used by\n", ls);
	if (!mods || uname(&u) != 0) {
		if (ls)
			fclose(ls);
		free(mods);
		return 0;
	}
	kdir = xasprintf("/usr/lib/modules/%s", u.release);
	for (char *l = strtok_r(mods, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		char name[64], size[32], used[16];
		if (sscanf(l, "%63s %31s %15s", name, size, used) != 3)
			continue;
		if (ls)
			fprintf(ls, "%-19s %8s  %s\n", name, size, used);
		char *ko = find_module(kdir, name);
		if (!ko)
			continue;
		char *fw = module_firmware(ko);
		free(ko);
		if (!*fw) {   /* most drivers request no firmware */
			free(fw);
			continue;
		}
		if (n == cap) {
			cap = cap ? cap * 2 : 16;
			struct drv *r = realloc(dv, (size_t)cap * sizeof(*dv));
			if (!r)
				exit(1);
			dv = r;
		}
		snprintf(dv[n].name, sizeof(dv[n].name), "%s", name);
		dv[n].files = fw;
		dv[n].on = true;
		n++;
	}
	if (ls)
		fclose(ls);
	free(kdir);
	free(mods);
	/* the firmware loader's debug messages are on only on the install medium */
	char *argv[] = { "dmesg", NULL }, *log = capture(argv);
	fwlog_keep(&dv, &n, log, driver_module);
	free(log);
	*out = dv;
	return n;
}
