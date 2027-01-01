# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# lib/common.sh - shared code for cigbuild.
# Layout under $CIG_VAR (default /var/cig):
#   sources/   downloaded, verified source archives
#   build/     per-package build trees (temporary)
#   pkgs/      finished packages: <name>-<version>-<rel>.tar.gz
#   (installed packages are managed by smoke: /usr/pkg/INVENTORY)
#   logs/      build logs

die()  { echo "!! $*" >&2; exit 1; }
info() { echo "==> $*"; }
warn() { echo "   ! $*" >&2; }

export LC_ALL=POSIX
export PATH=/usr/bin:/usr/sbin
export MAKEFLAGS="-j$(nproc)"
export CFLAGS="${CFLAGS:--O2 -pipe}"
export CXXFLAGS="${CXXFLAGS:--O2 -pipe}"
export LDFLAGS="${LDFLAGS:--Wl,-z,relro,-z,now}"
# jobs_for <MB>: how many compilers at once, when each may need that much memory: large C++ files
# with one compiler per processor ran a computer with 4 GB out of memory (recipes: llvm, nodejs, i2pd)
jobs_for() {
    local n; n=$(($(awk '/^MemTotal/ { print $2 }' "${MEMINFO:-/proc/meminfo}") / 1000 / $1))
    [ "$n" -ge 1 ] || n=1
    [ "$n" -le "$(nproc)" ] || n=$(nproc)
    echo "$n"
}
umask 022
export PYTHONDONTWRITEBYTECODE=1   # no bytecode caches written into /usr

mkdir -p "$CIG_VAR"/{sources,build,pkgs,db,logs} 2>/dev/null \
    || die "cannot create $CIG_VAR (cigbuild's work folder): run as root, or set CIG_VAR (on the host: CIG_VAR=~/.cache/cig)"
. "$CIG_REPO/lib/hardware.sh"
. "$CIG_REPO/lib/fixlinks.sh"

# packages that come from bootstrap/, not from recipes
BOOTSTRAP_PROVIDES=" "   # everything has a recipe now

# ---------------- recipes ----------------

# cig's recipe, or a local one ($CIG_VAR/local/packages: cigbuild alpine); cig's own wins
recipe_path() {
    if [ ! -f "$CIG_REPO/packages/$1/recipe" ] && [ -f "$CIG_VAR/local/packages/$1/recipe" ]; then
        echo "$CIG_VAR/local/packages/$1/recipe"
    else
        echo "$CIG_REPO/packages/$1/recipe"
    fi
}

load_recipe() {
    local f; f=$(recipe_path "$1")
    # one written by hand as root is root's alone (umask 027), and the build runs as _cigbuild
    if [ ! -f "$f" ] && [ -d "$CIG_VAR/local" ] && { [ ! -x "$CIG_VAR/local/packages" ] || [ -d "$CIG_VAR/local/packages/$1" ]; }; then
        die "no readable recipe for $1; one of your own: chmod -R a+rX $CIG_VAR/local"
    fi
    [ -f "$f" ] || die "no recipe: packages/$1/recipe"
    # reset everything a recipe may set
    name= version= rel=1 license= source= signature= sha256= depends= makedepends= style=
    configure_args= meson_args= make_args= wrksrc= keep_static= nostrip= config_files= link_dirs= copy_files= noextract= alpine_sum= split= split_from= split_files= track= upstream= stable= keys= keep_man= notice=
    unset -f pre_build do_build do_install post_install upstream_version can_repack 2>/dev/null || true
    PKGDIR=$(dirname "$f")
    # shellcheck disable=SC1090
    . "$f"
    [ "$name" = "$1" ] || die "recipe packages/$1 says name=$name"
    [ -n "$version" ] || die "$1: version not set"
    [ -n "$style" ] || die "$1: style not set (gnu, meson, make, custom)"
    WORK="$CIG_VAR/build/$name"
    DEST="$WORK/dest"
    PKGFILE="$CIG_VAR/pkgs/$name-$version-$rel.tar.gz"
}

# source entries: "url" or "filename::url"
src_name() { case "$1" in *::*) echo "${1%%::*}" ;; *) basename "$1" ;; esac; }
src_url()  { case "$1" in *::*) echo "${1#*::}" ;; *) echo "$1" ;; esac; }

# ---------------- fetch + verify ----------------

# host_ok <url>: dies unless the URL is HTTPS on a host in lib/hosts (forges and projects'
# own official release sites; never SourceForge, generic download sites or mirrors)
host_ok() {
    local url=$1 host
    case "$url" in https://*) ;; *) die "not an HTTPS URL: $url" ;; esac
    # the host part must be a plain name (and port): "allowed.host:x@other.host" is other.host
    host=${url#https://}; host=${host%%/*}
    case "$host" in ""|*[!A-Za-z0-9.:-]*|*:*:*) die "not a plain host name in the URL: $url" ;; esac
    host=${host%%:*}
    awk -v h="$host" '!/^#/ && $1 == h { found = 1 } END { exit !found }' "$CIG_REPO/lib/hosts" \
        || die "$host is not an allowed source host (lib/hosts: forges and projects' own release sites): $url"
}

# fetch <url> <file>: an HTTPS download from an allowed host, whole or not at all (a broken
# download never leaves a file that a later run would checksum)
# Three more tries when the server does not answer, stalls for a minute or is busy: an Alpine desktop
# is hundreds of downloads. A "not found" is final at once
fetch() {
    local url=$1 out=$2 n=0 rc
    host_ok "$url"
    while :; do
        rc=0
        curl -fL --proto '=https' --proto-redir '=https' --tlsv1.2 --connect-timeout 30 \
            --retry 3 --speed-limit 100 --speed-time 60 -o "$out.part" "$url" || rc=$?
        [ $rc != 0 ] || { mv "$out.part" "$out"; return 0; }
        rm -f "$out.part"
        # no connection or one that broke: --retry does not cover these, and one of a program's
        # several hundred files is enough to end it all. Any other error stays the same: no second try
        case $rc in 6|7|16|18|35|52|55|56|92) ;; *) return 1 ;; esac
        n=$((n + 1)); [ $n -le 2 ] || return 1
        warn "${url##*/}: no connection, trying again"
        sleep $((n * ${FETCH_WAIT:-2}))
    done
}

# get_local <file in $CIG_VAR/sources>: a copy from the install media (CIG_SOURCE_MIRROR) or
# the bootstrap, if there is one; only what a build needs is copied, and it is still verified
get_local() {
    local f=$1 m
    for m in ${CIG_SOURCE_MIRROR:-} /sources; do
        if [ ! -s "$f" ] && [ -s "$m/${f##*/}" ]; then cp "$m/${f##*/}" "$f"; fi
    done
    [ -s "$f" ]
}

# ed_verify <file> <minisign=<url> | signify=<url>>: an Ed25519 signature (minisign's or
# OpenBSD's signify), checked with openssl against the recipe's own keys= entries of that kind
# (minisign:<public key> / signify:<public key>, the base64 line of the project's .pub file).
# There is no keyserver for these: a key comes only from cigbuild trust, after the developer
# checked it on the project's site. minisign: legacy (Ed) and prehashed (ED, BLAKE2b-512)
# signatures, and the trusted comment's global signature. signify: detached, or embedded
# (signify -e: a signed checksum list after the two signature lines, e.g. SHA256.sig).
# Sets SIGNER (the keys= entry) and HOW; on failure returns 1 with ED_ERR. Needs openssl.
ed_verify() {
    local f=$1 e=$2 kind url sigf d k alg msg n want have
    kind=${e%%=*}; url=${e#*=}; SIGNER=; ED_ERR=
    command -v openssl >/dev/null || { ED_ERR="$kind signatures are checked with openssl (smoke add openssl)"; return 1; }
    sigf="$CIG_VAR/sources/${url##*/}"
    get_local "$sigf" || fetch "$url" "$sigf" || { ED_ERR="signature download failed: $url"; return 1; }
    d=$(mktemp -d)
    # line 2 of both formats: base64 of the algorithm (2 bytes), the key id (8), the signature (64)
    sed -n 2p "$sigf" | base64 -d > "$d/sig" 2>/dev/null || true
    if [ "$(wc -c < "$d/sig")" -ne 74 ]; then rm -rf "$d"; ED_ERR="${sigf##*/} is not a $kind signature"; return 1; fi
    alg=$(head -c 2 "$d/sig")
    tail -c +3 "$d/sig" | head -c 8 > "$d/id"
    tail -c 64 "$d/sig" > "$d/ed"
    for k in ${keys:-}; do   # the key with that id
        case "$k" in "$kind":*) ;; *) continue ;; esac
        echo "${k#*:}" | base64 -d > "$d/pub" 2>/dev/null || continue
        [ "$(wc -c < "$d/pub")" -eq 42 ] && [ "$(head -c 2 "$d/pub")" = Ed ] || continue
        tail -c +3 "$d/pub" | head -c 8 > "$d/kid"
        if cmp -s "$d/id" "$d/kid"; then SIGNER=$k; break; fi
    done
    if [ -z "$SIGNER" ]; then
        ED_ERR="${sigf##*/} is signed by $kind key id $(od -An -tx1 "$d/id" | tr -d ' \n'), which is not in keys= (${keys:-none}). Check the project's public key on its own site, then: cigbuild trust $name $kind:<the key's base64 line>"
        rm -rf "$d"; return 1
    fi
    # the public key as an Ed25519 SubjectPublicKeyInfo: a fixed 12-byte prefix, then the key
    { printf '\x30\x2a\x30\x05\x06\x03\x2b\x65\x70\x03\x21\x00'; tail -c 32 "$d/pub"; } > "$d/pub.der"
    openssl pkey -pubin -inform DER -in "$d/pub.der" -out "$d/pub.pem" 2>/dev/null \
        || { rm -rf "$d"; ED_ERR="cannot read the $kind key"; return 1; }
    msg=$f
    case "$kind:$alg" in
        minisign:ED) openssl dgst -blake2b512 -binary "$f" > "$d/hash"; msg="$d/hash" ;;
        minisign:Ed) ;;
        signify:Ed)
            n=$(wc -l < "$sigf")
            if [ "$n" -gt 2 ]; then tail -n +3 "$sigf" > "$d/plain"; msg="$d/plain"; fi ;;
        *) rm -rf "$d"; ED_ERR="${sigf##*/}: unknown $kind signature type"; return 1 ;;
    esac
    if ! openssl pkeyutl -verify -pubin -inkey "$d/pub.pem" -rawin -in "$msg" -sigfile "$d/ed" > /dev/null 2>&1; then
        rm -rf "$d"; ED_ERR="${sigf##*/}: BAD $kind signature (tampered, or not for this file)"; return 1
    fi
    if [ "$kind" = minisign ]; then
        # the trusted comment is signed too: the signature, then the comment's text
        sed -n 3p "$sigf" | grep -q '^trusted comment: ' \
            || { rm -rf "$d"; ED_ERR="${sigf##*/}: no trusted comment"; return 1; }
        { cat "$d/ed"; sed -n 3p "$sigf" | sed 's/^trusted comment: //' | tr -d '\n'; } > "$d/global"
        sed -n 4p "$sigf" | base64 -d > "$d/gsig" 2>/dev/null || true
        openssl pkeyutl -verify -pubin -inkey "$d/pub.pem" -rawin -in "$d/global" -sigfile "$d/gsig" > /dev/null 2>&1 \
            || { rm -rf "$d"; ED_ERR="${sigf##*/}: BAD signature on its trusted comment"; return 1; }
    fi
    if [ "$msg" = "$d/plain" ]; then   # a signed checksum list: it must list this file
        want=$(awk -v n="${f##*/}" '$2 == n || $2 == "*" n { print $1; exit }
                  ($1 == "SHA256" || $1 == "SHA512") && $2 == "(" n ")" && $3 == "=" { print $4; exit }' "$d/plain")
        case ${#want} in
            64)  have=$(sha256sum "$f" | cut -d' ' -f1) ;;
            128) have=$(sha512sum "$f" | cut -d' ' -f1) ;;
            *)   rm -rf "$d"; ED_ERR="the signed ${sigf##*/} lists no checksum for ${f##*/}"; return 1 ;;
        esac
        [ "$want" = "$have" ] || { rm -rf "$d"; ED_ERR="CHECKSUM MISMATCH: ${f##*/} does not match the signed ${sigf##*/}"; return 1; }
        HOW="signed checksum list ($kind)"
    else
        HOW="$kind signature"
    fi
    rm -rf "$d"
    return 0
}

# gpgv_verify <file> <signature entry>: the upstream signature, checked on this device with
# gpgv against the recipe's own keys (keys/<fingerprint>.gpg in the repository) and no
# others: a detached signature of the file, or a signed checksum file (sums=) that lists it.
# Returns 2 when it cannot be checked here: no gpgv yet (bootstrap), no keys=, or a signed
# tag (needs git): the pinned sha256 decides then. A signature or checksum file that cannot be
# fetched ends the build: both have to match.
# A failed check leaves nothing in $CIG_VAR/sources that the next run would use again
# (sig_drop): the signature or checksum list always goes (a broken download, or an older list
# under the same name), the source too unless it matched a pinned sha256 (<pinned>).
sig_drop() { rm -rf "$d"; rm -f "$sigf" "$sigf.asc"; [ -n "$pinned" ] || rm -f "$f"; }
gpgv_verify() {   # gpgv_verify <file> <signature entry> [<pinned sha256>]
    local f=$1 e=$2 pinned=${3:-} d sigf url out signer k want have
    case "$e" in
        minisign=*|signify=*)   # Ed25519: openssl, not gpgv
            sigf="$CIG_VAR/sources/${e##*/}"; d=
            ed_verify "$f" "$e" && return 0
            sig_drop; die "$name: $ED_ERR" ;;
    esac
    command -v gpgv >/dev/null && [ -n "${keys:-}" ] || return 2
    case "$e" in tag=*) return 2 ;; esac
    d=$(mktemp -d)
    for k in $keys; do
        case "$k" in *:*) continue ;; esac   # minisign:/signify:/ssh: keys are not GPG keys
        [ -s "$CIG_REPO/keys/$k.gpg" ] || { rm -rf "$d"; die "$name: key $k is not in keys/ (on the host: cigbuild keys $name)"; }
        cat "$CIG_REPO/keys/$k.gpg" >> "$d/keyring.gpg"
    done
    case "$e" in
        sums=*)
            url=${e#sums=}; sigf="$CIG_VAR/sources/${url##*/}"
            get_local "$sigf" || fetch "$url" "$sigf" || { rm -rf "$d"; die "$name: the signed checksum list cannot be downloaded: $url"; }
            if head -c 15 "$sigf" | grep -q '^-----BEGIN PGP'; then
                # inline-signed: gpgv writes the signed text (to stdout: a file name leaves a .part)
                gpgv --homedir "$d" --keyring "$d/keyring.gpg" --status-fd 3 --output - "$sigf" \
                    3> "$d/status" > "$d/plain" 2>/dev/null || true
            else
                # plain text with a detached <url>.asc
                get_local "$sigf.asc" || fetch "$url.asc" "$sigf.asc" || { rm -rf "$d"; die "$name: the checksum list's signature cannot be downloaded: $url.asc"; }
                gpgv --homedir "$d" --keyring "$d/keyring.gpg" --status-fd 3 "$sigf.asc" "$sigf" \
                    3> "$d/status" 2>/dev/null || true
                cp "$sigf" "$d/plain"
            fi
            out=$(cat "$d/status") ;;
        *)
            sigf="$CIG_VAR/sources/${e##*/}"
            get_local "$sigf" || fetch "$e" "$sigf" || { rm -rf "$d"; die "signature download failed: $e"; }
            case "$e:$f" in   # kernel.org signs the uncompressed tarball
                *.sign:*.xz) out=$(xz -dc "$f" | gpgv --homedir "$d" --keyring "$d/keyring.gpg" --status-fd 1 "$sigf" - 2>/dev/null || true) ;;
                *.sign:*.gz) out=$(gzip -dc "$f" | gpgv --homedir "$d" --keyring "$d/keyring.gpg" --status-fd 1 "$sigf" - 2>/dev/null || true) ;;
                *)           out=$(gpgv --homedir "$d" --keyring "$d/keyring.gpg" --status-fd 1 "$sigf" "$f" 2>/dev/null || true) ;;
            esac ;;
    esac
    # status lines only ($1 $2): a user ID or a file name may contain the word too
    signer=$(echo "$out" | awk '$1 == "[GNUPG:]" && $2 == "VALIDSIG" { p = $NF; if (length(p) < 40) p = $3; print p; exit }')
    [ -n "$signer" ] || { sig_drop; die "$name: no valid signature on ${sigf##*/} by its trusted keys ($keys): tampered, or signed by another key"; }
    case " $keys " in *" $signer "*) ;; *) sig_drop; die "$name: ${sigf##*/} is signed by $signer, not by $keys" ;; esac
    if [ -f "$d/plain" ]; then
        want=$(awk -v n="${f##*/}" '$2 == n || $2 == "*" n { print $1; exit }' "$d/plain")
        case ${#want} in
            64)  have=$(sha256sum "$f" | cut -d' ' -f1) ;;
            128) have=$(sha512sum "$f" | cut -d' ' -f1) ;;
            *)   rm -rf "$d"; rm -f "$sigf" "$sigf.asc"   # the list of another version: fetched again next time
                 die "$name: the signed ${sigf##*/} lists no checksum for ${f##*/}" ;;
        esac
        [ "$want" = "$have" ] || { sig_drop; die "$name: CHECKSUM MISMATCH: ${f##*/} does not match the signed ${sigf##*/}"; }
    fi
    rm -rf "$d"
    return 0
}

# fetch_sources: every source, checked against its pinned sha256 and its upstream signature
# with gpgv (if it has one and gpgv is installed): both must match. The signature says who
# made the file, the pin says which file: a signature alone is also valid for every older
# release the key signed, served under the new name. A signed source without a pin (an empty
# entry, or the "-" of recipes written between 2026-10-07 and 2026-11-17) is refused:
# `cigbuild pin` fills it in. A source with neither is trusted on first use: its sha256 is
# recorded on this device ($CIG_VAR/tofu) and any later change refuses it.
fetch_sources() {
    local i=0 e f url want have sig tofu kept
    local -a sums sigs
    read -r -a sums <<< "$(echo $sha256)"
    read -r -a sigs <<< "$(echo $signature)"
    for e in $source; do
        f=$(src_name "$e"); url=$(src_url "$e")
        want=${sums[$i]:-}; sig=${sigs[$i]:--}
        [ "$want" != - ] || want=""
        [ -n "$want" ] || [ "$sig" = - ] \
            || die "$name: $f is signed but not pinned: its signature alone would also accept an older signed release. On the host: cigbuild pin $name"
        kept=1
        if ! get_local "$CIG_VAR/sources/$f"; then
            kept=
            info "$name: downloading $f"
            fetch "$url" "$CIG_VAR/sources/$f" || die "download failed: $url"
        fi
        have=$(sha256sum "$CIG_VAR/sources/$f" | cut -d' ' -f1)
        # a copy from here, not from the network: most likely the version before had a file of that
        # name (patches do). Downloaded once; what comes must match the pin like everything else
        if [ -n "$want" ] && [ "$want" != "$have" ] && [ -n "$kept" ]; then
            info "$name: the $f kept here is another one, downloading it"
            ! fetch "$url" "$CIG_VAR/sources/$f" || have=$(sha256sum "$CIG_VAR/sources/$f" | cut -d' ' -f1)
        fi
        if [ -n "$want" ] && [ "$want" != "$have" ]; then
            rm -f "$CIG_VAR/sources/$f"
            die "$name: CHECKSUM MISMATCH for $f (expected $want, got $have). File deleted."
        fi
        if [ "$sig" != - ]; then
            gpgv_verify "$CIG_VAR/sources/$f" "$sig" "$want" || [ $? -eq 2 ] \
                || die "$name: signature check failed for $f"
        fi
        if [ -z "$want" ]; then
            tofu="$CIG_VAR/tofu/$f.sha256"
            if [ -s "$tofu" ]; then
                if [ "$(cat "$tofu")" != "$have" ]; then
                    rm -f "$CIG_VAR/sources/$f"
                    die "$name: $f CHANGED since its first use here (expected $(cat "$tofu"), got $have). File deleted."
                fi
            else
                mkdir -p "$CIG_VAR/tofu"; echo "$have" > "$tofu"
                warn "$name: $f is not signed upstream and not pinned: trusted on first use (sha256 recorded in $tofu)"
            fi
        fi
        i=$((i + 1))
    done
}

# ---------------- unpack ----------------

unpack_sources() {
    local e f n
    # the build user's stage gets an empty $WORK of its own from root (it may not remove it)
    [ -n "${CIG_STAGE:-}" ] || rm -rf "$WORK"
    mkdir -p "$WORK/src" "$DEST"
    for e in $source; do
        f="$CIG_VAR/sources/$(src_name "$e")"
        # noextract=1: the recipe unpacks what it needs itself (e.g. linux-firmware)
        [ -n "$noextract" ] && continue
        case "$f" in
            # BusyBox's xz decoder fails on some archives (Rust's): xz itself when it is there
            *.tar.xz)     if command -v xz >/dev/null; then xz -dc "$f" | tar -C "$WORK/src" -xf -
                          else tar -C "$WORK/src" -xf "$f"; fi ;;
            *.tar*|*.tgz) tar -C "$WORK/src" -xf "$f" ;;
            *.zip)        unzip -q -d "$WORK/src" "$f" ;;
            *)            cp "$f" "$WORK/src/" ;;
        esac
    done
    if [ -n "$wrksrc" ]; then
        SRCDIR="$WORK/src/$wrksrc"
    else
        n=$(find "$WORK/src" -mindepth 1 -maxdepth 1 | wc -l)
        if [ "$n" -eq 1 ] && [ -d "$(find "$WORK/src" -mindepth 1 -maxdepth 1)" ]; then
            SRCDIR=$(find "$WORK/src" -mindepth 1 -maxdepth 1)
        else
            SRCDIR="$WORK/src"
        fi
    fi
    [ -d "$SRCDIR" ] || die "$name: source dir $SRCDIR not found (set wrksrc)"
}

# ---------------- post-processing of $DEST ----------------

# man_pages_wanted: keep this package's manual pages (normalize_dest)
man_pages_wanted() {
    [ -z "${keep_man:-}" ] || return 0
    case "${CIG_MAN:-}" in 1) return 0 ;; 0) return 1 ;; esac
    [ -e "${SMOKE_ROOT:-}/etc/cig/man-pages" ]
}

normalize_dest() {
    local d t f m
    # merged /usr: /bin, /sbin, /lib, /lib64 go under /usr
    for d in bin sbin lib lib64; do
        if [ -d "$DEST/$d" ] && [ ! -L "$DEST/$d" ]; then
            t=$d; [ "$d" = lib64 ] && t=lib
            mkdir -p "$DEST/usr/$t"; cp -a "$DEST/$d/." "$DEST/usr/$t/"; rm -rf "${DEST:?}/$d"
        fi
    done
    [ -d "$DEST/usr/lib64" ] && { cp -a "$DEST/usr/lib64/." "$DEST/usr/lib/"; rm -rf "$DEST/usr/lib64"; }
    fix_links
    # no documentation is shipped, except manual pages: a recipe's own (keep_man=1: cig's tools,
    # mandoc) and every package's when the system keeps them (/etc/cig/man-pages, or CIG_MAN=1;
    # CIG_MAN=0 drops them; man/cig.7)
    rm -rf "$DEST"/usr/share/{doc,info,gtk-doc}
    man_pages_wanted || rm -rf "$DEST/usr/share/man"
    find "$DEST" -name '*.la' -delete
    [ -n "$keep_static" ] || find "$DEST" -name '*.a' -delete
    if [ -z "$nostrip" ]; then
        find "$DEST" -type f | while read -r f; do
            # read by the shell itself: two processes for each file took minutes with 80,000 icons
            m=; IFS= read -r -N 4 m 2>/dev/null < "$f" || true
            [ "$m" = $'\177ELF' ] || continue
            strip --strip-unneeded "$f" 2>/dev/null || true
        done
    fi
}

# the package's own files in $DEST. make_meta: .PKGINFO and .FILES, by whoever built it (the build
# user); install_meta: .RECIPE and .INSTALL, by who packs it (root)
install_meta() {
    # the recipe folder it was built from (recipe, files/): smoke update shows what changed since
    # (smoke keeps it in .meta)
    cp -R "$PKGDIR" "$DEST/.RECIPE"
    ! declare -F post_install >/dev/null || declare -f post_install > "$DEST/.INSTALL"
}
make_meta() {
    {
        echo "name=$name"; echo "version=$version"; echo "rel=$rel"
        echo "license=\"$license\""
        echo "depends=\"$depends\""
        echo "gpus=\"$(cig_gpus)\""
        echo "config_files=\"$(echo $config_files)\""
        echo "link_dirs=\"$(echo $link_dirs)\""
        echo "copy_files=\"$(echo $copy_files)\""
        echo "built=$(date -u +%Y-%m-%dT%H:%MZ)"
        echo "size=$(du -sk "$DEST" | cut -f1)"   # KiB installed (the installer's catalog shows it)
    } > "$DEST/.PKGINFO"
    ( cd "$DEST" && find . -path ./.RECIPE -prune -o \( -type f -o -type l \) ! -name '.PKGINFO' ! -name '.FILES' ! -name '.INSTALL' -print \
        | sed 's#^\./##' | sort ) > "$DEST/.FILES"
}

# pack_package (root): everything a package installs belongs to root and only root may change
# it, whoever built it; no setuid or setgid bit (a package's setup sets one where it is meant:
# doas). Then the archive. find never follows links: a link the build made into the system
# stays a link
pack_package() {
    local f
    [ -d "$DEST" ] && [ ! -L "$DEST" ] || die "$name: $DEST is not a folder"
    # its setup, which root runs, and the recipe shown at updates: from the recipe itself, not from
    # the folder that the build (sources from elsewhere) could write to
    rm -rf "$DEST/.INSTALL" "$DEST/.RECIPE"
    install_meta
    for f in .PKGINFO .FILES; do
        [ -f "$DEST/$f" ] && [ ! -L "$DEST/$f" ] || die "$name: $f is not a file"
    done
    [ "$(sed -n 's/^\(name\|version\|rel\)=//p' "$DEST/.PKGINFO" | tr '\n' ' ')" = "$name $version $rel " ] \
        || die "$name: the build changed the package's name or version"
    find "$DEST" -exec chown -h 0:0 {} +
    find "$DEST" ! -type l -exec chmod go-w,ug-s {} +
    tar -C "$DEST" -czf "$PKGFILE.part" .
    mv "$PKGFILE.part" "$PKGFILE"
    sha256sum "$PKGFILE" | sed "s#$CIG_VAR/pkgs/##" > "$PKGFILE.sha256"
}
make_package() { make_meta; pack_package; }

# ---------------- installed packages (smoke) ----------------

# smoke (C): next to cigbuild when installed (cig-tools), otherwise the installed one with
# this repository's recipes (the dev chroot)
if [ -x "$CIG_REPO/smoke" ]; then SMOKE="$CIG_REPO/smoke"; else SMOKE=/usr/share/cig/smoke; fi
export CIG_REPO CIGBUILD="$CIG_REPO/cigbuild"
is_installed() { "$SMOKE" installed "$1"; }

# ---------------- commands ----------------

# exported: a build starts smoke, which may start another cigbuild for a dependency
export CIG_BUILDING="${CIG_BUILDING:- }"

pkg_build() {   # pkg_build <pkg> [<split package>]: the second one: build for it, even if <pkg> is there
    local p=$1 for=${2:-} d
    case "$CIG_BUILDING" in *" $p "*) die "circular dependencies:$CIG_BUILDING$p" ;; esac
    CIG_BUILDING="$CIG_BUILDING$p "
    load_recipe "$p"
    # a prebuilt package (CIG_PKG_MIRROR, set only when the user chose prebuilt packages): the
    # local ones or cig's package pool (lib/pool.sh), fetched only when it is actually installed;
    # without one it is compiled
    [ -n "$for" ] || [ -n "${CIG_REPACK:-}" ] || prebuilt_get "$PKGFILE" || true
    if [ -z "$for" ] && [ -f "$PKGFILE" ]; then info "$name $version-$rel: package exists"; CIG_BUILDING="${CIG_BUILDING% "$p" } "; return; fi
    if [ -n "$split_from" ]; then   # made by another recipe's build
        d=$PKGFILE
        pkg_build "$split_from" "$p"
        [ -f "$d" ] || die "$p: the build of $split_from did not make it (split= in its recipe)"
        CIG_BUILDING="${CIG_BUILDING% "$p" } "
        return
    fi
    # dependencies must be installed before we can build
    # Building happens on THIS machine, so everything needed to build must be
    # installed here - even when installing into another root (SMOKE_ROOT, the
    # installer). The target only receives runtime dependencies (smoke does that).
    # An Alpine package (alpine_sum=) is only packed again: nothing has to be there for that.
    if [ -z "$alpine_sum" ] && [ -z "${CIG_REPACK:-}" ]; then
        for d in $depends; do
            case " $split " in *" $d "*) continue ;; esac   # comes out of this very build
            case "$d" in alpine-*) continue ;; esac   # programs, only to run: nothing is compiled against them
            # and so is what cig puts on top of a set of Alpine's (flatpak, which flatpak-portals needs)
            ! grep -qs '^depends=.*alpine-set-' "$CIG_REPO/packages/$d/recipe" || continue
            SMOKE_ROOT= "$SMOKE" installed "$d" || SMOKE_ROOT= "$SMOKE" install --as dependency "$d"
        done
        for d in $makedepends; do
            SMOKE_ROOT= "$SMOKE" installed "$d" || SMOKE_ROOT= "$SMOKE" install --as build "$d"
        done
    fi
    load_recipe "$p"
    fetch_sources
    local rc bu log="$CIG_VAR/logs/$name.log"
    mkdir -p "$CIG_VAR/logs"
    bu=$(build_user) || exit 1
    info "$name $version-$rel: building${bu:+ as $bu} (log: $log)"
    set +e
    if [ -n "$bu" ]; then
        stage_prepare "$bu"
        # the build user unpacks, compiles, installs into $DEST and writes the metadata; root packs
        "$SMOKE" _as-builder "$bu" -- env HOME="$WORK/home" TMPDIR=/tmp CIG_STAGE=1 $STAGE_ENV \
            bash "$CIG_REPO/cigbuild" _stage "$p" > "$log" 2>&1
        rc=$?
        # the build folder is root's again, finished or failed: the next build runs as the same
        # user and must not read or change this one (a failed kernel build keeps its module
        # signing key there)
        chown root:root "$WORK" && chmod 700 "$WORK"
        if [ $rc -eq 0 ]; then
            ( set -euo pipefail; pack_all ) >> "$log" 2>&1
            rc=$?
        fi
    else
        (
            set -euo pipefail
            build_stage
            pack_all
        ) > "$log" 2>&1
        rc=$?
    fi
    set -e
    if [ $rc -ne 0 ]; then
        tail -n 40 "$CIG_VAR/logs/$name.log"
        die "$name: build failed. Full log: $CIG_VAR/logs/$name.log"
    fi
    rm -rf "$WORK"
    info "$name $version-$rel: packaged"
    CIG_BUILDING="${CIG_BUILDING% "$p" } "
}

# pkg_repack <pkg>: the package from programs that are there already, without compiling. Only for
# a recipe with can_repack() (cig-tools: an update of cig that changes recipes changes no program);
# it says whether there are any, and names their folder in CIG_REPACK. 1 = no
pkg_repack() {
    load_recipe "$1"
    declare -F can_repack > /dev/null || return 1
    CIG_REPACK=
    can_repack || return 1
    export CIG_REPACK
    pkg_build "$1"
    unset CIG_REPACK
}

# build_stage: unpack, compile, install into $DEST, tidy it, write the metadata. Run by the build
# user (cigbuild _stage) or, without one, by root
build_stage() {
    unpack_sources
    cd "$SRCDIR"
    if declare -F pre_build >/dev/null; then pre_build; fi
    if declare -F do_build  >/dev/null; then do_build;  else style_build;  fi
    cd "$SRCDIR"
    if declare -F do_install >/dev/null; then do_install; else style_install; fi
    normalize_dest
    split_out
    make_meta
}

# split_out: one build, several packages (gcc: gcc-libs). The recipe names the others in split=;
# each has a recipe of its own with split_from= (this one), the same version and rel, and
# split_files=, the files that move from this package into it. A pattern without a file ends
# the build: a renamed library must not quietly stay behind
split_out() {
    local c
    for c in $split; do
        (
            from=$name; ver=$version-$rel; all=$DEST; work=$WORK
            load_recipe "$c"
            [ "$split_from" = "$from" ] || die "$c: named in split= of $from, but its recipe says split_from=$split_from"
            [ "$version-$rel" = "$ver" ] || die "$c is $version-$rel, $from is $ver: they come from one build, so both have the same version and rel"
            DEST="$work/split/$c"
            mkdir -p "$DEST"
            cd "$all"
            for f in $split_files; do
                [ -e "$f" ] || [ -L "$f" ] || die "$c: $from has no file $f"
                mkdir -p "$DEST/$(dirname "$f")"
                mv "$f" "$DEST/$f"
            done
            make_meta
        )
    done
}

# pack_all (root): the packages of one build, the split ones first: when the main one is there,
# all are. One that exists already stays as it is (it may be installed, or from the pool)
pack_all() {
    local c
    [ ! -L "$WORK/split" ] || die "$name: $WORK/split is a link"
    for c in $split; do
        (
            work=$WORK
            load_recipe "$c"
            DEST="$work/split/$c"
            [ -f "$PKGFILE" ] || pack_package
        )
    done
    [ -f "$PKGFILE" ] || pack_package
}
pkg_stage() {   # cigbuild _stage <pkg>: the build user's part of pkg_build
    load_recipe "$1"
    set -euo pipefail
    mkdir -p "$HOME"   # $WORK/home: caches (cargo, npm) stay in the build
    build_stage
}

# build_user: who compiles: the build user _cigbuild (cig-base makes it; CIG_BUILD_USER names
# another, root = the old way), so a build script cannot change the system. Nothing (root
# builds) when cigbuild does not run as root, or there is no such user yet
BUILD_USER_CHECKED=
build_user() {
    local u=${CIG_BUILD_USER:-_cigbuild}
    [ "$u" != root ] && [ "$(id -u)" = 0 ] || return 0
    if [ -z "$BUILD_USER_CHECKED" ]; then
        if id "$u" > /dev/null 2>&1; then
            # there is one: never quietly as root instead
            "$SMOKE" _as-builder "$u" -- true > /dev/null || die "cannot build as $u (above). As root, only if you mean it: CIG_BUILD_USER=root"
            BUILD_USER_CHECKED=yes
        else
            BUILD_USER_CHECKED=no
            warn "no build user $u here (cig-base makes it): building as root"
        fi
    fi
    [ "$BUILD_USER_CHECKED" = no ] || echo "$u"
}

# stage_prepare <user>: an empty $WORK of the build user's own; what it must read made readable:
# the recipe's sources, and files root's installer hands over (CIG_KERNEL_IMA_KEY, a public key,
# CIG_KERNEL_LSMOD, CIG_FIRMWARE_LIST), copied into $WORK. What recipes read from /etc/cig
# (0750, root's) is handed over too: the firmware list and GPUs an installed system chose,
# Layer 3's key (CIG_SYSTEM_IMA_KEY, for a kernel update). Sets STAGE_ENV (VAR=value words for env)
stage_prepare() {
    local u=$1 e f v g
    rm -rf "$WORK"; mkdir -p "$WORK"; chown "$u:$u" "$WORK"; chmod 700 "$WORK"
    chmod a+rx "$CIG_VAR" "$CIG_VAR/sources" "$CIG_VAR/build" 2>/dev/null || true
    for e in $source; do
        f="$CIG_VAR/sources/$(src_name "$e")"
        [ ! -f "$f" ] || chmod a+r "$f"
    done
    STAGE_ENV=
    local CIG_SYSTEM_IMA_KEY=
    if [ "$name" = linux ] && [ -f /etc/cig/ima/policy ] && [ -f /etc/keys/x509_ima.der ]; then
        openssl x509 -inform DER -in /etc/keys/x509_ima.der -pubkey -noout > "$WORK/system-ima.pub" \
            || die "cannot read Layer 3's certificate /etc/keys/x509_ima.der"
        CIG_SYSTEM_IMA_KEY=$WORK/system-ima.pub
    fi
    local CIG_FIRMWARE_LIST=${CIG_FIRMWARE_LIST:-}
    [ -n "$CIG_FIRMWARE_LIST" ] || [ ! -f /etc/cig/firmware.list ] || CIG_FIRMWARE_LIST=/etc/cig/firmware.list
    for v in CIG_KERNEL_IMA_KEY CIG_KERNEL_LSMOD CIG_FIRMWARE_LIST CIG_SYSTEM_IMA_KEY; do
        f=${!v:-}
        [ -n "$f" ] || continue
        [ -f "$f" ] || die "$v: no file $f"
        install -m 644 "$f" "$WORK/input-$v"
        STAGE_ENV="$STAGE_ENV $v=$WORK/input-$v"
    done
    rm -f "$WORK/system-ima.pub"
    if [ -z "${CIG_GPUS:-}" ] && [ -f /etc/cig/hardware.conf ]; then
        g=$(cig_gpus)
        [ -z "$g" ] || export CIG_GPUS="$g"   # the environment is passed on (spaces: not in STAGE_ENV)
    fi
    # the install medium's initramfs (scripts/build-initramfs.sh): its files and the list,
    # whose lines name the files by their absolute path
    f=${CIG_KERNEL_INITRAMFS:-}
    if [ -n "$f" ] && [ -s "$f/initramfs.list" ]; then
        local line d="$WORK/input-initramfs"
        f=$(cd "$f" && pwd)   # as build-initramfs.sh wrote it into the list
        mkdir -p "$d"
        cp -R "$f/files" "$d/files"
        chmod -R a+rX "$d"
        while IFS= read -r line; do
            printf '%s\n' "${line//"$f/files/"/"$d/files/"}"
        done < "$f/initramfs.list" > "$d/initramfs.list"
        ! awk -v d="$d/files/" '$1 == "file" && index($3, d) != 1 { bad = 1 } END { exit !bad }' \
            "$d/initramfs.list" || die "$f/initramfs.list names files outside $f/files"
        STAGE_ENV="$STAGE_ENV CIG_KERNEL_INITRAMFS=$d"
    fi
}

pkg_rebuild() {   # build again from source, smoke switches to the new build
    local p=$1 c with
    load_recipe "$p"
    if [ -n "$split_from" ]; then p=$split_from; load_recipe "$p"; fi
    with=$split   # what comes out of the same build
    for c in $with "$p"; do ( load_recipe "$c"; rm -f "$PKGFILE" "$PKGFILE.sha256" ); done
    pkg_build "$p"
    for c in $with "$p"; do
        if [ "$c" = "$1" ] || is_installed "$c"; then "$SMOKE" install --as keep "$c"; fi
    done
}

pkg_meta() {      # fields smoke needs, for packages built before they were recorded
    load_recipe "$1"
    printf 'config_files="%s"\nlink_dirs="%s"\ncopy_files="%s"\n' \
        "$(echo $config_files)" "$(echo $link_dirs)" "$(echo $copy_files)"
}

# verify_sig <file> <sigfile>: GPG check (keys fetched from keyservers as needed)
# gpg_check <what> <command...>: run a GPG verification (any command that prints GPG status
# lines on stdout); a missing key is fetched by its ID and the check repeated. Sets SIGNER
# (the signing key's fingerprint); dies on a bad or unverifiable signature.
gpg_check() {
    local what=$1 out key ks; shift
    out=$("$@" 2>&1 || true)
    # GnuPG's own status lines only ($1 $2): the words also appear inside them as text an
    # attacker chooses (GOODSIG prints the signing key's user ID, spaces and all). No pipe into
    # grep -q or awk's exit: under pipefail a long output made a match count as none (SIGPIPE)
    if grep -q '^\[GNUPG:\] NO_PUBKEY ' <<< "$out"; then
        key=$(awk '$1 == "[GNUPG:]" && $2 == "NO_PUBKEY" {print $NF; exit}' <<< "$out")
        for ks in hkps://keyserver.ubuntu.com hkps://keys.openpgp.org hkps://pgp.mit.edu; do
            gpg --homedir "$GH" --keyserver "$ks" --recv-keys "$key" >/dev/null 2>&1 && break
        done
        out=$("$@" 2>&1 || true)
    fi
    ! grep -q '^\[GNUPG:\] BADSIG ' <<< "$out" || die "BAD SIGNATURE on $what"
    # the primary key's fingerprint (the last VALIDSIG field), so signing subkeys of the same
    # key count as the same signer; old keys without it: the signing key itself
    SIGNER=$(awk '$1 == "[GNUPG:]" && $2 == "VALIDSIG" { p = $NF; if (length(p) < 40) p = $3; print p; exit }' <<< "$out")
    [ -n "$SIGNER" ] || die "could not verify the signature of $what (key not found?)"
}

gpg_init() {
    command -v gpg >/dev/null || die "gpg not found. Run 'cigbuild pin' on the host (e.g. CIG_VAR=~/.cache/cig ~/cig/cigbuild pin ...)"
    GH="$CIG_VAR/gnupg"
    mkdir -p "$GH"; chmod 700 "$GH"
}

verify_sig() {   # verify_sig <file> <detached signature>
    local f=$1 sig=$2
    gpg_init
    case "$sig:$f" in
        *.sign:*.xz)   # kernel.org: the signature covers the uncompressed tarball
            gpg_check "$(basename "$f")" sh -c 'xz -dc "$0" | gpg --homedir "$1" --status-fd 1 --verify "$2" -' "$f" "$GH" "$sig" ;;
        *.sign:*.gz)
            gpg_check "$(basename "$f")" sh -c 'gzip -dc "$0" | gpg --homedir "$1" --status-fd 1 --verify "$2" -' "$f" "$GH" "$sig" ;;
        *)
            gpg_check "$(basename "$f")" gpg --homedir "$GH" --status-fd 1 --verify "$sig" "$f" ;;
    esac
}

# ssh_tag_verify <repo> <tag>: a git tag signed with an SSH key (git's gpg.format=ssh), checked
# by git and ssh-keygen against the recipe's ssh:<key> entries in keys= (the base64 of the
# public key, as in an allowed_signers or .pub file). Like minisign there is no keyserver: a key
# comes only from cigbuild trust, after the developer checked it on the project's own site.
# Host only (pin, sig, keys). Sets SIGNER; on failure returns 1 with ED_ERR.
ssh_tag_verify() {
    local repo=$1 tag=$2 d n key type
    SIGNER=; ED_ERR=
    command -v ssh-keygen >/dev/null || { ED_ERR="SSH-signed tags are checked with ssh-keygen (OpenSSH)"; return 1; }
    d=$(mktemp -d)
    # git checks the signature at the very end of the tag: that one must be SSH (a copy of an
    # SSH block in the message text, above a GPG signature, must not pick the key)
    git -C "$repo" cat-file tag "$tag" > "$d/tag"
    [ "$(tail -n 1 "$d/tag")" = "-----END SSH SIGNATURE-----" ] \
        || { rm -rf "$d"; ED_ERR="tag $tag: its signature is not an SSH signature"; return 1; }
    # the signer's key, from the signature (SSHSIG: magic 6, version 4, key length 4, key): the
    # last block
    awk '/^-----BEGIN SSH SIGNATURE-----$/ { b = ""; on = 1; next }
         /^-----END SSH SIGNATURE-----$/ { on = 0; last = b; next }
         on { b = b $0 "\n" } END { printf "%s", last }' "$d/tag" | base64 -d > "$d/sig" 2>/dev/null || true
    [ "$(head -c 6 "$d/sig")" = SSHSIG ] || { rm -rf "$d"; ED_ERR="tag $tag: no readable SSH signature"; return 1; }
    n=$(tail -c +11 "$d/sig" | head -c 4 | od -An -tu1 | awk '{ print (($1*256+$2)*256+$3)*256+$4 }')
    key=$(tail -c +15 "$d/sig" | head -c "$n" | base64 | tr -d '\n')
    n=$(printf %s "$key" | base64 -d | head -c 4 | od -An -tu1 | awk '{ print (($1*256+$2)*256+$3)*256+$4 }')
    type=$(printf %s "$key" | base64 -d | tail -c +5 | head -c "$n")
    case " ${keys:-} " in
        *" ssh:$key "*) ;;
        *) rm -rf "$d"
           ED_ERR="tag $tag is signed by the SSH key $type $key, which is not in keys= (${keys:-none}). Check the key on the project's own site, then: cigbuild trust $name ssh:$key"
           return 1 ;;
    esac
    echo "signer $type $key" > "$d/allowed"
    # an empty GnuPG home: whatever git verifies here, it is never against the host's keyring
    mkdir -m 700 "$d/gnupg"
    if ! GNUPGHOME="$d/gnupg" GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null git -C "$repo" \
            -c gpg.ssh.allowedSignersFile="$d/allowed" -c gpg.ssh.program=ssh-keygen \
            verify-tag "$tag" > "$d/out" 2>&1; then
        sed 's/^/   /' "$d/out" >&2; rm -rf "$d"
        ED_ERR="tag $tag: BAD SSH signature"; return 1
    fi
    rm -rf "$d"
    SIGNER="ssh:$key"
}

# verify_source <file> <signature entry>: how a source's authenticity is established at pin
# time, with gpg on the host (devices check signatures and checksum files again with gpgv, and
# signed tags through the pinned SHA256):
#   <url>                 a detached upstream GPG signature of the file
#   sums=<url>            a GPG-signed checksum file (inline-signed, or with a detached <url>.asc)
#                         listing the file's SHA-256 or SHA-512
#   tag=<git url>#<tag>   a GPG- or SSH-signed git tag: the archive must hold exactly the tag's
#                         tree (for archives a forge generates from a tag); SSH: ssh_tag_verify
#   minisign=<url>        a minisign signature; signify=<url> an OpenBSD signify signature or a
#                         signify-signed checksum list (ed_verify; keys= must hold the key first)
# Sets SIGNER and HOW.
verify_source() {
    local f=$1 e=$2 url sumf plain want have tag t top
    case "$e" in
        sums=*)
            url=${e#sums=}; sumf="$CIG_VAR/sources/$(basename "$url")"
            host_ok "$url"
            curl -fsL --proto '=https' --tlsv1.2 -o "$sumf" "$url" || die "checksum file download failed: $url"
            gpg_init
            if curl -fsL --proto '=https' --tlsv1.2 -o "$sumf.asc" "$url.asc" 2>/dev/null; then
                gpg_check "$(basename "$url")" gpg --homedir "$GH" --status-fd 1 --verify "$sumf.asc" "$sumf"
                plain=$sumf
            else
                plain="$sumf.plain"; rm -f "$plain"
                gpg_check "$(basename "$url")" gpg --homedir "$GH" --batch --yes --status-fd 1 --output "$plain" --decrypt "$sumf"
            fi
            want=$(awk -v n="$(basename "$f")" '$2 == n || $2 == "*" n { print $1; exit }' "$plain")
            case ${#want} in
                64)  have=$(sha256sum "$f" | cut -d' ' -f1) ;;
                128) have=$(sha512sum "$f" | cut -d' ' -f1) ;;
                *)   die "$(basename "$url") lists no checksum for $(basename "$f")" ;;
            esac
            [ "$want" = "$have" ] || die "CHECKSUM MISMATCH: $(basename "$f") does not match the signed $(basename "$url")"
            HOW="signed checksum file" ;;
        minisign=*|signify=*)
            host_ok "${e#*=}"
            ed_verify "$f" "$e" || die "$ED_ERR" ;;
        tag=*)
            url=${e#tag=}; tag=${url##*#}; url=${url%#*}
            command -v git >/dev/null || die "git not found (needed to check a signed tag)"
            host_ok "$url"
            t=$(mktemp -d)
            git -c advice.detachedHead=false clone -q --depth 1 --branch "$tag" "$url" "$t/repo" \
                || { rm -rf "$t"; die "cannot clone $url at $tag"; }
            if grep -q '^-----BEGIN SSH SIGNATURE' < <(git -C "$t/repo" cat-file tag "$tag" 2>/dev/null); then
                ssh_tag_verify "$t/repo" "$tag" || { rm -rf "$t"; die "$ED_ERR"; }
            else
                gpg_init
                gpg_check "tag $tag of $url" env GNUPGHOME="$GH" git -C "$t/repo" verify-tag --raw "$tag"
            fi
            mkdir "$t/tag" "$t/arc"
            git -C "$t/repo" archive --format=tar "$tag" | tar -x -C "$t/tag"
            tar -xf "$f" -C "$t/arc"
            top=$(find "$t/arc" -mindepth 1 -maxdepth 1)
            [ "$(echo "$top" | wc -l)" -eq 1 ] && [ -d "$top" ] || top="$t/arc"
            # links are compared as links: one may lead nowhere before the build (wireguard-tools)
            if ! diff -r --no-dereference "$t/tag" "$top" > "$t/diff" 2>&1; then
                head -n 5 "$t/diff" >&2; rm -rf "$t"
                die "$(basename "$f") does not hold exactly the signed tag $tag"
            fi
            rm -rf "$t"
            HOW="signed git tag $tag" ;;
        *)
            sumf="$CIG_VAR/sources/$(basename "$e")"
            [ -s "$sumf" ] || fetch "$e" "$sumf" 2>/dev/null || die "signature download failed: $e"
            verify_sig "$f" "$sumf"
            HOW="GPG signature" ;;
    esac
}

# ---------------- signing keys ----------------
# keys= in a recipe lists the fingerprints (primary keys) that may sign its sources. pin and
# sig record them on first use, like sha256=, and from then on a signature by any other key
# stops the pin: a keyserver hands out whatever key has the signature's key ID, so a valid
# signature alone does not say who signed. A new key is accepted only with `cigbuild trust`.
NEWKEYS=
check_signer() {   # check_signer <pkg> <what was verified>
    local p=$1 what=$2
    if [ -z "${keys:-}" ]; then
        case " $NEWKEYS " in *" $SIGNER "*) ;; *) NEWKEYS="${NEWKEYS:+$NEWKEYS }$SIGNER" ;; esac
        export_key "$SIGNER"
        return 0
    fi
    case " $keys " in *" $SIGNER "*) export_key "$SIGNER"; return 0 ;; esac
    die "SIGNING KEY CHANGED: $what is signed by $SIGNER,
   but $p trusts only: $keys
   Do not continue unless the project announced the new key on its own site (not only the
   download host). Then: cigbuild trust $p $SIGNER, and pin again."
}
# export_key <fingerprint>: the public key into keys/ (what gpgv on a device checks against)
export_key() {
    local k=$1 out="$CIG_REPO/keys/$1.gpg"
    case "$k" in *:*) return 0 ;; esac   # minisign:/signify:/ssh: keys live in keys= itself
    [ ! -s "$out" ] || return 0
    [ -w "$CIG_REPO" ] || return 0
    mkdir -p "$CIG_REPO/keys"
    gpg --homedir "$GH" --export "$k" > "$out.part" 2>/dev/null   # whole key: export-minimal dropped signing subkeys
    if [ -s "$out.part" ]; then mv "$out.part" "$out"; else rm -f "$out.part"; die "cannot export key $k"; fi
}
set_recipe_keys() {   # set_recipe_keys <recipe> <fingerprints>
    local r=$1 k=$2
    if grep -q '^keys=' "$r"; then sed -i "s|^keys=.*|keys=\"$k\"|" "$r"
    else sed -i "/^sha256=/i keys=\"$k\"" "$r"; fi
}
record_keys() {   # after pin/sig/keys: write the keys seen on first use
    local p=$1 r
    [ -z "${keys:-}" ] && [ -n "$NEWKEYS" ] || return 0
    r=$(recipe_path "$p")
    if [ -w "$r" ]; then
        set_recipe_keys "$r" "$NEWKEYS"
        info "$p: signing key(s) recorded: $NEWKEYS"
    else
        echo "keys=\"$NEWKEYS\""
    fi
}
pkg_trust() {   # pkg_trust <pkg> <fingerprint>: accept one more signing key
    local p=$1 fp=${2^^} r
    case "$2" in
        ssh:*)   # an SSH public key's base64 (the second field of a .pub / allowed_signers line)
            fp=$2
            [ "$(echo "${fp#*:}" | base64 -d 2>/dev/null | head -c 8 | tail -c 4)" = ssh- ] \
                || [ "$(echo "${fp#*:}" | base64 -d 2>/dev/null | head -c 10 | tail -c 6)" = ecdsa- ] \
                || [ "$(echo "${fp#*:}" | base64 -d 2>/dev/null | head -c 7 | tail -c 3)" = sk- ] \
                || die "an ssh key is the base64 field of its .pub line (AAAA...)" ;;
        minisign:*|signify:*)   # the base64 line of the project's public key file
            fp=$2
            [ "$(echo "${fp#*:}" | base64 -d 2>/dev/null | head -c 2)" = Ed ] \
                && [ "$(echo "${fp#*:}" | base64 -d 2>/dev/null | wc -c)" -eq 42 ] \
                || die "a $2 key is the base64 line of its .pub file (RW...)" ;;
        *) [[ "$fp" =~ ^[0-9A-F]{40}$ ]] || die "a key fingerprint is 40 hex digits (gpg --fingerprint), or minisign:<key> / signify:<key> / ssh:<key>" ;;
    esac
    load_recipe "$p"
    r=$(recipe_path "$p")
    case " ${keys:-} " in *" $fp "*) info "$p: $fp is already trusted"; return 0 ;; esac
    set_recipe_keys "$r" "${keys:+$keys }$fp"
    warn "$p: now also trusts $fp"
}
pkg_keys() {   # pkg_keys <pkg>: verify the pinned sources again and record their signers
    local p=$1 e f i=0 sig
    local -a sums sigs
    NEWKEYS=
    load_recipe "$p"
    read -r -a sums <<< "$(echo $sha256)"
    read -r -a sigs <<< "$(echo $signature)"
    for e in $source; do
        f=$(src_name "$e"); sig=${sigs[$i]:--}
        if [ "$sig" != - ] && [ -n "${sums[$i]:-}" ]; then
            [ "${sums[$i]}" != - ] || die "$p: $f is not pinned yet (cigbuild pin $p)"
            [ -s "$CIG_VAR/sources/$f" ] || fetch "$(src_url "$e")" "$CIG_VAR/sources/$f" \
                || die "download failed: $(src_url "$e")"
            [ "$(sha256sum "$CIG_VAR/sources/$f" | cut -d' ' -f1)" = "${sums[$i]}" ] \
                || die "$p: $f does not match its pinned sha256"
            verify_source "$CIG_VAR/sources/$f" "$sig"
            check_signer "$p" "$f"
            info "$p: $f -> $HOW OK (key $SIGNER)"
        fi
        i=$((i + 1))
    done
    record_keys "$p"
}

pkg_pin() {
    local p=$1 e f have known i=0 new="" changed=0 sig sigf
    local -a sums sigs
    NEWKEYS=
    load_recipe "$p"
    read -r -a sums <<< "$(echo $sha256)"
    read -r -a sigs <<< "$(echo $signature)"
    for e in $source; do
        f=$(src_name "$e")
        # "-": signed but not pinned (recipes written before 2026-11-17), pinned like a new source
        if [ -n "${sums[$i]:-}" ] && [ "${sums[$i]}" != - ]; then new="$new ${sums[$i]}"; i=$((i+1)); continue; fi
        # 1. a checksum recorded when the bootstrap verified this file's signature
        known=$(awk -v f="$f" '$2 == f || $2 == "./" f { print $1; exit }' /sources/SHA256SUMS 2>/dev/null || true)
        if [ -n "$known" ]; then
            have=$known; info "$p: $f -> verified by the bootstrap record"
        else
            sig=${sigs[$i]:--}
            # unsigned: always the file as it is there now. A kept one of the same name may be the last
            # version's (patches of Rust, 2026-12-28), and nothing further down would notice
            { [ "$sig" != - ] && [ -s "$CIG_VAR/sources/$f" ]; } || fetch "$(src_url "$e")" "$CIG_VAR/sources/$f" \
                || die "download failed: $(src_url "$e")"
            have=$(sha256sum "$CIG_VAR/sources/$f" | cut -d' ' -f1)
            if [ "$sig" != "-" ]; then
                # 2. upstream: a GPG signature, a signed checksum file or a signed git tag
                verify_source "$CIG_VAR/sources/$f" "$sig"
                check_signer "$p" "$f"
                info "$p: $f -> $HOW OK (key $SIGNER)"
                # the hash is pinned as well: every device checks the signature again (gpgv),
                # but that alone would accept any older release the same key signed
            else
                # 3. nothing to verify against
                warn "$p: $f -> no upstream signature; trusted on first use"
            fi
        fi
        new="$new $have"; changed=1; i=$((i+1))
    done
    new=${new# }
    record_keys "$p"
    if [ $changed -eq 1 ]; then
        if [ -w "$(recipe_path "$p")" ]; then
            grep -q '^sha256=' "$(recipe_path "$p")" ||
                die "$p: nothing pinned: the recipe has no sha256= line (put an empty one, sha256=\"\", below its source)"
            sed -i "s|^sha256=.*|sha256=\"$new\"|" "$(recipe_path "$p")"
            info "$p: recipe updated"
        else
            echo "sha256=\"$new\""
        fi
    else
        info "$p: all sources already pinned"
    fi
}

pkg_sig() {   # pkg_sig <pkg> <signature URL | ->...: check pinned sources against upstream signatures, then record them
    local p=$1 e f i=0 n sig sigf r; shift
    local -a sums sigs=("$@")
    NEWKEYS=
    load_recipe "$p"
    r=$(recipe_path "$p")
    read -r -a sums <<< "$(echo $sha256)"
    n=$(echo $source | wc -w)
    [ ${#sigs[@]} -eq "$n" ] || die "$p: give one signature URL (or -) for each of its $n source(s)"
    [ -z "$signature" ] || [ "$(grep -c '^signature=' "$r")" -eq 1 ] && ! grep -q '^signature="[^"]*$' "$r" \
        || die "$p: the recipe's signature= spans several lines; edit it with pin instead"
    for e in $source; do
        f=$(src_name "$e"); sig=${sigs[$i]}
        [ -n "${sums[$i]:-}" ] && [ "${sums[$i]}" != - ] || die "$p: $f is not pinned yet (cigbuild pin $p)"
        if [ "$sig" != - ]; then
            [ -s "$CIG_VAR/sources/$f" ] || fetch "$(src_url "$e")" "$CIG_VAR/sources/$f" \
                || die "download failed: $(src_url "$e")"
            [ "$(sha256sum "$CIG_VAR/sources/$f" | cut -d' ' -f1)" = "${sums[$i]}" ] \
                || die "$p: $f does not match its pinned sha256"
            verify_source "$CIG_VAR/sources/$f" "$sig"
            check_signer "$p" "$f"
            info "$p: $f -> $HOW OK (key $SIGNER)"
        fi
        i=$((i + 1))
    done
    record_keys "$p"
    sig="$*"; sig=${sig//"$version"/'$version'}   # follows the recipe's version on updates
    if grep -q '^signature=' "$r"; then
        sed -i "s|^signature=.*|signature=\"$sig\"|" "$r"
    else
        sed -i "/^sha256=/i signature=\"$sig\"" "$r"
    fi
    info "$p: signature URLs recorded"
}

# An update in two steps (developer, 2026-12-24). A smoke from before 0.7.0 cannot move files from
# one installed package to another, as gcc and gcc-libs need: it refuses. But it asks the release it
# has just downloaded, so this cigbuild, what there is to update (0.6.0 and older: info, 0.6.1:
# depends). The answer is smoke itself and what that needs; everything else is "as installed". The
# new smoke (it sets SMOKE_HANDOVER) then does the rest.
STEP_ONE="==> smoke itself is updated first. Afterwards run 'smoke update' once more: it updates the rest"
# _step_one: the packages of the first step, " a b c "; nothing when this is not one
_step_one() {
    [ -z "${SMOKE_HANDOVER:-}" ] || return 0
    case "$CIG_REPO" in "$(readlink -f "$CIG_VAR")"/repo/cig-*) ;; *) return 0 ;; esac
    [ -n "$(_inv_version cig-tools)" ] || return 0
    echo " $(SMOKE_HANDOVER=1 pkg_depends cig-tools | cut -d' ' -f1 | tr '\n' ' ')"
}
# _held_back <pkg> <first step>: its installed version if it has to wait for the second step
_held_back() {
    case "$2" in ""|*" $1 "*) return 0 ;; esac
    _inv_version "$1"
}
_inv_version() { awk -v p="$1" '$1 == p { print $2; exit }' "${SMOKE_ROOT:-}/usr/pkg/INVENTORY" 2>/dev/null || true; }

pkg_info() {
    local first v
    load_recipe "$1"
    first=$(_step_one)
    [ -z "$first" ] || [ "$1" != cig-tools ] || echo "$STEP_ONE" >&2
    v=$(_held_back "$1" "$first")
    echo "name:     $name"
    echo "version:  ${v:-$version-$rel}"
    echo "license:  ${license:--}"
    echo "style:    $style"
    echo "depends:  ${depends:--}"
    echo "builds with: ${makedepends:--}"
    echo "source:   $source"
    local e sig=-   # the first upstream signature, expanded ("-": none)
    for e in $signature; do [ "$e" = - ] || { sig=$e; break; }; done
    echo "signature: $sig"
    [ -z "$notice" ] || echo "notice:   $(echo $notice)"
    if is_installed "$1"; then echo "installed: yes (smoke why $1)"; else echo "installed: no"; fi
}

# pkg_depends [-m|-p] <pkg>...: for smoke's plan (src/smoke/plan.c), one line for each of them and
# for everything they need: "<name> <version-rel> <package file name> <depends>...", with -m also
# "| <makedepends>..." (followed too); "<name> ?" without a working recipe. -p: prebuilt packages
# are going in: what the pool's signed list says they need (its Mesa is built for every GPU: more
# than the recipe says on this machine)
pkg_depends() {
    local m= pre= asked= pool= p l v f d first seen=" "
    first=$(_step_one)
    [ -z "$first" ] || echo "$STEP_ONE" >&2
    case "${1:-}" in
        -m) m=1; shift ;;
        -p) shift; pre=1 ;;
    esac
    while [ $# -gt 0 ]; do
        p=$1; shift
        case "$seen" in *" $p "*) continue ;; esac
        seen="$seen$p "
        if l=$(load_recipe "$p" > /dev/null 2>&1
               if [ -n "$m" ] && [ -n "$split_from" ]; then   # to compile it: what that build needs
                   makedepends=$(load_recipe "$split_from" > /dev/null 2>&1
                                 for l in $depends $makedepends; do [ "$l" = "$p" ] || echo "$l"; done)
               fi
               echo "$version-$rel ${PKGFILE##*/}" $depends ${m:+"|" $makedepends}); then
            if [ -n "$pre" ]; then
                # the pool is asked once, and only about what is not here (the install medium) and may be
                # there: without a network that takes minutes
                f=${l#* }; f=${f%% *}
                case "$f" in alpine-*) ;; *)
                    if [ ! -f "${CIG_PKG_MIRROR:-/var/empty}/$f" ]; then
                        [ -n "$asked" ] || { asked=1; ! pool_index || pool=1; }
                        if [ -n "$pool" ] && d=$(pool_depends "$f"); then l=$(echo ${l%% *} $f $d); fi
                    fi ;;
                esac
            fi
            v=$(_held_back "$p" "$first"); [ -z "$v" ] || l="$v ${l#* }"
            echo "$p $l"
            set -- "$@" $(set -- $l; shift 2; for l in "$@"; do [ "$l" = "|" ] || echo "$l"; done)
        else
            echo "$p ?"
        fi
    done
}

pkg_list() { "$SMOKE" list; }

# ---------------- upstream releases ----------------
# A release version: numbers with dots (or underscores in tags), optionally one letter or
# an OpenSSH-style pN at the end. Anything else (rc, alpha, beta, pre, dev) is not stable.
VER_RE='[0-9]+([._][0-9]+)*(p[0-9]+|[a-z])?'

# git_repo_of <source url>: the git repository of a source on a git host, if it can be told
git_repo_of() {
    case "$1" in
        https://github.com/*|https://codeberg.org/*|https://gitlab.com/*)
            echo "$1" | sed -E 's#^(https://[^/]+/[^/]+/[^/]+).*#\1.git#' ;;
        https://gitlab.freedesktop.org/*/-/*)
            echo "${1%%/-/*}.git" ;;
        https://git.sr.ht/*)
            echo "$1" | sed -E 's#^(https://git.sr.ht/[^/]+/[^/]+).*#\1#' ;;
    esac
}

# versions_git <repo> <current>: stable versions from the repository's tags. Tags carry
# prefixes and suffixes (v1.2, libnl3_11_0, pcre2-10.49, json-c-0.19-20260627): they are
# learnt from the tag of the current release, so other tag series in the repository are
# ignored. Underscores and dashes between numbers count as dots.
versions_git() {
    local repo=$1 cur=$2 tags t pre="" suf="" sre="" word="" re v found=0
    tags=$(git ls-remote --tags --refs "$repo" 2>/dev/null | sed 's#.*refs/tags/##') || return 0
    # a release suffix word the current version carries (6.18.54.hardened1 <- v6.18.54-hardened1)
    if [[ "$cur" =~ \.([a-z]+)[0-9]+$ ]]; then word=${BASH_REMATCH[1]}; fi
    re="^$VER_RE${word:+([.]$word[0-9]+)?}\$"
    while read -r t; do   # the current release's tag: its version written with . _ or -
        v=$t
        for sep in . _ -; do
            local c=${cur//./$sep}; [ -z "$word" ] || c=${c%$sep$word*}-$word${cur##*$word}
            if [[ "$t" == *"$c"* ]]; then
                pre=${t%%"$c"*}; suf=${t#*"$c"}
                # not part of a longer version: 1.4 is not the tail of v1.1.4 nor the head of v1.4.1
                if [[ "$pre" =~ (^|[^0-9])$ ]] && [[ ! "$pre" =~ [0-9][$sep]$ ]] \
                   && [[ ! "$suf" =~ ^[$sep]?[0-9] ]]; then found=1; break 2; fi
                pre= suf=
            fi
        done
    done <<< "$tags"
    sre=$(printf '%s' "$suf" | sed 's/[0-9]/[0-9]/g')
    while read -r t; do
        [ -n "$t" ] || continue
        if [ $found = 1 ]; then
            [[ "$t" == "$pre"* ]] || continue
            v=${t#"$pre"}
            if [ -n "$suf" ]; then [[ "$v" =~ ^(.*)$sre$ ]] || continue; v=${BASH_REMATCH[1]}; fi
        else
            v=${t#"${t%%[0-9]*}"}
        fi
        [ -z "$word" ] || v=${v//-$word/.$word}
        v=${v//_/.}; v=${v//-/.}
        if [[ "$v" =~ $re ]]; then echo "$v"; fi
    done <<< "$tags"
    return 0
}

# versions_pypi <source url>: the newest release of a Python package on PyPI
versions_pypi() {
    local n; n=${1##*/}; n=${n%-[0-9]*}
    curl -fsL --proto '=https' --tlsv1.2 --max-time 20 "https://pypi.org/pypi/$n/json" 2>/dev/null \
        | grep -oE '"version": ?"[^"]+"' | head -1 | sed -E 's/.*"([^"]+)"$/\1/'
}

# versions_list <page> <file name> <current>: stable versions named on a download page or
# directory listing. If a directory in the path carries the version (python/3.13.5/), the
# parent directory is listed instead. Only for finding versions: downloads still come from
# the recipe's source and are verified as always, so a GNU mirror may answer when
# ftp.gnu.org is slow.
versions_list() {
    local page=$1 base=$2 cur=$3 pre suf m re html
    if [[ "${page%/*}" == *"$cur"* ]] && [ "$page" != "${upstream:-}" ]; then
        base=${page%%"$cur"*}; base='"'${base##*/}"$cur"; suf=${page#*"$cur"}; base=$base${suf%%/*}/
        page=${page%%"$cur"*}; page=${page%/*}/
    elif [ "$page" != "${upstream:-}" ]; then
        page=${page%/*}/
    fi
    pre=${base%%"$cur"*}; suf=${base#*"$cur"}
    re=$(printf '%s' "$pre" | sed 's/[].[\*^$+?(){}|]/\\&/g')"$VER_RE"$(printf '%s' "$suf" | sed 's/[].[\*^$+?(){}|]/\\&/g')
    html=$(curl -fsL --proto '=https' --tlsv1.2 --max-time 20 "$page" 2>/dev/null) || html=
    if [ -z "$html" ] && [[ "$page" == https://ftp.gnu.org/gnu/* ]]; then
        html=$(curl -fsL --proto '=https' --tlsv1.2 --max-time 30 "https://mirrors.kernel.org/gnu/${page#https://ftp.gnu.org/gnu/}" 2>/dev/null) || html=
    fi
    while read -r m; do
        m=${m#"$pre"}; echo "${m%"$suf"}"
    done < <(printf '%s' "$html" | grep -oE "$re" | sort -u)
}

# ver_sort: version lines, oldest first, the same with GNU and BusyBox (their sort -V differ:
# BusyBox put 6.18.hardened1 after 6.18.54.hardened1). Numbers compare as numbers and sort
# above words, so the base release v6.18-hardened1 is older than 6.18.54.hardened1.
# Padded as text, never with %d: BusyBox awk has 32 bits there, and an update's date
# (202701012047) became a negative number: systems without gawk refused every update.
ver_sort() {
    awk '{ k = ""; s = $0
           while (s != "") {
               if (match(s, /^[0-9]+/)) { n = substr(s, 1, RLENGTH); sub(/^0+/, "", n); k = k "1" sprintf("%20s", n) }
               else if (match(s, /^[a-z]+/)) k = k "0" substr(s, 1, RLENGTH)
               else { k = k substr(s, 1, 1); RLENGTH = 1 }
               s = substr(s, RLENGTH + 1)
           }
           print k "\t" $0 }' | LC_ALL=C sort | cut -f2
}

# pkg_latest <pkg>: "<name> <recipe version> <newest upstream> <how>"; how = current, update,
# unknown (nothing found: set upstream= in the recipe: a git repository, or a page that names
# the release files). track=X limits it to the X series, stable=<ERE> to versions that match;
# a recipe may define upstream_version() to print the candidates itself.
pkg_latest() {
    local e url repo cand best
    load_recipe "$1"
    [ -z "$split_from" ] || { echo "$name $version $version current"; return; }   # $split_from is looked up itself
    # Alpine's: compared with Alpine's index instead, all at once (alpine_refresh); hundreds with a desktop program
    [ -z "$alpine_sum" ] || { echo "$name $version $version current"; return; }
    e=$(echo $source | cut -d' ' -f1); url=$(src_url "$e")
    case "${upstream:-}" in
        *.git|https://git.sr.ht/*) repo=$upstream ;;
        "") repo=$(git_repo_of "$url") ;;
        *) repo=; url=$upstream ;;
    esac
    if declare -F upstream_version >/dev/null; then cand=$(upstream_version)
    elif [ -n "$repo" ]; then cand=$(versions_git "$repo" "$version")
    elif [[ "$url" == https://files.pythonhosted.org/* ]]; then cand=$(versions_pypi "$url")
    else cand=$(versions_list "$url" "$(src_name "$e")" "$version"); fi
    if [ -n "${track:-}" ]; then
        cand=$(echo "$cand" | grep -E "^${track//./\\.}([.]|$)" || true)
    fi
    if [ -n "${stable:-}" ]; then cand=$(echo "$cand" | grep -E "$stable" || true); fi
    # dated snapshot tags (20021030) are not releases: the first number may not be much longer
    local n=${version%%[!0-9]*}; n=$(( ${#n} > 3 ? ${#n} : 3 ))
    cand=$(echo "$cand" | grep -E "^[0-9]{1,$n}([.]|[a-z]|p|\$)" || true)
    best=$( (echo "$cand"; echo "$version") | grep -v '^$' | ver_sort | tail -1)
    if [ -z "$cand" ]; then echo "$name $version ? unknown"
    elif [ "$best" = "$version" ]; then echo "$name $version $version current"
    else echo "$name $version $best update"; fi
}
