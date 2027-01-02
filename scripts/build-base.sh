#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# build-base.sh - phase 3: final base system. Run INSIDE the chroot (enter-chroot.sh):
#     bash /cig/scripts/build-base.sh
#
# Rebuilds musl, binutils and gcc natively (nothing built by Void remains),
# builds a trimmed BusyBox, and puts in sinit and the system configuration as their recipes do
# (cig-base: init scripts, services, hardening)
# Safe to re-run: finished steps are skipped, a failed step restarts.

set -euo pipefail

export PATH=/usr/bin:/usr/sbin
export LC_ALL=POSIX
export MAKEFLAGS="-j$(nproc)"
umask 022

SYS=
. "$(dirname "$(readlink -f "$0")")/bootstrap-lib.sh"

# ---------------- preflight ----------------
[ "$(id -u)" -eq 0 ] || die "run as root inside the chroot"
[ -f /etc/.handed-to-root ] || die "this must run inside the chroot"
[ -f "$SRC/VERSIONS" ] || die "$SRC/VERSIONS missing"
. "$SRC/VERSIONS"
mkdir -p "$LOGS" "$STAMPS"

# ---------------- toolchain, final ----------------

s_musl() {
    unpack "musl-$MUSL_VER.tar.gz" "musl-$MUSL_VER"
    ./configure --prefix=/usr
    make
    make install
    cd "$SRC"; rm -rf "musl-$MUSL_VER"
}

s_binutils() {
    unpack "binutils-$BINUTILS_VER.tar.xz" "binutils-$BINUTILS_VER"
    mkdir build; cd build
    ../configure --prefix=/usr --sysconfdir=/etc \
        --enable-ld=default --enable-plugins --enable-shared \
        --disable-werror --disable-nls --enable-gprofng=no \
        --enable-64-bit-bfd --enable-new-dtags --enable-default-hash-style=gnu
    make tooldir=/usr MAKEINFO=true
    make tooldir=/usr MAKEINFO=true install
    cd "$SRC"; rm -rf "binutils-$BINUTILS_VER"
}

s_gcc() {
    [ -d "$SRC/gcc-$GCC_VER" ] || { echo "gcc source tree missing"; exit 1; }
    # gcc's option generator needs GNU awk; BusyBox awk produces broken output
    ln -sf gawk /usr/bin/awk
    grep -q 'GNU Awk' < <(awk --version) || { echo "awk is not GNU awk"; exit 1; }
    cd "$SRC/gcc-$GCC_VER"
    rm -rf build4; mkdir build4; cd build4
    ../configure --prefix=/usr LD=ld \
        --enable-languages=c,c++ \
        --enable-default-pie --enable-default-ssp \
        --enable-host-pie --enable-host-bind-now \
        --enable-shared --enable-threads=posix --enable-tls --enable-__cxa_atexit \
        --disable-multilib --disable-bootstrap --disable-fixincludes \
        --disable-nls --disable-libsanitizer --disable-libssp --disable-libvtv \
        --disable-symvers --disable-libstdcxx-pch
    make MAKEINFO=true
    make MAKEINFO=true install
    ln -sf gcc /usr/bin/cc
    # let binutils use gcc's LTO plugin
    local plugin
    plugin=$(gcc -print-prog-name=liblto_plugin.so)
    mkdir -p /usr/lib/bfd-plugins
    ln -sf "$plugin" /usr/lib/bfd-plugins/
}

s_test_gcc() {
    cd /tmp
    printf 'int main(void){return 0;}\n' > t.c
    cc t.c -o t
    ./t
    grep -q '/lib/ld-musl-x86_64.so.1' < <(readelf -l t)
    grep -q 'DYN' < <(readelf -h t)            # PIE by default
    rm -f t t.c
}

s_cleanup_toolchain() {
    rm -rf /tools
    find /usr/lib -name '*.la' -delete
}

# ---------------- BusyBox, trimmed ----------------

BB_DISABLE="
TC SHA1_HWACCEL SHA256_HWACCEL LINUXRC
INIT FEATURE_SUID SU CRONTAB CROND
HTTPD TELNETD TELNET FTPD FTPGET FTPPUT TFTP TFTPD INETD
UDHCPD DHCPRELAY DUMPLEASES FAKEIDENTD
SENDMAIL POPMAILDIR REFORMIME MAKEMIME LPD LPR LPQ
SSL_CLIENT FEATURE_WGET_HTTPS TLS
"

s_busybox() {
    unpack "busybox-$BUSYBOX_VER.tar.bz2" "busybox-$BUSYBOX_VER"
    make defconfig
    local o
    for o in $BB_DISABLE; do
        sed -i "s/^CONFIG_$o=y\$/# CONFIG_$o is not set/" .config
    done
    make

    # BusyBox's own "make install" deletes each link and recreates it with
    # ln - which, inside this system, IS one of those links. So we install
    # by hand, always calling the new binary by its full path.
    local B=/usr/bin/busybox
    cp busybox /usr/bin/busybox.new
    mv -f /usr/bin/busybox.new "$B"

    # 1. remove links to applets that were trimmed out
    "$B" --list > /tmp/bb.list
    local d f
    for d in /usr/bin /usr/sbin; do
        for f in "$d"/*; do
            [ -L "$f" ] || continue
            case "$("$B" readlink "$f")" in *busybox) ;; *) continue ;; esac
            "$B" grep -Fqx "${f##*/}" /tmp/bb.list || "$B" rm -f "$f"
        done
    done
    "$B" rm -f /tmp/bb.list

    # 2. create links for every applet, never touching real files
    #    (bash, gawk, make...) or links that point somewhere else
    local p
    "$B" --list-full > /tmp/bb.paths
    while read -r p; do
        [ -n "$p" ] || continue
        p="/${p#/}"
        [ -L "$p" ] && continue       # existing link: busybox or deliberate (sh, awk)
        [ -e "$p" ] && continue       # real program: leave it
        "$B" ln -s /usr/bin/busybox "$p"
    done < /tmp/bb.paths
    "$B" rm -f /tmp/bb.paths

    "$B" ln -sf bash /usr/bin/sh     # bash stays /bin/sh while building
    "$B" ln -sf gawk /usr/bin/awk    # GNU awk stays awk (build scripts need it)
    cp .config "$SRC/busybox.config"
    cd "$SRC"; rm -rf "busybox-$BUSYBOX_VER"
}

# ---------------- cig's own packages ----------------

# own <pkg>: a package made only of this repository's files, by its recipe; smoke, which will own them, is
# not there yet. An old link (BusyBox's poweroff) goes first: a copy would write through it
own() {
    local f PKGDIR="$REPO/packages/$1" WORK="$SRC/own-$1" CIG_REPO=$REPO
    local DEST="$WORK/dest"
    rm -rf "$WORK"; mkdir -p "$DEST"
    . "$PKGDIR/recipe"
    do_build
    do_install
    (cd "$DEST"; find . ! -type d) | while read -r f; do rm -f "/$f"; done
    cp -a "$DEST/." /
    ! declare -F post_install >/dev/null || post_install
    cd "$SRC"; rm -rf "$WORK"
}

s_sinit() { own sinit; }

# ---------------- system configuration ----------------

s_config() {
    if [ ! -f /etc/shadow ]; then
        echo 'root:!:20000:0:99999:7:::' > /etc/shadow
        chmod 600 /etc/shadow
    fi
    own cig-base    # also the groups and the user that builds
    mkdir -p /var/log /var/tmp
    chmod 1777 /var/tmp

    # --- filesystems ---
    cat > /etc/fstab <<'EOF'
# device      mount  type   options                                  dump pass
LABEL=root    /      ext4   defaults,noatime                         0    1
LABEL=home    /home  ext4   defaults,noatime,nodev,nosuid            0    2
LABEL=ESP     /boot  vfat   noauto,nodev,nosuid,noexec,umask=0077    0    0
tmpfs         /tmp   tmpfs  nosuid,nodev,noexec,mode=1777            0    0
EOF

    [ -s /etc/hostname ] || echo cig > /etc/hostname
}

# ---------------- run ----------------

run_step 20-musl-final       s_musl
run_step 21-binutils-final   s_binutils
run_step 22-gcc-final        s_gcc
run_step 23-test-gcc         s_test_gcc
run_step 24-cleanup-tools    s_cleanup_toolchain
run_step 25-busybox-final    s_busybox
run_step 26-sinit            s_sinit
run_step 27-config           s_config

# ---------------- accounts (interactive) ----------------
if grep -q '^root:!:' /etc/shadow; then
    echo
    info "set the ROOT password:"
    passwd root
fi
if ! awk -F: '$3 >= 1000 && $3 < 65534 { found=1 } END { exit !found }' /etc/passwd; then
    echo
    printf '==> name for your normal user: '
    read -r NEWUSER
    adduser -D -s /bin/bash "$NEWUSER"
    for g in audio video users; do addgroup "$NEWUSER" "$g"; done   # not input: its members read every key typed
    info "set the password for $NEWUSER:"
    passwd "$NEWUSER"
fi

echo
info "Base system finished."
info "Next (on Void, after 'exit'): install kernel, modules, firmware and boot entry."
