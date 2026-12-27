#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# test/network.sh: the WiFi networks of cig's wpa_supplicant go over to GNOME's NetworkManager
# (packages/gnome, usr/lib/cig/gnome/network), in a folder instead of the system's /etc and /run
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); CIG_REPO=$(cd "$HERE/../../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
n=0 ok=0
is() { n=$((n + 1)); if [ "$2" = "$3" ]; then ok=$((ok + 1)); else echo "FAIL $1: got '$2', want '$3'"; fi; }
mkdir -p "$T"/etc/{service,wpa_supplicant,NetworkManager/system-connections} "$T/run/service"
sed "s,\([= (\"]\|^\)/\(etc\|run\)/,\1$T/\2/,g" "$CIG_REPO/packages/gnome/files/usr/lib/cig/gnome/network" > "$T/network"
ln -s /etc/sv/wpa_supplicant "$T/etc/service/wpa_supplicant"; ln -s /etc/sv/udhcpc-eth0 "$T/etc/service/udhcpc-eth0"; ln -s /etc/sv/sshd "$T/etc/service/sshd"
C=$T/etc/NetworkManager/system-connections
cat > "$T/etc/wpa_supplicant/wpa_supplicant.conf" <<'E2'
ctrl_interface=DIR=/run/wpa_supplicant GROUP=root
network={
	ssid=6d6f6e20726573656175
	psk=00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff
	sae_password=205c70617373776f7264
	key_mgmt=WPA-PSK SAE
	ieee80211w=1
}
network={
	ssid="Café"
	#psk="eight888"
	psk=11112233445566778899aabbccddeeff00112233445566778899aabbccddee11
	scan_ssid=1
}
network={
	ssid="wpa3"
	sae_password="pass word"
	key_mgmt=SAE
}
network={
	ssid="open"
	key_mgmt=NONE
}
E2
sh "$T/network" > "$T/out"; is "exit" $? 0
f() { cat "$C/$(printf %s "$1" | od -An -tx1 | tr -d ' \n').nmconnection"; }
v() { f "$1" | sed -n "s/^$2=//p"; }
is "four networks" "$(find "$C" -type f | wc -l)" 4
is "root only" "$(stat -c %a "$C"/* | sort -u)" 600
is "from the installer (hex): name" "$(v "mon reseau" id) $(v "mon reseau" ssid)" "mon reseau 109;111;110;32;114;101;115;101;97;117;"
is "from the installer: password, WPA2 and WPA3" "$(v "mon reseau" psk) $(v "mon reseau" key-mgmt)" '\s\\password wpa-psk'
is "typed by hand: bytes of an accent" "$(v "Café" ssid)" "67;97;102;195;169;"
is "typed by hand: the derived key, hidden" "$(v "Café" psk) $(v "Café" hidden)" "11112233445566778899aabbccddeeff00112233445566778899aabbccddee11 true"
is "WPA3 only" "$(v wpa3 psk) $(v wpa3 key-mgmt)" "pass word sae"
is "without a password" "$(f open | grep -c wifi-security)" 0
is "cig's own services end, others stay" "$(ls "$T/etc/service")" sshd
is "no password is printed" "$(grep -ciE 'pass|1122' "$T/out")" 0
is "DNS: the network's" "$(cat "$T/run/NetworkManager/conf.d/cig.conf" | tr '\n' ' ')" "[main] rc-manager=file "
# a second start changes nothing; a server of the user's own (encrypted DNS) stays
echo changed > "$C/6f70656e.nmconnection"; ln -s /etc/sv/wpa_supplicant "$T/etc/service/wpa_supplicant"; mkdir "$T/etc/service/iwd"
echo "nameserver 127.0.0.1" > "$T/etc/resolv.conf.static"
sh "$T/network" > /dev/null
is "a network that is there stays" "$(cat "$C/6f70656e.nmconnection")" changed
is "encrypted DNS, iwd" "$(cat "$T/run/NetworkManager/conf.d/cig.conf" "$T/etc/resolv.conf" | tr '\n' ' ')" "[main] dns=none [device] wifi.backend=iwd nameserver 127.0.0.1 "
echo "$ok of $n passed"; [ $ok = $n ]
