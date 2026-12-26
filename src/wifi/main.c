/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * cig-wifi - choose a WiFi network in the terminal. The screens and the scan are the
 * installer's (src/installer). It writes the settings of the daemon that is in use,
 * wpa_supplicant's wpa_supplicant.conf or iwd's files in /var/lib/iwd, tells it, and waits until
 * the machine is connected. No daemon of its own and nothing setuid: it needs root and starts
 * itself again through doas, which lets the members of wheel do that.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "conf.h"
#include "sys.h"
#include "ui.h"

#define IF "wlan0"   /* the interface of cig's WiFi services */
#define CONF "/etc/wpa_supplicant/wpa_supplicant.conf"
#define CTRL "/run/wpa_supplicant"
#define IWD_DIR "/var/lib/iwd"
#define TITLE "WiFi"

static bool iwd;                  /* the daemon in use: iwd, else wpa_supplicant */
static char station[128];         /* iwd's object for the card */
static struct iwd_net nets[WIFI_MAX];
static int nnets;

static void wipe(char *s)
{
	if (s)
		explicit_bzero(s, strlen(s));
	free(s);
}

/* ---------------- files and services ---------------- */

/* text to path, readable by root only, all of it or nothing */
static bool write_private(const char *path, const char *text)
{
	char *tmp = xasprintf("%s.cig-new", path);
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	size_t len = strlen(text), k = 0;
	while (fd >= 0 && k < len) {
		ssize_t w = write(fd, text + k, len - k);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			break;
		k += (size_t)w;
	}
	bool ok = fd >= 0 && k == len && fsync(fd) == 0;
	if (fd >= 0)
		ok = close(fd) == 0 && ok;
	ok = ok && rename(tmp, path) == 0;
	if (!ok)
		unlink(tmp);
	free(tmp);
	return ok;
}

/* the service at every boot, and now (/run/service: what runsvdir starts within 5 s) */
static void service_on(const char *name)
{
	const char *const dirs[] = { "/etc/service", "/run/service" };
	char *sv = xasprintf("/etc/sv/%s", name);
	for (int i = 0; i < 2; i++) {
		struct stat st;
		char *l = xasprintf("%s/%s", dirs[i], name);
		if (stat(dirs[i], &st) == 0 && lstat(l, &st) != 0 && symlink(sv, l) != 0)
			errno = 0;   /* seen below: the network does not connect */
		free(l);
	}
	free(sv);
}

static void sv(const char *cmd, const char *name)
{
	char *a[] = { "sv", (char *)cmd, (char *)name, NULL };
	run(a);
}

/* ---------------- wpa_supplicant ---------------- */

static char *wcli(const char *cmd, const char *arg)
{
	char *a[] = { "wpa_cli", "-p", CTRL, "-i", IF, (char *)cmd, (char *)arg, NULL };
	return capture(a);
}

/* the value of "key=" at the start of a line (malloc), or NULL */
static char *value(const char *text, const char *key)
{
	size_t kl = strlen(key);
	for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
		if (!strncmp(l, key, kl) && l[kl] == '=')
			return xasprintf("%.*s", (int)strcspn(l + kl + 1, "\n"), l + kl + 1);
	return NULL;
}

/* this network's line in list_networks: its number, or -1; *off: switched off for a while, as
 * wpa_supplicant does after a password was refused */
static int wpa_id(const char *ssid, bool *off)
{
	char *o = wcli("list_networks", NULL);
	int id = -1;
	*off = false;
	for (const char *l = o ? strchr(o, '\n') : NULL; l && *++l && id < 0; l = strchr(l, '\n')) {
		const char *t = strchr(l, '\t'), *e = t ? strchr(t + 1, '\t') : NULL;
		char name[33];
		if (e && e < l + strcspn(l, "\n") && wifi_decode(t + 1, (size_t)(e - t - 1), name, sizeof(name))
		    && !strcmp(name, ssid)) {
			char *line = xasprintf("%.*s", (int)strcspn(l, "\n"), l);
			id = atoi(l);
			*off = strstr(line, "[TEMP-DISABLED]") != NULL;
			free(line);
		}
	}
	free(o);
	return id;
}

/* ---------------- iwd ---------------- */

/* dbus-send to iwd; its reply, or NULL when iwd refused (seconds: how long it may take) */
static char *iwd_call(int seconds, const char *path, const char *method, const char *a1, const char *a2)
{
	char *t = xasprintf("--reply-timeout=%d", seconds * 1000);
	char *a[] = { "dbus-send", "--system", "--print-reply", t, "--dest=net.connman.iwd",
	              (char *)path, (char *)method, (char *)a1, (char *)a2, NULL };
	char *o = capture(a);
	free(t);
	return o;
}

static bool iwd_find(void)
{
	char *o = iwd_call(10, "/", "org.freedesktop.DBus.ObjectManager.GetManagedObjects", NULL, NULL);
	bool ok = o && iwd_station(o, station, sizeof(station));
	free(o);
	return ok;
}

static char *iwd_path(const char *ssid, bool open)
{
	char *name = iwd_file_name(ssid);
	*strrchr(name, '.') = '\0';
	char *p = xasprintf(IWD_DIR "/%s.%s", name, open ? "open" : "psk");
	free(name);
	return p;
}

/* ---------------- both ---------------- */

/* the name of the network the card is connected to, "" for none */
static void connected(char *ssid)
{
	ssid[0] = '\0';
	if (iwd) {
		char *o = *station ? iwd_call(5, station, "org.freedesktop.DBus.Properties.Get",
		                              "string:net.connman.iwd.Station", "string:State") : NULL;
		bool up = o && strstr(o, "\"connected\"");
		free(o);
		o = up ? iwd_call(5, station, "org.freedesktop.DBus.Properties.Get",
		                  "string:net.connman.iwd.Station", "string:ConnectedNetwork") : NULL;
		char *p = o ? strstr(o, "object path \"") : NULL;
		struct wifi_net n;
		if (p) {
			p += strlen("object path \"");
			p[strcspn(p, "\"\n")] = '\0';
			if (iwd_path_name(p, &n))
				strcpy(ssid, n.ssid);
		}
		free(o);
		return;
	}
	char *o = wcli("status", NULL), *st = value(o, "wpa_state"), *id = value(o, "ssid");
	if (st && id && !strcmp(st, "COMPLETED") && !wifi_decode(id, strlen(id), ssid, 33))
		ssid[0] = '\0';
	free(st);
	free(id);
	free(o);
}

/* the card's IPv4 address, "" for none */
static void address(char *out, size_t n)
{
	struct ifaddrs *a = NULL;
	out[0] = '\0';
	if (getifaddrs(&a) != 0)
		return;
	for (struct ifaddrs *i = a; i; i = i->ifa_next)
		if (!strcmp(i->ifa_name, IF) && i->ifa_addr && i->ifa_addr->sa_family == AF_INET)
			inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr, out, (socklen_t)n);
	freeifaddrs(a);
}

static bool saved(const char *ssid)
{
	if (iwd) {
		char *a = iwd_path(ssid, false), *b = iwd_path(ssid, true);
		bool yes = file_exists(a) || file_exists(b);
		free(a);
		free(b);
		return yes;
	}
	char *c = read_text(CONF);
	bool yes = c && conf_has(c, ssid);
	wipe(c);
	return yes;
}

static void scan(void)
{
	ui_wait(TITLE, "Looking for WiFi networks (up to 10 seconds)...");
	char *rf[] = { "rfkill", "unblock", "wifi", NULL };
	run(rf);   /* optional: not every system has a block */
	nnets = 0;
	if (iwd) {
		if (!iwd_find()) {
			nnets = -1;
			return;
		}
		free(iwd_call(5, station, "net.connman.iwd.Station.Scan", NULL, NULL));   /* refused: one is running */
		for (int t = 0, last = -1; t < 10; t++) {
			sleep(1);
			char *o = iwd_call(5, station, "net.connman.iwd.Station.GetOrderedNetworks", NULL, NULL);
			nnets = o ? iwd_networks(o, nets, WIFI_MAX) : 0;
			free(o);
			if (t >= 3 && nnets > 0 && nnets == last)
				break;
			last = nnets;
		}
		return;
	}
	static struct wifi_net w[WIFI_MAX];
	nnets = wifi_scan(IF, w, WIFI_MAX, true);
	for (int i = 0; i < nnets; i++)
		nets[i].net = w[i];
}

/* wpa_supplicant reads its file again; one that has no control socket is started again */
static void wpa_reload(void)
{
	service_on("wpa_supplicant");
	char *o = file_exists(CTRL "/" IF) ? wcli("reconfigure", NULL) : NULL;
	bool ok = o && !strcmp(o, "OK");
	free(o);
	if (ok)
		return;
	sv("restart", "wpa_supplicant");
	for (int t = 0; t < 12 && !file_exists(CTRL "/" IF); t++)
		sleep(1);
}

/* saved settings of this network: put back when a new password turns out wrong */
struct old { char *conf, *psk, *open; };

static struct old old_get(const char *ssid)
{
	struct old o = { NULL, NULL, NULL };
	if (iwd) {
		char *a = iwd_path(ssid, false), *b = iwd_path(ssid, true);
		o.psk = read_text(a);
		o.open = read_text(b);
		free(a);
		free(b);
	} else {
		o.conf = read_text(CONF);
	}
	return o;
}

static void old_put(const char *ssid, const struct old *o)
{
	if (iwd) {
		for (int i = 0; i < 2; i++) {
			char *p = iwd_path(ssid, i), *t = i ? o->open : o->psk;
			if (!t || !write_private(p, t))
				unlink(p);
			free(p);
		}
	} else {
		write_private(CONF, o->conf ? o->conf : "ctrl_interface=" CTRL "\n");
		wpa_reload();
	}
}

/* write the network's settings; false: they could not be made or written */
static bool save(const char *ssid, const char *psk, bool hidden)
{
	bool ok = false;
	if (iwd) {
		char *p = iwd_path(ssid, !psk), *other = iwd_path(ssid, psk != NULL), *t = psk ? iwd_file_text(psk) : xstrdup("");
		char *all = xasprintf("%s%s", t, hidden ? "[Settings]\nHidden=true\n" : "");
		ok = write_private(p, all);
		if (ok)
			unlink(other);
		wipe(t);
		wipe(all);
		free(p);
		free(other);
		return ok;
	}
	char *derived = NULL;
	if (psk) {
		char *in = xasprintf("%s\n", psk);
		char *a[] = { "wpa_passphrase", (char *)ssid, NULL };
		derived = capture_input(a, in);
		wipe(in);
	}
	char *b = wpa_block(ssid, psk, derived, hidden), *conf = read_text(CONF);
	free(derived);
	if (b) {
		char *rest = conf_without(conf ? conf : "", ssid);
		bool ctrl = !strncmp(rest, "ctrl_interface=", 15) || strstr(rest, "\nctrl_interface=");
		size_t n = strlen(rest);
		char *all = xasprintf("%s%s%s\n%s", ctrl ? "" : "ctrl_interface=" CTRL "\n", rest,
		                      n && rest[n - 1] != '\n' ? "\n" : "", b);
		ok = write_private(CONF, all);
		wipe(rest);
		wipe(all);
	}
	wipe(b);
	wipe(conf);
	return ok;
}

enum result { OK, REFUSED, TIMEOUT };

/* join a saved network (path: iwd's object for it, or NULL) and wait for it */
static enum result join(const char *ssid, const char *path)
{
	char now[33];
	bool off;
	if (iwd) {
		service_on("udhcpc-" IF);
		if (path) {
			char *o = NULL;
			for (int i = 0; i < 3 && !o; i++) {   /* iwd sees a new file within a moment */
				sleep(1);
				o = iwd_call(30, path, "net.connman.iwd.Network.Connect", NULL, NULL);
			}
			bool ok = o != NULL;
			free(o);
			if (!ok)
				return REFUSED;
		}
	} else {
		wpa_reload();
		service_on("udhcpc-" IF);
		int id = wpa_id(ssid, &off);
		char *n = xasprintf("%d", id);
		if (id >= 0)
			free(wcli("select_network", n));
		free(n);
	}
	enum result r = TIMEOUT;
	for (int t = 0; t < 30 && r == TIMEOUT; t++) {
		connected(now);
		if (!strcmp(now, ssid))
			r = OK;
		else if (!iwd && (wpa_id(ssid, &off), off))
			r = REFUSED;
		else
			sleep(1);
	}
	if (!iwd)   /* select_network had switched the others off */
		free(wcli("enable_network", "all"));
	return r;
}

/* a new network, a new lease: the old address is given back first */
static void lease(void)
{
	char ip[INET_ADDRSTRLEN];
	sv("2", "udhcpc-" IF);
	sleep(1);
	sv("1", "udhcpc-" IF);
	for (int t = 0; t < 15; t++) {
		sleep(1);
		address(ip, sizeof(ip));
		if (*ip)
			return;
	}
}

/* ask for the password (net: known to need none), save, join, say what came of it */
static void add(const char *ssid, const char *shown, const char *path, bool open, bool hidden)
{
	char psk[256] = "";
	if (open) {
		char *q = xasprintf("%s has no password: everyone near it can read what is not encrypted by the program "
		                    "itself, and anyone can offer a network with this name. Connect?", shown);
		bool yes = ui_yesno(TITLE, q, false);
		free(q);
		if (!yes)
			return;
	} else {
		char *q = xasprintf("Password for %s:", shown);
		bool have = false;
		while (!have && ui_input(TITLE, q, psk, sizeof(psk), true)) {
			size_t len = strlen(psk);
			have = len >= 8 && len <= 63;
			if (!have) {
				explicit_bzero(psk, sizeof(psk));
				ui_msg(TITLE, "A WiFi password has 8 to 63 characters (letters, digits, symbols).");
			}
		}
		free(q);
		if (!have) {
			explicit_bzero(psk, sizeof(psk));
			return;
		}
	}
	char *w = xasprintf("Connecting to %s (up to 30 seconds)...", shown);
	ui_wait(TITLE, w);
	free(w);
	struct old o = old_get(ssid);
	bool ok = save(ssid, open ? NULL : psk, hidden);
	explicit_bzero(psk, sizeof(psk));
	if (!ok) {
		ui_msg(TITLE, "The network's settings could not be written. Nothing was changed.");
	} else {
		enum result r = join(ssid, path);
		if (r == OK) {
			lease();
		} else {
			char *q = xasprintf("%s did not connect%s. Keep its settings? They are used when it is in range.", shown,
			                    r == REFUSED ? (open ? ": it refused" : ": the password is probably wrong")
			                                 : hidden ? " in time (another name or password, or out of range)"
			                                 : open ? " in time" : " in time (a wrong password, or a weak signal)");
			if (!ui_yesno(TITLE, q, false))
				old_put(ssid, &o);
			free(q);
		}
	}
	wipe(o.conf);
	wipe(o.psk);
	wipe(o.open);
}

static void forget(const char *ssid)
{
	if (iwd) {
		for (int i = 0; i < 2; i++) {
			char *p = iwd_path(ssid, i);
			unlink(p);
			free(p);
		}
		return;
	}
	char *c = read_text(CONF);
	if (c) {
		char *n = conf_without(c, ssid);
		if (!write_private(CONF, n))
			ui_msg(TITLE, "The settings could not be written.");
		else
			wpa_reload();
		wipe(n);
	}
	wipe(c);
}

/* a network that is saved: what to do with it */
static void known(const char *ssid, const char *shown, const char *path, bool open, bool here, bool is_up)
{
	const char *items[4];
	int act[4], n = 0, sel = 0;
	if (!is_up && here) {
		items[n] = "Connect";
		act[n++] = 0;
	}
	if (is_up) {
		items[n] = "Disconnect (until the next start, or until you connect)";
		act[n++] = 1;
	}
	if (here && !open) {
		items[n] = "Another password";
		act[n++] = 2;
	}
	items[n] = "Forget it: delete its password from this system";
	act[n++] = 3;
	int c = ui_menu(shown, is_up ? "Connected." : here ? "Saved, in range." : "Saved, not in range.", items, NULL, n, &sel);
	if (c < 0)
		return;
	if (act[c] == 0) {
		ui_wait(TITLE, "Connecting (up to 30 seconds)...");
		enum result r = join(ssid, path);
		if (r == OK)
			lease();
		else
			ui_msg(TITLE, r == REFUSED ? "It did not connect: it refused the saved password."
			                           : "It did not connect in time.");
	} else if (act[c] == 1 || act[c] == 3) {
		if (act[c] == 3)
			forget(ssid);
		if (is_up && iwd)
			free(iwd_call(10, station, "net.connman.iwd.Station.Disconnect", NULL, NULL));
		else if (is_up && act[c] == 1)
			free(wcli("disconnect", NULL));
		if (is_up)
			sv("2", "udhcpc-" IF);
	} else {
		add(ssid, shown, path, false, false);
	}
}

/* a hidden network: its name, then its password */
static void other(void)
{
	char ssid[64] = "", shown[136];
	if (!ui_input(TITLE, "Network name (SSID):", ssid, sizeof(ssid), false) || !*ssid)
		return;
	if (strlen(ssid) > 32) {
		ui_msg(TITLE, "A network name has at most 32 characters.");
		return;
	}
	wifi_encode(ssid, shown, sizeof(shown));
	bool pass = ui_yesno(TITLE, "Does this network have a password?", true);
	if (!ui_escaped())
		add(ssid, shown, NULL, !pass, true);
}

/* saved networks, also those not in range */
static void saved_screen(const char *up)
{
	static char names[WIFI_MAX][33], shown[WIFI_MAX][136];
	const char *items[WIFI_MAX];
	int n = 0, sel = 0;
	if (iwd) {   /* wpa_supplicant's are in one file; iwd's are files, named after the network */
		char *a[] = { "ls", IWD_DIR, NULL }, *o = capture(a);
		for (char *l = o ? strtok(o, "\n") : NULL; l && n < WIFI_MAX; l = strtok(NULL, "\n")) {
			char *dot = strrchr(l, '.'), hex[80];
			struct wifi_net w;
			if (!dot || (strcmp(dot, ".psk") && strcmp(dot, ".open")))
				continue;
			*dot = '\0';
			if (*l == '=') {
				snprintf(hex, sizeof(hex), "/net/connman/iwd/%s_psk", l + 1);
				if (!iwd_path_name(hex, &w))
					continue;
				strcpy(names[n], w.ssid);
			} else if (strlen(l) <= 32) {
				strcpy(names[n], l);
			} else {
				continue;
			}
			if (!n || strcmp(names[n - 1], names[n]))
				n++;
		}
		free(o);
	} else {
		char *c = read_text(CONF);
		n = c ? conf_names(c, names, WIFI_MAX) : 0;
		wipe(c);
	}
	if (!n) {
		ui_msg(TITLE, "No network is saved.");
		return;
	}
	for (int i = 0; i < n; i++) {
		wifi_encode(names[i], shown[i], sizeof(shown[i]));
		items[i] = shown[i];
	}
	int c = ui_menu("Saved networks", "Connected to by themselves when they are in range.", items, NULL, n, &sel);
	if (c < 0)
		return;
	for (int i = 0; i < nnets; i++)
		if (!strcmp(nets[i].net.ssid, names[c])) {
			known(names[c], shown[c], nets[i].path, !nets[i].net.wpa2 && !nets[i].net.wpa3, true, !strcmp(up, names[c]));
			return;
		}
	known(names[c], shown[c], NULL, false, false, !strcmp(up, names[c]));
}

static void main_screen(void)
{
	bool again = true;
	for (int sel = 0;;) {
		if (again)
			scan();
		again = false;
		char up[33], ip[INET_ADDRSTRLEN], shown[136], *items[WIFI_MAX + 3], *vals[WIFI_MAX + 3], *text;
		connected(up);
		address(ip, sizeof(ip));
		wifi_encode(up, shown, sizeof(shown));
		text = nnets < 0 ? xasprintf("%s does not answer. Is its service running? (sv status %s)",
		                             iwd ? "iwd" : "wpa_supplicant", iwd ? "iwd" : "wpa_supplicant")
		     : *up && *ip ? xasprintf("Connected to %s, address %s.", shown, ip)
		     : *up ? xasprintf("Connected to %s, but it has given no address (yet).", shown)
		     : xstrdup(nnets ? "Not connected. Networks in range, strongest first:" : "Not connected, and no network in range.");
		int k = 0, n = nnets > 0 ? nnets : 0;
		for (; k < n; k++) {
			const struct wifi_net *w = &nets[k].net;
			items[k] = xstrdup(w->shown);
			/* iwd says only that it has a password */
			vals[k] = xasprintf("%s%s  %d dBm", !strcmp(w->ssid, up) ? "connected  " : saved(w->ssid) ? "saved  " : "",
			                    iwd && w->wpa2 ? "password" : w->wpa2 && w->wpa3 ? "WPA2/WPA3" : w->wpa2 ? "WPA2"
			                    : w->wpa3 ? "WPA3" : "open", w->signal);
		}
		const char *const more[] = { "Another network (hidden: type its name)", "Saved networks", "Look again" };
		for (int i = 0; i < 3; i++, k++) {
			items[k] = xstrdup(more[i]);
			vals[k] = NULL;
		}
		if (sel >= k)
			sel = 0;
		int c = ui_menu(TITLE, text, (const char *const *)items, (const char *const *)vals, k, &sel);
		for (int i = 0; i < k; i++) {
			free(items[i]);
			free(vals[i]);
		}
		free(text);
		if (c < 0)
			return;
		if (c == n + 2) {
			again = true;
		} else if (c == n + 1) {
			saved_screen(up);
		} else if (c == n) {
			other();
			again = true;
		} else {
			const struct wifi_net *w = &nets[c].net;
			bool open = !w->wpa2 && !w->wpa3;
			if (saved(w->ssid))
				known(w->ssid, w->shown, nets[c].path, open, true, !strcmp(w->ssid, up));
			else
				add(w->ssid, w->shown, nets[c].path, open, false);
		}
	}
}

int main(int argc, char **argv)
{
	if (argc > 1) {
		bool help = !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help");
		fprintf(help ? stdout : stderr, "usage: cig-wifi    choose a WiFi network (for members of wheel; asks for your password)\n");
		return help ? 0 : 1;
	}
	if (geteuid() != 0) {
		execlp("doas", "doas", "/usr/bin/cig-wifi", (char *)NULL);
		fprintf(stderr, "cig-wifi: needs root, and doas could not be started: %s\n", strerror(errno));
		return 1;
	}
	LOG = "/dev/null";   /* the installer's functions keep a log; here names of networks would be in it */
	umask(077);
	if (!file_exists("/sys/class/net/" IF)) {
		fprintf(stderr, "cig-wifi: there is no WiFi card (" IF "). Usually its firmware is missing: dmesg | grep -i firmware\n");
		return 1;
	}
	struct stat st;
	iwd = lstat("/etc/service/iwd", &st) == 0;
	if (!iwd && !file_exists("/usr/sbin/wpa_supplicant") && !file_exists("/usr/bin/wpa_supplicant")) {
		fprintf(stderr, "cig-wifi: neither wpa_supplicant nor iwd is installed: smoke add wpa_supplicant\n");
		return 1;
	}
	if (!iwd && !file_exists(CTRL "/" IF))
		service_on("wpa_supplicant");
	ui_name = "cig-wifi";
	ui_init();
	main_screen();
	ui_end();
	return 0;
}
