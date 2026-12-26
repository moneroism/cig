# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# The desktop chosen in the installer starts by itself after logging in on tty1: /etc/cig/session
# holds its command (startdwl, sway, labwc). tty2 stays a console. Not when the boot audit found
# problems: they are shown first (cig-audit.sh), and the desktop is started by typing its command.
# Remove /etc/cig/session to turn it off. A graphical login (SDDM, with Plasma) has its own choice.
# With dbus installed the session has a D-Bus session bus, which ends with it: some desktop programs
# do not start without one. A program from Alpine may have brought Alpine's D-Bus: then that one.
if [ -z "${WAYLAND_DISPLAY:-}${XDG_SESSION_DESKTOP:-}" ] && [ -r /etc/cig/session ] && [ ! -f /run/cig/audit-problems ] &&
   [ "$(tty 2>/dev/null)" = /dev/tty1 ]; then
    _s=$(grep -v '^#' /etc/cig/session | head -n 1)
    if [ -n "$_s" ] && command -v "$_s" >/dev/null; then
        # its keys, in a terminal, the first time only (cig-keys shows them again)
        cig-keys --once "$_s" >/dev/null 2>&1 &
        set -- "$_s"
        _a=/usr/lib/alpine/bin/dbus
        if [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then :
        elif command -v dbus-run-session >/dev/null; then set -- dbus-run-session -- "$_s"
        elif [ -x $_a-run-session ] && [ -x $_a-daemon ]; then set -- $_a-run-session --dbus-daemon=$_a-daemon -- "$_s"
        fi
        unset _a
        if [ -n "${XDG_RUNTIME_DIR:-}" ]; then exec "$@" 2> "$XDG_RUNTIME_DIR/session.log"; else exec "$@"; fi
    fi
    unset _s
fi
