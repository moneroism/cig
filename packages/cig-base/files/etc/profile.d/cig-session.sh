# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# The desktop chosen in the installer starts by itself after logging in on tty1: /etc/cig/session
# holds its command (startdwl, sway, labwc). tty2 stays a console. Not when the boot audit found
# problems: they are shown first (cig-audit.sh), and the desktop is started by typing its command.
# Remove /etc/cig/session to turn it off.
if [ -z "${WAYLAND_DISPLAY:-}" ] && [ -r /etc/cig/session ] && [ ! -f /run/cig/audit-problems ] &&
   [ "$(tty 2>/dev/null)" = /dev/tty1 ]; then
    _s=$(grep -v '^#' /etc/cig/session | head -n 1)
    if [ -n "$_s" ] && command -v "$_s" >/dev/null; then
        if [ -n "${XDG_RUNTIME_DIR:-}" ]; then exec "$_s" 2> "$XDG_RUNTIME_DIR/session.log"; else exec "$_s"; fi
    fi
    unset _s
fi
