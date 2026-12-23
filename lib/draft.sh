# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# draft.sh - cigbuild draft <url> [<name>]: a recipe written from an upstream's repository on a
# forge (GitHub, Codeberg, GitLab, sourcehut), for a program cig has no recipe for. smoke add
# <url> uses it. The newest stable tag's archive is downloaded; its build files are read
# straight out of the archive (nothing is unpacked) to find the build system, the libraries it
# needs (pkg-config names: the cig packages that provide them) and the license. Anything it
# cannot resolve stops it with a message instead of a guess. The draft goes to
# $CIG_VAR/local/packages/<name>/recipe, marked as not reviewed. A forge's archive has no
# signature: the source is trusted on first use (its sha256 is kept, a later change refuses it).
#
# Messages and the draft go to stderr; the package name, last, to stdout (smoke reads it).

# draft_pc_owner <pkg-config name>: the cig package that provides it: the installed one whose
# .pc file it is, or a recipe named like it (wayland-client -> wayland, gtk+-3.0 -> gtk+)
# draft_pc_installed <pkg-config name>: the installed package whose .pc file it is
# Names come from the repository: only plain ones (no glob, path or shell characters).
draft_pc_installed() {
    local f t
    [[ "$1" =~ ^[A-Za-z0-9_.+-]+$ ]] || return 1
    for f in /usr/lib/pkgconfig/$1.pc /usr/share/pkgconfig/$1.pc; do
        t=$(readlink "$f" 2>/dev/null) || continue
        case "$t" in /usr/pkg/*) t=${t#/usr/pkg/}; echo "${t%%/*}"; return 0 ;; esac
    done
    return 1
}
draft_pc_owner() {
    local pc=$1 n
    [[ "$pc" =~ ^[A-Za-z0-9_.+-]+$ ]] || return 1
    draft_pc_installed "$pc" && return 0
    for n in "$pc" "${pc%-[0-9]*}" "${pc%%-*}" "lib$pc" "${pc#lib}" "${pc%w}"; do
        [ -n "$n" ] && [ -f "$CIG_REPO/packages/$n/recipe" ] && { echo "$n"; return 0; }
    done
    return 1
}

# draft_license <archive> <top folder>: SPDX identifiers guessed from the license files
draft_license() {
    local a=$1 top=$2 f t out=""
    while read -r f; do
        t=$(tar -xzOf "$a" "$f" 2>/dev/null | tr -s ' \n\t' '   ' | cut -c1-20000) || true
        case "$t" in
            *"GNU LESSER GENERAL PUBLIC LICENSE"*"Version 3"*) out="$out LGPL-3.0-only" ;;
            *"GNU LESSER GENERAL PUBLIC LICENSE"*"Version 2.1"*) out="$out LGPL-2.1-only" ;;
            *"GNU AFFERO GENERAL PUBLIC LICENSE"*) out="$out AGPL-3.0-only" ;;
            *"GNU GENERAL PUBLIC LICENSE"*"Version 3"*) out="$out GPL-3.0-only" ;;
            *"GNU GENERAL PUBLIC LICENSE"*"Version 2"*) out="$out GPL-2.0-only" ;;
            *"Apache License"*"Version 2.0"*) out="$out Apache-2.0" ;;
            *"Mozilla Public License Version 2.0"*) out="$out MPL-2.0" ;;
            *"Permission is hereby granted, free of charge"*) out="$out MIT" ;;
            *"Permission to use, copy, modify, and/or distribute"*|*"Permission to use, copy, modify, and distribute"*) out="$out ISC" ;;
            *"Redistribution and use in source and binary forms"*"Neither the name"*) out="$out BSD-3-Clause" ;;
            *"Redistribution and use in source and binary forms"*) out="$out BSD-2-Clause" ;;
            *"This software is provided 'as-is'"*) out="$out Zlib" ;;
            *"This is free and unencumbered software"*) out="$out Unlicense" ;;
        esac
    done < <(grep -iE "^$top/(LICEN[CS]E|COPYING|UNLICENSE)[^/]*$" <<< "$DRAFT_LIST" || true)
    out=$(tr ' ' '\n' <<< "$out" | awk 'NF && !s[$0]++' | paste -sd ' ' - | sed 's/ / AND /g')
    echo "${out:-LicenseRef-unknown}"
}

draft_main() {
    local url=$1 want=${2:-} repo host owner proj tags line tag version top archive file style
    local deps="" mk="" unres="" n o="" f pcs="" body="" lic name wr d list left=""
    local -; set -f   # names from the repository are split into words below, never globbed
    command -v git > /dev/null || die "cigbuild draft reads the repository's tags with git (smoke add git)"
    url=${url%/}; url=${url%.git}
    host_ok "$url"
    repo=$(git_repo_of "$url/") || true
    [ -n "$repo" ] || die "$url: not a repository on a forge cigbuild knows (GitHub, Codeberg, GitLab, sourcehut)"
    host=${url#https://}; host=${host%%/*}
    owner=$(echo "$url" | cut -d/ -f4); proj=$(echo "$url" | cut -d/ -f5)
    [ -n "$owner" ] && [ -n "$proj" ] || die "$url: expected https://<forge>/<owner>/<project>"
    # everything the repository or its link decides goes into a recipe that cigbuild sources as
    # root: only characters that mean nothing to the shell (a tag "v1$(...)" is a valid git ref)
    [[ "$owner/$proj" =~ ^[A-Za-z0-9._~-]+/[A-Za-z0-9._-]+$ ]] || die "$url: unexpected characters in the owner or project name"
    name=${want:-$(tr 'A-Z_' 'a-z-' <<< "$proj")}
    [[ "$name" =~ ^[a-z0-9][a-z0-9+._-]*$ ]] || die "$name: not a usable package name (give one: cigbuild draft <url> <name>)"
    [[ "$name" != alpine-* ]] || die "$name: names with alpine- are for packages from Alpine's pool (give another: cigbuild draft <url> <name>)"
    # a reviewed recipe of cig's for this repository (its source or upstream there) wins
    o=$(grep -liE "^(source|upstream)=.*://$host/$owner/$proj([/.\"#]|$)" "$CIG_REPO"/packages/*/recipe 2> /dev/null \
        | sed -n 1p) || true
    if [ -n "$o" ]; then
        o=${o%/recipe}; o=${o##*/}
        info "$url: cig has a reviewed recipe for it: $o" >&2
        echo "$o"
        return 0
    fi
    [ ! -f "$CIG_REPO/packages/$name/recipe" ] || die "cig has a recipe named $name for another source: smoke add $name, or draft under another name (cigbuild draft $url <name>)"

    # the newest stable tag: a version number in it, no rc/alpha/beta/pre/dev
    info "$name: reading the tags of $repo" >&2
    tags=$(git ls-remote --tags --refs "$repo" 2> /dev/null | sed 's#.*refs/tags/##') \
        || die "cannot read the tags of $repo"
    line=$(while read -r tag; do
               [ -n "$tag" ] || continue
               [[ "$tag" =~ ^[A-Za-z0-9._+/-]+$ ]] || continue   # shell characters: see above
               grep -qiE 'rc|alpha|beta|pre|dev|test|snap|nightly' <<< "$tag" && continue
               version=$(grep -oE '[0-9]+([._][0-9]+)*' <<< "$tag" | sed -n 1p)
               [ -n "$version" ] && echo "${version//_/.} $tag"
           done <<< "$tags" | ver_sort | tail -n1)
    [ -n "$line" ] || die "$repo has no tag that looks like a stable release"
    version=${line%% *}; tag=${line#* }

    case "$host" in
        github.com) archive="https://github.com/$owner/$proj/archive/refs/tags/$tag.tar.gz" ;;
        codeberg.org) archive="https://codeberg.org/$owner/$proj/archive/$tag.tar.gz" ;;
        git.sr.ht) archive="https://git.sr.ht/$owner/$proj/archive/$tag.tar.gz" ;;
        *) archive="https://$host/$owner/$proj/-/archive/$tag/$proj-$tag.tar.gz" ;;
    esac
    file="$name-$version.tar.gz"
    if [ ! -s "$CIG_VAR/sources/$file" ]; then
        info "$name: downloading $tag ($archive)" >&2
        fetch "$archive" "$CIG_VAR/sources/$file" >&2 || die "download failed: $archive"
    fi
    f="$CIG_VAR/sources/$file"
    # the file list once (tar | head would die of SIGPIPE under pipefail)
    list=$(tar -tzf "$f") || die "$file: not a gzip tar archive"
    top=$(sed -n '1s#/.*##p' <<< "$list")
    [ -n "$top" ] || die "$file: an empty archive"
    [[ "$top" =~ ^[A-Za-z0-9._+-]+$ ]] || die "$file: unexpected characters in its top folder's name"
    has() { grep -qx "$top/$1" <<< "$list"; }
    cat_in() { tar -xzOf "$f" "$top/$1" 2> /dev/null; }

    # the build system, and the pkg-config names of what it needs
    if has meson.build; then
        style=meson; mk="meson pkgconf"
        # optional ones (required: an option or a variable): meson's auto features use them when
        # this system has them, so then they are dependencies too
        n=$(grep -E '(^|/)meson\.build$' <<< "$list" | grep -v '/subprojects/' \
            | while read -r o; do tar -xzOf "$f" "$o"; done | tr '\n' ' ' \
            | grep -oE "dependency\([^)]*\)" \
            | awk '{ opt = 0; if (match($0, /required *: *[A-Za-z_]+/)) { w = substr($0, RSTART, RLENGTH)
                       sub(/.*: */, "", w); if (w != "true") opt = 1 } print opt " " $0 }' \
            | sed -E "s/^([01]) dependency\( *'([^']*)'.*/\1 \2/" | grep -E '^[01] [^ ]+$' | sort -u)
        pcs=$(awk '$1 == 0 { print $2 }' <<< "$n")
        for o in $(awk '$1 == 1 { print $2 }' <<< "$n"); do
            if o=$(draft_pc_installed "$o"); then deps="$deps $o"; fi
        done
    elif has CMakeLists.txt; then
        style=custom; mk="cmake make pkgconf"
        pcs=$(cat_in CMakeLists.txt | tr '\n' ' ' | grep -oE 'pkg_check_modules *\([^)]*\)' \
              | sed -E 's/pkg_check_modules *\( *[A-Za-z0-9_]+//; s/\)//' \
              | tr ' ' '\n' | sed -E 's/[<>=].*//' \
              | grep -vxE '|REQUIRED|QUIET|IMPORTED_TARGET|GLOBAL|NO_CMAKE_PATH|NO_CMAKE_ENVIRONMENT_PATH' | sort -u)
        n=$(cat_in CMakeLists.txt | grep -oE 'find_package *\( *[A-Za-z0-9_]+[^)]*REQUIRED' \
            | sed -E 's/find_package *\( *([A-Za-z0-9_]+).*/\1/' | grep -vE '^(PkgConfig|Threads)$' | sort -u)
        for o in $n; do unres="$unres cmake:$o"; done
        body='do_build() {
    cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_BUILD_TYPE=Release
    cmake --build build
}
do_install() { DESTDIR="$DEST" cmake --install build; }'
    elif has configure || has configure.ac; then
        mk="make pkgconf"
        pcs=$(cat_in configure.ac | tr '\n' ' ' | grep -oE 'PKG_CHECK_MODULES\([^)]*\)' \
              | sed -E 's/PKG_CHECK_MODULES\( *\[?[A-Za-z0-9_]+\]? *, *\[?//; s/\].*//; s/,.*//' \
              | tr ' ' '\n' | sed -E 's/[<>=].*//' | grep -E '^[A-Za-z]' | sort -u)
        # gettext's autotools macros (autopoint) are needed to make configure
        if ! has configure && cat_in configure.ac | grep -qE 'AM_GNU_GETTEXT|AM_NLS'; then
            if [ -f "$CIG_REPO/packages/gettext/recipe" ]; then mk="$mk gettext"; else unres="$unres gettext(autopoint)"; fi
        fi
        if has configure; then style=gnu
        else
            style=custom; mk="$mk autoconf automake libtool"
            body='do_build() {
    autoreconf -fi
    ./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --disable-static
    make
}
do_install() { make DESTDIR="$DEST" install; }'
        fi
    elif has Cargo.toml; then
        style=custom; mk="rust"
        body='# cargo downloads the crates Cargo.lock names and checks them against its checksums
do_build() { cargo build --release --locked; }
do_install() { cargo install --path . --root "$DEST/usr" --locked --offline --no-track; }'
    elif has go.mod; then
        style=custom; mk="go"
        body='# go downloads the modules go.sum names and checks them against its checksums
do_build() { go build -trimpath -o "$WORK/bin/" ./...; }
do_install() { install -d "$DEST/usr/bin"; install -m 755 "$WORK"/bin/* "$DEST/usr/bin/"; }'
    elif has Makefile || has GNUmakefile || has makefile; then
        style=make; mk="make"
    else
        die "$file: no build system cigbuild knows (meson, CMake, autotools, make, cargo, go): write the recipe by hand"
    fi
    for n in $pcs; do
        [[ "$n" =~ ^[A-Za-z0-9_.+-]+$ ]] || { unres="$unres <a name with unexpected characters>"; continue; }
        case "$n" in threads|dl|m|libm|libdl|libpthread) continue ;; esac
        # what cig never has (no systemd, logind or X11): a build that insists stops later, with
        # its own message
        case "$n" in libsystemd|systemd|libelogind|elogind|x11|x11-*|xext|xrandr|xi|xinerama|xcursor|xfixes|xcb|xcb-*|xkbfile|xt|ice|sm)
            left="$left $n"; continue ;; esac
        if o=$(draft_pc_owner "$n"); then deps="$deps $o"; else unres="$unres $n"; fi
    done
    deps=$(tr ' ' '\n' <<< "$deps" | awk 'NF && !s[$0]++' | paste -sd ' ' -)
    if [ -n "$unres" ]; then
        die "$name: no cig package provides:$unres
   Add the packages that do (smoke search <word>), then draft again, or write the recipe by hand."
    fi
    DRAFT_LIST=$list
    lic=$(draft_license "$f" "$top")
    [ -z "$left" ] || warn "$name: left out (cig has no systemd, logind or X11):$left"

    wr=""
    if [ "$top" != "$name-$version" ]; then wr=${top//$version/\$version}; fi
    d="$CIG_VAR/local/packages/$name"
    mkdir -p "$d"
    {
        echo "# $name - draft written by cigbuild draft from $repo ($(date -u +%Y-%m-%d), tag $tag):"
        echo "# NOT REVIEWED. Check the build steps, the dependencies and the license before trusting it."
        echo "name=$name"
        echo "version=$version"
        echo "license=\"$lic\"   # guessed from the license files: check"
        echo "source=\"\$name-\$version.tar.gz::${archive//$tag/${tag//$version/\$version}}\""
        echo "signature=\"-\"   # a forge's archive has no signature: trusted on first use"
        echo "sha256=\"\""
        echo "depends=\"$deps\""
        echo "makedepends=\"$mk\""
        echo "style=$style"
        [ -z "$wr" ] || echo "wrksrc=\"$wr\""
        echo "upstream=\"$repo\""
        [ -z "$body" ] || echo "$body"
    } > "$d/recipe"
    info "$name: draft written to $d/recipe" >&2
    sed 's/^/   | /' "$d/recipe" >&2
    echo "$name"
}
