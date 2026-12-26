/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* conf_test.c - wpa_supplicant.conf as text, wpa_block(), and iwd's replies */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "conf.h"
#include "sys.h"

bool file_exists(const char *p) { return false; }
int run(char *const argv[]) { return 1; }
char *capture(char *const argv[]) { return NULL; }
void *xmalloc(size_t n) { void *p = malloc(n); if (!p) abort(); return p; }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static bool is(char *got, const char *want)
{
	bool ok = got && !strcmp(got, want);
	if (!ok)
		printf("got: %s\n", got ? got : "(null)");
	free(got);
	return ok;
}

int main(void)
{
	const char *conf =
		"# my own comment\n"
		"ctrl_interface=/run/wpa_supplicant\n"
		"country=UA\n"
		"\n"
		"network={\n\tssid=\"Home\"\n\t#psk=\"secret } here\"\n\tpsk=00\n}\n"
		"\n"
		"  network={\n    ssid=4361666522  # Cafe\" in hex\n    key_mgmt=NONE\n  }\n"
		"network={\n\tssid=P\"\\xd0\\x94om\"\n}\n"
		"network={\n\tssid=\"a \"quoted\" name\"\n}\n"
		"network={\n\tssid=\"Home\"\n\tpriority=3\n}\n"
		"network={\n\tpsk=11\n}\n"                                   /* no name: never touched */
		"# the end";
	char names[8][33];
	CHECK(conf_names(conf, names, 8) == 4);
	CHECK(!strcmp(names[0], "Home") && !strcmp(names[1], "Cafe\"") && !strcmp(names[2], "\xd0\x94om") && !strcmp(names[3], "a \"quoted\" name"));
	CHECK(conf_names(conf, names, 2) == 2);
	CHECK(conf_has(conf, "Home") && conf_has(conf, "Cafe\"") && !conf_has(conf, "home") && !conf_has(conf, "Hom") && !conf_has("", "Home"));
	CHECK(is(conf_without(conf, "Nobody"), conf));
	CHECK(is(conf_without(conf, "Home"),
		"# my own comment\nctrl_interface=/run/wpa_supplicant\ncountry=UA\n"
		"\n"
		"  network={\n    ssid=4361666522  # Cafe\" in hex\n    key_mgmt=NONE\n  }\n"
		"network={\n\tssid=P\"\\xd0\\x94om\"\n}\n"
		"network={\n\tssid=\"a \"quoted\" name\"\n}\n"
		"network={\n\tpsk=11\n}\n"
		"# the end"));
	CHECK(is(conf_without("network={\n\tssid=\"x\"\n}\n", "x"), ""));
	CHECK(is(conf_without("network={\n\tssid=\"x\"\n", "x"), "network={\n\tssid=\"x\"\n"));   /* never ends: left alone */
	CHECK(is(conf_without("", "x"), ""));

	/* added and removed again: the same text */
	char key[] = "network={\n\tssid=\"A\"\n\t#psk=\"pass word\"\n\tpsk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n}";
	char *b = wpa_block("A\"\n", "pass word", key, false);
	CHECK(!*key && b && conf_has(b, "A\"\n") == false);   /* a control character: nobody can have it saved */
	free(b);
	char key2[] = "network={\n\tssid=\"A\"\n\tpsk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n}";
	b = wpa_block("A\"", "pass word", key2, true);
	CHECK(b && conf_has(b, "A\"") && strstr(b, "\n\tscan_ssid=1\n") && strstr(b, "sae_password=7061737320776f7264\n") && !strstr(b, "pass word"));
	char all[2048];
	snprintf(all, sizeof(all), "%s\n\n%s", conf, b ? b : "");
	char *w = conf_without(all, "A\"");
	CHECK(!strncmp(w, conf, strlen(conf)) && !strcmp(w + strlen(conf), "\n"));
	free(w);
	free(b);
	CHECK(is(wpa_block("Cafe", NULL, NULL, false), "network={\n\tssid=43616665\n\tkey_mgmt=NONE\n}\n"));
	char bad[] = "Passphrase must be 8..63 characters";
	CHECK(!wpa_block("A", "short", bad, false));

	/* names there and back */
	char shown[136], back[33];
	wifi_encode("\xd0\x94om \"q\" \\", shown, sizeof(shown));
	CHECK(!strcmp(shown, "\\xd0\\x94om \\\"q\\\" \\\\") && wifi_decode(shown, strlen(shown), back, sizeof(back)) && !strcmp(back, "\xd0\x94om \"q\" \\"));
	wifi_encode("\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", shown, sizeof(shown));
	CHECK(strlen(shown) == 128);

	/* open networks, only when asked for */
	struct wifi_net n[8];
	const char *res = "h\na\t2412\t-40\t[ESS]\tCafe\nb\t2412\t-41\t[WPA2-EAP-CCMP][ESS]\tOffice\nc\t2412\t-42\t[WEP][ESS]\tOld\n"
	                  "d\t2412\t-43\t[RSN-OWE-CCMP][ESS]\tOwe\ne\t2412\t-44\t[WPA2-PSK-CCMP][ESS]\tHome\n";
	CHECK(wifi_parse(res, n, 8, false) == 1 && !strcmp(n[0].ssid, "Home"));
	CHECK(wifi_parse(res, n, 8, true) == 2 && !strcmp(n[0].ssid, "Cafe") && !n[0].wpa2 && !n[0].wpa3);

	/* iwd; a network named like an interface must not pass for the station */
	const char *objs =
		"method return time=1 sender=:1.3\n   array [\n"
		"      dict entry(\n         object path \"/net/connman/iwd\"\n         array [\n"
		"            dict entry(\n               string \"net.connman.iwd.AgentManager\"\n"
		"      dict entry(\n         object path \"/net/connman/iwd/0/3/6e_psk\"\n"
		"                        string \"Name\"\n                        variant                            string \"net.connman.iwd.Station\"\n"
		"               string \"net.connman.iwd.Station\"\n"
		"      dict entry(\n         object path \"/net/connman/iwd/0/3\"\n"
		"               string \"net.connman.iwd.Device\"\n"
		"                        variant                            object path \"/net/connman/iwd/0\"\n"
		"               string \"net.connman.iwd.Station\"\n";
	char path[128];
	CHECK(iwd_station(objs, path, sizeof(path)) && !strcmp(path, "/net/connman/iwd/0/3"));
	CHECK(!iwd_station("", path, sizeof(path)));
	const char *ord =
		"   array [\n      struct {\n         object path \"/net/connman/iwd/0/3/486f6d65_psk\"\n         int16 -4800\n      }\n"
		"      struct {\n         object path \"/net/connman/iwd/0/3/4f6666_8021x\"\n         int16 -5000\n      }\n"
		"      struct {\n         object path \"/net/connman/iwd/0/3/43616665_open\"\n         int16 -4100\n      }\n"
		"      struct {\n         object path \"/net/connman/iwd/0/3/0a41_psk\"\n         int16 -6200\n      }\n   ]\n";
	struct iwd_net x[4];
	CHECK(iwd_networks(ord, x, 4) == 2);
	CHECK(!strcmp(x[1].net.ssid, "Home") && x[1].net.wpa2 && x[1].net.signal == -48 && !strcmp(x[1].path, "/net/connman/iwd/0/3/486f6d65_psk"));
	CHECK(!strcmp(x[0].net.ssid, "Cafe") && !x[0].net.wpa2 && x[0].net.signal == -41);   /* iwd puts known ones first */
	CHECK(iwd_networks(ord, x, 1) == 1);
	printf(fails ? "conf: %d checks FAILED\n" : "conf: all checks pass\n", fails);
	return fails != 0;
}
