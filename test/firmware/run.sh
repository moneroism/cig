#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# run.sh - the linux-firmware recipe's selection, with a small archive made here: all firmware
# (the install medium), the installer's selection from that medium, and the selection from
# the archive. GitHub issue #3: Intel WiFi files are links in linux-firmware, and iwlwifi
# names newer versions than exist; neither reached an installed system.
set -euo pipefail
export CIG_REPO; CIG_REPO=$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)
PKGDIR=$CIG_REPO/packages/linux-firmware
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
fails=0
ok() { if "$@"; then :; else echo "FAIL: $*"; fails=1; fi; }
no() { if "$@"; then echo "FAIL (should not be): $*"; fails=1; fi; }

# no zstd here (a build host): one that stores without compressing, enough for these files
if ! command -v zstd >/dev/null; then
    mkdir "$t/bin"
    printf '#!/bin/sh\ncase $1 in -dqc) cat ;; -q) cp "$2" "$4" ;; esac\n' > "$t/bin/zstd"
    chmod 755 "$t/bin/zstd"
    PATH=$t/bin:$PATH
fi

# the archive: links as WHENCE has them, and a copy-firmware.sh that makes them
version=$(sed -n 's/^version=//p' "$PKGDIR/recipe")
src=$t/src/linux-firmware-$version
mkdir -p "$src/intel/iwlwifi" "$src/rtw88" "$t/var/sources"
for f in cc-a0-77 ty-a0-gf-a0-86 ty-a0-gf-a0-89 6000-4 bz-b0-fm-c0-100 bz-b0-fm-c0-101 bz-b0-fm-c0-c106; do
    echo "iwl $f" > "$src/intel/iwlwifi/iwlwifi-$f.ucode"
done
echo pnvm > "$src/intel/iwlwifi/iwlwifi-ty-a0-gf-a0.pnvm"
echo rtw > "$src/rtw88/rtw8821c_fw.bin"
{
    echo "Driver: iwlwifi - Intel WiFi"
    for f in "$src"/intel/iwlwifi/*; do
        f=${f##*/}
        echo "File: intel/iwlwifi/$f"
        echo "Link: $f -> intel/iwlwifi/$f"
    done
    echo "Licence: Redistributable. See LICENCE.iwlwifi_firmware for details"
    echo "--------------------------------------------------------------------------"
    echo "Driver: rtw88 - Realtek"
    echo "File: rtw88/rtw8821c_fw.bin"
    echo "Licence: Redistributable."
} > "$src/WHENCE"
cat > "$src/copy-firmware.sh" <<'EOS'
while [ $# -gt 1 ]; do shift; done
cd "$(dirname "$0")"
for f in intel/iwlwifi/* rtw88/*; do
    mkdir -p "$1/${f%/*}"; zstd -q "$f" -o "$1/$f.zst"
    case $f in intel/iwlwifi/*) ln -s "$f.zst" "$1/${f##*/}.zst" ;; esac
done
EOS
tar -C "$t/src" -cJf "$t/var/sources/linux-firmware-$version.tar.xz" "linux-firmware-$version"

# build <name> [VAR=value...]: the recipe's build and install in a shell of its own
build() {
    local n=$1; shift
    mkdir -p "$t/$n/work" "$t/$n/dest"
    ( for v; do export "${v?}"; done
      export CIG_VAR=$t/var WORK=$t/$n/work DEST=$t/$n/dest
      . "$PKGDIR/recipe"
      _treeinfo=$t/medium/dest/usr/share/cig
      do_build; do_install ) > "$t/$n.log" 2>&1 || { cat "$t/$n.log"; echo "FAIL: build $n"; exit 1; }
}

build medium CIG_FIRMWARE=all
list=$t/medium/dest/usr/share/cig/firmware.list
ok grep -qxF iwlwifi-cc-a0-77.ucode "$list"
ok grep -qxF intel/iwlwifi/iwlwifi-cc-a0-77.ucode "$list"
ok grep -q '^iwlwifi-cc-a0-77.ucode	non-free' "$t/medium/dest/usr/share/cig/firmware.licenses"

# what drivers ask for: a link, versions newer than any shipped one, a plain file, and
# files that are not linux-firmware's (wireless-regdb's, another package)
cat > "$t/list" <<'EOS'
iwlwifi-cc-a0-77.ucode
iwlwifi-ty-a0-gf-a0-100.ucode
iwlwifi-ty-a0-gf-a0.pnvm
iwlwifi-6000-6.ucode
iwlwifi-bz-b0-fm-c0-c99.ucode
rtw88/rtw8821c_fw.bin
regulatory.db
EOS
echo db > "$t/medium/dest/usr/lib/firmware/regulatory.db"
build installed CIG_FIRMWARE_LIST="$t/list" CIG_FIRMWARE_TREE="$t/medium/dest/usr/lib/firmware"
build archive CIG_FIRMWARE_LIST="$t/list"
for n in installed archive; do
    fw=$t/$n/dest/usr/lib/firmware
    for f in cc-a0-77 ty-a0-gf-a0-89 6000-4 bz-b0-fm-c0-101; do
        ok cmp -s "$fw/iwlwifi-$f.ucode" "$src/intel/iwlwifi/iwlwifi-$f.ucode"
    done
    ok cmp -s "$fw/iwlwifi-ty-a0-gf-a0.pnvm" "$src/intel/iwlwifi/iwlwifi-ty-a0-gf-a0.pnvm"
    ok cmp -s "$fw/rtw88/rtw8821c_fw.bin" "$src/rtw88/rtw8821c_fw.bin"
    no test -e "$fw/regulatory.db"
    no test -e "$fw/iwlwifi-ty-a0-gf-a0-86.ucode"
    ok test "$(wc -l < "$t/$n/dest/usr/share/cig/firmware.licenses")" = 6
done
[ $fails = 0 ] && echo "as expected: firmware selection (medium, installer, archive)"
exit $fails
