# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# The desktop chosen in the installer starts by itself after logging in on tty1: /etc/cig/session
# holds its command (startdwl, sway, labwc). tty2 stays a console. Not when the boot audit found
# problems: they are shown first (cig-audit.sh), and the desktop is started by typing its command.
# Remove /etc/cig/session to turn it off.
# With dbus installed the session has a D-Bus session bus, which ends with it: some desktop programs
# do not start without one.
if [ -z "${WAYLAND_DISPLAY:-}" ] && [ -r /etc/cig/session ] && [ ! -f /run/cig/audit-problems ] &&
   [ "$(tty 2>/dev/null)" = /dev/tty1 ]; then
    _s=$(grep -v '^#' /etc/cig/session | head -n 1)
    if [ -n "$_s" ] && command -v "$_s" >/dev/null; then
        # its keys, in a terminal, the first time only (cig-keys shows them again)
        cig-keys --once "$_s" >/dev/null 2>&1 &
        set -- "$_s"
        [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ] || ! command -v dbus-run-session >/dev/null || set -- dbus-run-session -- "$_s"
        if [ -n "${XDG_RUNTIME_DIR:-}" ]; then exec "$@" 2> "$XDG_RUNTIME_DIR/session.log"; else exec "$@"; fi
    fi
    unset _s
fi
