#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# pool.sh - the package pool's signed index and the list of dependencies it names (lib/pool.sh),
# from a folder (make -C src/smoke test). No network and no key: the signature check itself is
# replaced by "the .sig holds the file's checksum".
set -uo pipefail
R=$(cd "$(dirname "$(readlink -f "$0")")/../../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0 count=0
mkdir -p "$T/repo/packages/a" "$T/repo/packages/b" "$T/repo/packages/c" "$T/pool" "$T/var"
cp -R "$R/cigbuild" "$R/lib" "$T/repo/"
printf 'release_verify() { [ "$(cat "$1")" = "$(sha256sum < "$2")" ]; }\n' >> "$T/repo/lib/sync.sh"
printf 'name=a\nversion=1\nstyle=custom\ndepends="b"\nmakedepends="mk"\n' > "$T/repo/packages/a/recipe"
printf 'name=%s\nversion=1\nstyle=custom\n' b > "$T/repo/packages/b/recipe"
printf 'name=%s\nversion=1\nstyle=custom\n' c > "$T/repo/packages/c/recipe"
sum() { sha256sum "$1" | cut -d' ' -f1; }
now=$(date +%s)
index() { printf 'date %s\n%s\na-1-1.tar.gz %064d a 1\n' "$((now - 86400 + $1))" "$2" 0 > "$T/pool/INDEX"; sha256sum < "$T/pool/INDEX" > "$T/pool/INDEX.sig"; }
cb() { rm -f "$T/err"; env CIG_VAR="$T/var" CIG_POOL_DIR="$T/pool" "$T/repo/cigbuild" "$@" > "$T/out" 2> "$T/err"; }
later() { [ ! -f "$T/var/pool/INDEX" ] || touch -d "@$(($(date +%s) - 3600))" "$T/var/pool/INDEX"; }   # fetched again
ok() { count=$((count + 1)); if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; sed 's/^/     | /' "$T/out" "$T/err" | tail -8; fails=$((fails + 1)); fi; }

printf 'a-1-1.tar.gz b c\nb-1-1.tar.gz\n' > "$T/pool/DEPENDS"
index 100 "# depends $(sum "$T/pool/DEPENDS")"
cb depends -p a
ok "the list's dependencies, and theirs" '[ "$(cat "$T/out")" = "$(printf "a 1-1 a-1-1.tar.gz b c\nb 1-1 b-1-1.tar.gz\nc 1-1 c-1-1.tar.gz")" ]'
cb depends -m a
ok "compiling: the recipe's own" 'grep -qx "a 1-1 a-1-1.tar.gz b | mk" "$T/out"'

printf 'a-1-1.tar.gz evil\n' > "$T/pool/DEPENDS"; later; rm -f "$T/var/pool/DEPENDS"; cb depends -p a
ok "a list the index does not name: said and not used" 'grep -q "not the one its signed index names" "$T/err" && grep -qx "a 1-1 a-1-1.tar.gz b" "$T/out" && [ ! -e "$T/var/pool/DEPENDS" ]'
printf 'a-1-1.tar.gz b c\n' > "$T/pool/DEPENDS"; index 200 "# depends $(sum "$T/pool/DEPENDS")"; later; cb depends -p a
printf 'a-1-1.tar.gz b\n' > "$T/pool/DEPENDS"; later; cb depends -p a
ok "the kept list goes on while it is the one named" 'grep -qx "a 1-1 a-1-1.tar.gz b c" "$T/out" && [ ! -s "$T/err" ]'
index 300 "# depends $(printf %064d 1)"; later; cb depends -p a
ok "a new index never uses the old list" 'grep -qx "a 1-1 a-1-1.tar.gz b" "$T/out" && [ ! -e "$T/var/pool/DEPENDS" ]'
index 400 "# no list"; later; cb depends -p a
ok "an index without a list: as before, nothing said" 'grep -qx "a 1-1 a-1-1.tar.gz b" "$T/out" && [ ! -s "$T/err" ]'
printf 'a-1-1.tar.gz b c\n' > "$T/pool/DEPENDS"; index 500 "# depends $(sum "$T/pool/DEPENDS")"; echo x > "$T/pool/INDEX.sig"; later; cb depends -p a
ok "an index that does not verify: neither is used" 'grep -q "DID NOT VERIFY" "$T/err" && grep -qx "a 1-1 a-1-1.tar.gz b" "$T/out"'
index 150 "# depends $(sum "$T/pool/DEPENDS")"; later; cb depends -p a
ok "an older index served again: refused, its list too" 'grep -q "older index" "$T/err" && grep -qx "a 1-1 a-1-1.tar.gz b" "$T/out"'

# its age: said after 60 days, and the pool is used all the same
rm -rf "$T/var/pool"; index $((-58 * 86400)) "# depends $(sum "$T/pool/DEPENDS")"; cb depends -p a
ok "signed 59 days ago: nothing said" 'grep -qx "a 1-1 a-1-1.tar.gz b c" "$T/out" && [ ! -s "$T/err" ]'
rm -rf "$T/var/pool"; index $((-60 * 86400)) "# depends $(sum "$T/pool/DEPENDS")"; cb depends -p a
ok "signed 61 days ago: a warning, and used" 'grep -q "last signed 61 days ago" "$T/err" && grep -qx "a 1-1 a-1-1.tar.gz b c" "$T/out"'
mv "$T/pool/INDEX" "$T/away"; later; cb depends -p a
ok "the pool out of reach, the kept index old: both said" 'grep -q "cannot be reached" "$T/err" && grep -q "61 days ago" "$T/err" && grep -qx "a 1-1 a-1-1.tar.gz b c" "$T/out"'
mv "$T/away" "$T/pool/INDEX"

# what lies on the install medium, and what is Alpine's: the pool is not asked (without a network: minutes)
mkdir -p "$T/medium" "$T/repo/packages/alpine-x"; touch "$T/medium/a-1-1.tar.gz" "$T/medium/b-1-1.tar.gz"
printf 'name=alpine-x\nversion=1\nstyle=custom\n' > "$T/repo/packages/alpine-x/recipe"
mv "$T/pool/INDEX" "$T/away"; rm -rf "$T/var/pool"
CIG_PKG_MIRROR="$T/medium" cb depends -p a alpine-x
ok "all on the medium or Alpine's: the pool is not asked" 'grep -qx "a 1-1 a-1-1.tar.gz b" "$T/out" && grep -q "^alpine-x 1-1" "$T/out" && [ ! -s "$T/err" ]'
CIG_PKG_MIRROR="$T/medium" cb depends -p a c b
ok "one is missing there, no pool: asked once, said once" '[ "$(grep -c "cannot be reached" "$T/err")" = 1 ] && [ "$(wc -l < "$T/out")" = 3 ]'
mv "$T/away" "$T/pool/INDEX"; rm -rf "$T/var/pool"

# compilers at once, by memory
jobs() { local cpus=$3; (export CIG_VAR="$T/var" CIG_REPO="$R"; . "$R/lib/common.sh"; nproc() { echo "$cpus"; }; printf 'MemTotal: %s kB\n' "$1" > "$T/mem"; MEMINFO="$T/mem" jobs_for "$2"); }
ok "large C++ files: 4 GB, 4 processors: 2 at once; 32 GB: all 4; 1 GB: 1" '[ "$(jobs 4010000 1800 4) $(jobs 32000000 1800 4) $(jobs 1000000 1800 4)" = "2 4 1" ]'

# cig before 0.7 reads the same index
index 600 "# depends $(sum "$T/pool/DEPENDS")"
ok "0.6's readers see only the package lines" '[ "$(awk "!/^#/ && NF == 4" "$T/pool/INDEX" | wc -l)" = 1 ] && [ "$(awk "\$1 == \"date\" { print \$2; exit }" "$T/pool/INDEX")" = $((now - 86400 + 600)) ]'

# a download: a curl that answers with the exit codes given, one a call
get() { rm -f "$T/got"; : > "$T/calls"; printf '%s\n' "$@" > "$T/codes"
    (export CIG_VAR="$T/var" CIG_REPO="$R" FETCH_WAIT=0; . "$R/lib/common.sh"
     host_ok() { :; }
     curl() { echo x >> "$T/calls"; while [ $# -gt 1 ]; do [ "$1" != -o ] || echo data > "$2"; shift; done
              return "$(sed -n "$(wc -l < "$T/calls")p" "$T/codes")"; }
     fetch https://example.org/f "$T/got") > "$T/out" 2> "$T/err"; }
get 7 56 0; st=$?
ok "a download: no connection, broken, then there: taken" '[ $st = 0 ] && [ "$(cat "$T/got")" = data ] && [ "$(wc -l < "$T/calls")" = 3 ]'
get 7 7 7 0; st=$?
ok "a download: given up after three times, nothing left behind" '[ $st = 1 ] && [ ! -e "$T/got" ] && [ ! -e "$T/got.part" ] && [ "$(wc -l < "$T/calls")" = 3 ]'
get 22 0; st=$?
ok "a download: a file that is not there is not asked for twice" '[ $st = 1 ] && [ ! -e "$T/got" ] && [ "$(wc -l < "$T/calls")" = 1 ]'
echo "$((count - fails)) of $count passed"
[ $fails = 0 ]
