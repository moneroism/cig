/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* zone_test.c - finding a time zone by country or word, and reading the country from the network's answer */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../osprobe.h"
#include "../sys.h"
#include "../ui.h"
#include "../zone.h"

/* what zone.c's screens use: not run here */
char *xstrdup(const char *s) { char *p = strdup(s); if (!p) exit(1); return p; }
void *xmalloc(size_t n) { void *p = malloc(n); if (!p) exit(1); return p; }
char *xasprintf(const char *fmt, ...)
{
	va_list a;
	char *p = xmalloc(4096);
	va_start(a, fmt);
	vsnprintf(p, 4096, fmt, a);
	va_end(a);
	return p;
}
char *capture(char *const argv[]) { (void)argv; return NULL; }
char *read_text(const char *p) { (void)p; return NULL; }
bool live_online(const struct state *s) { (void)s; return false; }
const char *probe_zone(const struct layout *l, char *os, size_t n) { (void)l; (void)os; (void)n; return NULL; }
int ui_menu(const char *t, const char *x, const char *const *i, const char *const *v, int n, int *s) { (void)t; (void)x; (void)i; (void)v; (void)n; (void)s; return -1; }
bool ui_input(const char *t, const char *p, char *b, size_t n, bool h) { (void)t; (void)p; (void)b; (void)n; (void)h; return false; }
bool ui_yesno(const char *t, const char *x, bool d) { (void)t; (void)x; return d; }
void ui_msg(const char *t, const char *x) { (void)t; (void)x; }
void ui_wait(const char *t, const char *x) { (void)t; (void)x; }

static const char Z[] = "# comment\nUA\t+5026+03031\tEurope/Kyiv\tmost of Ukraine\nUS\t+404251-0740023\tAmerica/New_York\tEastern (most areas)\n"
	"US\t+340308-1181434\tAmerica/Los_Angeles\tPacific\nUS\t+415100-0873900\tAmerica/Chicago\tCentral (most areas)\nFR\t+4852+00220\tEurope/Paris\nbroken line\nXX\t\n";
static const char C[] = "#code\nFR\tFrance\nUA\tUkraine\nUS\tUnited States\n";
static int bad;

static void find(const char *code, const char *word, const char *want)
{
	struct zone *z;
	char got[256] = "";
	int n = zone_find(Z, C, code, word, &z);
	for (int i = 0; i < n; i++) {
		strcat(got, z[i].name);
		strcat(got, " ");
	}
	free(z);
	if (strcmp(got, want))
		bad = 1, printf("FAIL %s/%s: \"%s\", not \"%s\"\n", code ? code : "-", word, got, want);
}

static void country(const char *trace, const char *want)
{
	char c[3] = "";
	bool ok = zone_country(trace, c);
	if (ok != !!*want || (ok && strcmp(c, want)))
		bad = 1, printf("FAIL country of \"%s\": %s\n", trace, ok ? c : "none");
}

int main(void)
{
	find("UA", "", "Europe/Kyiv ");
	find("US", "", "America/New_York America/Los_Angeles America/Chicago ");   /* the largest first */
	find("DE", "", "");
	find(NULL, "kyiv", "Europe/Kyiv ");
	find(NULL, "new york", "America/New_York ");
	find(NULL, "united", "America/Chicago America/Los_Angeles America/New_York ");
	find(NULL, "FRANCE", "Europe/Paris ");
	find(NULL, "atlantis", "");
	find(NULL, "", "America/Chicago America/Los_Angeles America/New_York Europe/Kyiv Europe/Paris ");
	{   /* a code of one letter against a last line of one: nothing past its end is read (found by fuzzing) */
		struct zone *z;
		char *end = strdup("U");
		if (!end || zone_find("U\tx\tEurope/Kyiv\n", end, NULL, "", &z) != 0)
			bad = 1, printf("FAIL a country code of one letter is taken\n");
		free(z);
		free(end);
	}
	country("fl=1\nip=192.0.2.1\nloc=UA\ntls=TLSv1.3\n", "UA");
	country("loc=FR", "FR");
	country("loc=XX\n", "");
	country("loc=ukraine\n", "");
	country("xloc=UA\n", "");
	country("<html>", "");
	static const char *const no[] = { "", "../../etc/passwd", "/etc/passwd", "Europe/../../../etc/passwd", "Europe/Kyiv;reboot", "Europe", "No/Such", "zone.tab" };
	for (size_t i = 0; i < sizeof(no) / sizeof(*no); i++)
		if (zone_ok(no[i]))
			bad = 1, printf("FAIL \"%s\" is taken for a time zone\n", no[i]);
	if (!bad)
		puts("time zones: all checks pass");
	return bad;
}
