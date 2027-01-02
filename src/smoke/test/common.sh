# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# common.sh <smoke> - what deps.sh and rollback.sh share: a throwaway root and a stand-in for
# cigbuild that packs a recipe folder's few lines
SMOKE=$(realpath "${1:?usage: <test>.sh <smoke>}")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0 count=0

cat > "$T/cigbuild" <<'CB'
#!/bin/bash
# the few cigbuild commands smoke uses, for recipes made of version, depends, files, broken,
# nopool (no finished package)
set -euo pipefail
cmd=$1 p=${2:-}
r=$CIG_REPO/packages/$p/recipe
load() { version=1 rel=1 depends= files="usr/share/$p" broken= nopool= pkgdepends= makedepends= linkdirs= copyfiles= nested=; [ -f "$r" ] || { echo "no recipe: $p" >&2; exit 1; }; . "$r"; f=$CIG_VAR/pkgs/$p-$version-$rel.tar.gz; }
case $cmd in
    pkgfile) load; echo "$f" ;;
    info) load; printf 'name:     %s\nversion:  %s-%s\ndepends:  %s\nsource:   \nsignature: -\n' "$p" "$version" "$rel" "${depends:--}" ;;
    depends)
        shift; list=; case $1 in -m) shift ;; -p) shift; [ ! -e "$CIG_VAR/pool-list" ] || list=1 ;; esac
        seen=" "
        while [ $# -gt 0 ]; do
            p=$1; shift; r=$CIG_REPO/packages/$p/recipe
            case "$seen" in *" $p "*) continue ;; esac
            seen="$seen$p "
            [ -f "$r" ] || { echo "$p ?"; continue; }
            load; [ -z "$list" ] || depends="$depends ${pkgdepends:-}"   # the pool's signed list has it
            echo "$p $version-$rel ${f##*/} $depends | ${makedepends:-}"; set -- "$@" $depends ${makedepends:-}
        done ;;
    build|prebuilt)
        load; [ -f "$f" ] && exit 0
        echo "$cmd $p" >> "$CIG_VAR/log"
        [ $cmd = build ] || [ -z "$nopool" ] || exit 1
        for x in ${nested:-}; do "$SMOKE_UNDER_TEST" install --as dependency "$x"; done   # like the real one
        [ $cmd != build ] || for x in ${makedepends:-}; do "$SMOKE_UNDER_TEST" install --as build "$x"; done
        [ -z "${powercut:-}" ] || kill -9 $PPID
        [ -z "$broken" ] || exit 1
        d=$(mktemp -d); mkdir -p "$CIG_VAR/pkgs"
        depends="$depends ${pkgdepends:-}"   # the package needs more than the recipe says here
        for x in $files; do mkdir -p "$d/$(dirname "$x")"; echo "$p $version" > "$d/$x"; case $x in etc/*) echo "the same" > "$d/$x" ;; esac; done
        [ -z "${many:-}" ] || ( cd "$d" && mkdir -p usr/share/many && cd usr/share/many && seq "$many" | split -l 1 -a 5 - i. )
        printf 'name=%s\nversion=%s\nrel=%s\ndepends="%s"\nconfig_files=""\nlink_dirs="%s"\ncopy_files="%s"\n' "$p" "$version" "$rel" "$depends" "$linkdirs" "$copyfiles" > "$d/.PKGINFO"
        ( cd "$d" && find $(ls) -type f | sort ) > "$d/.FILES"
        tar -C "$d" -czf "$f" .; rm -rf "$d" ;;
    latest) : ;;
    *) exit 2 ;;
esac
CB
chmod +x "$T/cigbuild"

new() { rm -rf "$T/r" "$T/repo" "$T/var"; mkdir -p "$T/r/usr/pkg" "$T/repo/packages" "$T/var/pkgs" "$T/var/build"; }
pkg() { mkdir -p "$T/repo/packages/$1"; printf '%s\n' "${@:2}" > "$T/repo/packages/$1/recipe"; }   # pkg <name> <line>...
# against runaway recursion; not where hardened_malloc is preloaded (cig), it reserves far more
limit=2000000; ( ulimit -v $limit; "$SMOKE" list ) > /dev/null 2>&1 || limit=unlimited
s() { ( ulimit -v $limit; SMOKE_UNDER_TEST=$SMOKE SMOKE_ROOT=$T/r CIG_REPO=$T/repo CIGBUILD=$T/cigbuild CIG_VAR=$T/var timeout 10 "$SMOKE" "$@" ) > "$T/out" 2>&1 < /dev/null; }
have() { local n; n=$(grep -v '^#' "$T/r/usr/pkg/INVENTORY" 2>/dev/null | cut -d' ' -f1 | sort | tr '\n' ' '); echo "${n% }"; }
ok() { count=$((count + 1)); if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; sed 's/^/     | /' "$T/out" | head -8; echo "     installed: $(have)"; fails=$((fails + 1)); fi; }

