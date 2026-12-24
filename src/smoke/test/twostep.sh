#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# twostep.sh [<smoke>...] - a smoke from before 0.7.0 is told to update only smoke itself first
# (_step_one in lib/common.sh). With real old smoke programs as arguments: what they plan
set -uo pipefail
R=$(cd "$(dirname "$(readlink -f "$0")")/../../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0 count=0 N=$T/var/repo/cig-9.0.0
mkdir -p "$N/packages" "$T/root/usr/pkg" "$T/other"
cp -R "$R/cigbuild" "$R/lib" "$N/"; echo 9.0.0 > "$N/VERSION"
rec() { mkdir -p "$N/packages/$1"; printf 'name=%s\nversion=2\nstyle=custom\nsource=""\ndepends="%s"\n' "$1" "$2" > "$N/packages/$1/recipe"; }
rec cig-tools ssl; rec ssl ""; rec gcc "gcc-libs"; rec gcc-libs ""; rec new ""
printf '%s 1-1 explicit - 0 1-1-0\n' cig-tools ssl gcc > "$T/root/usr/pkg/INVENTORY"
cb() { env -u SMOKE_HANDOVER SMOKE_ROOT="$T/root" CIG_VAR="$T/var" ${H:+SMOKE_HANDOVER=1} "${C:-$N}/cigbuild" "$@" > "$T/out" 2> "$T/err"; }
ok() { count=$((count + 1)); if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; sed 's/^/     | /' "$T/out" "$T/err" | head -12; fails=$((fails + 1)); fi; }
v() { awk -v p="$1" '$1 == p { print $2 }' "$T/out"; }

H= ; cb depends cig-tools ssl gcc
ok "old smoke: only smoke itself and what it needs" '[ "$(v cig-tools) $(v ssl) $(v gcc)" = "2-1 2-1 1-1" ] && grep -q "once more" "$T/err"'
cb info gcc; ok "the same for smoke 0.6.0, which asks with info" 'grep -qx "version:  1-1" "$T/out"'
cb info cig-tools; ok "smoke itself is offered to it" 'grep -qx "version:  2-1" "$T/out" && grep -q "once more" "$T/err"'
cb info new; ok "a package that is not installed is shown as it is" 'grep -qx "version:  2-1" "$T/out"'
H=1; cb depends cig-tools ssl gcc; ok "new smoke: everything" '[ "$(v cig-tools) $(v ssl) $(v gcc)" = "2-1 2-1 2-1" ] && [ ! -s "$T/err" ]'
H= ; cp -R "$N" "$T/other/"; C=$T/other/cig-9.0.0; cb depends gcc
ok "by hand, from any other folder: everything" '[ "$(v gcc)" = 2-1 ] && [ ! -s "$T/err" ]'
sed -i /^cig-tools/d "$T/root/usr/pkg/INVENTORY"; C=; cb depends gcc
ok "without an installed cig-tools: everything" '[ "$(v gcc)" = 2-1 ]'
printf '%s 1-1 explicit - 0 1-1-0\n' cig-tools ssl gcc > "$T/root/usr/pkg/INVENTORY"
for old in "$@"; do
    env -u SMOKE_HANDOVER SMOKE_ROOT="$T/root" CIG_VAR="$T/var" CIG_REPO="$N" CIGBUILD="$N/cigbuild" timeout 20 "$old" update --check > "$T/out" 2> "$T/err" < /dev/null
    ok "$(basename "$old"): plans cig-tools and ssl, not gcc" 'grep -q "cig-tools .*1-1 -> 2-1" "$T/out" && grep -q "ssl .*1-1 -> 2-1" "$T/out" && ! grep -qE "gcc.*->" "$T/out"'
done
echo "$((count - fails)) of $count passed"
[ $fails = 0 ]
