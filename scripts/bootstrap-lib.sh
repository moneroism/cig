# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# bootstrap-lib.sh - what build-toolchain.sh, build-temp.sh and build-base.sh share (read by them, not run).
# They set SYS, the new system's root: /mnt/cig on the host, empty inside it

REPO="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
SRC="$SYS/sources"
LOGS="$SRC/logs"
STAMPS="$SRC/.stamps"

die()  { echo; echo "!! $*" >&2; exit 1; }
info() { echo "==> $*"; }

# the script again with nothing of the host's environment: none of it leaks into the build
clean_env() {
    [ -z "${CIG_CLEAN_ENV:-}" ] || return 0
    exec env -i CIG_CLEAN_ENV=1 HOME="$HOME" USER="$(id -un)" TERM="${TERM:-xterm}" \
        PATH=/usr/bin:/bin /bin/bash "$0" "$@"
}

# recipe <pkg> <variable>: versions, checksums and signing keys come from the recipes (packages/<name>/recipe,
# keys/), the same record cigbuild builds the final system from
recipe() { CIG_REPO=$REPO bash -c '. "$0/packages/$1/recipe" >/dev/null 2>&1; eval "echo \"\$$2\""' "$REPO" "$1" "$2"; }

need_tools() {   # need_tools <program>...
    local c missing=""
    for c in "$@"; do command -v "$c" >/dev/null || missing="$missing $c"; done
    [ -z "$missing" ] || die "missing host tools:$missing"
}

# run_step <name> <function>: logs to $LOGS/<name>.log, skips if already done
run_step() {
    local name=$1 fn=$2 rc
    if [ -f "$STAMPS/$name" ]; then
        info "$name: already done, skipping"
        return
    fi
    info "$name: started $(date +%H:%M)  (log: $LOGS/$name.log)"
    set +e
    ( set -euo pipefail; "$fn" ) >"$LOGS/$name.log" 2>&1
    rc=$?
    set -e
    if [ "$rc" -ne 0 ]; then
        tail -n 40 "$LOGS/$name.log"
        die "$name failed. Full log: $LOGS/$name.log"
    fi
    touch "$STAMPS/$name"
    info "$name: done $(date +%H:%M)"
}

unpack() {   # unpack <archive> <folder>: a fresh source folder, and into it
    cd "$SRC"; rm -rf "$2"; tar xf "$1"; cd "$2"
}

fetch() {   # fetch <url>: $SRC/<file name>
    local f
    f="$SRC/$(basename "$1")"
    if [ -s "$f" ]; then return; fi
    wget -q --show-progress -O "$f.part" "$1" || { rm -f "$f.part"; die "download failed: $1"; }
    mv "$f.part" "$f"
}

# signed <pkg> <url> <signature's url>: fetched, and signed by a key the recipe names (keys= ->
# keys/<fingerprint>.gpg), no other
signed() {
    local k f=${2##*/} s=${3##*/} ring="$SRC/keys-$1.gpg" gh="$SRC/.gnupg"
    fetch "$2"; fetch "$3"
    mkdir -p "$gh"; chmod 700 "$gh"
    : > "$ring"
    for k in $(recipe "$1" keys); do
        [ -s "$REPO/keys/$k.gpg" ] || die "$1: key $k is not in $REPO/keys"
        cat "$REPO/keys/$k.gpg" >> "$ring"
    done
    [ -s "$ring" ] || die "$1: the recipe lists no keys="
    case "$s" in
        *.tar.sign) xz -dc "$SRC/$f" | gpgv --homedir "$gh" --keyring "$ring" "$SRC/$s" - ;;   # kernel.org signs the uncompressed archive
        *)          gpgv --homedir "$gh" --keyring "$ring" "$SRC/$s" "$SRC/$f" ;;
    esac || die "SIGNATURE CHECK FAILED: $f"
}

# release <pkg> <url> <signature's url>: also exactly the file the recipe pins, not only one signed by its key
release() {
    signed "$@"
    case " $(recipe "$1" sha256 | tr '\n' ' ') " in
        *" $(sha256sum "$SRC/${2##*/}" | cut -d' ' -f1) "*) ;;
        *) die "${2##*/} is not the file the recipe of $1 pins (sha256)" ;;
    esac
}
