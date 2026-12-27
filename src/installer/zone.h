/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* zone.h - the time zone: suggested from what is on this computer, asked over the network only when the user
 * wants that, or chosen by city or country */
#ifndef CIG_ZONE_H
#define CIG_ZONE_H

#include "state.h"

void zone_screen(struct state *s);
/* a time zone of this system's data (package tzdata), "Europe/Kyiv"? */
bool zone_ok(const char *name);

/* for the tests: the zones of a country ("UA"), or whose name or country has the word (any case; "" = all),
 * from the texts of zone.tab and iso3166.tab. Sorted, except a country's: its largest first */
struct zone { char name[48], country[64]; };
int zone_find(const char *zones, const char *countries, const char *code, const char *word, struct zone **out);
/* the country in the answer of a Cloudflare server's /cdn-cgi/trace; false: none in it */
bool zone_country(const char *trace, char code[3]);

#endif
