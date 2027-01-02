#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# build-media.sh - the install medium: a hybrid ISO (cig-<version>.iso) that boots through
# UEFI from CD/DVD and from a USB stick it was written to (dd). Run inside cig as root (the
# dev chroot), after building xorriso, the medium's initramfs and kernel, and the firmware:
#
#   smoke add -c -y xorriso dosfstools
#   /cig/scripts/build-initramfs.sh /cig/media-build/initramfs
#   CIG_VAR=/cig/media-build CIG_SOURCE_MIRROR=/var/cig/sources CIG_KERNEL_PROFILE=generic \
#       CIG_KERNEL_INITRAMFS=/cig/media-build/initramfs \
#       CIG_KERNEL_CMDLINE_EXTRA="console=ttyS0,115200 console=tty0" cigbuild build linux
#   CIG_VAR=/cig/media-build CIG_SOURCE_MIRROR=/var/cig/sources CIG_FIRMWARE=all \
#       cigbuild build linux-firmware       (zstd-compressed: the live system's firmware, and
#                                            the installer copies a machine's files from it)
#   CIG_VAR=/cig/media-build/generic CIG_SOURCE_MIRROR=/var/cig/sources CIG_KERNEL_PROFILE=generic \
#       cigbuild build linux       (the installer's "generic kernel": all drivers, root by name)
#   /cig/scripts/build-media.sh [output.iso]      (default: the repository, cig-<version>.iso)
#
# The ISO: the live system as ISO 9660 with Rock Ridge (read-only; the volume label
# CIG_<version> is what the initramfs looks for), and an EFI system partition image with the
# medium's kernel as EFI/BOOT/BOOTX64.EFI, used for El Torito (CD/DVD) and appended as a GPT
# partition (USB stick). The kernel's built-in initramfs (scripts/initramfs/init) finds the
# ISO by its label, mounts it and starts the live system. The medium checks itself (src/medium):
# a hash tree over the live system lies in a partition of its own, its root hash beside the kernel.
# The live system (cig-live) keeps the medium read-only and works in RAM. It is a netinstall
# medium: the installer fetches prebuilt packages from cig's package pool (lib/pool.sh,
# scripts/publish-packages.sh) and sources from their upstreams; the medium carries only the
# generic install kernel and the package sizes for the installer. Logins: root and cig, both with
# the password ciglinux (only at the keyboard: nothing on the live system listens on the network).
# CIG_MEDIA_PACKAGES=yes: a test image before the release, whose packages are not in the pool yet:
# it carries them (all but the largest build tools), and installs without a network.
# The live system starts only the logins and seatd, whatever the dev system has switched on.

set -euo pipefail
umask 022

REPO="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
VERSION=$(cat "$REPO/VERSION")
OUT=${1:-$REPO/cig-$VERSION.iso}
LABEL="CIG_${VERSION//./_}"       # the ISO's volume label: the medium's kernel gets it from medium.cpio
DEV_VAR=/var/cig                  # the dev system: its packages and sources
# media kernel, firmware, the media's own builds and the staging folder: several GB, so by
# default in the repository (the host's disk in the dev chroot; git-ignored), not in the image
MEDIA_VAR=${CIG_MEDIA_VAR:-$REPO/media-build}
STAGE=$MEDIA_VAR/stage            # the live system, before it becomes a filesystem
ESP_MB=30       # El Torito records the boot image size in 512-byte sectors (16 bits): at most 32 MiB
CIGBUILD="$REPO/cigbuild"
# the C smoke (cig-tools) with this repository's recipes; file names may contain spaces
SMOKE="${SMOKE:-/usr/share/cig/smoke}"
export CIG_REPO=$REPO CIGBUILD

die()  { echo "!! build-media: $*" >&2; exit 1; }
step() { echo "==> $*"; }

[ "$(id -u)" -eq 0 ] || die "run as root (inside the dev chroot)"
for c in xorriso mkfs.fat losetup chpasswd adduser; do
    command -v "$c" >/dev/null || die "missing tool: $c"
done
for p in linux linux-firmware; do
    f=$(CIG_VAR=$MEDIA_VAR "$CIGBUILD" pkgfile "$p")
    [ -f "$f" ] || die "no media $p package ($f): build it first (see the top of this script)"
done
# the live firmware must be the compressed build (an older all-firmware package is 2 GiB);
# grep -c reads the whole list: grep -q would stop tar with SIGPIPE, a failure under pipefail
zst=$(tar -tzf "$(CIG_VAR=$MEDIA_VAR "$CIGBUILD" pkgfile linux-firmware)" | grep -c '\.zst$' || true)
[ "${zst:-0}" -gt 0 ] || die "the media firmware package is not zstd-compressed: delete it and build it again (see the top)"

# the generic install kernel (root=PARTLABEL=cig-root): the all-drivers one from the media
# build if there is one, otherwise the dev system's test kernel
generic=
for g in "$MEDIA_VAR/generic" "$DEV_VAR/generic"; do
    ls "$g"/pkgs/linux-[0-9]*.tar.gz >/dev/null 2>&1 || continue   # a folder without a kernel does not count
    # the installer takes it only when it is the recipe's version-rel: an older one would leave
    # the medium without its generic kernel (linux rel 2 did, 2026-10-16)
    [ -f "$(CIG_VAR=$g "$CIGBUILD" pkgfile linux)" ] \
        || die "the generic install kernel in $g is older than the linux recipe; build it first:
    CIG_VAR=$g CIG_SOURCE_MIRROR=$DEV_VAR/sources CIG_KERNEL_PROFILE=generic $CIGBUILD build linux"
    generic=$g
    break
done
[ -n "$generic" ] || die "no generic install kernel (the installer's \"generic kernel\" option); build it first:
    CIG_VAR=$MEDIA_VAR/generic CIG_SOURCE_MIRROR=$DEV_VAR/sources CIG_KERNEL_PROFILE=generic $CIGBUILD build linux"

# the installer's prebuilt packages must match the recipes: a component (group=), or any
# package built before, whose current version-rel has no package is built now (smoke
# update only rebuilds what the dev system has installed; fastfetch was missed once)
stale=
for r in "$REPO"/packages/*/recipe; do
    p=${r%/recipe}; p=${p##*/}
    case " cig-base cig-tools cig-installer cig-live cig-check pixel clock " in *" $p "*) continue ;; esac
    ! grep -q '^ondevice=' "$r" || continue   # made on each computer, and some cig may not pass on (b43-firmware)
    if ! grep -q '^group=' "$r" && ! ls "$DEV_VAR/pkgs/$p"-[0-9]*.tar.gz >/dev/null 2>&1; then continue; fi
    [ -f "$("$CIGBUILD" pkgfile "$p")" ] || stale="$stale $p"
done
if [ -n "$stale" ]; then
    step "Building prebuilt packages that are missing or older than their recipe:$stale"
    for p in $stale; do "$CIGBUILD" build "$p"; done
fi

cleanup() {
    for m in boot dev/pts dev proc sys run; do
        mountpoint -q "$STAGE/$m" 2>/dev/null && umount "$STAGE/$m" || true
    done
}
trap cleanup EXIT
# before the tree is deleted or packed: rm would go on into /dev, the ISO would get what is mounted
unmounted() { cleanup; ! grep " $STAGE/" /proc/mounts >&2 || die "still mounted (above): umount these, then again"; }

# ---- the live system ----
step "Live system in $STAGE"
unmounted
rm -rf "$STAGE" "$MEDIA_VAR/esp.img"
mkdir -p "$STAGE"/{usr/bin,usr/lib,usr/sbin,etc/cig,var/log,var/tmp,var/cig,dev,proc,sys,run,tmp,root,home,boot,mnt}
ln -s usr/bin "$STAGE/bin"; ln -s usr/lib "$STAGE/lib"; ln -s usr/sbin "$STAGE/sbin"
chmod 1777 "$STAGE/tmp" "$STAGE/var/tmp"; chmod 0750 "$STAGE/root"
cat > "$STAGE/etc/passwd" <<'EOF'
root:x:0:0:root:/root:/bin/bash
nobody:x:65534:65534:nobody:/:/bin/false
EOF
cat > "$STAGE/etc/group" <<'EOF'
root:x:0:
tty:x:5:
wheel:x:10:
audio:x:11:
video:x:12:
input:x:24:
users:x:100:
nogroup:x:65534:
EOF
printf 'root:!:20000:0:99999:7:::\nnobody:!:20000:0:99999:7:::\n' > "$STAGE/etc/shadow"
chmod 600 "$STAGE/etc/shadow"
echo cig-live > "$STAGE/etc/hostname"
printf '127.0.0.1 localhost cig-live\n::1       localhost cig-live\n' > "$STAGE/etc/hosts"
: > "$STAGE/etc/resolv.conf"
# the root is mounted read-only by the kernel; everything that changes lives in RAM (rc.init)
echo "tmpfs  /tmp  tmpfs  nosuid,nodev,noexec,mode=1777  0  0" > "$STAGE/etc/fstab"
touch "$STAGE/etc/cig/efi-fallback"     # the kernel also goes to EFI/BOOT/BOOTX64.EFI

# the media's own packages: cig-*, built for this version
step "Building the media's cig packages"
# always fresh: they are built from this repository, and their version does not change
# with every edit (an existing package file would otherwise be reused)
REPO_PKGS="cig-base cig-tools cig-installer cig-live cig-check pixel clock"
for p in $REPO_PKGS; do
    rm -f "$(CIG_VAR=$MEDIA_VAR "$CIGBUILD" pkgfile "$p")"
    CIG_VAR=$MEDIA_VAR CIG_SOURCE_MIRROR=$DEV_VAR/sources "$CIGBUILD" build "$p"
done

# every package the installer can install must declare the libraries it links (an
# undeclared one breaks installs with another selection: file/liblzma, mesa/libdisplay-info)
step "Declared dependencies of every package"
set --
for r in "$REPO"/packages/*/recipe; do
    p=${r%/recipe}; p=${p##*/}
    case " linux linux-firmware " in *" $p "*) continue ;; esac
    case " $REPO_PKGS " in
        *" $p "*) f=$(CIG_VAR=$MEDIA_VAR "$CIGBUILD" pkgfile "$p") ;;
        *)        f=$("$CIGBUILD" pkgfile "$p") ;;
    esac
    [ ! -f "$f" ] || set -- "$@" "$f"
done
"$REPO/scripts/check-deps.sh" "$@" || die "packages link libraries they do not declare (above)"

# the base system, the components chosen by default and the GPU drivers, with everything needed
# to compile them (the installer can do that on the device). By the recipes, not by what this
# dev system happens to have installed: Go and kitty came along that way once. Not the clock and
# DNS services: the medium starts none. Kernel and firmware are the media's own builds
step "Installing packages into the live system"
# b43-fwcutter: what the installer makes b43-firmware with (/usr is read-only here: it cannot add it)
set -- build-tools mesa mandoc cig-installer cig-live cig-check b43-fwcutter
for r in "$REPO"/packages/*/recipe; do
    p=${r%/recipe}; p=${p##*/}
    case $p in chrony|unbound) continue ;; esac
    ! grep -q '^group="*base"*\([ #]\|$\)\|^default="*on"*\([ #]\|$\)' "$r" || set -- "$@" "$p"
done
need=$(CIG_PROFILE=generic "$CIGBUILD" depends -m "$@") || die "could not list the live system's packages"
! grep ' ?$' <<< "$need" || die "no working recipe for these (above)"
pkgs=
while read -r p _ f _; do
    case " linux linux-firmware $REPO_PKGS " in *" $p "*) ;; *) [ -f "$DEV_VAR/pkgs/$f" ] || CIG_PROFILE=generic "$CIGBUILD" build "$p" < /dev/null ;; esac
    case $p in linux|linux-firmware) ;; *) pkgs="$pkgs $p" ;; esac
done <<< "$need"
export CIG_VAR=$MEDIA_VAR CIG_PKG_MIRROR=$DEV_VAR/pkgs CIG_SOURCE_MIRROR=$DEV_VAR/sources CIG_POOL_URL=
for p in linux linux-firmware $pkgs; do
    SMOKE_ROOT=$STAGE "$SMOKE" add -p -y "$p" > /dev/null || die "could not install $p"
done
unset CIG_VAR CIG_PKG_MIRROR CIG_SOURCE_MIRROR CIG_POOL_URL

# the ESP: a small FAT image, mounted while the kernel hook deploys the kernel
step "EFI system partition"
truncate -s "${ESP_MB}M" "$MEDIA_VAR/esp.img"
mkfs.fat -F 16 -n ESP "$MEDIA_VAR/esp.img" > /dev/null   # FAT16 (UEFI reads it; dosfstools)
mount -o loop "$MEDIA_VAR/esp.img" "$STAGE/boot"

step "Package setup and live logins"
mount --bind /dev "$STAGE/dev"; mount -t devpts devpts "$STAGE/dev/pts" 2>/dev/null || true
mount -t proc proc "$STAGE/proc"; mount -t sysfs sysfs "$STAGE/sys"; mount -t tmpfs tmpfs "$STAGE/run"
SMOKE_ROOT=$STAGE "$SMOKE" hooks --all
chroot "$STAGE" adduser -D -s /bin/bash -h /home/cig cig
# not input: its members read every key typed on the machine; compositors use seatd
for g in wheel audio video users; do chroot "$STAGE" addgroup cig "$g"; done
printf 'root:ciglinux\ncig:ciglinux\n' | chroot "$STAGE" chpasswd -c sha512 > /dev/null
# services: only the logins and seatd. The packages' setup enables what the dev system runs
# (with BlueZ installed: dbus and bluetoothd, as root, reachable over Bluetooth)
for s in "$STAGE"/etc/service/*; do
    [ -e "$s" ] || [ -L "$s" ] || continue
    case " getty-tty1 getty-tty2 getty-ttyS0 seatd " in
        *" ${s##*/} "*) ;;
        *) rm -rf -- "$s"; echo "    not started on the medium: ${s##*/}" ;;
    esac
done
# every program on the live system must find its libraries (gpgv once linked libassuan and
# npth, which only the dev system had as build tools)
libs=$(SMOKE_ROOT=$STAGE "$SMOKE" audit --quick 2>&1 | grep ' needs ' || true)
[ -z "$libs" ] || { echo "$libs" >&2; die "programs on the live system miss libraries (above)"; }
[ -f "$STAGE/boot/EFI/BOOT/BOOTX64.EFI" ] || die "the kernel did not reach the ESP"
# the medium's label and checksum (empty until the ISO is made): the kernel reads both from here (its built-in
# initrd=), so one kernel serves every version
make -s -C "$REPO/src/medium" O="$MEDIA_VAR" "$MEDIA_VAR/medium-seal"
mkdir -p "$STAGE/boot/EFI/cig"
"$MEDIA_VAR/medium-seal" note "$LABEL" > "$STAGE/boot/EFI/cig/medium.cpio"
[ "$(df -k "$STAGE/boot" | awk 'NR == 2 { print $4 }')" -gt 1024 ] \
    || die "the ESP image ($ESP_MB MiB, the El Torito limit) is full: the kernel is too large for it"
unmounted

# no source or package mirror (netinstall): only what the installer needs from the medium
step "Installer files (package sizes, generic kernel)"
# build, db, logs: cigbuild creates them when it starts, and on the read-only medium it could
# not (the installer's cigbuild pkgfile calls failed: only installed packages were kept)
mkdir -p "$STAGE"/var/cig/{sources,pkgs,build,db,logs}
# installed sizes for the installer's catalog (KiB, the size= of each current package's
# .PKGINFO: the packages the pool serves; ones built before size= was recorded: the sum of
# the archive's file sizes, as in publish-packages.sh)
for r in "$REPO"/packages/*/recipe; do
    p=${r%/recipe}; p=${p##*/}
    var=$DEV_VAR
    case " $REPO_PKGS " in *" $p "*) var=$MEDIA_VAR ;; esac   # built above, only there
    f=$(CIG_VAR=$var "$CIGBUILD" pkgfile "$p" 2>/dev/null) && [ -f "$f" ] || continue
    sz=$(tar -xzOf "$f" ./.PKGINFO 2>/dev/null | sed -n 's/^size=//p')
    [ -n "$sz" ] || sz=$(tar -tzvf "$f" | awk '{ s += $3 } END { printf "%d", (s + 1023) / 1024 }')
    echo "$p $sz"
done | sort -u > "$STAGE/var/cig/pkgs/sizes"
if [ "${CIG_MEDIA_PACKAGES:-}" = yes ]; then
    step "Packages on the medium"
    for r in "$REPO"/packages/*/recipe; do
        p=${r%/recipe}; p=${p##*/}
        case $p in go|nodejs*|rust|rust-bindgen|cbindgen) continue ;; esac
        ! grep -q '^ondevice=' "$r" || continue
        var=$DEV_VAR
        case " $REPO_PKGS " in *" $p "*) var=$MEDIA_VAR ;; esac   # built above, only there
        f=$(CIG_VAR=$var "$CIGBUILD" pkgfile "$p" 2>/dev/null) && [ -f "$f" ] || { echo "    not there: $p"; continue; }
        cp "$f" "$STAGE/var/cig/pkgs/"
        [ ! -f "$f.sha256" ] || cp "$f.sha256" "$STAGE/var/cig/pkgs/"
    done
    chown 0:0 "$STAGE"/var/cig/pkgs/*; chmod 644 "$STAGE"/var/cig/pkgs/*
fi
# the generic install kernel (chosen and checked at the top): the recipe's version only
mkdir -p "$STAGE"/var/cig/generic/{sources,pkgs,build,db,logs}
f=$(CIG_VAR=$generic "$CIGBUILD" pkgfile linux)
# copies owned by root: the installer copies the kernel package to the new system, where a
# file kept with the build user's uid belonged to the first user (0.4.1's QEMU test)
cp "$f" "$STAGE/var/cig/generic/pkgs/"
[ ! -f "$f.sha256" ] || cp "$f.sha256" "$STAGE/var/cig/generic/pkgs/"
chown 0:0 "$STAGE"/var/cig/generic/pkgs/*; chmod 644 "$STAGE"/var/cig/generic/pkgs/*

# ---- the ISO: Rock Ridge (owners, modes, links as they are), the ESP image for El Torito
# and as an appended GPT partition (the same file: UEFI finds it on a CD and on a USB stick)
step "ISO $OUT ($LABEL)"
rm -f "$OUT"
# CIG-DATA: a small writable FAT partition on a USB stick (cig-check saves its report there;
# read it on any computer). On a CD it is read-only, like the rest
step "CIG-DATA partition"
rm -f "$MEDIA_VAR/data.img"
truncate -s 64M "$MEDIA_VAR/data.img"
mkfs.fat -F 32 -n CIG-DATA "$MEDIA_VAR/data.img" > /dev/null

# room for the hash tree: 32 bytes for each block of 2048, and its upper levels; the filesystem's own
# structures are not in du's sum (-k only: BusyBox). medium-seal stops when it does not fit
rm -f "$MEDIA_VAR/tree.img"
truncate -s "$(( $(du -sk "$STAGE" | cut -f1) / 62 + 2048 ))K" "$MEDIA_VAR/tree.img"

xorriso -as mkisofs -o "$OUT" -V "$LABEL" -iso-level 3 -R \
    -append_partition 2 0xef "$MEDIA_VAR/esp.img" -appended_part_as_gpt \
    -append_partition 3 ebd0a0a2-b9e5-4433-87c0-68b6b72699c7 "$MEDIA_VAR/data.img" \
    -append_partition 4 2c7357ed-ebd2-46d9-aec1-23d437ec2bf5 "$MEDIA_VAR/tree.img" \
    -e --interval:appended_partition_2:all:: -no-emul-boot \
    "$STAGE" 2> "$MEDIA_VAR/xorriso.log" || { tail -n 20 "$MEDIA_VAR/xorriso.log" >&2; die "xorriso failed"; }
rm -f "$MEDIA_VAR/esp.img" "$MEDIA_VAR/data.img" "$MEDIA_VAR/tree.img"
step "The medium's checksum"
"$MEDIA_VAR/medium-seal" seal "$OUT" || die "the ISO could not be sealed"
chown "$(stat -c %u:%g "$REPO")" "$OUT"    # QEMU runs as the developer, not as root
sync
step "Done: $OUT ($(du -h "$OUT" | cut -f1))"
echo "    QEMU as a CD: CIG_CDROM=$OUT scripts/run-vm.sh     as a disk: CIG_IMG=$OUT scripts/run-vm.sh"
echo "    USB stick: dd if=$OUT of=/dev/<the stick> bs=4M conv=fsync"
