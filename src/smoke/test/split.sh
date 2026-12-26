#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# split.sh - cigbuild: one build, several packages (split=, split_from=, split_files=), with
# made-up recipes in a copy of cigbuild (make -C src/smoke test). No root rights, no network; a
# stand-in for smoke only writes down what it is asked to do.
set -uo pipefail
R=$(cd "$(dirname "$(readlink -f "$0")")/../../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
# as root cigbuild hands over to the build user, which the stand-in cannot; and it is run from $T
[ "$(id -u)" != 0 ] || { echo "split.sh: SKIPPED (as root; run it as a user)"; exit 0; }
printf '#!/bin/sh\n' > "$T/x"; chmod +x "$T/x"; "$T/x" 2> /dev/null || { echo "split.sh: SKIPPED ($T is noexec; set TMPDIR)"; exit 0; }
fails=0 count=0
mkdir -p "$T/repo/packages/big/files" "$T/repo/packages/big-libs" "$T/bin"
cp -R "$R/cigbuild" "$R/lib" "$T/repo/"
printf '#!/bin/sh\necho "$*" >> "%s/smoke.log"\n[ "$1" != installed ] || grep -qx "$2" "%s/installed" 2>/dev/null\n' "$T" "$T" > "$T/repo/smoke"
printf '#!/bin/sh\nexit 0\n' > "$T/bin/chown"   # packing gives everything to root
chmod +x "$T/repo/smoke" "$T/bin/chown"
sed -i "s|^export PATH=|&$T/bin:|" "$T/repo/lib/common.sh"   # cigbuild sets its own PATH

big() {   # the recipes as they should be, then the given lines
    cat > "$T/repo/packages/big/recipe" <<'X'
name=big
version=2
rel=3
depends="big-libs tool"
makedepends="maker"
split="big-libs"
style=custom
do_build() { echo built >> "$CIG_VAR/builds"; }
do_install() {
    mkdir -p "$DEST/usr/lib" "$DEST/usr/bin"; echo prog > "$DEST/usr/bin/big"; echo a > "$DEST/usr/lib/libbig.a"
    echo lib > "$DEST/usr/lib/libbig.so.1.5"; ln -s libbig.so.1.5 "$DEST/usr/lib/libbig.so.1"
}
keep_static=1
post_install() { echo big; }
X
    printf '%s\n' 'name=big-libs' 'version=2' 'rel=3' 'depends="musl"' 'style=custom' 'split_from=big' \
        'split_files="usr/lib/libbig.so.[0-9]*"' > "$T/repo/packages/big-libs/recipe"
    rm -rf "$T/var" "$T/smoke.log" "$T/installed"; mkdir -p "$T/var"
}
cb() { env CIG_VAR="$T/var" CIG_PKG_MIRROR= CIG_BUILDING= "$T/repo/cigbuild" "$@" > "$T/out" 2>&1; }
files() { tar -xzOf "$T/var/pkgs/$1-2-3.tar.gz" ./.FILES 2>/dev/null | tr '\n' ' '; }
meta() { tar -xzOf "$T/var/pkgs/$1-2-3.tar.gz" ./.PKGINFO 2>/dev/null; }
builds() { cat "$T/var/builds" 2>/dev/null | wc -l; }
ok() { count=$((count + 1)); if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; sed 's/^/     | /' "$T/out" | tail -8; fails=$((fails + 1)); fi; }

big; cb build big; st=$?
ok "one build makes both packages" '[ $st = 0 ] && [ -f "$T/var/pkgs/big-2-3.tar.gz.sha256" ] && [ -f "$T/var/pkgs/big-libs-2-3.tar.gz.sha256" ]'
ok "each file is in one of them" '[ "$(files big)" = "usr/bin/big usr/lib/libbig.a " ] && [ "$(files big-libs)" = "usr/lib/libbig.so.1 usr/lib/libbig.so.1.5 " ]'
ok "each has its own dependencies and name" 'meta big | grep -qx "depends=\"big-libs tool\"" && meta big-libs | grep -qx "depends=\"musl\"" && meta big-libs | grep -qx name=big-libs'
ok "the setup script stays with the main package" 'tar -tzf "$T/var/pkgs/big-2-3.tar.gz" | grep -q "^./.INSTALL" && ! tar -tzf "$T/var/pkgs/big-libs-2-3.tar.gz" | grep -q "^./.INSTALL"'
ok "what comes out of the build is not installed before it" '! grep -q "install.*big-libs" "$T/smoke.log" && grep -q "install --as dependency tool" "$T/smoke.log"'
cb build big-libs; cb build big
ok "a second time nothing is built" '[ "$(builds)" = 1 ]'

big; cb build big-libs; st=$?
ok "asking for the libraries runs the same build, once" '[ $st = 0 ] && [ -f "$T/var/pkgs/big-2-3.tar.gz" ] && [ "$(files big-libs)" = "usr/lib/libbig.so.1 usr/lib/libbig.so.1.5 " ] && cb build big && [ "$(builds)" = 1 ]'

big; cb build big; a=$(sha256sum < "$T/var/pkgs/big-2-3.tar.gz"); mv "$T/var/pkgs/big-libs-2-3.tar.gz" "$T/gone"; sleep 1; cb build big-libs; st=$?
ok "the libraries' package lost: built again, the main one is left as it is" '[ $st = 0 ] && [ -f "$T/var/pkgs/big-libs-2-3.tar.gz" ] && [ "$a" = "$(sha256sum < "$T/var/pkgs/big-2-3.tar.gz")" ]'

big; cb build big; printf 'big\nbig-libs\n' > "$T/installed"; : > "$T/smoke.log"; cb rebuild big-libs; st=$?
ok "rebuild: both are new, the libraries go in first" '[ $st = 0 ] && [ "$(builds)" = 2 ] && [ "$(grep keep "$T/smoke.log" | tr "\n" ,)" = "install --as keep big-libs,install --as keep big," ]'

big; sed -i 's/^rel=3/rel=4/' "$T/repo/packages/big-libs/recipe"; cb build big; st=$?
ok "different versions: refused, no package" '[ $st != 0 ] && grep -q "same version and rel" "$T/out" && [ -z "$(ls "$T/var/pkgs")" ]'
big; sed -i 's/^split_files=.*/split_files="usr\/lib\/libbig.so.9*"/' "$T/repo/packages/big-libs/recipe"; cb build big; st=$?
ok "a file that is not there: refused, no package" '[ $st != 0 ] && grep -q "big has no file usr/lib/libbig.so.9" "$T/out" && [ -z "$(ls "$T/var/pkgs")" ]'
big; sed -i '/^split=/d' "$T/repo/packages/big/recipe"; cb build big-libs; st=$?
ok "the main recipe does not know it: refused, not built for ever" '[ $st != 0 ] && grep -q "did not make it" "$T/out"'

big; cb depends -m big big-libs
ok "compiling the libraries needs what the main build needs" 'grep -qx "big-libs 2-3 big-libs-2-3.tar.gz musl | tool maker" "$T/out"'
cb depends big-libs
ok "a prebuilt one needs only its own" 'grep -qx "big-libs 2-3 big-libs-2-3.tar.gz musl" "$T/out"'

# only programs are stripped; the test for one starts no process for each file (icon themes: 80,000)
P=$T/st; mkdir -p "$P/usr/bin" "$P/usr/share"; printf '\177ELF\002prog' > "$P/usr/bin/prog"; printf 'ELF text' > "$P/usr/share/text"; : > "$P/usr/share/empty"; printf '\177EL' > "$P/usr/share/three bytes"
( CIG_REPO=$R CIG_VAR=$T/var DEST=$P; set -euo pipefail; . "$R/lib/common.sh"; keep_static= nostrip= keep_man=; strip() { echo "strip ${2#"$P"}"; }; head() { echo "a process: head"; }; normalize_dest ) > "$T/out" 2>&1; st=$?
ok "stripped: the program, nothing else, no process for each file" '[ $st = 0 ] && [ "$(cat "$T/out")" = "strip /usr/bin/prog" ]'

# Alpine's index records against the real gcc-libs recipe
own() { ( CIG_REPO=$R CIG_VAR=$T/var; set -euo pipefail; . "$R/lib/common.sh"; . "$R/lib/alpine.sh"; own_libs "$1" ) > "$T/out" 2>&1; }
ok "Alpine's libstdc++, older than cig's: gcc-libs instead" 'own "$(printf "P:libstdc++\np:so:libstdc++.so.6=6.0.34")"'
ok "Alpine's libgcc" 'own "$(printf "P:libgcc\np:so:libgcc_s.so.1=1")"'
ok "the same version" 'own "$(printf "P:libstdc++\np:so:libstdc++.so.6=6.0.36")"'
ok "a newer one: not replaced" '! own "$(printf "P:libstdc++\np:so:libstdc++.so.6=6.0.100")"'
ok "a package with another library too: not replaced" '! own "$(printf "P:x\np:so:libgcc_s.so.1=1 so:libx.so.1=1")"'
ok "another library, or none: not replaced" '! own "$(printf "P:x\np:so:libx.so.1=1")" && ! own "$(printf "P:x\np:cmd:x=1")" && ! own "P:x"'

for p in "$R"/packages/*/recipe; do   # the real recipes
    s=$(sed -n 's/^split="\([^"]*\)".*/\1/p' "$p")
    for c in $s; do
        a=$(. "$p" > /dev/null 2>&1; echo "$version-${rel:-1}")
        b=$(. "$R/packages/$c/recipe"; echo "$version-${rel:-1} $split_from")
        ok "$c has the version of $(basename "$(dirname "$p")")" '[ "${b% *}" = "$a" ] && [ "${b#* }" = "$(basename "$(dirname "$p")")" ]'
    done
done
echo "$((count - fails)) of $count passed"
[ $fails = 0 ]
