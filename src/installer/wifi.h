/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* wifi.h - the WiFi networks in range (wpa_cli scan) and the daemons' settings for one, for the
 * installer's Network: WiFi screen and for cig-wifi (src/wifi) */
#ifndef WIFI_H
#define WIFI_H

#include <stdbool.h>
#include <stddef.h>

#define WIFI_MAX 64

struct wifi_net {
	char ssid[33];    /* the name as bytes (no control characters) */
	char shown[136];  /* the name as wpa_cli prints it: printable ASCII, \xNN for the rest */
	int signal;       /* dBm, the strongest access point with this name */
	bool wpa2, wpa3;  /* WPA2-Personal (PSK), WPA3-Personal (SAE); neither: open, no password */
};

/* `wpa_cli scan_results` output -> the WPA2/WPA3-Personal networks with a name, one per
 * name, strongest first; returns how many (at most max). open: also networks without a password */
int wifi_parse(const char *results, struct wifi_net *nets, int max, bool open);

/* a network's name as bytes -> as wpa_cli prints it (shown), and back (false: too long,
 * malformed or with control characters) */
void wifi_encode(const char *ssid, char *shown, size_t n);
bool wifi_decode(const char *shown, size_t len, char *ssid, size_t n);

/* the network block for wpa_supplicant.conf (malloc; the caller wipes it). derived: what
 * wpa_passphrase printed for this name and password (wiped here); psk NULL: an open network;
 * hidden: it does not announce its name. NULL if derived has no key */
char *wpa_block(const char *ssid, const char *psk, char *derived, bool hidden);

/* scan on ifname (through the running wpa_supplicant, or a temporary one); -1 if no scan
 * could be started, else as wifi_parse */
int wifi_scan(const char *ifname, struct wifi_net *nets, int max, bool open);

/* iwd's file for a WPA2/WPA3-Personal network in /var/lib/iwd, its name and its text (malloc;
 * the text holds the password: the caller wipes it) */
char *iwd_file_name(const char *ssid);
char *iwd_file_text(const char *psk);

#endif
