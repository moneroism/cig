# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# The desktop chosen in the installer starts by itself after logging in on tty1: /etc/cig/session
# holds its command (startdwl, sway, labwc, start-hyprland). zz: it never returns, so the other scripts here come
# first (Flatpak's puts its apps into the menus). tty2 stays a console. Not when the boot audit found
# problems: they are shown first (cig-audit.sh), and the desktop is started by typing its command.
# Remove /etc/cig/session to turn it off. A graphical login (SDDM, with Plasma) has its own choice.
# When the desktop ended right after the last login (no 3D driver, a mistake in its settings), its messages
# are shown and this login stays a console: otherwise there would only be the login prompt again.
# With dbus installed the session has a D-Bus session bus, which ends with it: some desktop programs
# do not start without one. A program from Alpine may have brought Alpine's D-Bus: then that one.
if [ -z "${WAYLAND_DISPLAY:-}${XDG_SESSION_DESKTOP:-}" ] && [ -r /etc/cig/session ] && [ ! -f /run/cig/audit-problems ] &&
   [ "$(tty 2>/dev/null)" = /dev/tty1 ]; then
    _s=$(grep -v '^#' /etc/cig/session | head -n 1)
    _d=${XDG_RUNTIME_DIR:-} _t=-1
    [ -z "$_d" ] || [ ! -e "$_d/session.start" ] || _t=$(($(date +%s) - $(date -r "$_d/session.start" +%s)))
    if [ "$_t" -ge 0 ] && [ "$_t" -lt 30 ]; then
        rm -f "$_d/session.start"
        printf '\nThe desktop (%s) ended right after it started. Its last messages:\n\n' "$_s"
        [ -s "$_d/session.log" ] || echo "(none)"
        grep -iE 'error|fail|cannot|could not|unable' "$_d/session.log" 2>/dev/null | tail -n 8 | cut -c 1-300
        printf '\nAll of them: %s\nThis login is a console. "exit" and log in again to try once more. Which desktop\nstarts is set in /etc/cig/session.\n\n' "$_d/session.log"
    elif [ -n "$_s" ] && command -v "$_s" >/dev/null; then
        [ -z "$_d" ] || : > "$_d/session.start"
        set -- "$_s"
        # its keys, in a terminal, at this user's first login only
        _k=${_s#start}; _k=/usr/share/cig/shortcuts/${_k#-} _o=${XDG_STATE_HOME:-$HOME/.local/state}/cig/keys-shown
        if [ -r "$_k" ] && [ ! -e "$_o" ] && [ -n "${XDG_RUNTIME_DIR:-}" ] && command -v foot >/dev/null; then
            set -- /usr/lib/cig/first-login "$_s" "$_k" "$_o"
        fi
        unset _k _o
        _a=/usr/lib/alpine/bin/dbus
        if [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then :
        elif command -v dbus-run-session >/dev/null; then set -- dbus-run-session -- "$@"
        elif [ -x $_a-run-session ] && [ -x $_a-daemon ]; then set -- $_a-run-session --dbus-daemon=$_a-daemon -- "$@"
        fi
        unset _a
        if [ -n "${XDG_RUNTIME_DIR:-}" ]; then exec "$@" 2> "$XDG_RUNTIME_DIR/session.log"; else exec "$@"; fi
    fi
    unset _s _d _t
fi
