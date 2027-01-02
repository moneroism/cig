#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# build-temp.sh - phase 2: temporary system for the hardened distro
#
# Cross-compiles into /mnt/cig, using the toolchain from build-toolchain.sh:
#   m4, make, gawk, BusyBox, bash, binutils (native), gcc (native)
# Afterwards /mnt/cig can be entered with enter-chroot.sh and the distro
# builds itself from then on.
#
# Run as your NORMAL user, after build-toolchain.sh has finished.
# Safe to re-run: finished steps are skipped, a failed step restarts.

set -euo pipefail

# ---------------- settings ----------------
SYS=/mnt/cig
TGT=x86_64-cig-linux-musl
. "$(dirname "$(readlink -f "$0")")/bootstrap-lib.sh"
clean_env "$@"
M4_VER=$(recipe m4 version)
MAKE_VER=$(recipe make version)
GAWK_VER=$(recipe gawk version)    # 5.4.x breaks GCC 16's option generator (opt-gather.awk)
BASH_VER=$(recipe bash version)
BUSYBOX_VER=1.36.1     # the temporary system's BusyBox (defconfig, tested); the final one is the recipe's
# ------------------------------------------

umask 022
export LC_ALL=POSIX
export PATH="$SYS/tools/bin:/usr/bin:/bin"
export MAKEFLAGS="-j$(nproc)"
export SYS TGT

preflight() {
    [ "$(id -u)" -ne 0 ] || die "run this as your normal user, not root"
    mountpoint -q "$SYS" || die "$SYS is not mounted"
    [ -O "$SRC" ] || die "$SRC is not owned by you. Has the system already been handed to root (enter-chroot.sh)?"
    [ -f "$SRC/VERSIONS" ] || die "run build-toolchain.sh first"
    [ -f "$STAMPS/08-test-cxx" ] || die "the toolchain did not finish; run build-toolchain.sh again"
    command -v "$TGT-gcc" >/dev/null || die "cross compiler not found in $SYS/tools/bin"
    [ -n "$M4_VER" ] && [ -n "$MAKE_VER" ] && [ -n "$GAWK_VER" ] && [ -n "$BASH_VER" ] \
        || die "could not read the versions from $REPO/packages"
    need_tools gcc make m4 wget gpgv bzip2 xz tar sha256sum
}

download_and_verify() {
    cd "$SRC"
    local v
    for v in M4_VER MAKE_VER GAWK_VER BASH_VER BUSYBOX_VER; do
        grep -q "^$v=" VERSIONS || echo "$v=${!v}" >> VERSIONS
    done
    info "versions: m4 $M4_VER, make $MAKE_VER, gawk $GAWK_VER, bash $BASH_VER, busybox $BUSYBOX_VER"

    local gnu=https://ftp.gnu.org/gnu bb=https://busybox.net/downloads/busybox-$BUSYBOX_VER.tar.bz2
    release m4 "$gnu/m4/m4-$M4_VER.tar.xz" "$gnu/m4/m4-$M4_VER.tar.xz.sig"
    release make "$gnu/make/make-$MAKE_VER.tar.gz" "$gnu/make/make-$MAKE_VER.tar.gz.sig"
    release gawk "$gnu/gawk/gawk-$GAWK_VER.tar.xz" "$gnu/gawk/gawk-$GAWK_VER.tar.xz.sig"
    release bash "$gnu/bash/bash-$BASH_VER.tar.gz" "$gnu/bash/bash-$BASH_VER.tar.gz.sig"
    signed busybox "$bb" "$bb.sig"    # not the recipe's version: nothing to compare its checksum with
    info "all signatures OK"

    find . -maxdepth 1 -type f -name '*.tar.*' ! -name '*.sig' ! -name '*.asc' ! -name '*.sign' \
        | sort | xargs sha256sum > SHA256SUMS
}

# ---------------- build steps ----------------

s_m4() {
    unpack "m4-$M4_VER.tar.xz" "m4-$M4_VER"
    ./configure --prefix=/usr --host="$TGT" --build="$BUILD"
    make
    make DESTDIR="$SYS" install
    cd "$SRC"; rm -rf "m4-$M4_VER"
}

s_make() {
    unpack "make-$MAKE_VER.tar.gz" "make-$MAKE_VER"
    # make 4.4.1 has pre-C23 code (extern char *getenv ();). GCC 15+ defaults
    # to C23, where () means "no arguments", so build it as C17.
    ./configure --prefix=/usr --host="$TGT" --build="$BUILD" --without-guile \
        CFLAGS="-O2 -std=gnu17"
    make
    make DESTDIR="$SYS" install
    cd "$SRC"; rm -rf "make-$MAKE_VER"
}

s_gawk() {
    unpack "gawk-$GAWK_VER.tar.xz" "gawk-$GAWK_VER"
    sed -i 's/extras//' Makefile.in
    ./configure --prefix=/usr --host="$TGT" --build="$BUILD"
    make
    make DESTDIR="$SYS" install
    cd "$SRC"; rm -rf "gawk-$GAWK_VER"
}

s_busybox() {
    unpack "busybox-$BUSYBOX_VER.tar.bz2" "busybox-$BUSYBOX_VER"
    make defconfig
    # tc: broken with current kernel headers. SHA hw-accel: breaks with PIE.
    # linuxrc: not needed, and would write outside our directories.
    sed -i \
        -e 's/^CONFIG_TC=y/# CONFIG_TC is not set/' \
        -e 's/^CONFIG_SHA1_HWACCEL=y/# CONFIG_SHA1_HWACCEL is not set/' \
        -e 's/^CONFIG_SHA256_HWACCEL=y/# CONFIG_SHA256_HWACCEL is not set/' \
        -e 's/^CONFIG_LINUXRC=y/# CONFIG_LINUXRC is not set/' \
        .config
    make CROSS_COMPILE="$TGT-"
    make CROSS_COMPILE="$TGT-" CONFIG_PREFIX="$SYS" install
    cd "$SRC"; rm -rf "busybox-$BUSYBOX_VER"
}

s_bash() {
    unpack "bash-$BASH_VER.tar.gz" "bash-$BASH_VER"
    ./configure --prefix=/usr --host="$TGT" --build="$BUILD" --without-bash-malloc
    make
    make DESTDIR="$SYS" install
    ln -sf bash "$SYS/usr/bin/sh"     # bash as /bin/sh while building; revisit later
    cd "$SRC"; rm -rf "bash-$BASH_VER"
}

s_binutils2() {
    unpack "binutils-$BINUTILS_VER.tar.xz" "binutils-$BINUTILS_VER"
    mkdir build; cd build
    ../configure --prefix=/usr --build="$BUILD" --host="$TGT" \
        --disable-nls --disable-shared --enable-gprofng=no --disable-werror \
        --enable-64-bit-bfd --enable-new-dtags --enable-default-hash-style=gnu
    make
    make DESTDIR="$SYS" install
    cd "$SRC"; rm -rf "binutils-$BINUTILS_VER"
}

s_gcc_native() {
    [ -d "$SRC/gcc-$GCC_VER" ] || { echo "gcc source tree missing"; exit 1; }
    cd "$SRC/gcc-$GCC_VER"
    sed '/thread_header =/s/@.*@/gthr-posix.h/' \
        -i libgcc/Makefile.in libstdc++-v3/include/Makefile.in
    rm -rf build3; mkdir build3; cd build3
    ../configure --build="$BUILD" --host="$TGT" --target="$TGT" \
        LDFLAGS_FOR_TARGET="-L$PWD/$TGT/libgcc" \
        --prefix=/usr --with-build-sysroot="$SYS" \
        --enable-default-pie --enable-default-ssp \
        --disable-nls --disable-multilib --disable-libatomic --disable-libgomp \
        --disable-libquadmath --disable-libsanitizer --disable-libssp --disable-libvtv \
        --disable-symvers --disable-libstdcxx-pch \
        --enable-languages=c,c++
    make
    make DESTDIR="$SYS" install
    ln -sf gcc "$SYS/usr/bin/cc"
}

# ---------------- main ----------------

preflight
mkdir -p "$LOGS" "$STAMPS"
. "$SRC/VERSIONS"   # binutils and gcc from build-toolchain.sh; a re-run keeps what it recorded
BUILD=$(gcc -dumpmachine)       # the Void host's own triplet
download_and_verify

run_step 10-m4          s_m4
run_step 11-make        s_make
run_step 12-gawk        s_gawk
run_step 13-busybox     s_busybox
run_step 14-bash        s_bash
run_step 15-binutils2   s_binutils2
run_step 16-gcc-native  s_gcc_native

echo
info "Temporary system finished."
info "Next: sudo $REPO/scripts/enter-chroot.sh"
