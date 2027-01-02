/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* state.h - everything the user chose, filled by the screens, used by the install */
#ifndef STATE_H
#define STATE_H

#include <stdbool.h>

#include "disk.h"
#include "sys.h"

#define TARGET "/mnt/cig-target"
#define WORKDIR "/tmp/cig-install"

struct state {
	char share[4096];         /* /usr/share/cig: cigbuild, smoke, packages */
	char *cigbuild, *smoke, *version;

	char disk[64];            /* chosen disk, "" = none yet */
	struct layout lay;
	bool layout_ok;
	bool sep_home;
	unsigned root_g, swap_g;  /* auto layout; swap_g also the swap file's size */
	bool swap_file;           /* swap is a file on /, not a partition */
	bool alongside;           /* the partitions on the disk stay, cig goes into the free space */
	bool others;              /* another system is on one of the disks */
	bool boot_last;           /* ... and goes on starting by itself: cig from the firmware's menu */
	bool root_given;          /* root_size in an answers file: never shrunk to fit */

	char host[64], user[33];
	char userpass[256], rootpass[256];
	char zone[48];            /* the time zone, "Europe/Kyiv" ("" = not chosen yet) */
	bool root_lock;

	struct comp *comps;
	int ncomp;
	char *base;               /* base packages, always installed */
	char session[64];         /* the desktop started after logging in on tty1: a component's
	                             name ("" = the first chosen desktop, "none" = the console) */
	char *alpine;             /* packages from Alpine Linux, " a b" (NULL/"" = none; alpineui.c) */

	struct drv *drvs;
	int ndrv;
	char ssid[64], psk[128];
	bool hidden;              /* the WiFi network does not send its name */
	enum dns { DNS_TLS, DNS_RECURSIVE, DNS_DHCP } dns;   /* DNS_TLS (0) is the default */

	bool compile_pkgs;        /* compile everything (default) or prebuilt */
	bool noexec;              /* Layer 1: only installed programs run (default; /etc/cig/noexec) */
	bool listed_services;     /* Layer 2: only package services start, audit at boot (default;
	                             /etc/cig/listed-services) */
	bool lock_modules;        /* no module loading after boot (/etc/lock-modules) */
	bool readonly;            /* only smoke changes /usr (default; /etc/cig/readonly) */
	bool layer3;              /* Layer 3: the kernel runs only files signed by this machine's own
	                             key (IMA; off by default; needs the kernel compiled here) */
	int l3_mode;              /* its passphrase: 0 at every smoke change, 1 once per boot, 2 none */
	char l3pass[256];
	char warnings[4096];      /* optional steps that did not work (shown at the end) */
	bool rollback;            /* updates keep the old versions for smoke rollback (/etc/smoke/smoke.conf) */
	/* skipped steps (skipped.c) */
	bool wifi_card, cable;    /* a WiFi card; a network cable (or tethering) that works */
	bool bluetooth;           /* this computer's Bluetooth drivers are loaded (look_bluetooth) */
	unsigned sec_left, sec_done;   /* sections left with Esc, sections finished: one bit each */
	unsigned accepted;        /* "continue anyway", one bit per check */
	bool generic_kernel;      /* only if the media kernel finds root by name */
	bool *disk_changed;       /* shared with the installing process: it began writing to the disk */
	bool *installed;          /* the same: the new system is complete */
};

/* the DNS choice as a short value for the menu */
const char *dns_value(const struct state *s);
/* installed: component i is chosen, or a chosen one needs it; the same by name */
bool comp_in(const struct state *s, int i);
bool comp_on(const struct state *s, const char *name);
void comp_set(struct state *s, const char *name, bool on);
/* the component whose session starts after login on tty1, NULL for none */
const struct comp *session_comp(const struct state *s);

#define MENU_MADE "/run/cig-install.menu"   /* the boot menu was set up */

/* returns only on success; a failure is shown and ends the process (exit 1) */
void do_install(struct state *s);
void install_cleanup(void);         /* unmounts what an ended install left mounted */
char *install_table(const struct state *s);   /* for install_undo; NULL: it can't be taken back */
bool install_undo(struct state *s, const char *before);
void disk_remember(struct state *s);   /* the table now is the one the layout was made for */
char *other_cig(const struct state *s, bool *here);   /* a cig-root partition that stays, or NULL */
const char *disk_busy(const char *disk);   /* why it can't be written to now, or NULL */
bool needs_network(void);           /* a netinstall medium on the live system */
bool cable_network(void);           /* a DHCP lease on a cable or a phone's USB tethering */
bool live_online(const struct state *s);   /* that, or the WiFi network that was chosen */
void disk_screen(struct state *s);
char *disk_auto(struct state *s);   /* --answers: auto layout, NULL or why not */
char *disk_review(const struct state *s);   /* now, afterwards and every partition (caller frees) */
char *size_h(unsigned long long bytes);   /* 512M / 40G / 39.5G / 1.8T */

#endif
