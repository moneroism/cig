/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* conf.h - wpa_supplicant.conf as text, and what iwd says over D-Bus (dbus-send's output) */
#ifndef CONF_H
#define CONF_H

#include <stdbool.h>
#include "wifi.h"

/* does the text have a network block with this name? */
bool conf_has(const char *conf, const char *ssid);

/* the text without the blocks with this name; everything else stays as it is (malloc) */
char *conf_without(const char *conf, const char *ssid);

/* the names in the text's blocks, each once; returns how many (at most max) */
int conf_names(const char *conf, char (*names)[33], int max);

struct iwd_net {
	struct wifi_net net;
	char path[128];   /* its D-Bus object: /net/connman/iwd/0/3/<name in hex>_psk */
};

/* GetManagedObjects -> the first station's object path */
bool iwd_station(const char *objects, char *path, size_t n);
/* GetOrderedNetworks -> the personal and open networks, strongest first; how many (at most max) */
int iwd_networks(const char *reply, struct iwd_net *nets, int max);
/* a network's object path -> its name; false when it is not one */
bool iwd_path_name(const char *path, struct wifi_net *net);

#endif
