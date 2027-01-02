/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* sys.h - commands, the install log, components (recipes) and hardware */
#ifndef SYS_H
#define SYS_H

#include <stdbool.h>
#include <stddef.h>

extern const char *LOG;   /* /var/log/cig-install.log */

void *xmalloc(size_t n);
char *xstrdup(const char *s);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void xappend(char **s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));   /* more text behind *s */
void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* false: another cig-install is running */
bool lock_installer(void);

/* called about once a second while a command runs (to redraw progress) */
extern void (*run_tick)(void);
/* set: asked 20 times a second while a program runs; true ends it (run gives RUN_STOPPED) */
extern bool (*run_stop)(void);
#define RUN_STOPPED (-2)

/* run a command, its output appended to the log; returns the exit status */
int run(char *const argv[]);
/* run a command with stdin from a string (passwords never reach the log) */
int run_input(char *const argv[], const char *input);
/* a command's stdout (NULL if it failed); stderr goes to the log */
char *capture(char *const argv[]);
/* the same with stdin from a string (secrets: never in argv, never in the log) */
char *capture_input(char *const argv[], const char *input);
bool file_exists(const char *p);
char *read_text(const char *p);

struct comp {
	char name[64], group[32], desc[200];
	char session[64];   /* a desktop: the command that starts its session (recipe's session=) */
	bool ask_start;     /* a service that is not started by itself (recipe's autostart=ask) */
	bool start;         /* the user wants it at every boot */
	char set[32];       /* Alpine packages it is made of (depends= alpine-set-<name>): Plasma, Flatpak */
	char notice[400];   /* what it changes for the whole system: asked about when chosen (notice=) */
	char instead[64];   /* the component whose place it takes: the same files, so never both (instead=) */
	bool on;            /* chosen by the user */
	bool *needs;        /* [i]: component i is installed with this one (depends=, all the way down) */
};
/* a desktop of Alpine's packages without a command to start it brings a graphical login (Plasma; not Hyprland) */
static inline bool comp_login(const struct comp *c)
{
	return *c->set && !*c->session && !strcmp(c->group, "desktop");
}
/* components offered by the recipes (group= other than base); base packages in *base */
int load_components(const char *share, struct comp **out, char **base);
/* the named packages (space-separated) with every runtime dependency, "\n"-separated starting
 * with "\n"; their installed KiB (*unknown: how many have no recorded size); a size as text
 * (NULL when no size of the n packages is known) */
char *pkg_closure(const char *share, const char *names);
long pkg_size(const char *list, int *unknown);
char *size_text(long kib, int unknown, int n);
/* value of `key=` in a recipe's text, quotes removed ("" if missing) */
void recipe_value(const char *text, const char *key, char *out, size_t n);

struct drv {
	char name[64];
	char *files;   /* firmware files to install for it, space-separated */
	int nreq;      /* files its firmware= list names (and others it loaded) */
	int loaded;    /* -1: unknown (no firmware log); else how many of them it loaded */
	bool on;
	bool suggested;   /* on when it was detected */
};
/* loaded drivers that request firmware (no CPU microcode); lsmod copied to lsmod_out. A
 * driver keeps only the files the kernel logged as loaded ("Loaded FW: <name>", the install
 * medium's firmware_class.dyndbg=+p; fwlog.h); one that loaded none is off (checking it
 * installs its whole list) */
int detect_hardware(struct drv **out, const char *lsmod_out);
/* the wired interfaces in sysnet (/sys/class/net), " eth0 usb0" (malloc) */
char *wired_interfaces(const char *sysnet);

#endif
