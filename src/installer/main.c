/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * cig-install - install cig onto a disk. Run as root on a running cig system
 * (the install media, or for testing a VM with a second, empty disk).
 *
 * The sections open one after the other; Esc goes to the main menu, which
 * shows every section with its current value; Enter edits a section (and
 * walks on from there), Install is at the bottom. Nothing is written to any disk before
 * the final confirmation (typing the disk name).
 */
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "alpineui.h"
#include "libreui.h"
#include "skipped.h"
#include "zone.h"
#include "state.h"
#include "ui.h"
#include "wifi.h"

/* why a name can't be used (caller frees), or NULL: a hostname as in DNS, one label; a user name
 * as adduser takes it */
static char *name_problem(const char *s, bool user)
{
	const char *what = user ? "user name" : "hostname";
	size_t n = strlen(s), max = user ? 32 : 63;
	if (!n)
		return xasprintf("The %s can't be empty.", what);
	if (n > max)
		return xasprintf("That has %zu characters: a %s has at most %zu.", n, what, max);
	bool ok = user ? *s != '-' && !(*s >= '0' && *s <= '9') : *s != '-' && s[n - 1] != '-';
	for (size_t i = 0; i < n && ok; i++)
		ok = (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-' ||
		     (user ? s[i] == '_' : s[i] >= 'A' && s[i] <= 'Z');
	if (!ok)
		return xasprintf(user ? "A %s has only lowercase letters, digits, - and _, and starts with a letter or _."
		                      : "A %s has only letters, digits and dashes, and no dash at its start or end.", what);
	if (!user)
		return NULL;
	/* accounts the system or its packages create (test/run.sh compares it with the recipes):
	 * adduser would fail at the end of the install, or the package's own setup */
	static const char *const taken[] = {
		"root", "nobody", "daemon", "bin", "sys", "tty", "wheel", "audio", "video", "input", "users", "nogroup",
		"_cigbuild", "chrony", "colord", "gdm", "i2pd", "messagebus", "netdev", "polkitd", "sddm", "shadow", "sshd", "tor", "unbound" };
	for (size_t i = 0; i < sizeof(taken) / sizeof(*taken); i++)
		if (!strcmp(s, taken[i]))
			return xasprintf("%s is a system account. Choose another user name.", s);
	return NULL;
}

/* asks until the name is right (into out); false on Esc */
static bool ask_name(const char *question, bool user, char *out, size_t n)
{
	char buf[512];   /* larger than any name may be: what is too long is said, not cut */
	snprintf(buf, sizeof(buf), "%s", out);
	while (ui_input("Identity", question, buf, sizeof(buf), false)) {
		char *why = name_problem(buf, user);
		if (!why) {
			memcpy(out, buf, strnlen(buf, n - 1) + 1);   /* it fits: name_problem */
			return true;
		}
		ui_msg("Identity", why);
		free(why);
	}
	return false;
}

/* a password, typed twice */
static bool password(const char *title, const char *who, char *out, size_t n)
{
	char a[256] = "", b[256] = "";
	bool done = false;
	for (;;) {
		char *q = xasprintf("Password for %s:", who);
		bool ok = ui_input(title, q, a, sizeof(a), true);
		free(q);
		if (!ok)
			break;
		if (!*a) {
			ui_msg(title, "The password can't be empty.");
			continue;
		}
		if (!ui_input(title, "The same password again:", b, sizeof(b), true))
			break;
		if (!strcmp(a, b)) {
			snprintf(out, n, "%s", a);
			done = true;
			break;
		}
		ui_msg(title, "The passwords did not match.");
	}
	explicit_bzero(a, sizeof(a));
	explicit_bzero(b, sizeof(b));
	return done;
}

static void identity_screen(struct state *s)
{
	if (!ask_name("Hostname (letters, digits, dashes):", false, s->host, sizeof(s->host)) ||
	    !ask_name("Your user name (lowercase letters, digits, - and _):", true, s->user, sizeof(s->user)) ||
	    !password("Identity", s->user, s->userpass, sizeof(s->userpass)))
		return;
	static const char *const modes[] = { "locked: admin tasks only through doas (recommended)",
	                                     "with its own password" };
	int sel = s->root_lock ? 0 : 1;
	int c = ui_menu("Root account", "The user is in: wheel (doas), audio, video, users.", modes, NULL, 2, &sel);
	if (c == 1 && password("Root account", "root", s->rootpass, sizeof(s->rootpass)))
		s->root_lock = false;
	else if (c == 0)
		s->root_lock = true;
}

/* two that hold the same files (SwayFX and sway: instead= in a recipe) cannot both be installed; the pair's
 * components in *a and *b, *a the one that takes the other's place */
static bool both_chosen(const struct state *s, struct comp **a, struct comp **b)
{
	for (int i = 0; i < s->ncomp; i++)
		for (int j = 0; j < s->ncomp; j++)
			if (s->comps[i].on && s->comps[j].on && !strcmp(s->comps[i].instead, s->comps[j].name)) {
				*a = &s->comps[i];
				*b = &s->comps[j];
				return true;
			}
	return false;
}

/* the notice of a component that would now be installed, chosen or needed by another; asked once: false = no */
static bool notice_ok(const struct comp *c, const char *with)
{
	if (!*c->notice)
		return true;
	char *t = with ? xasprintf("%s needs %s.\n\n%s\n\nInstall %s and %s?", with, c->name, c->notice, with, c->name)
	               : xasprintf("%s\n\nInstall %s?", c->notice, c->name);
	bool ok = ui_yesno(c->name, t, false);
	free(t);
	return ok;
}

static void components_screen(struct state *s)
{
	/* cig's own, and in a second part of the page Alpine's: the well-known ones, and all when asked for */
	static struct program *known, *all;
	static int nknown = -1, nall = -1;
	if (nknown < 0)
		nknown = alpine_popular(s, &known);
	int own = s->ncomp, at = 0;
	bool *had = xmalloc((size_t)(own + 1) * sizeof(bool)), *ticked = xmalloc((size_t)(own + 1) * sizeof(bool));
	bool *needs = xmalloc((size_t)own * (size_t)own + 1);
	for (int i = 0; i < own; i++) {
		had[i] = comp_in(s, i);   /* installed as things were */
		ticked[i] = s->comps[i].on;
		for (int j = 0; j < own; j++)
			needs[i * own + j] = s->comps[i].needs[j];
	}
	char *text = xasprintf("Always installed: %s\nSizes: installed, with what a component needs beyond these. "
	                       "What it needs is chosen with it: [+]", s->base);
	for (bool again = true; again;) {
		size_t m = (size_t)(own + 1 + nknown + (nall > 0 ? nall : 0) + 1);
		const char **groups = xmalloc(m * sizeof(char *)), **names = xmalloc(m * sizeof(char *));
		const char **descs = xmalloc(m * sizeof(char *));
		bool *on = xmalloc(m * sizeof(bool));
		int n = 0, more = -1;
		for (; n < own; n++) {
			groups[n] = s->comps[n].group;
			names[n] = s->comps[n].name;
			descs[n] = s->comps[n].desc;
			on[n] = ticked[n];
		}
		if (nall < 0 && alpine_keys(s)) {   /* not by itself: Alpine's server sees the address */
			more = n;
			groups[n] = "Prebuilt by Alpine Linux, not by cig; downloaded during the install (needs a network)";
			names[n] = "SHOW ALL";
			descs[n] = "press Enter: fetches Alpine's whole list, about 28,000 packages";
			on[n++] = false;
		}
		for (int a = 0; a < nknown + (nall > 0 ? nall : 0); a++) {
			const struct program *p = a < nknown ? &known[a] : &all[a - nknown];
			bool twice = false;
			for (int k = 0; k < nknown && a >= nknown && !twice; k++)
				twice = !strcmp(known[k].name, p->name);
			if (twice)
				continue;
			groups[n] = p->group;
			names[n] = p->name;
			descs[n] = p->desc;
			on[n++] = alpine_chosen(s, p->name);
		}
		again = ui_catalog("Components", text, groups, names, descs, on, needs, own, "ALPINE PACKAGES BELOW", more, &at, n);
		memcpy(ticked, on, (size_t)own * sizeof(bool));
		for (int i = own; i < n; i++)
			if (i != more)
				alpine_choose(s, names[i], on[i]);
		if (again)
			nall = alpine_all(s, &all);
		free(groups);
		free(names);
		free(descs);
		free(on);
	}
	free(needs);
	for (int i = 0; i < own; i++) {
		struct comp *c = &s->comps[i];
		/* one that changes something for the whole system says so (notice= in its recipe), and
		 * so does one that comes along: without it, not the one that needs it either */
		bool ok = !ticked[i] || c->on || comp_in(s, i) || notice_ok(c, NULL);
		for (int j = 0; ok && ticked[i] && !c->on && j < own; j++)
			if (c->needs[j] && !had[j] && !comp_in(s, j))
				ok = notice_ok(&s->comps[j], c->name);
		c->on = ticked[i] && ok;
	}
	free(had);
	free(ticked);
	for (struct comp *x, *y; both_chosen(s, &x, &y);) {
		const char *two[] = { x->name, y->name }, *what[] = { x->desc, y->desc };
		int k = 0;
		char *t = xasprintf("%s is installed instead of %s: they are the same files, so there can be only one. Which?", x->name, y->name);
		(ui_menu("Components: one of two", t, two, what, 2, &k) == 1 ? x : y)->on = false;
		free(t);
	}
	/* chosen services that do not start by themselves: at every boot? */
	const char **names = xmalloc((size_t)(own + 1) * sizeof(char *));
	bool *on = xmalloc((size_t)(own + 1) * sizeof(bool));
	int nask = 0;
	for (int i = 0; i < s->ncomp; i++)
		if (comp_in(s, i) && s->comps[i].ask_start) {
			names[nask] = s->comps[i].name;
			on[nask++] = s->comps[i].start;
		}
	if (nask) {
		ui_checklist("Components: start at boot",
		             "These run in the background and connect to their network whenever they run. Ticked: "
		             "started at every boot. Not ticked: only installed.\n"
		             "Later: ln -s /etc/sv/<name> /etc/service/, then smoke services: it starts now and at every boot.", names, on, nask);
		nask = 0;
		for (int i = 0; i < s->ncomp; i++)
			if (comp_in(s, i) && s->comps[i].ask_start)
				s->comps[i].start = on[nask++];
	}
	/* which desktop starts by itself after logging in on tty1 */
	const char **items = xmalloc((size_t)(own + 1) * sizeof(char *));
	int n = 0, sel = 0;
	const struct comp *cur = session_comp(s);
	bool login = false;   /* with a graphical login that is chosen there */
	for (int i = 0; i < s->ncomp; i++) {
		login |= s->comps[i].on && comp_login(&s->comps[i]);
		if (s->comps[i].on && *s->comps[i].session) {
			if (cur == &s->comps[i])
				sel = n;
			items[n++] = s->comps[i].name;
		}
	}
	if (n && !login) {
		if (!cur)
			sel = n;
		items[n] = "none: the console (start a desktop by typing its command)";
		int c = ui_menu("Components: desktop at login",
		                "Started by itself after you log in on tty1 (tty2 stays a console).", items, NULL, n + 1, &sel);
		if (c >= 0)
			snprintf(s->session, sizeof(s->session), "%s", c == n ? "none" : items[c]);
	}
	free(items);
	free(names);
	free(on);
	free(text);
}

bool comp_in(const struct state *s, int i)
{
	bool in = s->comps[i].on;
	for (int j = 0; j < s->ncomp && !in; j++)
		in = s->comps[j].on && s->comps[j].needs[i];
	return in;
}

/* the component of this name, NULL: the installer offers none */
static struct comp *comp_named(const struct state *s, const char *name)
{
	for (int i = 0; i < s->ncomp; i++)
		if (!strcmp(s->comps[i].name, name))
			return &s->comps[i];
	return NULL;
}

bool comp_on(const struct state *s, const char *name)
{
	const struct comp *c = comp_named(s, name);
	return c && comp_in(s, (int)(c - s->comps));
}

void comp_set(struct state *s, const char *name, bool on)
{
	struct comp *c = comp_named(s, name);
	if (c)
		c->on = on;
}

const struct comp *session_comp(const struct state *s)
{
	if (!strcmp(s->session, "none"))
		return NULL;
	for (int i = 0; i < s->ncomp; i++)   /* a graphical login is there: it asks which one */
		if (s->comps[i].on && comp_login(&s->comps[i]))
			return NULL;
	const struct comp *first = NULL;
	for (int i = 0; i < s->ncomp; i++)   /* the chosen one, else the first chosen desktop */
		if (s->comps[i].on && *s->comps[i].session) {
			if (!strcmp(s->session, s->comps[i].name))
				return &s->comps[i];
			if (!first)
				first = &s->comps[i];
		}
	return first;
}

static const char *on_off(bool on)
{
	return on ? "on" : "off";
}

const char *dns_value(const struct state *s)
{
	if (!comp_on(s, "unbound"))
		return "network's";
	return s->dns == DNS_TLS ? "encrypted" : s->dns == DNS_RECURSIVE ? "own resolver" : "network's";
}

/* DNS: unbound answers on 127.0.0.1 and either forwards over TLS (default) or asks the
 * root servers itself; or the DHCP server's DNS is used as it is */
static void dns_screen(struct state *s)
{
	static const char *const items[] = {
		"encrypted: DNS over TLS to Quad9 and Cloudflare (default)",
		"own resolver: asks the root servers itself, no third party (unencrypted)",
		"the network's DNS server from DHCP (unencrypted)" };
	if (!comp_on(s, "unbound")) {
		ui_msg("Network: DNS", "unbound is not selected (Components), so the network's DNS server from DHCP is used.");
		return;
	}
	int sel = (int)s->dns;
	int c = ui_menu("Network: DNS",
	                "unbound checks DNSSEC in the first two. Encrypted needs the clock to be right (TLS); "
	                "the servers are listed in /etc/unbound/unbound.conf.d/forward-tls.conf.",
	                items, NULL, 3, &sel);
	if (c >= 0)
		s->dns = (enum dns)c;
}

/* a network from a scan (or typed: hidden ones), then its password, typed once: a wrong
 * one only means no connection, and the network can be set up again after the first boot */
static void wifi_screen(struct state *s)
{
	static struct wifi_net nets[WIFI_MAX];
	char ssid[64] = "", shown[136] = "";
	bool hidden = false;
	for (int sel = 0;;) {
		ui_wait("Network: WiFi", "Looking for WiFi networks (up to 10 seconds)...");
		int n = wifi_scan("wlan0", nets, WIFI_MAX);
		const char **items = xmalloc((size_t)(n > 0 ? n + 2 : 2) * sizeof(char *));
		const char **values = xmalloc((size_t)(n > 0 ? n + 2 : 2) * sizeof(char *));
		int k = 0;
		for (int i = 0; i < n; i++, k++) {
			items[k] = nets[i].shown;
			values[k] = xasprintf("%s  %d dBm", nets[i].wpa2 && nets[i].wpa3 ? "WPA2/WPA3"
			                      : nets[i].wpa2 ? "WPA2" : "WPA3", nets[i].signal);
			if (!strcmp(nets[i].ssid, s->ssid))
				sel = i;
		}
		items[k] = "Other network (hidden: type its name)";
		values[k++] = NULL;
		items[k] = "Scan again";
		values[k++] = NULL;
		if (sel >= k)
			sel = 0;
		int c = ui_menu("Network: WiFi", n < 0 ? "No scan was possible (see the install log). Type the name of the network."
		                                  : n == 0 ? "No WPA2/WPA3-Personal network found."
		                                           : "WPA2/WPA3-Personal networks in range, strongest first.",
		                items, values, k, &sel);
		for (int i = 0; i < k; i++)
			free((char *)values[i]);
		free(items);
		free(values);
		if (c < 0)
			return;
		if (c == k - 1)
			continue;
		if (c == k - 2) {
			snprintf(ssid, sizeof(ssid), "%s", s->ssid);
			bool ok;
			while ((ok = ui_input("Network: WiFi", "Network name (SSID):", ssid, sizeof(ssid), false)) &&
			       strlen(ssid) > 32)
				ui_msg("Network: WiFi", "A network name has at most 32 characters.");
			if (!ok || !*ssid)
				continue;
			snprintf(shown, sizeof(shown), "%s", ssid);
			hidden = true;
		} else {
			snprintf(ssid, sizeof(ssid), "%s", nets[c].ssid);
			snprintf(shown, sizeof(shown), "%s", nets[c].shown);
		}
		break;
	}
	char *q = xasprintf("Password for %s:", shown);
	for (;;) {
		char psk[256] = "";
		if (!ui_input("Network: WiFi", q, psk, sizeof(psk), true))
			break;
		/* WPA2/WPA3-Personal: 8 to 63 printable ASCII characters (as wpa_supplicant wants);
		 * ui_input only takes printable ASCII */
		size_t len = strlen(psk);
		if (len >= 8 && len <= 63) {
			snprintf(s->psk, sizeof(s->psk), "%s", psk);
			snprintf(s->ssid, sizeof(s->ssid), "%s", ssid);
			s->hidden = hidden;
			explicit_bzero(psk, sizeof(psk));
			break;
		}
		explicit_bzero(psk, sizeof(psk));
		ui_msg("Network: WiFi", "A WiFi password has 8 to 63 characters (letters, digits, symbols).");
	}
	free(q);
}

/* bluez was chosen: this computer's Bluetooth drivers, which cig-modload leaves alone without it, are loaded now, so
 * that they and their firmware are found like the others'. What was ticked until now stays as it was */
static void look_bluetooth(struct state *s)
{
	if (s->bluetooth || !comp_on(s, "bluez") || !file_exists("/etc/cig/live"))
		return;
	s->bluetooth = true;
	char *argv[] = { "cig-modload", "--bluetooth", NULL };
	free(capture(argv));
	if (file_exists("/sys/class/bluetooth/hci0"))
		sleep(4);   /* it is switched on, and asks for its firmware, in the background */
	struct drv *was = s->drvs;
	int n = s->ndrv;
	s->ndrv = detect_hardware(&s->drvs, WORKDIR "/lsmod");
	for (int i = 0; i < s->ndrv; i++)
		s->drvs[i].suggested = s->drvs[i].on;
	for (int j = 0; j < n; j++) {
		for (int i = 0; i < s->ndrv; i++)
			if (!strcmp(s->drvs[i].name, was[j].name))
				s->drvs[i].on = was[j].on;
		free(was[j].files);
	}
	free(was);
}

static void hardware_screen(struct state *s)
{
	look_bluetooth(s);
	if (s->ndrv) {
		const char **items = xmalloc((size_t)s->ndrv * sizeof(char *));
		bool *on = xmalloc((size_t)s->ndrv * sizeof(bool));
		for (int i = 0; i < s->ndrv; i++) {
			const struct drv *d = &s->drvs[i];
			items[i] = d->loaded > 0 ? xasprintf("%-12s %d of %d files, those it loaded: %s", d->name, d->loaded,
			                                     d->nreq, d->files)
			         : d->loaded == 0 ? xasprintf("%-12s loaded none (off; checked: all %d files): %s", d->name,
			                                      d->nreq, d->files)
			                          : xasprintf("%-12s %s", d->name, d->files);
			on[i] = s->drvs[i].on;
		}
		ui_checklist("Hardware: firmware",
		             "Firmware for the drivers this machine uses (never CPU microcode).\n"
		             "Drivers without their firmware may not work.", items, on, s->ndrv);
		for (int i = 0; i < s->ndrv; i++) {
			s->drvs[i].on = on[i];
			free((char *)items[i]);
		}
		free(items);
		free(on);
	} else {
		ui_msg("Hardware", "No driver of this machine requests firmware.");
	}
	/* the WiFi network is chosen once, at the start (laptop test 2026-11-27: asked twice) */
	dns_screen(s);
}

/* the root= built into the media's generic kernel (in <CIG_VAR>/generic, apart from the
 * media system's own kernel): a generic kernel must find root by name */
static bool generic_kernel_ok(struct state *s)
{
	const char *mv = getenv("CIG_VAR") ? getenv("CIG_VAR") : "/var/cig";
	char *var = xasprintf("CIG_VAR=%s/generic", mv);
	char *argv[] = { "env", var, s->cigbuild, "pkgfile", "linux", NULL }, *pkg = capture(argv), *root = NULL;
	free(var);
	if (pkg && file_exists(pkg)) {
		ui_wait("Build: kernel", "Checking the generic kernel on the install media (a few seconds)...");
		char *sh[] = { "sh", "-c",
			"f=$(tar -tzf \"$0\" | grep '/vmlinuz$' | head -n1) && "
			"tar -xOzf \"$0\" \"$f\" | grep -ao 'root=[^ ]*' | head -n1", pkg, NULL };
		root = capture(sh);
	}
	bool ok = root && !strcmp(root, "root=PARTLABEL=cig-root");
	if (!ok) {
		char *m = xasprintf(pkg && file_exists(pkg)
		                    ? "The kernel on the install media is not generic: it was built for one installation "
		                      "(%s) and would not find this system's root.\n\nIt will be compiled for this machine instead."
		                    : "The install media has no prebuilt kernel%s; it will be compiled.",
		                    root ? root : pkg && file_exists(pkg) ? "no root= found" : "");
		ui_msg("Kernel", m);
		free(m);
	}
	free(pkg);
	free(root);
	return ok;
}

/* the optional security layers: Layers 1 and 2 now; Layer 3 (kernel-enforced allowlist) comes
 * later in 0.5 */
static void security_screen(struct state *s)
{
	static const char *const items[] = {
		"Layer 1: only installed programs run (noexec where users write)",
		"Layer 2: only services from packages start, audit at boot",
		"Layer 3: the kernel runs only files signed by this machine's key",
		"lock kernel module loading after boot",
		"only smoke changes the system's programs (/usr is read-only)" };
	bool on[] = { s->noexec, s->listed_services, s->layer3, s->lock_modules, s->readonly };
	ui_checklist("Security",
	             "Layer 1: no file in a place users or services can write is executed: a program you "
	             "download or compile in /home cannot be started (sh script still works). Packages "
	             "compiled with smoke are not affected. Off later: remove /etc/cig/noexec, reboot.\n"
	             "Layer 2: a service enabled in /etc/service that no installed package made, or whose "
	             "files were changed, is asked about at boot (no answer: not started); smoke audit "
	             "checks the system at every boot and reports problems at login. Off later: remove "
	             "/etc/cig/listed-services, reboot.\n"
	             "Layer 3: a key made for this machine signs every installed program; its kernel "
	             "(compiled here, with the key) runs nothing else. smoke signs what it installs and asks "
	             "for the key's passphrase. Compiling uses a filesystem of its own. Off later: remove "
	             "/etc/cig/ima/policy, reboot.\n"
	             "Module lock: no driver loads after boot, so a device plugged in later whose driver "
	             "is not loaded yet works only after a reboot. Off later: remove /etc/lock-modules.\n"
	             "Read-only /usr: nothing but smoke can change programs and libraries, not even a service "
	             "that runs as root. Off later: remove /etc/cig/readonly, reboot.",
	             items, on, 5);
	s->noexec = on[0];
	s->listed_services = on[1];
	s->lock_modules = on[3];
	s->readonly = on[4];
	if (!on[2]) {
		s->layer3 = false;
		return;
	}
	static const char *const modes[] = {
		"at every smoke change that installs (the key is never usable without you)",
		"once per boot (kept in the kernel's keyring until shutdown: root malware could sign meanwhile)",
		"never: no passphrase (root malware could sign its own files)" };
	int sel = s->l3_mode;
	int c = ui_menu("Security: Layer 3 passphrase", "When smoke asks for the signing key's passphrase:",
	                modes, NULL, 3, &sel);
	if (c < 0)
		return;   /* Esc: unchanged */
	if (c < 2 && !password("Security: Layer 3 passphrase", "the signing key", s->l3pass, sizeof(s->l3pass)))
		return;
	s->l3_mode = c;
	s->layer3 = true;
	if (s->generic_kernel) {   /* only now: Esc above changes nothing */
		ui_msg("Security: Layer 3", "Layer 3 needs the kernel compiled on this machine (with its key): "
		                            "the generic kernel is no longer chosen (Build).");
		s->generic_kernel = false;
	}
}

static void build_screen(struct state *s)
{
	static const char *const pk[] = { "compile everything on this machine from verified source (hours)",
	                                  "use prebuilt packages: downloaded from cig's package pool, checked against its signed index (fast)" };
	static const char *const kn[] = { "compile for this machine: only its drivers, a unique module signing key",
	                                  "generic kernel from the install media" };
	int sel = s->compile_pkgs ? 0 : 1;
	int c = ui_menu("Build: packages", NULL, pk, NULL, 2, &sel);
	if (c >= 0)
		s->compile_pkgs = c == 0;
	sel = s->generic_kernel ? 1 : 0;
	c = ui_menu("Build: kernel", "Compiling takes 20-60 minutes.", kn, NULL, 2, &sel);
	if (c == 0) {
		s->generic_kernel = false;
	} else if (c == 1 && s->layer3) {
		ui_msg("Build: kernel", "Layer 3 is on (Security): its kernel is compiled on this machine, with its key.");
	} else if (c == 1) {
		s->generic_kernel =
			ui_yesno("Build: kernel",
			         "WARNING: the generic kernel contains drivers for all common hardware (much larger "
			         "attack surface), and its modules were signed with a key used for every copy of the "
			         "install media, not one unique to this machine.\n\nUse the generic kernel anyway?", false) &&
			generic_kernel_ok(s);
	}
	static const char *const rb[] = { "keep the old versions at every update (smoke rollback)" };
	ui_checklist("Build: updates",
	             "An update replaces programs with their new versions. With this on, the versions before it "
	             "stay until the next update: smoke rollback undoes the last update as a whole, and the "
	             "previous kernel stays in the firmware's boot menu, for a new one that does not start.\n"
	             "It takes disk space: a second copy of everything the last update changed. "
	             "Later: rollback=yes or no in /etc/smoke/smoke.conf.", rb, &s->rollback, 1);
}

/* the chosen components (base packages are always installed) */
static char *selected(const struct state *s)
{
	int n = 0;
	char *out = xstrdup("");
	for (int i = 0; i < s->ncomp; i++)
		if (comp_in(s, i)) {
			xappend(&out, " %s", s->comps[i].name);
			n++;
		}
	/* the count and size first: a long list is cut at the screen's edge. The size: everything
	 * installed with the base, without the kernel and firmware (made for this machine) */
	char *names = xasprintf("%s%s", s->base, out), *cl = pkg_closure(s->share, names);
	int count = 0, unknown;
	for (char *c = cl + 1; *c; c++)
		count += *c == '\n';
	long kib = pkg_size(cl, &unknown);
	char *st = size_text(kib, unknown, count);
	const struct comp *ses = session_comp(s);
	/* made of Alpine's packages (Plasma, Flatpak): their size is not known here */
	char *set = xstrdup("");
	bool graphical = false;
	for (int i = 0; i < s->ncomp; i++)
		if (s->comps[i].on && *s->comps[i].set) {
			xappend(&set, " and %s", s->comps[i].name);
			graphical |= comp_login(&s->comps[i]);
		}
	const char *login = graphical ? "graphical" : ses ? ses->name : "console";
	char *t = st ? xasprintf("%d of %d + base, %s%s, at login %s:%s", n, s->ncomp, st, set, login, out)
	             : xasprintf("%d of %d + base, at login %s:%s", n, s->ncomp, login, out);
	free(st);
	free(set);
	free(cl);
	free(names);
	free(out);
	return t;
}

static char *disk_value(struct state *s)
{
	if (!*s->disk)
		return xstrdup("not chosen");
	if (!s->layout_ok)
		return xasprintf("/dev/%s: layout not finished", s->disk);
	char *out = xasprintf("/dev/%s: %s", s->disk, s->lay.wipe ? "erase disk; " : "");
	if (s->others)
		xappend(&out, "starts by itself: %s%s; ", s->boot_last ? "the other system" : "cig", comp_on(s, "limine") ? " (boot menu)" : "");
	layout_place(&s->lay);
	for (int i = 0; i < s->lay.n; i++) {
		struct part *p = &s->lay.p[i];
		if (!*p->mount && !p->isnew)
			continue;
		char *sz = size_h((unsigned long long)p->psize * s->lay.sect);
		xappend(&out, "%s %s %s, ", *p->mount ? p->mount : "unused", sz, p->isnew ? "new" : p->format ? "format" : "keep");
		free(sz);
	}
	if (s->swap_file)
		xappend(&out, "swap file %uG, ", s->swap_g);
	size_t l = strlen(out);
	if (l > 2 && !strcmp(out + l - 2, ", "))
		out[l - 2] = '\0';
	return out;
}

/* in one sentence what is lost, then what happens to every partition, one per line (caller frees) */
static char *changes(const struct state *s)
{
	int lost = s->lay.norig;
	bool shared = false, locked = false;
	for (int i = 0; i < s->lay.n; i++) {
		const struct part *p = &s->lay.p[i];
		if (p->isnew)
			continue;
		lost -= !p->format;
		shared |= !p->format && !strcmp(p->mount, "/boot") && p->other_loader && !strstr(p->os, "cig");
		locked |= strstr(p->os, "BitLocker") != NULL;
	}
	char *plan = layout_plan(&s->lay), *what = s->lay.wipe
		? xasprintf("ALL DATA ON /dev/%s WILL BE ERASED.", s->disk)
		: lost ? xasprintf("THE DATA ON %d PARTITION%s OF /dev/%s WILL BE LOST. The others stay.", lost, lost == 1 ? "" : "S", s->disk)
		       : xasprintf("Nothing on /dev/%s is deleted or formatted: every partition there stays.", s->disk);
	char *t = xasprintf("%s\n\n%s", what, plan);
	free(plan);
	free(what);
	if (s->swap_file)
		xappend(&t, "%-10s %6uG  swap    created: a file on /\n", "swapfile", s->swap_g);
	if (shared)
		xappend(&t, "\nEFI/BOOT/BOOTX64.EFI on the ESP becomes cig's kernel; the file there now stays as BOOTX64.before-cig.EFI.\n");
	if (locked)
		xappend(&t, "\nWindows is encrypted: have its BitLocker recovery key at hand, it may ask for it once.\n");
	t[strlen(t) - 1] = '\0';
	return t;
}

/* another cig that stays, and a kernel that finds its system by the name cig-root: on this disk
 * that is refused, on another one said (*stop). NULL: there is none (caller frees) */
static char *two_cigs(const struct state *s, bool *stop)
{
	char *dev = s->generic_kernel ? other_cig(s, stop) : NULL, *t;
	if (!dev)
		return NULL;
	t = xasprintf("There is another cig on %s. The generic kernel finds its system by the partition name cig-root, which both "
	              "have, and could start the wrong one. %s", dev, *stop
	              ? "Choose the kernel compiled for this machine (Build), or let cig use that partition."
	              : "With the kernel compiled for this machine (Build) that cannot happen.");
	free(dev);
	return t;
}

/* what will be lost, then type the disk name */
static bool confirm(struct state *s)
{
	bool stop = false;
	char *text = changes(s), *two = two_cigs(s, &stop);
	if (stop) {
		ui_msg("Install", two);
		free(text); free(two);
		return false;
	}
	if (s->others)
		xappend(&text, "\n\nStarts by itself: %s%s.", s->boot_last ? "the other system" : "cig",
		                 comp_on(s, "limine") ? ", after 5 seconds in a menu with both" : ". The other one: the firmware's boot menu");
	if (two)
		xappend(&text, "\n\n%s", two);
	char *open = skipped_list(s, "  - ");
	if (*open)
		xappend(&text, "\n\nSkipped:\n%.*s", (int)strlen(open) - 1, open);
	free(open);
	char buf[64] = "", *ask = xasprintf("%s\n\nType the disk name (%s) to install:", text, s->disk);
	bool ok = true;
	if (!ui_fits(ask)) {   /* a long list: all of it first */
		ui_text("Install: what will change", text);
		ok = !ui_escaped();
		free(ask);
		char *what = s->lay.wipe ? xasprintf("ALL DATA ON /dev/%s WILL BE ERASED.", s->disk)
		                         : xstrdup("The partitions listed before will be deleted, formatted or kept as shown there.");
		ask = xasprintf("%s\n\nType the disk name (%s) to install:", what, s->disk);
		free(what);
	}
	ok = ok && ui_input("Install", ask, buf, sizeof(buf), false) && !strcmp(buf, s->disk);
	if (!ok)
		ui_msg("Install", "Not confirmed. Nothing was changed.");
	free(ask); free(text); free(two);
	return ok;
}

static void settings(struct state *s)
{
	char exe[PATH_MAX];
	/* cigbuild, smoke, packages: next to the installer in the repository (src/installer),
	 * otherwise the shared /usr/share/cig */
	snprintf(s->share, sizeof(s->share), "/usr/share/cig");
	if (realpath("/proc/self/exe", exe)) {
		char *slash = strrchr(exe, '/');
		if (slash) {
			*slash = '\0';
			char *repo = xasprintf("%s/../../cigbuild", exe), real[PATH_MAX];
			if (access(repo, X_OK) == 0 && realpath(repo, real)) {
				*strrchr(real, '/') = '\0';   /* the repository itself */
				snprintf(s->share, sizeof(s->share), "%s", real);
			}
			free(repo);
		}
	}
	s->cigbuild = xasprintf("%s/cigbuild", s->share);
	s->smoke = xasprintf("%s/smoke", s->share);
	if (access(s->smoke, X_OK)) {   /* in the repository smoke is built in src/smoke */
		free(s->smoke);
		s->smoke = xasprintf("%s/src/smoke/smoke", s->share);
		/* there it would look for the recipes next to itself */
		setenv("CIG_REPO", s->share, 1);
	}
	char *vp = xasprintf("%s/VERSION", s->share);
	s->version = read_text(vp);
	free(vp);
	if (!s->version)
		s->version = xstrdup("unknown");
	s->version[strcspn(s->version, "\n")] = '\0';
	snprintf(s->host, sizeof(s->host), "cig");
	s->root_lock = true;
	s->compile_pkgs = true;
	s->sep_home = true;
	s->noexec = true;
	s->listed_services = true;
	s->readonly = true;
	s->root_g = 40;
}

/* "2026-12-31 23:59", and a day that exists */
static bool valid_date(const char *s)
{
	int y, mo, d, h, mi;
	char rest;
	if (sscanf(s, "%4d-%2d-%2d %2d:%2d%c", &y, &mo, &d, &h, &mi, &rest) != 5 || y < 2026 || y > 2099)
		return false;
	struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi };
	time_t at = timegm(&t);   /* moves February 31 into March */
	return at > 0 && t.tm_mon == mo - 1 && t.tm_mday == d && t.tm_hour == h && t.tm_min == mi;
}

/* a clock behind the medium's build time (a flat clock battery, a firmware reset: one laptop
 * said March 2024) makes signatures look made in the future and TLS certificates not yet
 * valid. rc.init moved it forward to the build time; ask for the real time, also for the
 * new system (the hardware clock is written too). */
enum clock { CLOCK_OK, CLOCK_BEHIND, CLOCK_AHEAD };

static enum clock clock_state(void)
{
	struct stat st;
	time_t now = time(NULL);
	bool built = stat("/usr/pkg/INVENTORY", &st) == 0;
	if (file_exists("/run/cig/clock-was-behind") || (built && now < st.st_mtime))
		return CLOCK_BEHIND;
	/* years ahead: certificates and signing keys look expired, and files get dates of the future */
	return built && now > st.st_mtime + 3LL * 366 * 86400 ? CLOCK_AHEAD : CLOCK_OK;
}

static void clock_screen(void)
{
	time_t now = time(NULL);
	enum clock is = clock_state();
	if (is == CLOCK_OK)
		return;
	char buf[32];
	struct tm tm;
	gmtime_r(&now, &tm);
	strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
	char *q = is == CLOCK_BEHIND
	          ? xasprintf("This computer's clock was behind (a flat clock battery or a firmware reset); it was "
	                      "set to %s UTC, when this medium was built. Signature checks, TLS and DNSSEC need the "
	                      "right time.\n\nThe current date and time in UTC (YYYY-MM-DD HH:MM):", buf)
	          : xasprintf("This computer's clock says %s UTC, more than three years after this medium was built. "
	                      "Signature checks, TLS and DNSSEC need the right time. If it is right, press Enter.\n\n"
	                      "The current date and time in UTC (YYYY-MM-DD HH:MM):", buf);
	bool ok;
	while ((ok = ui_input("Clock", q, buf, sizeof(buf), false)) && !valid_date(buf))
		ui_msg("Clock", "Not a date and time in the form YYYY-MM-DD HH:MM, from 2026 to 2099. Esc leaves the "
		                "clock as it is.");
	free(q);
	if (!ok)
		return;
	char *argv[] = { "date", "-u", "-s", buf, NULL }, *hw[] = { "hwclock", "-w", "-u", NULL };
	if (run(argv) != 0 || run(hw) != 0)
		ui_msg("Clock", "The clock could not be set.");
}

static void preflight(struct state *s)
{
	static const char *tools[] = { "sfdisk", "blkid", "mkfs.vfat", "mkfs.ext4", "mkswap", "chpasswd",
	                               "adduser", "chroot", "tar", NULL };
	/* only from the install medium: on an installed system it could wipe the machine's other
	 * disks. CIG_INSTALL_FROM_SYSTEM=1 is for development (the dev VM image) */
	if (!file_exists("/etc/cig/live") && !getenv("CIG_INSTALL_DEMO") && !getenv("CIG_INSTALL_FROM_SYSTEM")) {
		fputs("cig-install: runs only on the install medium (this is an installed system)\n", stderr);
		exit(1);
	}
	if (geteuid() != 0 && !getenv("CIG_INSTALL_DEMO")) {
		fputs("cig-install: run as root\n", stderr);
		exit(1);
	}
	if (!file_exists("/sys/firmware/efi") && !getenv("CIG_INSTALL_DEMO")) {
		fputs("cig-install: this machine did not boot in UEFI mode; cig needs UEFI\n", stderr);
		exit(1);
	}
	for (int i = 0; tools[i]; i++) {
		char *argv[] = { "sh", "-c", "command -v \"$0\" >/dev/null", (char *)tools[i], NULL };
		if (run(argv) != 0 && !getenv("CIG_INSTALL_DEMO")) {
			fprintf(stderr, "cig-install: missing tool: %s\n", tools[i]);
			exit(1);
		}
	}
	if (access(s->cigbuild, X_OK) || access(s->smoke, X_OK)) {
		fprintf(stderr, "cig-install: cigbuild/smoke not found in %s\n", s->share);
		exit(1);
	}
	if (!getenv("CIG_INSTALL_DEMO")) {
		if (!lock_installer()) {
			fprintf(stderr, "cig-install: %s\n", errno == EWOULDBLOCK ? "another cig-install is running (on another console?)"
			        : "/run/cig-install.lock cannot be made (is /run full?)");
			exit(1);
		}
		install_cleanup();   /* of one that was killed: its mounts would keep the disk busy */
	}
	mkdir(WORKDIR, 0700);
	/* long builds: keep the console from blanking while the installer runs */
	if (isatty(1)) {
		fputs("\033[9;0]", stdout);
		fflush(stdout);
	}
}

/* ---------------- cig-install --answers <file> (--check <file>: only look at it) ---------------- */

/* every answer the menus would ask, as "key = value" lines (# starts a comment line):
 *   disk = sda            required
 *   layout = erase | alongside   the whole disk (default), or its largest free space: everything on it stays
 *   erase = sda           required with layout = erase: the same disk again, so a wrong file can't erase another
 *   home = yes            separate /home (default yes); root_size = 40 (G, with home; default
 *                         40, or half the disk when 40 leaves no room for /home, as the menu)
 *   swap = 0              G; swap_file = yes: a file on / instead of a partition
 *   boot_default = cig | other   which system starts by itself (other: those there before; default cig)
 *                         with layout = alongside a menu asks at every start; without: components = -limine
 *   hostname = cig
 *   timezone = Europe/Kyiv   a name in /usr/share/zoneinfo (default UTC)
 *   user = name           required; password = ... (required); root_password = ... (none: locked)
 *   components = -openssh +labwc   changes to the default selection
 *   session = dwl | none  the desktop started after login on tty1 (default: the first chosen)
 *   alpine = jq htop      packages from Alpine Linux (prebuilt by Alpine; needs its key and a network)
 *   start = i2pd tor      chosen services that start at every boot (default: only installed)
 *   firmware = detected | none
 *   wifi_ssid = ...  wifi_psk = ...  wifi_hidden = no | yes (it does not send its name)
 *   dns = tls | recursive | dhcp
 *   compile = yes | no    (no: the media's prebuilt packages)
 *   kernel = local | generic
 *   noexec = yes | no     Layer 1, only installed programs run (default yes)
 *   listed_services = yes | no   Layer 2, only package services start (default yes)
 *   readonly = yes | no   only smoke changes /usr (default yes)
 *   lock_modules = yes | no   (default no)
 *   rollback = yes | no   updates keep the old versions for smoke rollback (default no)
 *   layer3 = yes | no     Layer 3, only files signed by this machine's key run (default no; needs
 *                         kernel = local); layer3_key = always | boot | none (when the passphrase
 *                         is asked, default always); layer3_passphrase = ... (not with none)
 * Progress goes to stdout as plain text, no screens and no keys: for testing (serial console). */
static _Noreturn void bad_answer(const char *path, int line, const char *msg)
{
	if (line)
		fprintf(stderr, "cig-install: %s:%d: %s\n", path, line, msg);
	else   /* about the file as a whole */
		fprintf(stderr, "cig-install: %s: %s\n", path, msg);
	exit(1);
}

static bool menu_said;   /* the answers name the boot menu's component (limine) */

/* which of these words the value is; msg: it is none of them */
static int one_of(const char *v, const char *path, int line, const char *msg, const char *const words[])
{
	for (int i = 0; words[i]; i++)
		if (!strcmp(v, words[i]))
			return i;
	bad_answer(path, line, msg);
}
#define ONE_OF(msg, ...) one_of(v, path, ln, msg, (const char *const[]){ __VA_ARGS__, NULL })

static void read_answers(struct state *s, const char *path)
{
	const struct { const char *key; bool *set; } yes_no[] = {
		{ "swap_file", &s->swap_file }, { "home", &s->sep_home }, { "wifi_hidden", &s->hidden },
		{ "compile", &s->compile_pkgs }, { "noexec", &s->noexec }, { "readonly", &s->readonly },
		{ "listed_services", &s->listed_services }, { "lock_modules", &s->lock_modules },
		{ "rollback", &s->rollback }, { "layer3", &s->layer3 } };
	struct stat st;
	bool there = stat(path, &st) == 0;
	char *text = there && !S_ISDIR(st.st_mode) ? read_text(path) : NULL, erase[64] = "", *seen = xstrdup("\n");
	int ln = 0;
	bool no_firmware = false;
	if (!text) {
		fprintf(stderr, "cig-install: cannot read %s\n", path);
		exit(1);
	}
	if (S_ISREG(st.st_mode) && (off_t)strlen(text) != st.st_size)   /* all after it would be ignored */
		bad_answer(path, 0, "a zero byte in it: not a text file");
	if (st.st_mode & 077)
		fprintf(stderr, "cig-install: warning: %s holds passwords and others can read it (chmod 600)\n", path);
	s->swap_g = 0;
	/* strtok_r would skip empty lines and miscount: split by hand */
	for (char *l = text, *next; l && *l; l = next) {
		next = strchr(l, '\n');
		if (next)
			*next++ = '\0';
		ln++;
		char *line = l;
		size_t len = strlen(line);
		l += strspn(l, " \t");
		if (!*l || *l == '#')
			continue;
		char *eq = strchr(l, '=');
		if (!eq)
			bad_answer(path, ln, "expected key = value");
		char *k = l, *v = eq + 1, *e = eq;
		while (e > k && (e[-1] == ' ' || e[-1] == '\t'))
			e--;
		*e = '\0';
		v += strspn(v, " \t");
		size_t vn = strlen(v);
		if (vn && v[vn - 1] == '\r')
			v[--vn] = '\0';
		/* blanks around a value do not count; in a password they could be meant, so nobody
		 * finds out at the login that they were left out */
		bool secret = strstr(k, "password") || !strcmp(k, "wifi_psk") || !strcmp(k, "layer3_passphrase");
		if (secret && ((vn && (v[vn - 1] == ' ' || v[vn - 1] == '\t')) || v > eq + 2))
			bad_answer(path, ln, "blanks before or after a password: this file cannot hold such a password; "
			                     "write one blank after the = and none at the end");
		while (vn && (v[vn - 1] == ' ' || v[vn - 1] == '\t'))
			v[--vn] = '\0';
		/* two lines for one answer: a mistake, and the wrong one could count */
		if (strcmp(k, "components") && strcmp(k, "start")) {
			if (listed(seen, k))
				bad_answer(path, ln, "this key is given twice");
			xappend(&seen, "%s\n", k);
		}
		bool *set = NULL;
		for (size_t i = 0; i < sizeof(yes_no) / sizeof(*yes_no) && !set; i++)
			set = strcmp(k, yes_no[i].key) ? NULL : yes_no[i].set;
		if (set) {
			*set = !ONE_OF("yes or no", "yes", "no");
		} else if (!strcmp(k, "disk") || !strcmp(k, "erase")) {
			if (!*v || strchr(v, '/') || vn >= sizeof(s->disk))
				bad_answer(path, ln, "a disk name as in /sys/block, e.g. sda");
			snprintf(!strcmp(k, "disk") ? s->disk : erase, sizeof(erase), "%s", v);
		} else if (!strcmp(k, "layout")) {
			s->alongside = ONE_OF("layout: erase or alongside", "erase", "alongside");
		} else if (!strcmp(k, "boot_default")) {
			s->boot_last = ONE_OF("boot_default: cig or other", "cig", "other");
		} else if (!strcmp(k, "root_size") || !strcmp(k, "swap")) {
			if (!parse_g(v, !strcmp(k, "swap") ? &s->swap_g : &s->root_g))
				bad_answer(path, ln, "a whole number of G (GiB)");
			s->root_given |= !strcmp(k, "root_size");
		} else if (!strcmp(k, "hostname")) {
			char *why = name_problem(v, false);
			if (why)
				bad_answer(path, ln, why);
			snprintf(s->host, sizeof(s->host), "%s", v);
		} else if (!strcmp(k, "timezone")) {
			if (!zone_ok(v))
				bad_answer(path, ln, "timezone: a name in /usr/share/zoneinfo, e.g. Europe/Kyiv or UTC");
			snprintf(s->zone, sizeof(s->zone), "%s", v);
		} else if (!strcmp(k, "user")) {
			char *why = name_problem(v, true);
			if (why)
				bad_answer(path, ln, why);
			snprintf(s->user, sizeof(s->user), "%s", v);
		} else if (!strcmp(k, "password") || !strcmp(k, "root_password")) {
			bool root = !strcmp(k, "root_password");
			if (!*v || vn >= sizeof(s->userpass))
				bad_answer(path, ln, "an empty or too long password");
			snprintf(root ? s->rootpass : s->userpass, sizeof(s->userpass), "%s", v);
			if (root)
				s->root_lock = false;
		} else if (!strcmp(k, "components")) {
			char *w2 = NULL;
			for (char *w = strtok_r(v, " \t", &w2); w; w = strtok_r(NULL, " \t", &w2)) {
				struct comp *c = *w == '+' || *w == '-' ? comp_named(s, w + 1) : NULL;
				if (!c)
					bad_answer(path, ln, "components: +name or -name of a component the installer offers");
				c->on = *w == '+';
				menu_said |= !strcmp(w + 1, "limine");
			}
		} else if (!strcmp(k, "session")) {
			if (!*v || vn >= sizeof(s->session))
				bad_answer(path, ln, "session: a desktop component or none");
			snprintf(s->session, sizeof(s->session), "%s", v);
		} else if (!strcmp(k, "alpine")) {
			char *w2 = NULL, *list = xstrdup("");
			for (char *w = strtok_r(v, " \t", &w2); w; w = strtok_r(NULL, " \t", &w2)) {
				if (!alpine_name_ok(w))
					bad_answer(path, ln, "alpine: names of Alpine packages");
				xappend(&list, " %s", w);
			}
			free(s->alpine);
			s->alpine = list;
		} else if (!strcmp(k, "start")) {
			char *w2 = NULL;
			for (char *w = strtok_r(v, " \t", &w2); w; w = strtok_r(NULL, " \t", &w2)) {
				struct comp *c = comp_named(s, w);
				if (!c || !c->ask_start)
					bad_answer(path, ln, "start: components that are services not started by themselves");
				c->start = true;
			}
		} else if (!strcmp(k, "firmware")) {
			no_firmware = ONE_OF("firmware: detected or none", "detected", "none");
		} else if (!strcmp(k, "wifi_ssid")) {
			if (!*v || vn > 32)
				bad_answer(path, ln, "a network name has 1 to 32 characters");
			snprintf(s->ssid, sizeof(s->ssid), "%s", v);
		} else if (!strcmp(k, "wifi_psk")) {
			bool ok = vn >= 8 && vn <= 63;
			for (size_t i = 0; i < vn && ok; i++)
				ok = v[i] >= 32 && v[i] < 127;
			if (!ok)
				bad_answer(path, ln, "a WiFi password has 8 to 63 printable ASCII characters");
			snprintf(s->psk, sizeof(s->psk), "%s", v);
		} else if (!strcmp(k, "dns")) {
			s->dns = (enum dns)ONE_OF("dns: tls, recursive or dhcp", "tls", "recursive", "dhcp");   /* in enum dns' order */
		} else if (!strcmp(k, "layer3_key")) {
			s->l3_mode = ONE_OF("layer3_key: always, boot or none", "always", "boot", "none");
		} else if (!strcmp(k, "layer3_passphrase")) {
			if (!*v || vn >= sizeof(s->l3pass))
				bad_answer(path, ln, "an empty or too long passphrase");
			snprintf(s->l3pass, sizeof(s->l3pass), "%s", v);
		} else if (!strcmp(k, "kernel")) {
			s->generic_kernel = ONE_OF("kernel: local or generic", "local", "generic");
		} else {
			bad_answer(path, ln, "unknown key");
		}
		explicit_bzero(line, len);   /* no password left in memory longer than needed */
	}
	free(text);
	free(seen);
	ln = 0;
	if (!*s->zone)
		snprintf(s->zone, sizeof(s->zone), "UTC");
	struct comp *x, *y;
	if (both_chosen(s, &x, &y))
		bad_answer(path, ln, xasprintf("components: %s is installed instead of %s: only one of them", x->name, y->name));
	const struct comp *sc = session_comp(s);
	if (*s->session && strcmp(s->session, "none") && (!sc || strcmp(sc->name, s->session)))
		bad_answer(path, ln, "session: not a chosen desktop component (or none)");
	for (int i = 0; i < s->ncomp; i++)
		if (s->comps[i].start && !comp_in(s, i))
			bad_answer(path, ln, xasprintf("start: %s is not among the chosen components", s->comps[i].name));
	if (s->alongside && *erase)
		bad_answer(path, ln, "erase does not go with layout = alongside: nothing on the disk is erased");
	if (s->alongside && !*s->disk)
		bad_answer(path, ln, "disk = <name> is required");
	if (!s->alongside && (!*s->disk || strcmp(s->disk, erase)))
		bad_answer(path, ln, "disk = <name> and erase = <the same name> are both required");
	if (s->swap_file && !s->swap_g)
		bad_answer(path, ln, "swap_file = yes needs its size: swap = <G>");
	if (!*s->user || !*s->userpass)
		bad_answer(path, ln, "user and password are required");
	if (s->root_given && !s->sep_home)
		bad_answer(path, ln, "root_size is for home = yes only: without /home the system gets all of it");
	if (!!*s->ssid != !!*s->psk)
		bad_answer(path, ln, "wifi_ssid and wifi_psk go together");
	if (s->layer3 && s->generic_kernel)
		bad_answer(path, ln, "layer3 needs kernel = local (compiled with the machine's key)");
	if (s->layer3 && s->l3_mode != 2 && !*s->l3pass)
		bad_answer(path, ln, "layer3: layer3_passphrase, or layer3_key = none");
	look_bluetooth(s);
	for (int i = 0; no_firmware && i < s->ndrv; i++)
		s->drvs[i].on = false;
}

/* said at the end when another system stays */
#define FIRMWARE_MENU "\n\nThe other system is still there: choose it in the firmware's boot menu (a key right after " \
	"switching on, often F12, F11, F9, F8 or Esc)."
#define BOOT_MENU "\n\nThe other system is still there: a menu asks at every start (its settings: EFI/cig/limine.conf on the " \
	"EFI partition; a system added later: smoke boot-menu)."
#define OTHERS " Windows may ask for its BitLocker recovery key once. " \
	"If its clock is wrong after cig ran: docs/dual-boot.md in cig's repository."

/* what a killed install started (smoke, tar) goes on writing to the disk, on a slow one for long, and
 * keeps it mounted. It belongs to this process now (PR_SET_CHILD_SUBREAPER): ended, and waited for */
static bool end_leftovers(void)
{
	char *list = xasprintf("/proc/self/task/%d/children", (int)getpid());
	bool ended = false;
	for (int i = 0; i < 300; i++) {   /* 30 s: a program that waits for the disk ends only after that */
		pid_t r;
		while ((r = waitpid(-1, NULL, WNOHANG)) > 0)
			;
		ended = r < 0 && errno == ECHILD;
		if (ended)
			break;
		char *l = read_text(list), *next;   /* read again: the children of one that ended come here too */
		for (char *t = l; t; t = next) {
			long c = strtol(t, &next, 10);
			if (next == t)
				break;
			if (c > 1)
				kill((pid_t)c, i < 20 ? SIGTERM : SIGKILL);
		}
		free(l);
		usleep(100000);
	}
	free(list);
	return ended;
}

/* the install, in a process of its own: whatever ends it (a failure, Ctrl-C, a crash), this one
 * unmounts the disk and goes on with every setting as it was. Returns its exit status */
static int install_apart(struct state *s, bool screens)
{
	fflush(NULL);
	*s->disk_changed = *s->installed = false;
	char *before = install_table(s);   /* to put back, when partitions are only added */
	/* Ctrl-C reaches every process on the terminal: only the install ends */
	struct sigaction ign = { .sa_handler = SIG_IGN }, dfl = { .sa_handler = SIG_DFL }, was[2];
	sigaction(SIGINT, &ign, &was[0]);
	sigaction(SIGQUIT, &ign, &was[1]);
	prctl(PR_SET_CHILD_SUBREAPER, 1);
	pid_t pid = fork();
	if (pid == 0) {
		sigaction(SIGINT, &dfl, NULL);
		sigaction(SIGQUIT, &dfl, NULL);
		do_install(s);
		if (screens) {
			char *m = xasprintf("cig %s is installed on /dev/%s.\n\n%s%sPower off, remove the install "
			                    "media, and boot from that disk.%s%s", s->version, s->disk, s->warnings, *s->warnings ? "\n" : "",
			                    !s->others ? "" : file_exists(MENU_MADE) ? BOOT_MENU : FIRMWARE_MENU, s->others ? OTHERS : "");
			ui_text("Installed", m);
		} else {
			printf("\ncig %s is installed on /dev/%s.\n%s", s->version, s->disk, s->warnings);
		}
		exit(0);
	}
	int st = 1 << 8;
	if (pid > 0)
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
			;
	ui_resume();
	bool back = false;
	if (st && *s->installed) {   /* only its last screen was cut off */
		end_leftovers();
		install_cleanup();
		st = 0;
	} else if (st) {
		bool ended = end_leftovers();   /* what still writes to the disk must not have it changed below it */
		install_cleanup();
		back = ended && *s->disk_changed && before && install_undo(s, before);
		if (*s->disk_changed)
			disk_remember(s);
	}
	free(before);
	sigaction(SIGINT, &was[0], NULL);   /* only now: nothing stops the cleaning up halfway */
	sigaction(SIGQUIT, &was[1], NULL);
	static const char undone[] = "The partitions made for cig were removed again; everything else on the disk is as before.";
	if (back)
		*s->disk_changed = false;
	if (pid < 0 || WIFSIGNALED(st)) {
		char *m = xasprintf("%s\n\n%s", pid > 0 && WTERMSIG(st) == SIGINT ? "Stopped with Ctrl-C."
		                    : "The installation ended unexpectedly (see the install log).",
		                    back ? undone : !*s->disk_changed ? "Nothing on the disk was changed."
		                    : s->lay.wipe ? "The disk was already being written to: it has no working system now."
		                                  : "The disk was already being written to: cig is not installed. The files on "
		                                    "the partitions that stay are still there.");
		ui_msg("INSTALLATION STOPPED", m);
		free(m);
		return 1;
	}
	if (back)
		ui_msg("INSTALLATION FAILED", undone);
	return WEXITSTATUS(st);
}

static int install_answers(struct state *s, const char *path, bool check)
{
	enum clock is = clock_state();
	if (is != CLOCK_OK && !getenv("CIG_INSTALL_DEMO"))
		fprintf(stderr, "cig-install: warning: this computer's clock %s; signatures and TLS need the right time "
		        "(date -u -s \"YYYY-MM-DD HH:MM\"; hwclock -w -u)\n", is == CLOCK_BEHIND ? "was behind"
		        : "is more than three years ahead of this medium");
	read_answers(s, path);
	if (s->generic_kernel && !generic_kernel_ok(s))
		s->generic_kernel = false;   /* generic_kernel_ok said why */
	/* demo (testing on a development host): the layout is not checked, sfdisk never runs */
	char *err = getenv("CIG_INSTALL_DEMO") ? NULL : disk_auto(s);
	if (err) {
		fprintf(stderr, "cig-install: %s\n", err);
		return 1;
	}
	if (s->others && !menu_said)
		comp_set(s, "limine", true);
	if (s->alpine && *s->alpine && !alpine_keys(s)) {
		fputs("cig-install: alpine: no Alpine key is trusted on this medium (keys/alpine, docs/alpine.md)\n", stderr);
		return 1;
	}
	if (!getenv("CIG_INSTALL_DEMO")) {
		bool stop = false;
		char *t = changes(s), *two = two_cigs(s, &stop);
		if (stop) {
			fprintf(stderr, "cig-install: %s\n", two);
			free(t); free(two);
			return 1;
		}
		printf("%s\n%s%s\n", t, two ? two : "", two ? "\n" : "");
		free(t);
		free(two);
	}
	char *pk = selected(s);
	char *lv = libre_value(s), *al = alpine_value(s);
	printf("cig %s: installing on /dev/%s (%s), host %s, user %s, root %s, time zone %s\ncomponents: %s\nAlpine: %s\n"
	       "libre-meter: %s\n"
	       "security: Layer 1 %s, Layer 2 %s, Layer 3 %s, module lock %s, read-only /usr %s\nold versions kept at updates (smoke rollback): %s\n",
	       s->version, s->disk, s->alongside ? "in its free space" : "ERASED", s->host, s->user, s->root_lock ? "locked" : "with password", s->zone, pk, al, lv,
	       on_off(s->noexec), on_off(s->listed_services), on_off(s->layer3), on_off(s->lock_modules), on_off(s->readonly),
	       s->rollback ? "yes" : "no");
	free(lv);
	free(al);
	free(pk);
	char *open = skipped_list(s, "note: ");
	fputs(open, stdout);
	free(open);
	for (int i = 0; i < s->ncomp; i++)   /* the screens ask about these */
		if (comp_in(s, i) && *s->comps[i].notice)
			printf("note: %s\n", s->comps[i].notice);
	fflush(stdout);
	if (check) {
		puts("the answers are valid; nothing was installed or changed (--check)");
		return 0;
	}
	if (getenv("CIG_INSTALL_DEMO")) {
		puts("demo: would install now");
		return 0;
	}
	return install_apart(s, false);
}

/* the main menu's sections (enum section), and the WiFi question before them */
static void run_section(struct state *s, enum section i)
{
	switch (i) {
	case SEC_DISK: disk_screen(s); break;
	case SEC_IDENTITY: identity_screen(s); break;
	case SEC_TIME: zone_screen(s); break;
	case SEC_COMPONENTS: components_screen(s); break;
	case SEC_HARDWARE: hardware_screen(s); break;
	case SEC_SECURITY: security_screen(s); break;
	case SEC_BUILD: build_screen(s); break;
	case SEC_LIBRE: libre_screen(s); break;
	case SEC_WIFI: wifi_screen(s); break;
	}
}

/* something important was skipped there: go back (everything entered stays)? Asked once */
static bool go_back(struct state *s, enum section i)
{
	static const char *const items[] = { "Go back", "Continue anyway" };
	char *text = skipped_ask(s, i);
	if (!text)
		return false;
	int sel = 0;
	bool back = ui_menu("Skipped", text, items, NULL, 2, &sel) != 1;
	if (!back)
		skipped_accept(s, i);
	free(text);
	return back;
}

enum left { DONE, TO_MENU, STEP_BEFORE, QUIT };

/* a required step was left undone: back to it, or somewhere else, but not past it */
static enum left required(const char *why, enum section i)
{
	const char *items[3] = { "Go back to it" };
	int n = 1, sel = 0;
	if (i > SEC_DISK)
		items[n++] = "The step before";
	items[n++] = "Quit the installer";
	char *text = xasprintf("This step is required. %s", why);
	int c = ui_menu("Required", text, items, NULL, n, &sel);
	free(text);
	return c < 1 ? DONE : c == n - 1 ? QUIT : STEP_BEFORE;
}

/* a section, again for as long as the user goes back to it or a required one is not done. DONE:
 * finished; TO_MENU: left with Esc */
static enum left do_section(struct state *s, enum section i)
{
	for (;;) {
		run_section(s, i);
		bool esc = ui_escaped();
		skipped_left(s, i, esc);
		const char *why = skipped_required(s, i);
		if (why) {
			enum left to = required(why, i);
			if (to != DONE)
				return to;
		} else if (!go_back(s, i)) {
			return esc ? TO_MENU : DONE;
		}
	}
}

/* Quit: asked, then said what is on the disk */
static bool quit(bool changed)
{
	if (!ui_yesno("Quit", changed ? "Quit? The disk was changed, but no working system is on it."
	                              : "Quit without changes?", true))
		return false;
	ui_end();
	puts(changed ? "cig is not installed." : "Nothing was changed.");
	return true;
}

/* a wired interface with a cable in it (known only for one that is up) */
static bool cable_in(void)
{
	char *l = wired_interfaces("/sys/class/net"), *save = NULL;
	bool in = false;
	for (char *w = l ? strtok_r(l, " ", &save) : NULL; w; w = strtok_r(NULL, " ", &save)) {
		char *f = xasprintf("/sys/class/net/%s/carrier", w), *c = read_text(f);
		in |= c && *c == '1';
		free(f);
		free(c);
	}
	free(l);
	return in;
}

/* what this computer has: its drivers, a WiFi card, a cable */
static void look(struct state *s)
{
	s->ndrv = detect_hardware(&s->drvs, WORKDIR "/lsmod");
	for (int i = 0; i < s->ndrv; i++)
		s->drvs[i].suggested = s->drvs[i].on;
	s->wifi_card = file_exists("/sys/class/net/wlan0");
	s->cable = cable_in();
}

/* no component made of Alpine's packages where no key of Alpine's is trusted */
static void drop_sets(struct state *s)
{
	int n = 0;
	if (alpine_keys(s))
		return;
	for (int i = 0; i < s->ncomp; i++)
		if (!*s->comps[i].set)
			s->comps[n++] = s->comps[i];
	s->ncomp = n;
}

int main(int argc, char **argv)
{
	static struct state s;
	signal(SIGPIPE, SIG_IGN);   /* a command that ends before it read its input is only a failed command */
	bool *shared = mmap(NULL, 2 * sizeof(bool), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shared == MAP_FAILED) {
		perror("cig-install");
		return 1;
	}
	s.disk_changed = shared;
	s.installed = shared + 1;
	umask(022);   /* system files are world-readable, whatever the caller's umask (cig's profile: 027) */
	settings(&s);
	if (getenv("CIG_INSTALL_DEMO"))
		LOG = WORKDIR "/install.log";   /* demo/testing: never touches the real log */
	bool check = argc == 3 && !strcmp(argv[1], "--check");
	if (check || (argc == 3 && !strcmp(argv[1], "--answers"))) {
		preflight(&s);
		s.ncomp = load_components(s.share, &s.comps, &s.base);
		drop_sets(&s);
		look(&s);
		return install_answers(&s, argv[2], check);
	}
	if (argc != 1) {
		fputs("usage: cig-install [--answers <file> | --check <file>]\n", stderr);
		return 2;
	}
	preflight(&s);
	s.ncomp = load_components(s.share, &s.comps, &s.base);
	drop_sets(&s);
	look(&s);
	ui_init();
	if (!getenv("CIG_INSTALL_DEMO"))
		clock_screen();
	/* the WiFi network, asked only here: on a netinstall medium without a network cable the
	 * installer connects with it before the disk changes; the new system keeps it either way */
	bool offline = false;
	if (needs_network()) {
		ui_wait("Network", "Looking for a network cable or USB tethering (a few seconds)...");
		s.cable = cable_network();
		offline = !s.cable;
	}
	if (!file_exists("/sys/class/net/wlan0")) {
		if (offline)
			ui_msg("Network", "No network cable and no WiFi device found.\n"
			                  "Packages come from the network (this medium carries none):\n"
			                  "plug in a network cable, or a phone with USB tethering on,\n"
			                  "before you choose Install.");
		else if (!s.cable)
			ui_msg("Network", "No WiFi card was found, and no network cable is plugged in.\n\n"
			                  "cig installs without a network: this medium carries cig's packages. GNOME, Plasma\n"
			                  "and Alpine's programs need one. The new system has no network until you set it up:\n"
			                  "README, \"No network after booting\".");
	} else if ((offline ? ui_yesno("Network", "No network cable found. Packages come from the network (this medium "
	                                         "carries none).\n\nChoose a WiFi network now? The new system keeps it.",
	                              true)
	                   : ui_yesno("Network", "Set up a WiFi network for the new system? (WPA2/WPA3-Personal)\n\n"
	                                         "Without one it has no WiFi until you add a network by hand.", true)) ||
		   go_back(&s, SEC_WIFI))
		do_section(&s, SEC_WIFI);

	/* the sections one after the other, from the first: finishing one opens the next, up to
	 * Install (never started by itself); Esc goes to the main menu, which lists them all, once
	 * the required ones are done */
	int sel = 0;
	bool walk = true, changed = false;
	for (;;) {
		for (int i = SEC_DISK; i <= SEC_TIME && !(walk && sel < i); i++)
			if (skipped_required(&s, (enum section)i)) {
				sel = i;
				walk = true;
			}
		if (walk && sel < SEC_WIFI) {
			enum left to = do_section(&s, (enum section)sel);
			if (to == QUIT && quit(changed))
				return changed;
			walk = to != TO_MENU;
			sel += to == DONE ? 1 : to == STEP_BEFORE ? -1 : 0;
			continue;
		}
		walk = false;
		char *v[11];
		/* asked once before the sections; here to change it (a mistyped password) */
		int wifi = file_exists("/sys/class/net/wlan0");
		look_bluetooth(&s);
		char *pk = selected(&s), *fw = xstrdup("");
		for (int i = 0; i < s.ndrv; i++)
			if (s.drvs[i].on)
				xappend(&fw, "%s ", s.drvs[i].name);
		v[0] = disk_value(&s);
		v[1] = *s.user ? xasprintf("host %s, user %s, root %s", s.host, s.user, s.root_lock ? "locked" : "with password")
		               : xstrdup("not set");
		v[2] = xstrdup(s.zone);
		v[3] = s.alpine && *s.alpine ? xasprintf("Alpine:%s; %s", s.alpine, pk) : xstrdup(pk);
		free(pk);
		v[4] = xasprintf("firmware: %s; WiFi: %s; DNS: %s", *fw ? fw : "none", !s.wifi_card ? "no card found" : *s.ssid ? s.ssid : "not set",
		                 dns_value(&s));
		v[5] = xasprintf("Layer 1 (only installed programs run) %s, Layer 2 (only package services start) %s, "
		                 "Layer 3 (only signed files run) %s, module lock %s, read-only /usr %s", on_off(s.noexec),
		                 on_off(s.listed_services), on_off(s.layer3), on_off(s.lock_modules), on_off(s.readonly));
		v[6] = xasprintf("packages %s, kernel %s%s", s.compile_pkgs ? "compiled here" : "prebuilt",
		                 s.generic_kernel ? "generic" : "compiled for this machine",
		                 s.rollback ? ", updates keep the old versions" : "");
		v[7] = libre_value(&s);
		v[8] = xstrdup(wifi ? *s.ssid ? s.ssid : "not set" : "");
		v[9] = xstrdup("");
		v[10] = xstrdup("");
		const char *items[11] = { "Disk", "Identity", "Time zone", "Components", "Hardware, network",
		                          "Security", "Build", "Libre-meter", "WiFi network" };
		items[8 + wifi] = "Install";
		items[9 + wifi] = changed ? "Quit" : "Quit without changes";
		char *title = xasprintf("cig %s - choose a section, Install when everything is set", s.version);
		int c = ui_menu(title, NULL, items, (const char *const *)v, 10 + wifi, &sel);
		free(title);
		for (int i = 0; i < 11; i++)
			free(v[i]);
		free(fw);
		if (wifi && c == SEC_WIFI) {
			do_section(&s, SEC_WIFI);
			continue;
		}
		if (c >= 0 && c < SEC_WIFI) {   /* then on to the next, unless left with Esc */
			sel = c;
			walk = true;
			continue;
		}
		switch (c - wifi) {
		case 8:   /* the required steps are done: the menu does not come before */
			if (!confirm(&s))
				break;
			if (getenv("CIG_INSTALL_DEMO")) {
				ui_end();
				puts("demo: would install now");
				return 0;
			}
			if (install_apart(&s, true) == 0) {
				ui_end();
				return 0;
			}
			changed |= *s.disk_changed;   /* and back to the menu, to try again */
			break;
		default:   /* Quit, or Esc */
			if (quit(changed))
				return changed;
		}
	}
}
