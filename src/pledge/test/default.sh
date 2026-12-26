#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# default.sh [profile] - the default profile must skip every program that starts others which
# need more than it allows: they inherit the filter (compositors were killed at login, the idle
# lock could not check a password, doas failed in a terminal opened from the bar)
f=${1:-$(dirname "$0")/../../../packages/cig-base/files/etc/pledge/default}
pats=$(sed -n 's/^skip //p' "$f" | tr '\n' ' ')
[ -n "$pats" ] || { echo "FAIL no skip lines in $f"; exit 1; }
bad=0
for n in sh bash foot tmux nnn swaylock dwl startdwl sway labwc Hyprland hyprland start-hyprland fuzzel rofi wmenu wmenu-run \
         dbus-run-session dbus-launch seatd-launch swayidle yambar \
         doas sudo smoke cigbuild cig-bar cig-check pledge pipewire-launcher; do
    ok=
    set -f
    # shellcheck disable=SC2254
    for p in $pats; do case $n in $p) ok=1 ;; esac; done
    set +f
    [ -n "$ok" ] || { echo "FAIL $n runs under the default profile"; bad=1; }
done
[ $bad = 0 ] && echo "ok   the default profile skips every program that starts others"
exit $bad
