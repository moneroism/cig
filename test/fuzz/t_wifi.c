/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* t_wifi.c - the networks in range (src/installer/wifi.c): their names are whatever anybody nearby
 * sends. Input: wpa_cli's scan_results; the names found go into both WiFi programs' files */
#include "../../src/installer/wifi.c"
#include "fuzz.h"

const char *fuzz_dict[] = { "bssid / frequency / signal level / flags / ssid\n", "\n00:11:22:33:44:55\t2412\t-50\t", "[WPA2-PSK-CCMP]",
	"[RSN-PSK+SAE-CCMP]", "[RSN-SAE-CCMP]", "[WPA2-EAP-CCMP]", "[ESS]\t", "\\x", "\\\\", "\\\"", "\\n", "\t", "\n", NULL };
size_t fuzz_max_len = 8192;

void fuzz_one(const uint8_t *data, size_t len)
{
	struct wifi_net nets[8];
	char *in = malloc(len + 1);
	memcpy(in, data, len);
	in[len] = '\0';
	int n = wifi_parse(in, nets, 8);
	for (int i = 0; i < n; i++) {
		char *f = iwd_file_name(nets[i].ssid), *t = iwd_file_text(nets[i].ssid);
		char derived[] = "network={\n\t#psk=\"x\"\n\tpsk=00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n}\n";
		bool hidden = len & 1;          /* one line more: scan_ssid */
		char *b = wpa_block(nets[i].ssid, nets[i].ssid, hidden, derived);
		int lines = 0;
		for (const char *c = b; c && *c; c++)
			lines += *c == '\n';
		/* a name must never lead out of iwd's folder, nor add a line to a settings file */
		if (strchr(f, '/') || strchr(nets[i].ssid, '\n') || strchr(nets[i].shown, '\n') || !b || lines != 7 + hidden ||
		    strchr(strchr(t, '\n') + 1, '\n') != t + strlen(t) - 1)
			abort();
		free(b);
		free(f);
		free(t);
	}
	free(in);
}
