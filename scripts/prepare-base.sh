#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# prepare-base.sh - run on VOID (not in the chroot), as your normal user.
#
# What the chroot does not have yet is copied in: sinit (src/sinit) and build-base.sh, into /mnt/cig/sources.

set -euo pipefail

SYS=/mnt/cig
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO=$(cd "$HERE/.." && pwd)

die() { echo "!! $*" >&2; exit 1; }

[ "$(id -u)" -ne 0 ] || die "run as your normal user"
mountpoint -q "$SYS" || die "$SYS is not mounted"
[ -f "$SYS/etc/.handed-to-root" ] || die "enter the chroot once first (enter-chroot.sh)"
[ -f "$HERE/build-base.sh" ] || die "build-base.sh must be next to this script"

echo "==> copying into $SYS/sources (sudo)"
sudo rm -rf "$SYS/sources/sinit"
sudo mkdir -p "$SYS/sources/sinit"
sudo install -m 644 "$REPO/src/sinit/Makefile" "$REPO/src/sinit/sinit.c" "$SYS/sources/sinit/"
sudo install -m 755 "$HERE/build-base.sh" "$SYS/sources/build-base.sh"

echo
echo "==> ready. Now:"
echo "    sudo $HERE/enter-chroot.sh"
echo "    bash /sources/build-base.sh"
