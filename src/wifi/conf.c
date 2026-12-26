/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* conf.c - see conf.h */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "conf.h"
#include "sys.h"

static int hexval(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
	     : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* hex digits -> a name; false when it is none, or one with control characters */
static bool unhex(const char *s, size_t len, char *out)
{
	if (!len || len % 2 || len > 64)
		return false;
	for (size_t i = 0; i < len; i += 2) {
		int a = hexval(s[i]), b = hexval(s[i + 1]), c = a * 16 + b;
		if (a < 0 || b < 0 || c < 32 || c == 127)
			return false;
		out[i / 2] = (char)c;
	}
	out[len / 2] = '\0';
	return true;
}

/* an ssid= value as wpa_supplicant reads it: "text" (up to the last quote), P"escaped" or hex */
static bool ssid_value(const char *v, size_t len, char *out)
{
	bool p = len > 1 && v[0] == 'P' && v[1] == '"';
	if (p || (len && v[0] == '"')) {
		const char *from = v + (p ? 2 : 1), *end = v + len;
		while (end > from && end[-1] != '"')
			end--;
		if (end <= from)
			return false;
		size_t n = (size_t)(end - 1 - from);
		if (p)
			return wifi_decode(from, n, out, 33);
		if (!n || n > 32)
			return false;
		memcpy(out, from, n);
		out[n] = '\0';
		return true;
	}
	size_t n = 0;
	while (n < len && hexval(v[n]) >= 0)
		n++;
	return unhex(v, n, out);
}

/* the next network block at or after s: from its line's start to after its "}" line, and its
 * name ("" when it has none that fits); NULL: no more */
static const char *block(const char *s, const char **end, char *name)
{
	const char *from = NULL;
	while (s && *s) {
		const char *l = s + strspn(s, " \t"), *nl = strchr(s, '\n');
		size_t len = nl ? (size_t)(nl - l) : strlen(l);
		const char *next = nl ? nl + 1 : l + len;
		if (!from) {
			if (!strncmp(l, "network={", 9)) {
				from = s;
				name[0] = '\0';
			}
		} else if (*l == '}') {
			*end = next;
			return from;
		} else if (!strncmp(l, "ssid=", 5)) {
			if (!ssid_value(l + 5, len - 5, name))
				name[0] = '\0';
		}
		s = next;
	}
	return NULL;   /* also for a block that never ends: left alone */
}

bool conf_has(const char *conf, const char *ssid)
{
	char name[33];
	const char *e = conf;
	while (e && block(e, &e, name))
		if (!strcmp(name, ssid))
			return true;
	return false;
}

char *conf_without(const char *conf, const char *ssid)
{
	char name[33], *out = xmalloc(strlen(conf) + 1);
	const char *s = conf, *e, *b;
	size_t k = 0;
	while ((b = block(s, &e, name))) {
		memcpy(out + k, s, (size_t)(b - s));
		k += (size_t)(b - s);
		if (strcmp(name, ssid)) {
			memcpy(out + k, b, (size_t)(e - b));
			k += (size_t)(e - b);
		} else if (k > 1 && out[k - 1] == '\n' && out[k - 2] == '\n') {
			k--;   /* the empty line before it goes too */
		}
		s = e;
	}
	memcpy(out + k, s, strlen(s) + 1);
	return out;
}

int conf_names(const char *conf, char (*names)[33], int max)
{
	char name[33];
	int n = 0;
	const char *e = conf;
	while (n < max && e && block(e, &e, name)) {
		int i = 0;
		while (i < n && strcmp(names[i], name))
			i++;
		if (i == n && *name)
			memcpy(names[n++], name, sizeof(name));
	}
	return n;
}

/* ---- iwd: an object path holds the name in hex and the kind, nothing a network can forge ---- */

#define IWD "/net/connman/iwd/"

bool iwd_path_name(const char *path, struct wifi_net *net)
{
	const char *h = strrchr(path, '/'), *u = h ? strrchr(h, '_') : NULL;
	memset(net, 0, sizeof(*net));
	if (strncmp(path, IWD, sizeof(IWD) - 1) || !u || !unhex(h + 1, (size_t)(u - h - 1), net->ssid))
		return false;
	net->wpa2 = !strcmp(u, "_psk");
	if (!net->wpa2 && strcmp(u, "_open"))
		return false;
	wifi_encode(net->ssid, net->shown, sizeof(net->shown));
	return true;
}

/* the path in: object path "/net/..." ; false when the line has none */
static bool path_in(const char *l, size_t len, char *path, size_t n)
{
	const char key[] = "object path \"";
	const char *p = strstr(l, key);
	if (!p || p >= l + len)
		return false;
	p += sizeof(key) - 1;
	size_t k = strcspn(p, "\"\n");
	if (k >= n)
		return false;
	memcpy(path, p, k);
	path[k] = '\0';
	return true;
}

bool iwd_station(const char *objects, char *path, size_t n)
{
	const char want[] = "string \"net.connman.iwd.Station\"";
	path[0] = '\0';
	for (const char *l = objects; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		size_t len = strcspn(l, "\n"), sp = strspn(l, " ");
		char p[128];
		/* an object of its own, not a property that names one ("variant   object path ...") */
		if (!strncmp(l + sp, "object path ", 12) && path_in(l, len, p, sizeof(p)) && strlen(p) < n)
			strcpy(path, p);
		else if (len - sp == sizeof(want) - 1 && !strncmp(l + sp, want, sizeof(want) - 1)
		         && !strncmp(path, IWD, sizeof(IWD) - 1) && strspn(path + sizeof(IWD) - 1, "0123456789/") == strlen(path + sizeof(IWD) - 1))
			return true;
	}
	return false;
}

static int by_signal(const void *a, const void *b)
{
	const struct wifi_net *x = &((const struct iwd_net *)a)->net, *y = &((const struct iwd_net *)b)->net;
	return x->signal != y->signal ? y->signal - x->signal : strcmp(x->shown, y->shown);
}

int iwd_networks(const char *reply, struct iwd_net *nets, int max)
{
	int n = 0;
	bool have = false;
	for (const char *l = reply; l && *l && n < max; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		size_t len = strcspn(l, "\n"), sp = strspn(l, " ");
		struct iwd_net *x = &nets[n];
		char p[128];
		if (path_in(l, len, p, sizeof(p))) {
			have = iwd_path_name(p, &x->net);
			strcpy(x->path, p);
		} else if (have && !strncmp(l + sp, "int16 ", 6)) {
			x->net.signal = atoi(l + sp + 6) / 100;   /* hundredths of a dBm */
			n++;
			have = false;
		}
	}
	qsort(nets, (size_t)n, sizeof(*nets), by_signal);
	return n;
}
