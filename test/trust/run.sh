#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# run.sh - what cigbuild must refuse: tampered, unsigned, wrongly signed and older sources,
# packages, pool indexes and cig releases. Offline, with throwaway keys in a temporary folder
# (never the real ones); needs gpg, gpgv.
set -uo pipefail
REPO=$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
export GNUPGHOME=$T/gnupg CIG_VAR=$T/var CIG_REPO=$T/cig
mkdir -m 700 "$GNUPGHOME"; mkdir -p "$CIG_REPO"/{packages/hello,keys} "$T"/{pool,rel,src} "$CIG_VAR"
cp -r "$REPO/cigbuild" "$REPO/lib" "$CIG_REPO/"
printf '#!/bin/sh\nexit 1\n' > "$CIG_REPO/smoke"; chmod +x "$CIG_REPO/smoke"
echo 5.0.0 > "$CIG_REPO/VERSION"
key() { gpg --batch --quiet --passphrase '' --quick-gen-key "$1" ed25519 sign never 2>/dev/null
        gpg --with-colons --list-keys "$1" | awk -F: '$1 == "fpr" { print $10; exit }'; }
GOOD=$(key good@test) EVIL=$(key evil@test)
gpg --export "$GOOD" > "$CIG_REPO/keys/$GOOD.gpg"; echo "$GOOD" > "$CIG_REPO/release-key"
sign() { gpg --batch --quiet --yes --local-user "$1" --detach-sign --output "$3" "$2"; }   # <key> <file> <sig>
n=0 bad=0
# t accept|<text a refusal must print> <what> <command>...: any other failure is a failed test
t() { local want=$1 what=$2 rc res=FAIL; shift 2; n=$((n + 1)); "$@" > "$T/out" 2>&1 < /dev/null; rc=$?
      if [ "$want" = accept ]; then [ $rc != 0 ] || res=ok
      elif [ $rc = 1 ] && grep -q -- "$want" "$T/out"; then res=ok; fi
      if [ $res = ok ]; then echo "ok   $([ "$want" = accept ] && echo accepted || echo refused): $what"
      else echo "FAIL $what (exit $rc, wanted: $want)"; sed 's/^/     | /' "$T/out" | tail -4; bad=$((bad + 1)); fi; }
cb() { "$CIG_REPO/cigbuild" "$@"; }

# ---- the package pool
export CIG_PKG_MIRROR=$T/none CIG_POOL_DIR=$T/pool
F=hello-1-1.tar.gz
recipe() { printf 'name=hello\nversion=1\nstyle=custom\nlicense=MIT\nsource="%s"\nsignature="%s"\nsha256="%s"\nkeys="%s"\n' "$@" > "$CIG_REPO/packages/hello/recipe"; }
recipe "" "" "" ""
pool() {   # pool <date> <signing key>
    echo "package" > "$T/pool/$F"
    { echo "date $1"; echo "$F $(sha256sum "$T/pool/$F" | cut -d' ' -f1) hello 1"; } > "$T/pool/INDEX"
    sign "$2" "$T/pool/INDEX" "$T/pool/INDEX.sig"; }
fresh() { rm -rf "$CIG_VAR/pkgs" "$CIG_VAR/sources"; mkdir -p "$CIG_VAR"/{pkgs,sources,build,logs}; }
got() { cb prebuilt hello; [ -f "$CIG_VAR/pkgs/$F" ] || return 1; }
new_pool() { fresh; rm -rf "$CIG_VAR/pool"; }
aged() { fresh; touch -d '1 hour ago' "$CIG_VAR/pool/INDEX"; }   # the kept index is looked at again
new_pool; pool 1000 "$GOOD"; t accept "a package the signed index lists" got
new_pool; pool 1000 "$EVIL"; t "INDEX DID NOT VERIFY" "an index signed by another key" got
new_pool; pool 1000 "$GOOD"; sed -i 's/^date 1000/date 1001/' "$T/pool/INDEX"; t "INDEX DID NOT VERIFY" "an index changed after signing" got
new_pool; pool 1000 "$GOOD"; rm "$T/pool/INDEX.sig"; t "cannot be reached" "an index without a signature" got
new_pool; pool 1000 "$GOOD"; : > "$T/pool/INDEX.sig"; t "INDEX DID NOT VERIFY" "an index with an empty signature" got
new_pool; pool 1000 "$GOOD"; echo changed > "$T/pool/$F"; t "does not match its SHA256 in the signed index" "a package that is not the one in the index" got
new_pool; pool 1000 "$GOOD"; got > /dev/null 2>&1; pool 999 "$GOOD"; aged; t "offers an older index" "an older index, validly signed (replay)" cb pool
new_pool; pool 1000 "$GOOD"; mv "$CIG_REPO/release-key" "$T/rk"; t "nothing can be checked against cig's release key" "a pool when cig has no release key" got; mv "$T/rk" "$CIG_REPO/release-key"

# ---- cig's own releases
export CIG_SYNC_DIR=$T/rel
rel() {   # rel <version> <signing key> [<folder>]
    rm -rf "$T/x"; mkdir -p "$T/x/${3:-cig-$1}/packages"; echo "$1" > "$T/x/${3:-cig-$1}/VERSION"
    tar -C "$T/x" -czf "$T/rel/cig-release.tar.gz" "${3:-cig-$1}"
    sign "$2" "$T/rel/cig-release.tar.gz" "$T/rel/cig-release.tar.gz.sig"; }
rel 5.0.1 "$GOOD"; t accept "a newer release" cb sync --check
rel 5.0.1 "$EVIL"; t "RELEASE DID NOT VERIFY" "a release signed by another key" cb sync --check
rel 5.0.1 "$GOOD"; cp "$T/rel/cig-release.tar.gz.sig" "$T/old.sig"; rel 5.0.2 "$GOOD"; cp "$T/old.sig" "$T/rel/cig-release.tar.gz.sig"
t "RELEASE DID NOT VERIFY" "a release with another release's signature" cb sync --check
rel 4.9.9 "$GOOD"; t "is older than the installed" "an older release, validly signed (replay)" cb sync --check
rel 5.0.1 "$GOOD" other; t "archive is malformed" "a release whose folder is not its version" cb sync --check

# an update of the same version, in one file, as it is downloaded
up() {   # up <version> <update> <signing key>
    rel "$1" "$3"; printf '%s\n' "$2" > "$T/x/cig-$1/UPDATE"; tar -C "$T/x" -czf "$T/rel/cig-release.tar.gz" "cig-$1"
    sign "$3" "$T/rel/cig-release.tar.gz" "$T/rel/cig-release.tar.gz.sig"
    tar -C "$T/rel" -cf "$T/rel/cig-update.tar" cig-release.tar.gz cig-release.tar.gz.sig; rm "$T/rel"/cig-release.*; }
said() { grep -q -- "$1" "$T/out" || { echo "FAIL it does not say: $1"; bad=$((bad + 1)); }; n=$((n + 1)); }
up 5.0.0 202701021505 "$GOOD"; t accept "an update of the same version" cb sync --check; said "5.0.0 -> 5.0.0 (update of 2027-01-02 15:05 UTC)"
up 5.0.0 202701021505 "$EVIL"; t "RELEASE DID NOT VERIFY" "an update signed by another key" cb sync --check
up 5.0.0 "1; id" "$GOOD"; t "archive is malformed" "an update whose number is none" cb sync --check
echo junk > "$T/rel/cig-update.tar"; cb sync --check > "$T/out" 2>&1; [ $? = 2 ] && said "cannot be reached"
echo 202701021505 > "$CIG_REPO/UPDATE"
up 5.0.0 202701021505 "$GOOD"; t accept "the update that is installed" cb sync --check; said "nothing newer"
up 5.0.0 202701021504 "$GOOD"; t "is older than the installed" "an older update, validly signed (replay)" cb sync --check
rm "$T/rel"/*; rel 5.0.0 "$GOOD"; t "is older than the installed" "the version as it was released, after an update" cb sync --check
up 4.9.9 202801010000 "$GOOD"; t "is older than the installed" "a later update of an older version" cb sync --check
rm "$T/rel"/*; rel 5.0.1 "$GOOD"; t accept "the next version, after an update" cb sync --check
rm "$CIG_REPO/UPDATE"
# BusyBox awk has 32 bits for %d, an update's date needs more: without gawk 0.7.0 refused every update. The host's GNU
# awk does not show it, so look at the code
no_32_bits() ( . "$CIG_REPO/lib/common.sh"; ! declare -f ver_sort | grep -E '%[0-9]*[di]' )
t accept "versions are sorted without awk's 32 bit numbers" no_32_bits

# ---- upstream sources
export CIG_SOURCE_MIRROR=$T/src
U=https://github.com/x/y/hello.tar.gz
echo source > "$T/src/hello.tar.gz"; H=$(sha256sum "$T/src/hello.tar.gz" | cut -d' ' -f1)
sign "$GOOD" "$T/src/hello.tar.gz" "$T/src/hello.tar.gz.sig"
Z=0000000000000000000000000000000000000000000000000000000000000000
fresh; recipe $U $U.sig "$H" "$GOOD"; t accept "a pinned source with its key's signature" cb fetch hello
fresh; recipe $U - $Z ""; t "CHECKSUM MISMATCH" "a source that is not the pinned one" cb fetch hello
# a file kept from the version before under the same name; "the network" is a curl that copies $T/net
online() ( curl() { while [ $# -gt 1 ]; do [ "$1" != -o ] || o=$2; shift; done; cp "$NET" "$o" || return 22; }
           export -f curl; export NET=$T/net; cb "$@" )
echo newer > "$T/net"; N=$(sha256sum "$T/net" | cut -d' ' -f1)
fresh; recipe $U - "$N" ""; t accept "the pinned source, while an older one of that name is kept" online fetch hello
fresh; recipe $U - $Z ""; t "CHECKSUM MISMATCH" "a source that is neither when kept nor when downloaded the pinned one" online fetch hello
pinned() { CIG_SOURCE_MIRROR= online pin hello && grep "$N" "$CIG_REPO/packages/hello/recipe"; }
fresh; cp "$T/src/hello.tar.gz" "$CIG_VAR/sources/"; recipe $U - "" ""; t accept "pin: the unsigned source as it is there now, not the kept one" pinned
fresh; recipe $U $U.sig "" "$GOOD"; t "signed but not pinned" "a signed source without a pin" cb fetch hello
fresh; recipe $U $U.sig - "$GOOD"; t "signed but not pinned" 'a signed source with "-" for its pin' cb fetch hello
sign "$EVIL" "$T/src/hello.tar.gz" "$T/src/hello.tar.gz.sig"
fresh; recipe $U $U.sig "$H" "$GOOD"; t "no valid signature on" "a pinned source signed by another key" cb fetch hello
echo other > "$T/other"; sign "$GOOD" "$T/other" "$T/src/hello.tar.gz.sig"
fresh; t "no valid signature on" "a pinned source with the signature of another file" cb fetch hello
fresh; recipe http://github.com/x/y/no.tar.gz - "$H" ""; t "not an HTTPS URL" "a source over plain HTTP" cb fetch hello
fresh; recipe https://github.com:x@evil.example/no.tar.gz - "$H" ""; t "not a plain host name" "a host hidden behind a user name" cb fetch hello
fresh; recipe https://sourceforge.net/no.tar.gz - "$H" ""; t "is not an allowed source host" "a host that is not on the list" cb fetch hello

# what gpg says is searched to its end: a long output once hid a bad signature from cigbuild pin
gpg_says() { printf '%s\n' "$1" '[GNUPG:] VALIDSIG x x'; seq 20000; }
checked() ( set -euo pipefail; . "$CIG_REPO/lib/common.sh"; gpg_check hello gpg_says "$1"; echo "$SIGNER" )
t "BAD SIGNATURE on hello" "a bad signature beside a valid one, in a long output" checked '[GNUPG:] BADSIG x x'
t accept "a valid signature in a long output" checked '[GNUPG:] GOODSIG x x'

echo "$((n - bad)) of $n passed"
gpgconf --kill all 2>/dev/null
[ $bad = 0 ]
