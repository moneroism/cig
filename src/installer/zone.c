/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* zone.c - the time zone (zone.h). The files: package tzdata */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "osprobe.h"
#include "sys.h"
#include "ui.h"
#include "zone.h"

#define ZONES "/usr/share/zoneinfo/"
#define ASKED "www.cloudflare.com"

bool zone_ok(const char *name)
{
	size_t n = strlen(name);
	if (!n || n >= sizeof(((struct state *)0)->zone) || !isalpha((unsigned char)*name) || strstr(name, "..") ||
	    strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+-/") != n)
		return false;
	char *p = xasprintf(ZONES "%s", name), magic[4] = "";
	FILE *f = fopen(p, "r");
	bool ok = f && fread(magic, 1, 4, f) == 4 && !memcmp(magic, "TZif", 4);
	if (f)
		fclose(f);
	free(p);
	return ok;
}

/* field n (from 0) of a line whose fields end with tabs */
static bool field(const char *line, int n, char *out, size_t size)
{
	for (; n; n--) {
		line += strcspn(line, "\t\n");
		if (*line != '\t')
			return false;
		line++;
	}
	snprintf(out, size, "%.*s", (int)strcspn(line, "\t\n"), line);
	return *out != '\0';
}

static bool has_word(const char *text, const char *word)
{
	size_t n = strlen(word);
	for (; *text; text++) {
		size_t i = 0;
		/* "new york" finds New_York */
		while (i < n && (tolower((unsigned char)text[i]) == tolower((unsigned char)word[i]) || (text[i] == '_' && word[i] == ' ')))
			i++;
		if (i == n)
			return true;
	}
	return !n;
}

static int by_name(const void *a, const void *b)
{
	return strcmp(((const struct zone *)a)->name, ((const struct zone *)b)->name);
}

int zone_find(const char *zones, const char *countries, const char *code, const char *word, struct zone **out)
{
	int n = 0;
	*out = NULL;
	for (const char *l = zones; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		struct zone z = { 0 };
		char cc[4];
		if (*l == '#' || !field(l, 0, cc, sizeof(cc)) || strlen(cc) != 2 || !field(l, 2, z.name, sizeof(z.name)))
			continue;
		for (const char *c = countries; c && *c; c = strchr(c, '\n') ? strchr(c, '\n') + 1 : NULL)
			if (*c != '#' && !strncmp(c, cc, 2) && c[2] == '\t')
				field(c, 1, z.country, sizeof(z.country));
		if (code ? strcmp(cc, code) != 0 : !has_word(z.name, word) && !has_word(z.country, word))
			continue;
		struct zone *t = realloc(*out, (size_t)(n + 1) * sizeof(z));
		if (!t)
			break;
		*out = t;
		t[n++] = z;
	}
	if (!code && n)
		qsort(*out, (size_t)n, sizeof(**out), by_name);
	return n;
}

bool zone_country(const char *trace, char code[3])
{
	for (const char *l = trace; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
		if (!strncmp(l, "loc=", 4) && isupper((unsigned char)l[4]) && isupper((unsigned char)l[5]) && (l[6] == '\n' || !l[6])) {
			memcpy(code, l + 4, 2);
			code[2] = '\0';
			return strcmp(code, "XX") != 0;   /* XX: unknown there */
		}
	return false;
}

/* the zone's time now, to compare with a watch; then it is chosen */
static bool take(struct state *s, const char *name, const char *why)
{
	char at[64] = "";
	time_t now = time(NULL);
	struct tm tm;
	char *path = xasprintf(":" ZONES "%s", name);
	setenv("TZ", path, 1);
	tzset();
	if (localtime_r(&now, &tm))
		strftime(at, sizeof(at), "%A, %e %B %Y, %H:%M (%Z)", &tm);
	unsetenv("TZ");
	tzset();
	char *q = xasprintf("%s%s%s\n\nIt is %s there now. Is that right?", why, *why ? "\n\n" : "", name, at);
	bool yes = ui_yesno("Time zone", q, true);
	if (yes)
		snprintf(s->zone, sizeof(s->zone), "%s", name);
	free(q);
	free(path);
	return yes;
}

static bool choose(struct state *s, const char *text, const struct zone *z, int n)
{
	const char **names = xmalloc((size_t)(n + 1) * sizeof(char *)), **where = xmalloc((size_t)(n + 1) * sizeof(char *));
	int sel = 0;
	for (int i = 0; i < n; i++) {
		names[i] = z[i].name;
		where[i] = z[i].country;
	}
	int c = ui_menu("Time zone", text, names, where, n, &sel);
	bool done = c >= 0 && take(s, names[c], "");
	free(names);
	free(where);
	return done;
}

static bool by_hand(struct state *s, const char *zones, const char *countries)
{
	char word[48] = "";
	while (ui_input("Time zone", "Your country, or a large city in your time zone (Kyiv, Brazil, New York). Empty: the whole list.",
	                word, sizeof(word), false)) {
		struct zone *z;
		int n = zone_find(zones, countries, NULL, word, &z);
		bool done = false;
		if (n)
			done = choose(s, "PgUp and PgDn go through a long list.", z, n);
		else
			ui_msg("Time zone", "No city or country in the list has that in its name. Try the English name, or a larger "
			                    "city that has the same time.");
		free(z);
		if (done)
			return true;
	}
	return false;
}

static bool ask_network(struct state *s, const char *zones, const char *countries)
{
	char *argv[] = { "curl", "-fsS", "--proto", "=https", "-m", "8", "https://" ASKED "/cdn-cgi/trace", NULL }, code[3];
	ui_wait("Time zone", "Asking " ASKED " for the country of this connection...");
	char *out = capture(argv);
	if (!out) {
		ui_wait("Time zone", "Connecting (cable, then the WiFi network you chose), then asking " ASKED "...");
		if (live_online(s))
			out = capture(argv);
	}
	bool known = out && zone_country(out, code), done = false;
	free(out);
	struct zone *z = NULL;
	int n = known ? zone_find(zones, countries, code, "", &z) : 0;
	if (n == 1) {
		char *why = xasprintf("This connection is in %s.", z->country);
		done = take(s, z->name, why);
		free(why);
	} else if (n) {
		char *t = xasprintf("This connection is in %s, which has more than one time zone.", z->country);
		done = choose(s, t, z, n);
		free(t);
	} else {
		ui_msg("Time zone", known ? "There is no time zone for the country it named. Please choose by hand."
		                          : "No answer: this computer is not online now, or the country is not known. Please choose by hand.");
	}
	free(z);
	return done;
}

void zone_screen(struct state *s)
{
	char *zones = read_text(ZONES "zone.tab"), *countries = read_text(ZONES "iso3166.tab"), had[48], os[64];
	const char *found = probe_zone(&s->lay, os, sizeof(os));
	bool utc = !strcmp(s->zone, "UTC");   /* that is the last line, chosen or not */
	if (*s->zone)
		snprintf(had, sizeof(had), "%s", utc ? "" : s->zone);
	else
		/* UTC is a line of its own, and what a system has that never asked */
		snprintf(had, sizeof(had), "%s", found && zone_ok(found) && !strstr(found, "UTC") ? found : "");
	const char *items[4], *values[4];
	int n = 0, sel = utc ? 2 : 0, first = !*had;
	if (*had) {
		items[n] = had;
		values[n++] = *s->zone ? "as chosen" : xasprintf("as %s on this computer has it", *os ? os : "a system");
	}
	items[n] = "Detect it over the network";
	values[n++] = "asks " ASKED ", which sees your internet address";
	items[n] = "Choose it by city or country";
	values[n++] = "";
	items[n] = "UTC";
	values[n++] = utc ? "no local time; as chosen" : "no local time";
	for (;;) {
		int c = ui_menu("Time zone", "Clocks and file dates are shown in it. Nothing is sent anywhere unless you choose to "
		                "detect it.\nLater: ln -sf /usr/share/zoneinfo/<area>/<city> /etc/localtime (with doas).", items, values, n, &sel);
		if (c < 0)
			break;
		c += first;
		if (c == 0 ? take(s, had, "") : c == 1 ? ask_network(s, zones, countries) : c == 2 ? by_hand(s, zones, countries) : false)
			break;
		if (c == 3) {
			snprintf(s->zone, sizeof(s->zone), "UTC");
			break;
		}
	}
	free(zones);
	free(countries);
}
