#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# check-deps.sh <package.tar.gz>... - every library a package links must come from the
# package itself, musl, or a package in its declared dependencies (depends= in its .PKGINFO,
# followed through the other packages given). An undeclared one works only while something
# else happens to install it, and breaks an install with another selection
# (mesa/libdisplay-info, gpgv/libassuan, file/liblzma). build-media runs it on every package
# the installer can install. A library in none of the packages given is a problem too, unless a
# dependency of the package was not given: then nobody can tell from here (give it as well).
# Needs readelf (binutils). Exit 1 on a problem, 2 when something could not be checked.
set -euo pipefail
[ $# -gt 0 ] || { echo "usage: check-deps.sh <package.tar.gz>..." >&2; exit 2; }
command -v readelf >/dev/null || { echo "check-deps: readelf not found (binutils)" >&2; exit 2; }
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

declare -A deps owner dir
for f in "$@"; do
    d="$W/$(basename "$f" .tar.gz)"
    mkdir -p "$d"
    tar -xzf "$f" -C "$d"
    name=$(sed -n 's/^name=//p' "$d/.PKGINFO")
    deps[$name]=$(sed -n 's/^depends="\(.*\)"$/\1/p' "$d/.PKGINFO")
    dir[$name]=$d
    for l in "$d"/usr/lib/*.so*; do          # libraries directly in /usr/lib (files and links)
        [ -e "$l" ] || [ -L "$l" ] || continue
        b=${l##*/}; [ -n "${owner[$b]:-}" ] || owner[$b]=$name
    done
done

closure() {   # closure <name>: the name and everything it depends on, space-separated
    local todo=$1 out=" " p d
    while [ -n "$todo" ]; do
        set -- $todo; p=$1; shift; todo="$*"
        case "$out" in *" $p "*) continue ;; esac
        out="$out$p "
        for d in ${deps[$p]:-}; do todo="$todo $d"; done
    done
    echo "$out"
}

bad=0 unsure=0
for name in $(printf '%s\n' "${!dir[@]}" | sort); do
    base=${dir[$name]}
    c=$(closure "$name")
    absent=""
    for p in $c; do [ "$p" = musl ] || [ -n "${dir[$p]:-}" ] || absent="$absent $p"; done
    # one readelf for many files (/dev/null: with two or more it names each: "File: <path>")
    f=
    while IFS= read -r line; do
        case "$line" in
            "File: "*) f=${line#File: }; continue ;;
            *"(NEEDED)"*"["*"]") lib=${line##*[}; lib=${lib%]} ;;
            *) continue ;;
        esac
        p=${owner[$lib]:-}
        if [ -z "$p" ]; then
            case "$lib" in libc.so|libc.musl-*|ld-musl-*) continue ;; esac
            # its own, in a folder of its own (RUNPATH: perl)
            [ -z "$(find "$base/usr" -name "$lib" -print -quit)" ] || continue
            if [ -n "$absent" ]; then
                echo "$name: /${f#"$base"/} links $lib: not checked, packages not given:$absent"
                unsure=1
            else
                echo "$name: /${f#"$base"/} links $lib, which no package it depends on has"
                bad=1
            fi
            continue
        fi
        [ "$p" != musl ] || continue      # the C library: under everything
        case "$c" in *" $p "*) continue ;; esac
        echo "$name: /${f#"$base"/} links $lib from $p, which $name does not depend on"
        bad=1
    done < <(find "$base/usr" -type f -size +1k -print0 2>/dev/null | xargs -0 readelf -d /dev/null 2>/dev/null |
        grep -e '^File: ' -e '(NEEDED)' || true)
done
[ $bad = 0 ] || exit 1
[ $unsure = 0 ] || { echo "check-deps: not everything could be checked"; exit 2; }
echo "check-deps: $# packages declare the libraries they link"
