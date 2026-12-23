#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# bench.sh [seconds] - what an idle cig system uses: run it as root on the installed system,
# some minutes after boot, before and after a change (same machine or VM, same session).
#   boot     seconds from the kernel's start to each milestone (process start times)
#   memory   free -m, and the largest processes by Pss (shared pages counted once)
#   idle     CPU time, context switches and new processes during [seconds] (default 60)
PATH=/usr/bin:/usr/sbin
secs=${1:-60}
case $secs in ""|*[!0-9]*|0*) echo "usage: bench.sh [seconds]" >&2; exit 2 ;; esac
[ "$(id -u)" = 0 ] || { echo "bench.sh: run as root (doas sh bench.sh)" >&2; exit 1; }

echo "== system: $(sed -n 's/^PRETTY_NAME="\(.*\)"/\1/p' /etc/os-release), $(uname -r), $(nproc) CPUs, up $(cut -d' ' -f1 /proc/uptime) s"

echo "== boot (s after the kernel's start)"
echo "kernel done: $(dmesg | sed -n 's/^\[ *\([0-9.]*\)\] Run .* as init process.*/\1/p' | tail -n 1)"
for p in /proc/[0-9]*; do
    c=$(cat "$p/comm" 2>/dev/null) || continue
    # after the name in parentheses: field 22 (start, in 1/100 s) is the 20th
    t=$(sed 's/^.*) //' "$p/stat" 2>/dev/null | awk '{ printf "%.2f", $20 / 100 }')
    case $c in runsvdir|getty|login|seatd|udhcpc|unbound|chronyd|dwl|foot) echo "$t $c" ;; esac
done | sort -n | awk '!seen[$2]++ { print $2 ": " $1 }'

echo "== memory"
free -m
for p in /proc/[0-9]*; do
    [ -r "$p/smaps_rollup" ] || continue
    awk -v c="$(cat "$p/comm" 2>/dev/null)" '/^Pss:/ { p = $2 } /^Private_Dirty:/ { d = $2 } END { if (p) print p, d, c }' \
        "$p/smaps_rollup" 2>/dev/null
done | sort -rn | awk '{ t += $1; u += $2; if (NR <= 12) print $1 " KiB (own " $2 ") " $3 } END { print t " KiB (own " u ") all " NR " processes" }'

snap() { awk '/^cpu / { b = $2 + $3 + $4 + $7 + $8; print b, b + $5 + $6 } /^ctxt/ { print $2 } /^processes/ { print $2 } /^intr/ { print $2 }' /proc/stat | tr '\n' ' '; }
a=$(snap); sleep "$secs"; b=$(snap)
echo "== idle, $secs s"
echo "$a $b" | awk -v s="$secs" '{ printf "CPU busy: %.3f %%\ninterrupts/s: %.1f\ncontext switches/s: %.1f\nnew processes: %d\n",
    ($6 - $1) * 100 / ($7 - $2), ($8 - $3) / s, ($9 - $4) / s, $10 - $5 }'
