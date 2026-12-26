/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* skipped.c - which important steps were skipped, and what follows from it (skipped.h). Only what
 * matters on this computer; Alpine packages, build choices and the libre-meter are optional and
 * never asked about */
#include <stdlib.h>
#include <string.h>

#include "skipped.h"
#include "sys.h"

static bool no_wifi(const struct state *s)
{
	return s->wifi_card && !s->cable && !*s->ssid;
}

static bool no_firmware(const struct state *s)
{
	for (int i = 0; i < s->ndrv; i++)
		if (s->drvs[i].suggested && !s->drvs[i].on)
			return true;
	return false;
}

static bool no_desktop(const struct state *s)
{
	bool offered = false;
	for (int i = 0; i < s->ncomp; i++) {
		if (!*s->comps[i].session && !comp_login(&s->comps[i]))
			continue;
		if (s->comps[i].on)
			return false;
		offered = true;
	}
	return offered;
}

static bool cut_off(const struct state *s, enum section sec)
{
	return (s->sec_left & ~s->sec_done) >> sec & 1;
}
static bool cut_disk(const struct state *s) { return cut_off(s, SEC_DISK); }
static bool cut_identity(const struct state *s) { return cut_off(s, SEC_IDENTITY); }
static bool cut_components(const struct state *s) { return cut_off(s, SEC_COMPONENTS); }
static bool cut_hardware(const struct state *s) { return cut_off(s, SEC_HARDWARE); }
static bool cut_security(const struct state *s) { return cut_off(s, SEC_SECURITY); }

static const struct check {
	enum section sec;
	bool (*open)(const struct state *s);
	const char *what, *then;
} checks[] = {
	{ SEC_WIFI, no_wifi, "No WiFi network is set.",
	  "This computer has a WiFi card and no network cable: the new system starts without a network until "
	  "you add one by hand." },
	{ SEC_DISK, cut_disk, "Disk was left before its last question.", "Install needs a disk and its layout." },
	{ SEC_IDENTITY, cut_identity, "Identity was left before its last question.",
	  "Install needs a user name and a password; the rest keeps its default." },
	{ SEC_COMPONENTS, cut_components, "Components was left before its last question.",
	  "What was not answered keeps its default." },
	{ SEC_COMPONENTS, no_desktop, "No desktop is chosen.", "The new system starts to a text console only." },
	{ SEC_HARDWARE, no_firmware, "Firmware this computer uses is unticked.",
	  "The devices of these drivers (WiFi or graphics, for example) may not work." },
	{ SEC_HARDWARE, cut_hardware, "Hardware, network was left before its last question.",
	  "The DNS choice keeps its default." },
	{ SEC_SECURITY, cut_security, "Security was left before its last question.",
	  "What was not answered keeps its default." },
};
#define N (sizeof(checks) / sizeof(*checks))

/* open now? Done in between: the earlier "continue anyway" no longer counts */
static bool is_open(struct state *s, size_t i)
{
	bool open = checks[i].open(s);
	if (!open)
		s->accepted &= ~(1u << i);
	return open;
}

void skipped_left(struct state *s, enum section sec, bool esc)
{
	if (esc)
		s->sec_left |= 1u << sec;
	else
		s->sec_done |= 1u << sec;
}

char *skipped_ask(struct state *s, enum section sec)
{
	char *out = NULL;
	for (size_t i = 0; i < N; i++) {
		if (!is_open(s, i) || checks[i].sec != sec || s->accepted >> i & 1)
			continue;
		char *t = xasprintf("%s%s%s\n%s", out ? out : "", out ? "\n\n" : "", checks[i].what, checks[i].then);
		free(out);
		out = t;
	}
	return out;
}

void skipped_accept(struct state *s, enum section sec)
{
	for (size_t i = 0; i < N; i++)
		if (checks[i].sec == sec && is_open(s, i))
			s->accepted |= 1u << i;
}

char *skipped_list(struct state *s, const char *prefix)
{
	char *out = xstrdup("");
	for (size_t i = 0; i < N; i++) {
		if (!is_open(s, i))
			continue;
		char *t = xasprintf("%s%s%s %s\n", out, prefix, checks[i].what, checks[i].then);
		free(out);
		out = t;
	}
	return out;
}
