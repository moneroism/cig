/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* skipped_test.c - which skipped steps are asked about, and that it is once */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../skipped.h"
#include "../sys.h"

/* the two helpers of sys.c it uses */
char *xstrdup(const char *s) { char *p = strdup(s); if (!p) exit(1); return p; }
char *xasprintf(const char *fmt, ...)
{
	va_list a;
	char *p = malloc(4096);
	if (!p)
		exit(1);
	va_start(a, fmt);
	vsnprintf(p, 4096, fmt, a);
	va_end(a);
	return p;
}

static int bad;
static void is(const char *what, bool ok)
{
	if (!ok) {
		printf("FAIL %s\n", what);
		bad = 1;
	}
}
static bool asks(struct state *s, enum section sec, const char *text)
{
	char *t = skipped_ask(s, sec);
	bool r = text ? t && strstr(t, text) : t != NULL;
	free(t);
	return r;
}

int main(void)
{
	static struct state s;
	static struct comp c[2] = { { .name = "dwl", .session = "dwl" }, { .name = "vim", .on = true } };
	static struct drv d[2] = { { .name = "iwlwifi", .on = true, .suggested = true }, { .name = "i915" } };
	s.comps = c, s.ncomp = 2, s.drvs = d, s.ndrv = 2;

	is("required: disk, user and time zone", skipped_required(&s, SEC_DISK) && skipped_required(&s, SEC_IDENTITY) &&
	                                          skipped_required(&s, SEC_TIME));
	is("nothing else is", !skipped_required(&s, SEC_COMPONENTS) && !skipped_required(&s, SEC_SECURITY) && !skipped_required(&s, SEC_WIFI));
	strcpy(s.disk, "sda"), strcpy(s.user, "ann"), strcpy(s.zone, "UTC");
	is("a disk without a finished layout, a user without a password: still", skipped_required(&s, SEC_DISK) && skipped_required(&s, SEC_IDENTITY));
	s.layout_ok = true, strcpy(s.userpass, "x");
	is("done", !skipped_required(&s, SEC_DISK) && !skipped_required(&s, SEC_IDENTITY) && !skipped_required(&s, SEC_TIME));

	is("no WiFi card: not asked", !asks(&s, SEC_WIFI, NULL));
	s.wifi_card = true;
	is("a card and no network: asked", asks(&s, SEC_WIFI, "No WiFi network"));
	s.cable = true;
	is("a cable: not asked", !asks(&s, SEC_WIFI, NULL));
	s.cable = false;
	skipped_accept(&s, SEC_WIFI);
	is("accepted: not asked again", !asks(&s, SEC_WIFI, NULL));
	char *l = skipped_list(&s, "- ");
	is("but listed before installing", strstr(l, "- No WiFi network is set.") != NULL);
	free(l);
	strcpy(s.ssid, "net");
	is("chosen after all: nothing", !asks(&s, SEC_WIFI, NULL));
	s.ssid[0] = '\0';
	is("and removed again: asked again", asks(&s, SEC_WIFI, NULL));

	is("no desktop: asked", asks(&s, SEC_COMPONENTS, "No desktop"));
	c[0].on = true;
	is("a desktop: not asked", !asks(&s, SEC_COMPONENTS, NULL));

	is("firmware that is off by itself: not asked", !asks(&s, SEC_HARDWARE, NULL));
	d[0].on = false;
	is("firmware unticked: asked", asks(&s, SEC_HARDWARE, "unticked"));
	d[0].on = true;

	skipped_left(&s, SEC_SECURITY, true);
	is("left with Esc: asked", asks(&s, SEC_SECURITY, "last question"));
	skipped_left(&s, SEC_SECURITY, false);
	is("finished later: not asked", !asks(&s, SEC_SECURITY, NULL));
	skipped_left(&s, SEC_SECURITY, true);
	is("Esc in a finished section: not asked", !asks(&s, SEC_SECURITY, NULL));
	skipped_left(&s, SEC_BUILD, true);
	skipped_left(&s, SEC_ALPINE, true);
	skipped_left(&s, SEC_LIBRE, true);
	is("optional sections: never asked", !asks(&s, SEC_BUILD, NULL) && !asks(&s, SEC_ALPINE, NULL) &&
	                                     !asks(&s, SEC_LIBRE, NULL));
	if (!bad)
		puts("skipped steps: all checks pass");
	return bad;
}
