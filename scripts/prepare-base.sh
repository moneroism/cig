#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# prepare-base.sh - run on VOID (not in the chroot), as your normal user.
#
# The chroot has no network, so anything new is fetched here and copied in: sinit, the release that
# its recipe pins, and build-base.sh, into /mnt/cig/sources.

set -euo pipefail

SYS=/mnt/cig
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO=$(cd "$HERE/.." && pwd)

die() { echo "!! $*" >&2; exit 1; }

[ "$(id -u)" -ne 0 ] || die "run as your normal user"
mountpoint -q "$SYS" || die "$SYS is not mounted"
[ -f "$SYS/etc/.handed-to-root" ] || die "enter the chroot once first (enter-chroot.sh)"
[ -f "$HERE/build-base.sh" ] || die "build-base.sh must be next to this script"

V=${CIG_VAR:-$HOME/.cache/cig}
CIG_VAR=$V "$REPO/cigbuild" fetch sinit   # checks it against the recipe's sha256
TAG=$(sed -n 's/^version=/v/p' "$REPO/packages/sinit/recipe")

echo "==> copying into $SYS/sources (sudo)"
sudo rm -rf "$SYS/sources/sinit"
sudo mkdir -p "$SYS/sources/sinit"
sudo tar -xzf "$V/sources/sinit-${TAG#v}.tar.gz" -C "$SYS/sources/sinit" --strip-components=1 --no-same-owner
sudo install -m 755 "$HERE/build-base.sh" "$SYS/sources/build-base.sh"

if ! sudo grep -q '^SINIT_TAG=' "$SYS/sources/VERSIONS"; then
    echo "SINIT_TAG=$TAG" | sudo tee -a "$SYS/sources/VERSIONS" >/dev/null
fi

echo
echo "==> ready. Now:"
echo "    sudo $HERE/enter-chroot.sh"
echo "    bash /sources/build-base.sh"
