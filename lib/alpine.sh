# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# alpine.sh - packages from Alpine Linux (cigbuild alpine <name>...). Alpine builds for musl
# too, so its x86_64 programs run on cig. Not compiled on this device: they are Alpine's
# builds, and Alpine's signing key vouches for them.
#
# What is checked, on this device, before anything is used:
#   1. APKINDEX.tar.gz: its RSA signature (first gzip member) over the index (second member)
#      with a key in keys/alpine/ (only those the developer checked: docs/alpine.md);
#   2. the .apk: its control part's SHA-1 (C: in the signed index), the signature of the
#      package itself with the same keys, and its data part's SHA-256 (datahash in the control
#      part).
# Then a local recipe, $CIG_VAR/local/packages/alpine-<name>/recipe, pins the whole .apk's
# SHA-256 and unpacks it again with the same checks; cigbuild builds it like any package and
# smoke installs, audits and removes it. Libraries the system has come from its own
# packages, the others from Alpine (imported too).
#
# A desktop program (alpine_desktop) is kept apart: everything it needs
# comes from Alpine, as alpine-app-<name>, below /usr/lib/alpine. cig's libraries of the same names
# are built with other options (no X11, no GLX, no LLVM): half of each fitted neither. Its programs use a loader
# there with its own library list (src/smoke/apart.c), so cig's programs never see these.

ALPINE_MIRROR=${CIG_ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine}
ALPINE_BRANCH=${CIG_ALPINE_BRANCH:-v3.24}
ALPINE_REPOS=${CIG_ALPINE_REPOS:-main community}
ALPINE_KEYS=${CIG_ALPINE_KEYS:-$CIG_REPO/keys/alpine}

# gz_split <file> <members> <prefix>: an .apk or APKINDEX is several gzip streams one after
# the other; writes them as <prefix>.0, <prefix>.1, ... A stream ends where the next one
# starts: the first "1f 8b 08" after which the bytes so far form one whole gzip stream. (The
# boundaries are within the first MiB: the signature and control parts are small.)
gz_split() {
    local f=$1 n=$2 pre=$3 c prev i=0 size bytes
    size=$(wc -c < "$f")
    local -a at=()
    for bytes in 16384 131072 1048576; do   # nearly always within the first few KB
        at=(); prev=0
        while read -r c; do
            [ "${#at[@]}" -lt $((n - 1)) ] || break
            [ "$c" -gt "$prev" ] || continue
            if (set +o pipefail; tail -c +$((prev + 1)) "$f" | head -c $((c - prev)) | gzip -dc > /dev/null 2>&1); then
                at+=("$c"); prev=$c
            fi
        done < <(od -An -v -tx1 -N "$bytes" "$f" | tr -s ' \n' '\n\n' | awk 'NF {
                     b[n++] = $1 } END { for (j = 1; j + 2 < n; j++)
                     if (b[j] == "1f" && b[j+1] == "8b" && b[j+2] == "08") print j }')
        [ "${#at[@]}" -lt $((n - 1)) ] || break
    done
    [ "${#at[@]}" -eq $((n - 1)) ] || return 1
    at+=("$size")
    prev=0
    for c in "${at[@]}"; do
        (set +o pipefail; tail -c +$((prev + 1)) "$f" | head -c $((c - prev)) > "$pre.$i")
        prev=$c; i=$((i + 1))
    done
    gzip -dc "$pre.$((n - 1))" > /dev/null 2>&1   # the last one whole too
}

# alpine_sig <signature member> <signed member> <what>: the RSA signature (.SIGN.RSA.<key>:
# SHA-1, .SIGN.RSA256.<key>: SHA-256) over the signed member, with a trusted key
alpine_sig() {
    local sm=$1 signed=$2 what=$3 t e key alg
    t=$(mktemp -d)
    # one file by its name, to a name of ours: nothing is unpacked before it is checked. (A tar
    # without its end blocks: its errors mean nothing)
    e=$(gzip -dc "$sm" | tar -tf - 2>/dev/null | awk '/^\.SIGN\.RSA/ && !f { print; f = 1 }' || true)
    case "$e" in
        .SIGN.RSA256.*) alg=sha256; key=${e#.SIGN.RSA256.} ;;
        .SIGN.RSA.*)    alg=sha1;   key=${e#.SIGN.RSA.} ;;
        *) rm -rf "$t"; die "$what: no Alpine signature in it" ;;
    esac
    case "$key" in */*|.*|"") rm -rf "$t"; die "$what: odd key name $key" ;; esac
    if [ ! -f "$ALPINE_KEYS/$key" ]; then
        rm -rf "$t"
        die "$what is signed with $key, which is not among the Alpine keys cig trusts ($ALPINE_KEYS; docs/alpine.md)"
    fi
    gzip -dc "$sm" | tar -xOf - "$e" > "$t/sig" 2>/dev/null || true
    if ! openssl dgst -"$alg" -verify "$ALPINE_KEYS/$key" -signature "$t/sig" "$signed" > /dev/null 2>&1; then
        rm -rf "$t"
        die "$what: BAD SIGNATURE ($key)"
    fi
    rm -rf "$t"
}

# alpine_index <repo>: ALPINE_IDX = the verified APKINDEX of a repository (fetched once per run)
declare -A ALPINE_FRESH=()
alpine_index() {
    local repo=$1 d="$CIG_VAR/alpine/$ALPINE_BRANCH/$1"
    ALPINE_IDX="$d/APKINDEX"
    [ -z "${ALPINE_FRESH[$repo]:-}" ] || return 0
    (umask 022; mkdir -p "$d")   # readable by everyone: smoke search runs as the user
    info "Alpine $ALPINE_BRANCH $repo: fetching the index"
    fetch "$ALPINE_MIRROR/$ALPINE_BRANCH/$repo/x86_64/APKINDEX.tar.gz" "$d/APKINDEX.tar.gz" \
        || die "download failed: Alpine $ALPINE_BRANCH $repo index"
    gz_split "$d/APKINDEX.tar.gz" 2 "$d/idx" || die "Alpine $repo index: not two gzip streams"
    alpine_sig "$d/idx.0" "$d/idx.1" "Alpine $ALPINE_BRANCH $repo index"
    gzip -dc "$d/idx.1" | tar -xOf - APKINDEX > "$d/APKINDEX.new" || die "Alpine $repo index: cannot unpack"
    # an old index is validly signed too: served again it would keep old packages. Its age is that
    # of the last package built in it
    if [ -s "$d/APKINDEX" ] && [ "$(alpine_newest "$d/APKINDEX.new")" -lt "$(alpine_newest "$d/APKINDEX")" ]; then
        rm -f "$d/APKINDEX.new" "$d"/idx.* "$d/APKINDEX.tar.gz"
        die "Alpine $ALPINE_BRANCH $repo: the server has an older index than the one checked before: refused (try again later)"
    fi
    chmod 644 "$d/APKINDEX.new" && mv "$d/APKINDEX.new" "$d/APKINDEX"
    rm -f "$d"/idx.* "$d/APKINDEX.tar.gz"
    ALPINE_FRESH[$repo]=1
}

alpine_newest() { awk '/^t:/ { t = substr($0, 3) + 0; if (t > m) m = t } END { printf "%d\n", m }' "$1"; }

# alpine_map: next to a verified index, one line per name and per thing provided:
# "P:<name> <first line> <last line>" and "p:<what> ...". Reading the whole index (28,000
# packages) for every dependency took seconds each
alpine_map() {
    awk 'function out(k, i) { for (i = 1; i <= n; i++) print key[i], from, NR - 1; n = 0 }
         BEGIN { from = 1 }
         /^P:/ { key[++n] = $0 }
         /^p:/ { m = split(substr($0, 3), q, " ")
                 for (j = 1; j <= m; j++) { sub(/[=<>~].*/, "", q[j]); key[++n] = "p:" q[j] } }
         /^$/  { out(); from = NR + 1 }
         END   { NR++; out() }' "$1" > "$1.map.new" && mv "$1.map.new" "$1.map"
}

# the map of each index in memory, read once: a desktop program asks thousands of times
declare -A ALPINE_AT=() ALPINE_READ=() ALPINE_REC=()
alpine_load() {   # <repo>
    local k from to
    [ "$ALPINE_IDX.map" -nt "$ALPINE_IDX" ] || { alpine_map "$ALPINE_IDX"; ALPINE_READ=(); }
    [ "${ALPINE_READ[$1]:-}" != "$ALPINE_IDX" ] || return 0
    # read before, from another file: everything again
    [ ${#ALPINE_READ[@]} -gt 0 ] && [ -z "${ALPINE_READ[$1]:-}" ] || { ALPINE_AT=() ALPINE_REC=() ALPINE_READ=(); }
    while read -r k from to; do   # the first one that has the name or provides it
        [ -n "${ALPINE_AT["$1 $k"]:-}" ] || ALPINE_AT["$1 $k"]="$from,$to"
    done < "$ALPINE_IDX.map"
    ALPINE_READ[$1]=$ALPINE_IDX
}

# alpine_find <field> <value>: FOUND_REPO and FOUND_REC, the record of the package whose P: is
# <value> (field P) or which provides <value> (field p); the first repository that has it
alpine_find() {
    local repo at
    for repo in $ALPINE_REPOS; do
        alpine_index "$repo"; alpine_load "$repo"
        at=${ALPINE_AT["$repo $1:$2"]:-}
        if [ -n "$at" ]; then
            [ -n "${ALPINE_REC["$repo $at"]:-}" ] || ALPINE_REC["$repo $at"]=$(sed -n "${at}p;${at#*,}q" "$ALPINE_IDX")
            FOUND_REC=${ALPINE_REC["$repo $at"]}; FOUND_REPO=$repo; return 0
        fi
    done
    return 1
}

field() { sed -n "s/^$1://p" <<< "$2" | head -n1; }

# alpine_tmp: a folder to unpack in, on the disk: /tmp is memory, and a game's data are larger than that
# (SuperTuxKart: 700 MB). In a build it is the build's own, which the build user may write to
alpine_tmp() {
    if [ -n "${WORK:-}" ] && [ -d "$WORK" ] && [ -w "$WORK" ]; then mktemp -d "$WORK/apk.XXXXXX"; return; fi
    mkdir -p "$CIG_VAR/tmp" || return 1
    find "$CIG_VAR/tmp" -maxdepth 1 -name 'alpine.*' -mtime +1 -exec rm -rf {} + 2>/dev/null || true   # an import cut off
    mktemp -d "$CIG_VAR/tmp/alpine.XXXXXX"
}
# alpine_unpack <apk> <C: value> <dest>: the package's checks again, then its files into dest
# (used by the local recipes at build time)
# (ends with 2 when the package is good but could not be unpacked: no space)
alpine_unpack() {
    local apk=$1 sum=$2 dest=$3 t have want
    t=$(alpine_tmp) || die "${apk##*/}: no folder to unpack in"
    gz_split "$apk" 3 "$t/m" || { rm -rf "$t"; die "${apk##*/}: not an Alpine package (three gzip streams)"; }
    have="Q1$(openssl dgst -sha1 -binary "$t/m.1" | openssl base64 -A)"
    [ "$have" = "$sum" ] || { rm -rf "$t"; die "${apk##*/}: control part does not match the signed index ($have, index $sum)"; }
    alpine_sig "$t/m.0" "$t/m.1" "${apk##*/}"
    want=$(gzip -dc "$t/m.1" | tar -xOf - .PKGINFO 2>/dev/null | sed -n 's/^datahash = //p' || true)
    have=$(sha256sum "$t/m.2" | cut -d' ' -f1)
    [ -n "$want" ] && [ "$want" = "$have" ] \
        || { rm -rf "$t"; die "${apk##*/}: data part does not match its signed datahash"; }
    mkdir -p "$dest"
    gzip -dc "$t/m.2" | tar -C "$dest" -xf - \
        || { rm -rf "$t"; warn "${apk##*/}: cannot unpack (is the disk full? df -h $CIG_VAR)"; exit 2; }
    gzip -dc "$t/m.1" | tar -tf - 2>/dev/null | grep -E '^\.(pre|post)-(install|upgrade|deinstall)$' \
        | sed "s/^/   ! ${apk##*/}: Alpine script NOT run: /" >&2 || true
    rm -rf "$t"
}

# the installed package that owns lib/<library> or bin/<program>, if any
farm_owner() {
    local t
    t=$(readlink "${SMOKE_ROOT:-}/usr/$1" 2>/dev/null) || return 1
    case "$t" in /usr/pkg/*) t=${t#/usr/pkg/}; echo "${t%%/*}" ;; *) return 1 ;; esac
}
# has_cmd <program>: links name places on the running system, so in another root (the installer's)
# they lead nowhere: a link is enough
has_cmd() { [ -e "${SMOKE_ROOT:-}/usr/bin/$1" ] || [ -L "${SMOKE_ROOT:-}/usr/bin/$1" ]; }
# to_refresh <package>: for smoke update, an installed one from Alpine is read again like the
# program that needs it. Taken as it is, it would never be updated
to_refresh() { [ -n "$ALPINE_OUT" ] && [[ "$1" = alpine-* ]]; }

# own_libs <index record>: true if cig's gcc-libs has every library this Alpine package provides
# (libstdc++, libgcc, libgomp, ...), each at least as new: gcc-libs then goes in instead. The two
# could never both be there (the same files), and gcc needs its own. The versions are those of
# the file names in gcc-libs' recipe, as in Alpine's index (so:libstdc++.so.6=6.0.36)
own_libs() {
    local w so v have f n=0 files
    files=$(load_recipe gcc-libs > /dev/null 2>&1; echo ${split_files:-})
    for w in $(field p "$1"); do
        case "$w" in so:*=*) ;; so:*) return 1 ;; *) continue ;; esac
        so=${w#so:}; v=${so#*=}; so=${so%%=*}; have=
        case " $files " in *"/$so "*) ;; *) return 1 ;; esac
        for f in $files; do   # the longest name of this library: libstdc++.so.6.0.36
            case "$f" in */"${so%%.so.*}".so.*) f=${f##*.so.}; [ ${#f} -le ${#have} ] || have=$f ;; esac
        done
        [ "$(printf '%s\n' "$v" "$have" | ver_sort | tail -n 1)" = "$have" ] || return 1
        n=$((n + 1))
    done
    [ $n -gt 0 ]
}

# Programs that cannot run with hardened_malloc, by Alpine package name: they get Alpine's own
# loader, which knows no /etc/ld-musl-x86_64.preload. Everything else keeps it (developer,
# 2026-12-24 LibreWolf, 2026-12-25 Firefox and its ESR, whose own allocator then gets memory that is not its own). And the
# image loaders: glycin gives them a memory limit below what hardened_malloc reserves. They are
# not the programs, but small processes of their own, shut in by src/pledge/glycin.c
# These packages run under pledge however they are started (packages/flatpak has the profiles): menu entries,
# scripts and D-Bus name them by their full path, past /etc/pledge/bin. The program itself goes to
# /usr/libexec, and in /usr/bin is what starts it under its profile
ALPINE_PLEDGED="flatpak"
alpine_pledged() {   # alpine_pledged <program> [<a line of sh before the program>]
    local f
    mv "$DEST/usr/bin/$1" "$DEST/usr/libexec/$1"
    printf '#!/bin/sh\n# %s, under its pledge profile (docs/pledge.md)\nexec /usr/bin/pledge -a -- /usr/libexec/%s "$@"\n' "$1" "$1" > "$DEST/usr/bin/$1"
    chmod 755 "$DEST/usr/bin/$1"
    if [ -n "${2:-}" ]; then   # /etc/pledge/bin starts /usr/libexec/<program> itself, too
        mv "$DEST/usr/libexec/$1" "$DEST/usr/libexec/$1-program"
        printf '#!/bin/sh\n%s\nexec /usr/libexec/%s-program "$@"\n' "$2" "$1" > "$DEST/usr/libexec/$1"
        chmod 755 "$DEST/usr/libexec/$1"
    fi
    for f in "$DEST"/usr/share/dbus-1/services/*.service; do
        [ ! -f "$f" ] || sed -i 's,^Exec=/usr/libexec/,Exec=/usr/bin/pledge -a -- /usr/libexec/,' "$f"
    done
}
# Flatpak with the package flatpak-portals: each app starts where the files chosen for it are
# (and always bubblewrap itself, not the bwrap for image loaders that comes first for Alpine's programs)
ALPINE_FLATPAK_ENV='p=/usr/lib/cig/portals/bwrap; [ -x $p ] || p=/usr/bin/bwrap; export FLATPAK_BWRAP=$p'
# alpine_fusermount: fusermount3 is setuid root elsewhere; here it could mount nothing for users. For Flatpak's
# document portal alone it does, in a user namespace of its own (packages/flatpak-portals, docs/flatpak.md)
alpine_fusermount() {
    mkdir -p "$DEST/usr/libexec"
    mv "$DEST/usr/bin/fusermount3" "$DEST/usr/libexec/fusermount3"
    cat > "$DEST/usr/bin/fusermount3" <<'EOF'
#!/bin/sh
# fusermount3, without setuid root: the folder of Flatpak's document portal is mounted in a user namespace of its
# own, which each app joins (/usr/lib/cig/portals/bwrap, docs/flatpak.md)
case " $* " in
    *subtype=portal*) exec /usr/bin/bwrap --dev-bind / / --unshare-user --cap-add CAP_SYS_ADMIN -- /usr/libexec/fusermount3 "$@" ;;
esac
exec /usr/libexec/fusermount3 "$@"
EOF
    chmod 755 "$DEST/usr/bin/fusermount3"
}
ALPINE_NO_HARDENED_MALLOC="librewolf firefox firefox-esr glycin-image-rs glycin-svg glycin-heif glycin-jxl"
# Chromium has a sandbox of its own, which the box of pledge would keep from starting: cig's kernel gives users no
# namespaces, so its small helper is setuid root (it sets the sandbox up and drops root), and under pledge nothing
# gains privileges. So: no box, it sees the home folder. The program itself is a real copy: it looks for its data
# in its own folder, and two other packages of Alpine's have some of it
ALPINE_OWN_SANDBOX="chromium"
ALPINE_ROOT=/usr/lib/alpine      # known to src/smoke/apart.c too

# alpine_top <Alpine's name>: is it the program asked for, or one of a set's programs?
alpine_top() { case " $ALPINE_TOP " in *" $1 "*) return 0 ;; esac; return 1; }

# alpine_name <Alpine's name>: the package here (the program asked for is always alpine-<name>)
alpine_name() {
    local x; x=$(tr 'A-Z' 'a-z' <<< "$1")
    if [ -n "$ALPINE_APART" ] && ! alpine_top "$1"; then echo "alpine-app-$x"; else echo "alpine-$x"; fi
}

# alpine_desktop <folder> [<what it needs>]: does this package hold a desktop program? Its menu entries
# say so; without any, that it is built on GTK or Qt (bars, notifications, menus: waybar, swaync, wofi) or
# draws with OpenGL itself (wallpapers: mpvpaper, wpaperd): Alpine's Mesa and cig's cannot share a place
alpine_desktop() {
    local f some=
    for f in "$1"/usr/share/applications/*.desktop; do
        [ -f "$f" ] || continue
        some=1
        grep -qi '^Terminal=true' "$f" || return 0
    done
    [ -z "$some" ] && [ -n "$(ls "$1/usr/bin" 2>/dev/null)" ] || return 1   # a library alone is none
    case " ${2:-}" in *" so:libgtk-"[34].so*|*" so:libQt"[56]Gui.so*|*" so:libgtk-layer-shell.so"*|*" so:libgtk4-layer-shell.so"*) return 0 ;;
        *" so:libEGL.so"*|*" so:libGLESv2.so"*|*" so:libGL.so"*) return 0 ;; esac
    return 1
}

# alpine_extras: what Alpine's own package manager would add to the packages in ALPINE_DONE: those
# whose install_if (i:) are all there. Wayland always is (Alpine waits for wayland-libs-server): the Wayland
# parts of Qt, imv and others, which only find X11 without
alpine_extras() {
    local r
    # GTK's own icons (folders, buttons, file types): every GTK program counts on them, none asks
    case "$ALPINE_DONE" in *" adwaita-icon-theme "*) ;; *" gtk4.0 "*|*" gtk+3.0 "*) echo adwaita-icon-theme ;; esac
    # glycin's other formats (HEIC: photos of phones; JPEG XL), which Alpine leaves out until asked,
    # and its previews for file managers
    case "$ALPINE_DONE" in *" glycin-image-rs "*)
        for r in glycin-heif glycin-jxl glycin-thumbnailer; do
            case "$ALPINE_DONE" in *" $r "*) ;; *) echo $r ;; esac
        done ;;
    esac
    # the same for KDE's previews: Qt alone reads neither webp and tiff nor avif, HEIC and JPEG XL
    case "$ALPINE_DONE" in *" kio-extras "*)
        for r in qt6-qtimageformats kimageformats; do
            case "$ALPINE_DONE" in *" $r "*) ;; *) echo $r ;; esac
        done ;;
    esac
    for r in $ALPINE_REPOS; do
        alpine_index "$r" > /dev/null
        awk -v have="$ALPINE_DONE" 'BEGIN { n = split(have, a, " "); for (k = 1; k <= n; k++) h[a[k]] = 1; h["wayland-libs-server"] = 1 }
            function out(k, m, q) {
                if (i == "" || (P in h)) return
                m = split(i, q, " ")
                for (k = 1; k <= m; k++) { sub(/[=<>~].*/, "", q[k]); if (!(q[k] in h)) return }
                print P
            }
            /^P:/ { P = substr($0, 3); i = "" }
            /^i:/ { i = substr($0, 3) }
            /^$/ { out(); i = "" }
            END { out() }' "$ALPINE_IDX"
    done
}

# apart_place <unpacked files> <loader>: into $DEST below $ALPINE_ROOT, with /lib and /usr/lib as
# one lib and all programs in bin; links, scripts and binaries then name that folder
apart_place() {
    local from=$1 loader=$2 R=$DEST$ALPINE_ROOT d l t theirs=
    _apart_path() {
        case "$1" in
            /usr/lib/*) echo "$ALPINE_ROOT/lib/${1#/usr/lib/}" ;;
            /lib/*) echo "$ALPINE_ROOT/lib/${1#/lib/}" ;;
            /usr/bin/*|/usr/sbin/*|/bin/*|/sbin/*) echo "$ALPINE_ROOT/bin/${1##*bin/}" ;;
            /usr/libexec/*|/usr/share/*) echo "$ALPINE_ROOT/${1#/usr/}" ;;
            /etc/*) echo "$ALPINE_ROOT$1" ;;
            *) echo "$1" ;;
        esac
    }
    while read -r l; do
        t=$(readlink "$l")
        case "$t" in
            /*) ;;
            */*) t=$(_normpath "$(dirname "${l#"$from"}")/$t") ;;
            # next to it; or meant so, but another package has it (pipewire-pulse -> pipewire)
            *) [ ! -e "${l%/*}/$t" ] && [ ! -L "${l%/*}/$t" ] || continue
               t=$(dirname "${l#"$from"}")/$t ;;
        esac
        t=$(_apart_path "$t")
        # /sbin/udevadm -> /bin/udevadm: one folder here, and the link would take the program's place
        if [ "$t" = "$(_apart_path "${l#"$from"}")" ]; then rm "$l"; else ln -sfn "$t" "$l"; fi
    done < <(find "$from" -type l)
    # a package for both Qt 6 and Qt 5: the second half stays out, its libraries are not here
    if grep -rqF libQt6Core.so.6 "$from"; then
        while read -r l; do rm -f "$l"; done < <(grep -rlF libQt5Core.so.5 "$from" || true)
    fi
    mkdir -p "$R"
    for d in usr/lib:lib lib:lib usr/bin:bin bin:bin usr/sbin:bin sbin:bin usr/libexec:libexec usr/share:share etc:etc; do
        [ -d "$from/${d%:*}" ] || continue
        mkdir -p "$R/${d#*:}"
        cp -a "$from/${d%:*}/." "$R/${d#*:}/"
    done
    rm -rf "$R"/share/{doc,man,info,gtk-doc}
    # Python looks for modules next to its real file, where only its own package's are: the folder of them all
    for l in "$R"/bin/python3.*; do
        d=$R/lib/${l##*/}
        [ -f "$l" ] && [ -d "$d" ] || continue
        install -d -m 755 "$d/site-packages"
        echo "$ALPINE_ROOT/lib/${l##*/}/site-packages" > "$d/site-packages/cig.pth"
        chmod 644 "$d/site-packages/cig.pth"
    done
    while read -r l; do
        case "$(head -c 2 "$l" | tr -d '\000')" in '#!') ;; *) continue ;; esac
        # what runs it (JavaScript, Python; a shell is a shell), then its paths, whole ones in quotes too
        sed -i -e "1{/^#! *[^ ]*\/\(env  *\)\{0,1\}\(sh\|bash\|ash\|dash\|busybox\)\( \|\$\)/!s,^#! */usr/bin/\(env  *\)\{0\,1\},#!$ALPINE_ROOT/bin/,;}" \
            -e "2,\$s,/usr/\(lib\|libexec\|share\|bin\)\([/\"']\),$ALPINE_ROOT/\1\2,g" \
            -e "2,\$s,\([\"']\)/usr\([\"']\),\1$ALPINE_ROOT\2,g" "$l"
    done < <(find "$R" -type f -perm -100)
    for l in "$R"/share/glycin-loaders/*/conf.d/*.conf; do
        [ ! -f "$l" ] || sed -i "s,/usr/libexec/,$ALPINE_ROOT/libexec/," "$l"
    done
    # previews; what a shortcut of KDE's starts (KRunner)
    for l in "$R"/share/thumbnailers/*.thumbnailer "$R"/share/kglobalaccel/*.desktop; do
        [ ! -f "$l" ] || [ -L "$l" ] || sed -i "s,^\(\(Try\)\{0\,1\}Exec=\)/usr/bin/,\1$ALPINE_ROOT/bin/," "$l"
    done
    # KDE's packages (a folder with a metadata.json: effects, applets, System Monitor's graphs): KDE takes
    # none whose files lead out of the folder, as links to each do, so the whole folder is one link
    link_dirs="${link_dirs:-} $(cd "$DEST" && { find "${ALPINE_ROOT#/}/share" -name metadata.json ! -path '*/share/icons/*' 2>/dev/null || true; } | sed 's,/metadata.json$,,' | sort | awk '!p || index($0, p "/") != 1 { print; p = $0 }')"
    for d in ${3:-}; do   # folders of its data packages: named here while smoke corrects the paths to them
        [ -e "$R/share/$d" ] || { mkdir -p "$R/share/$d"; theirs="$theirs $d"; }
    done
    "$SMOKE" _apart "$R" "$loader" || die "$name: cannot set its loader"
    for d in $theirs; do rmdir "$R/share/$d"; done
    # KDE's and GNOME's portals: no app sees the screen again without a question (src/smoke/apart.c). A version
    # where that could not be done does not offer the screen to apps at all
    for f in kde gnome; do
        l=$R/libexec/xdg-desktop-portal-$f
        [ -f "$l" ] || continue
        tr -d '\000' < "$l" > "$DEST/.portal"
        if ! grep -q persist_none "$DEST/.portal" || grep -q persist_mode "$DEST/.portal"; then
            warn "$name: this version's question before sharing the screen is not known here: sharing it is left out"
            sed -i 's/org\.freedesktop\.impl\.portal\.ScreenCast;//' "$R/share/xdg-desktop-portal/portals/$f.portal"
        fi
        rm "$DEST/.portal"
    done
}

# apart_box <Alpine package's desktop files>: B, a box by default (docs/box.md); b, only when the user
# turns it on: file managers and terminals are of no use in one, and a desktop's own parts would
# take everything started from them along
apart_box() {
    local f b=b
    for f in "$1"/share/applications/*.desktop; do
        [ -f "$f" ] || continue
        ! grep -qE '^Categories=(.*;)?(FileManager|TerminalEmulator)(;|$)' "$f" || { echo b; return 0; }
        grep -qiE '^(NoDisplay|Terminal)=true' "$f" || b=B
    done
    echo $b
}

# apart_programs: /usr/bin/<program> for each of the package's own, its settings and menu entries
apart_programs() {
    local f own box R=$DEST$ALPINE_ROOT
    box="pledge -$(apart_box "$R") ${name#alpine-} -- "
    case " $ALPINE_OWN_SANDBOX " in *" ${name#alpine-} "*)
        box=; f=$R/lib/${name#alpine-}/${name#alpine-}-launcher.sh   # it would follow its link into the package's folder
        grep -q '^PROGDIR=' "$f" && [ -f "${f%/*}/chrome-sandbox" ] || die "$name: Alpine's package has changed"
        sed -i "s|^PROGDIR=.*|PROGDIR=$ALPINE_ROOT/lib/${name#alpine-}|" "$f"
        # KDE's wallet never answers it, and no page loads (2027-01-01, laptop): its own store there, as without KDE
        mkdir -p "$R/etc/${name#alpine-}"
        cat > "$R/etc/${name#alpine-}/cig.conf" <<'EOF'
# On KDE Chromium waits for the wallet for ever. Its own store: saved passwords are then as safe as your home folder
case "${XDG_CURRENT_DESKTOP:-}" in *KDE*) CHROMIUM_FLAGS="$CHROMIUM_FLAGS --password-store=basic" ;; esac
EOF
        chmod 644 "$R/etc/${name#alpine-}/cig.conf" ;;
    esac
    mkdir -p "$DEST/usr/bin"
    # Mozilla's programs load libraries from a folder of their own
    own=$(cd "$R/lib" 2>/dev/null && for f in */libxul.so; do [ ! -f "$f" ] || echo "export LD_LIBRARY_PATH=\$A/lib/${f%/*}"; done) || own=
    # with Flatpak installed there are user namespaces, which their sandbox would try and the box refuses: every
    # page crashed. As without: its other parts stay on
    [ -z "$own" ] || own="$own
export MOZ_ASSUME_USER_NS=0"
    for f in "$R"/bin/*; do
        # a link names its place on the system (GNOME's scripts lie in share)
        [ -L "$f" ] || { [ -f "$f" ] && [ -x "$f" ]; } || continue
        cat > "$DEST/usr/bin/${f##*/}" <<EOF
#!/bin/sh
# ${f##*/} from Alpine Linux, with its own libraries in $ALPINE_ROOT (docs/alpine.md)
A=$ALPINE_ROOT V=/var/lib/alpine-apps
export XDG_DATA_DIRS="\$A/share:\$V/share:\${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
export GSETTINGS_SCHEMA_DIR=\$V/schemas QT_PLUGIN_PATH=\$A/lib/qt5/plugins:\$A/lib/qt6/plugins
export QML_IMPORT_PATH=\$A/lib/qt6/qml XDG_CONFIG_DIRS="\$A/etc/xdg:\$V/xdg:\${XDG_CONFIG_DIRS:-/etc/xdg}"
export QT_QPA_PLATFORM="\${QT_QPA_PLATFORM:-wayland}"
export GI_TYPELIB_PATH=\$A/lib/girepository-1.0   # GNOME's programs in JavaScript and Python
# GStreamer (video, sound) looks next to its library's real file, where only its own package's parts are
export GST_PLUGIN_SYSTEM_PATH_1_0=\$A/lib/gstreamer-1.0
# only bwrap is there: what starts GNOME's image loaders shut in (src/pledge/glycin.c). First: with Flatpak there
# is a /usr/bin/bwrap, which pledge gives no namespaces here, and GTK dies without its icons
case "\$PATH" in /usr/lib/cig/glycin:*) ;; *) export PATH="/usr/lib/cig/glycin:\$PATH" ;; esac
# ICU looks for its data only where Alpine has it (Thunderbird crashes without)
for d in \$A/share/icu/*/icudt*.dat; do [ ! -f "\$d" ] || export ICU_DATA="\${d%/*}"; done
$own
exec $box\$A/bin/${f##*/} "\$@"
EOF
        chmod 755 "$DEST/usr/bin/${f##*/}"
    done
    # the program's own settings: where it reads them and a user edits them (/etc/gimp)
    for f in "$R"/etc/*; do
        case "${f##*/}" in xdg|ssl|fonts|dbus-1|pam.d|"*") continue ;; esac
        mkdir -p "$DEST/etc"; mv "$f" "$DEST/etc/"
    done
    if [ -d "$R/share/applications" ]; then
        mkdir -p "$DEST/usr/share"
        mv "$R/share/applications" "$DEST/usr/share/"
        # started by its command, and not through D-Bus (GNOME's: no service of theirs is installed)
        sed -i -e "s,^\(Try\)\{0\,1\}Exec=/usr/bin/,\1Exec=," -e /^DBusActivatable=/d "$DEST"/usr/share/applications/*.desktop
        # Firefox's name the program in its folder (/usr/lib/firefox/firefox): its command, too, which
        # knows where the libraries are and keeps it in its box
        for f in "$DEST"/usr/bin/*; do
            [ -f "$f" ] || continue
            sed -i "s,^\(\(Try\)\{0\,1\}Exec=\)/usr/lib/[^ ]*/${f##*/}\( \|\$\),\1${f##*/}\3," "$DEST"/usr/share/applications/*.desktop
        done
        for f in "$R"/share/kglobalaccel/*.desktop; do   # KDE's shortcuts (Dolphin: Meta+E): the same files
            [ ! -L "$f" ] || ln -sfn "/usr/share/applications/${f##*/}" "$f"
        done
    fi
}

# apart_loader_recipe: alpine-app-loader, the folder's loader (cig's musl under another name) and
# its library list
apart_loader_recipe() {
    mkdir -p "${ALPINE_OUT:-$CIG_VAR/local/packages}/alpine-app-loader"
    cat > "${ALPINE_OUT:-$CIG_VAR/local/packages}/alpine-app-loader/recipe" <<EOF
# alpine-app-loader - what Alpine's desktop programs start with (lib/alpine.sh, docs/alpine.md)
name=alpine-app-loader
version=1
rel=$ALPINE_REL
license="GPL-3.0-or-later"
depends="musl"
style=custom
alpine_sum=none
do_build() { :; }
do_install() {
    mkdir -p "\$DEST$ALPINE_ROOT/lib" "\$DEST$ALPINE_ROOT/etc"
    ln -s /usr/lib/libc.so "\$DEST$ALPINE_ROOT/lib/ld.so"
    echo $ALPINE_ROOT/lib > "\$DEST$ALPINE_ROOT/etc/ld-musl-x86_64.path"
    ln -s $ALPINE_ROOT/lib "\$DEST/usr/lib/lib"   # the whole path: a relative one stays in this package
    ln -s $ALPINE_ROOT/share "\$DEST/usr/lib/share"
    ln -s $ALPINE_ROOT/libexec "\$DEST/usr/lib/libexec"
    ln -s $ALPINE_ROOT/bin "\$DEST/usr/lib/bin"
    ln -s $ALPINE_ROOT/bin "\$DEST/usr/lib/sbin"
}
EOF
}

# apart_caches (a program's post_install): GTK aborts without compiled schemas. Alpine's tools
# make them, as the build user, and root copies the result. And the list of what opens which files
apart_caches() {
    cat <<'EOF'
post_install() {
    local A=/usr/lib/alpine V=/var/lib/alpine-apps t bad=0
    # (inside: smoke keeps post_install of a recipe, nothing beside it)
    # all of it: KDE's programs read the file of each type (image/avif.xml), GNOME's the cache. Written by
    # the build user: links are copied as links and then refused
    apart_types() {
        rm -rf "$2/mime.new"
        cp -dR "$1" "$2/mime.new" && rm -rf "$2/mime.new/packages" && [ -s "$2/mime.new/mime.cache" ] \
            && [ -z "$(find "$2/mime.new" ! -type f ! -type d)" ] \
            && chown -R 0:0 "$2/mime.new" && chmod -R u=rwX,go=rX "$2/mime.new" \
            && rm -rf "$2/mime" && mv "$2/mime.new" "$2/mime" && return 0
        rm -rf "$2/mime.new"; return 1
    }
    t=$(mktemp -d) || return 1
    chown _cigbuild "$t" && chmod 755 "$t" || { rm -rf "$t"; return 1; }
    mkdir -p "$V/schemas" "$V/share/applications"
    # which program opens which kind of file: GNOME's programs look only here (desktop-file-utils'
    # update-desktop-database writes the same)
    awk 'BEGIN { print "[MIME Cache]" }
        FNR == 1 { id = FILENAME; sub(/.*\//, "", id); here = 0 }
        /^\[/ { here = $0 == "[Desktop Entry]" }
        here && sub(/^MimeType *= */, "") {
            n = split($0, m, ";")
            for (k = 1; k <= n; k++) if (m[k] ~ /^[a-zA-Z0-9.+_\/-]+$/ && !((m[k], id) in had)) {
                had[m[k], id] = 1
                if (!(m[k] in by)) order[++c] = m[k]
                by[m[k]] = by[m[k]] id ";"
            }
        }
        END { for (k = 1; k <= c; k++) print order[k] "=" by[order[k]] }' /usr/share/applications/*.desktop > "$t/cache" \
        && install -m 644 "$t/cache" "$V/share/applications/mimeinfo.cache" || bad=1
    # KDE's programs (Dolphin) know only the programs of a menu, and only Plasma brings one: without it
    # "open with" is empty on dwl, sway and labwc. Plasma still takes its own (plasma-applications.menu)
    mkdir -p "$V/xdg/menus" && printf '%s\n' '<!DOCTYPE Menu PUBLIC "-//freedesktop//DTD Menu 1.0//EN"' \
        ' "http://www.freedesktop.org/standards/menu-spec/1.0/menu.dtd">' \
        '<Menu><Name>Applications</Name><DefaultAppDirs/><DefaultDirectoryDirs/><Include><All/></Include></Menu>' \
        > "$t/menu" && install -m 644 "$t/menu" "$V/xdg/menus/applications.menu" || bad=1
    if [ -x $A/bin/glib-compile-schemas ] && [ -d $A/share/glib-2.0/schemas ]; then
        smoke _as-builder _cigbuild -- $A/bin/glib-compile-schemas --targetdir="$t" $A/share/glib-2.0/schemas \
            && [ ! -L "$t/gschemas.compiled" ] \
            && install -m 644 "$t/gschemas.compiled" "$V/schemas/gschemas.compiled" || bad=1
    fi
    if [ -x $A/bin/update-mime-database ] && [ -d $A/share/mime/packages ]; then
        smoke _as-builder _cigbuild -- sh -c "mkdir $t/mime && cp -rL $A/share/mime/packages $t/mime/ && $A/bin/update-mime-database $t/mime" > /dev/null 2>&1 \
            && apart_types "$t/mime" "$V/share" || bad=1
    fi
    rm -rf "$t"
    # Plasma's and GNOME's folders are made from their parts' (packages/plasma, packages/gnome)
    for t in plasma gnome; do [ ! -x /usr/lib/cig/$t/prepare ] || /usr/lib/cig/$t/prepare || bad=1; done
    return $bad
}
EOF
}

# alpine_settle <package>: the dependencies of all recipes this import wrote, now that all are known.
# Some of Alpine's packages need each other (Qt 6: qtbase-x11 and qtbase-wayland), which smoke
# refuses. Inside such a circle no package names another; <package>, the one asked for, names them
# all. The same whichever of them came first, so two programs agree on it
declare -A ALPINE_DEPS=()
alpine_uncircle() {   # "name dep dep ..." a line, on stdin; the same, without circles
    awk -v top="$1" '
        function visit(v, k, w, c) {
            idx[v] = low[v] = ++count; stack[++sp] = v; on[v] = 1
            for (k = 1; k <= n[v]; k++) {
                w = dep[v, k]
                if (!(w in idx)) { visit(w); if (low[w] < low[v]) low[v] = low[w] }
                else if (on[w] && idx[w] < low[v]) low[v] = idx[w]
            }
            if (low[v] == idx[v]) {
                do { w = stack[sp--]; on[w] = 0; comp[w] = v; size[v]++ } while (w != v)
            }
        }
        { name[NR] = $1; n[$1] = NF - 1; for (k = 2; k <= NF; k++) dep[$1, k - 1] = $k }
        END {
            for (r = 1; r <= NR; r++) if (!(name[r] in idx)) visit(name[r])
            for (r = 1; r <= NR; r++) {
                v = name[r]; out = v; split("", has)
                for (k = 1; k <= n[v]; k++)
                    if (comp[dep[v, k]] != comp[v]) { out = out " " dep[v, k]; has[dep[v, k]] = 1 }
                if (v == top)
                    for (q = 1; q <= NR; q++)
                        if (name[q] != v && size[comp[name[q]]] > 1 && !(name[q] in has)) out = out " " name[q]
                print out
            }
        }'
}
alpine_settle() {
    local n deps r file2
    while read -r n deps; do
        r="${ALPINE_OUT:-$CIG_VAR/local/packages}/$n/recipe"
        sed -i "s|^depends=.*|depends=\"$deps\"|" "$r"
        # packed earlier, when this system had other libraries: the package must name today's
        file2="$CIG_VAR/pkgs/$n-$(sed -n 's/^version=//p' "$r")-$(sed -n 's/^rel=//p' "$r").tar.gz"
        if [ -f "$file2" ] && [ "$(tar -xzOf "$file2" ./.PKGINFO | sed -n 's/^depends="\(.*\)"$/\1/p')" != "$deps" ]; then
            rm -f "$file2" "$file2.sha256"
        fi
    done < <(for n in "${!ALPINE_DEPS[@]}"; do echo "$n ${ALPINE_DEPS[$n]}"; done | sort | alpine_uncircle "$1")
}

ALPINE_DONE=" " ALPINE_APART= ALPINE_TOP=
ALPINE_OUT=   # where recipes are written; empty: $CIG_VAR/local/packages
# a folder, while several programs are read in one go: what was found out about a library they
# share (its recipe, its dependencies, whom to read next), the same for all of them
ALPINE_KEPT=
# the rel of what is imported: higher when cig places Alpine's files in another way, so that
# smoke update puts the same version in again. 2: the folder of their own (0.6.2), 3: Qt's strings
ALPINE_REL=3
# and one more for these alone (0.7.1: a game's data in a package of their own; Chromium beside KDE's wallet)
ALPINE_REL_MORE="chromium supertuxkart supertux luanti blender okular"
alpine_rel() { case " $ALPINE_REL_MORE " in *" $1 "*) echo $((ALPINE_REL + 1)) ;; *) echo "$ALPINE_REL" ;; esac; }
# alpine_shares <a recipe's depends>: the folders of share that a program's data packages bring
# (supertuxkart-data, luanti-common): the program names them, and its own package does not have them
alpine_shares() {
    local d r f
    for d in $1; do
        case "$d" in alpine-app-*-data|alpine-app-*-common|alpine-app-*-shared|alpine-app-*-assets) ;; *) continue ;; esac
        r="${ALPINE_OUT:-$CIG_VAR/local/packages}/$d/recipe"
        f="$CIG_VAR/sources/$(sed -n 's/^source="\([^:"]*\)::.*/\1/p' "$r")"
        # the system's own folders stay the system's; the names go into a recipe: nothing odd
        { gzip -dc "$f" | tar -tf - 2>/dev/null || true; } | sed -n 's,^\(\./\)\{0\,1\}usr/share/\([A-Za-z0-9+._-]*\)/.*,\2,p'
    done | sort -u | { grep -vxE 'applications|bash-completion|config.kcfg|dbus-1|doc|fish|fonts|glib-2.0|help|icons|info|licenses|locale|man|metainfo|appdata|mime|pixmaps|qlogging-categories6|zoneinfo|zsh' || true; } | tr '\n' ' '
}
# alpine_checked <name> <C: value> <apk>: this very file passed all checks when an earlier import
# wrote its recipe (hundreds for a desktop program; the build checks each again)
alpine_checked() {
    local r="$CIG_VAR/local/packages/$1/recipe"
    [ -f "$r" ] && grep -qxF "alpine_sum=\"$2\"" "$r" && grep -qxF "sha256=\"$(sha256sum "$3" | cut -d' ' -f1)\"" "$r"
}
# alpine_import <name>: a local recipe alpine-<name> (and for what it needs), then built
alpine_import() {
    local want=$1 repo rec P V C D L T url file sum deps d dn owner prov n t loader extra walk= keep= shares=
    case "$ALPINE_DONE" in *" $want "*) return 0 ;; esac
    ALPINE_DONE="$ALPINE_DONE$want "
    if [ -n "$ALPINE_KEPT" ] && [ -n "$ALPINE_APART" ] && ! alpine_top "$want"; then
        keep=$ALPINE_KEPT/$want n=$(alpine_name "$want")
        if [ -f "$keep/recipe" ]; then
            read -r ALPINE_DEPS[$n] < "$keep/deps"
            mkdir -p "$ALPINE_OUT/$n"; cp "$keep/recipe" "$ALPINE_OUT/$n/recipe"
            for d in $(cat "$keep/walk"); do alpine_import "$d"; done
            return 0
        fi
    fi
    alpine_find P "$want" || die "$want: no such package in Alpine $ALPINE_BRANCH ($ALPINE_REPOS)"
    repo=$FOUND_REPO; rec=$FOUND_REC
    P=$(field P "$rec"); V=$(field V "$rec"); C=$(field C "$rec"); D=$(field D "$rec")
    L=$(field L "$rec"); T=$(field T "$rec")
    [ -n "$ALPINE_APART" ] || ! own_libs "$rec" || die "$P: cig has these libraries itself: smoke add gcc-libs"
    [ "$(field A "$rec")" = x86_64 ] || [ "$(field A "$rec")" = noarch ] || die "$P: not for x86_64"
    case "$P$V" in *[!A-Za-z0-9+._-]*) die "$P $V: odd characters" ;; esac
    # these go into a recipe that cigbuild sources as root: nothing the shell would act on
    case "$L" in *[!A-Za-z0-9\ +._:\(\)-]*) L="LicenseRef-unknown (Alpine's text had odd characters)" ;; esac
    [[ "$C" =~ ^Q1[A-Za-z0-9+/]+=*$ ]] || die "$P: odd checksum field in Alpine's index"

    # the package itself: checked now, pinned in the recipe, checked again at build time
    file="$P-$V.apk"
    url="$ALPINE_MIRROR/$ALPINE_BRANCH/$repo/x86_64/$file"
    mkdir -p "$CIG_VAR/sources"
    if [ ! -s "$CIG_VAR/sources/$file" ]; then
        info "$P: downloading $file (Alpine $ALPINE_BRANCH $repo)"
        fetch "$url" "$CIG_VAR/sources/$file" || die "download failed: $url"
    fi
    t=$(alpine_tmp) || die "$P: no folder to unpack in"
    d=0
    if ! alpine_top "$P" && alpine_checked "$(alpine_name "$P")" "$C" "$CIG_VAR/sources/$file"; then :
    else (alpine_unpack "$CIG_VAR/sources/$file" "$C" "$t/files") || d=$?; fi
    if [ $d = 2 ]; then   # the file itself is good: kept
        rm -rf "$t"
        die "$P: not unpacked"
    elif [ $d != 0 ]; then
        rm -rf "$t" "$CIG_VAR/sources/$file"
        die "$file failed its checks: deleted"
    fi
    if [ -z "$ALPINE_APART" ] && alpine_top "$P" && alpine_desktop "$t/files" "$D"; then
        ALPINE_APART=1
        apart_loader_recipe
        info "$P is a desktop program: its libraries come from Alpine too, apart from cig's, in $ALPINE_ROOT"
    fi
    rm -rf "$t"
    sum=$(sha256sum "$CIG_VAR/sources/$file" | cut -d' ' -f1)
    n=$(alpine_name "$P")

    # dependencies: cig's own where this system has them, Alpine's otherwise (the system is
    # SMOKE_ROOT's when set: the installer imports for the new system). Apart: all Alpine's but musl
    deps="${ALPINE_APART:+musl alpine-app-loader}"
    for d in $D; do
        case "$d" in '!'*) continue ;; esac
        dn=${d%%[=<>~]*}
        if [ -n "$ALPINE_APART" ]; then
            # built for both Qt 6 and Qt 5 (Breeze, for old programs): only the first half is taken
            case "$dn: $D " in so:lib[QK][tF]5*:*\ so:libQt6Core.so.6\ *) continue ;; esac
            case "$dn" in
                so:libc.musl-*|pc:*|/*|musl|busybox*|alpine-baselayout*) continue ;;
                cmd:*) ! has_cmd "${dn#cmd:}" || continue ;;
                # two packages have this file, English only or everything, and some programs name
                # the second: in one folder for all it is always that one
                icu-data|icu-data-en) dn=icu-data-full ;;
                # PipeWire in its place, as Alpine offers it: two sound servers would want one card
                pulseaudio) dn=pipewire-pulse ;;
            esac
            if alpine_find P "$dn"; then prov=$dn
            elif alpine_find p "$dn"; then prov=$(field P "$FOUND_REC")
            else die "$P needs $dn: nothing in Alpine provides it"; fi
            alpine_import "$prov"; deps="$deps $(alpine_name "$prov")" walk="$walk $prov"
            continue
        fi
        case "$dn" in
            so:libc.musl-*) deps="$deps musl" ;;
            so:*)
                if owner=$(farm_owner "lib/${dn#so:}") && ! to_refresh "$owner"; then deps="$deps $owner"
                else
                    alpine_find p "$dn" || die "$P needs $dn: nothing in Alpine provides it"
                    if own_libs "$FOUND_REC"; then deps="$deps gcc-libs"; continue; fi
                    prov=$(field P "$FOUND_REC")
                    alpine_import "$prov"; deps="$deps alpine-$(tr 'A-Z' 'a-z' <<< "$prov")"
                fi ;;
            cmd:*)
                ! has_cmd "${dn#cmd:}" || to_refresh "$(farm_owner "bin/${dn#cmd:}")" || continue
                alpine_find p "$dn" || die "$P needs $dn: nothing in Alpine provides it"
                prov=$(field P "$FOUND_REC")
                alpine_import "$prov"; deps="$deps alpine-$(tr 'A-Z' 'a-z' <<< "$prov")" ;;
            pc:*) ;;                       # build-time only
            ncurses-terminfo*) deps="$deps ncurses" ;;   # fish: the same files are in cig's ncurses
            /*) [ -e "${SMOKE_ROOT:-}$dn" ] || warn "$P wants $dn, which this system does not have" ;;
            *)
                if [ -f "$CIG_REPO/packages/$dn/recipe" ]; then deps="$deps $dn"
                else   # a package, or a name some package provides (pkgconfig: pkgconf)
                    if alpine_find P "$dn"; then prov=$dn
                    elif alpine_find p "$dn"; then prov=$(field P "$FOUND_REC")
                    else die "$P needs $dn: no such package in Alpine $ALPINE_BRANCH, and none provides it"; fi
                    if [ -f "$CIG_REPO/packages/$prov/recipe" ]; then deps="$deps $prov"
                    elif own_libs "$FOUND_REC"; then deps="$deps gcc-libs"
                    else alpine_import "$prov"; deps="$deps alpine-$(tr 'A-Z' 'a-z' <<< "$prov")"; fi
                fi ;;
        esac
    done
    loader=/lib/alpine/lib/ld.so
    if [ -n "$ALPINE_APART" ] && alpine_top "$P"; then
        while extra=$(alpine_extras | sed -n 1p); [ -n "$extra" ]; do   # one may bring the next
            alpine_import "$extra"; deps="$deps $(alpine_name "$extra")"
        done
    fi
    if [ -n "$ALPINE_APART" ]; then
        case " $ALPINE_NO_HARDENED_MALLOC " in *" $P "*)
            loader=/lib/alpine/lib/ldp.so
            alpine_import musl; deps="$deps alpine-app-musl" walk="$walk musl" ;;
        esac
    fi
    deps=$(tr ' ' '\n' <<< "$deps" | awk 'NF && !s[$0]++' | tr '\n' ' ' | sed 's/ $//')

    ALPINE_DEPS[$n]=$deps
    mkdir -p "${ALPINE_OUT:-$CIG_VAR/local/packages}/$n"
    cat > "${ALPINE_OUT:-$CIG_VAR/local/packages}/$n/recipe" <<EOF
# $n - $T
# Imported from Alpine Linux by cigbuild alpine ($(date -u +%Y-%m-%d)): $P $V, Alpine $ALPINE_BRANCH
# $repo, x86_64. Alpine's build, not compiled here. Checked: the index's signature, the
# package's own signature and both checksums (lib/alpine.sh); run cigbuild alpine $P again
# for a newer version.
name=$n
version=${V//-/_}
rel=$(alpine_rel "$P")
license="$L"
source="$file::$url"
sha256="$sum"
signature="-"
depends="$deps"
noextract=1
style=custom
alpine_sum="$C"
do_build() { :; }
EOF
    if [ -z "$ALPINE_APART" ]; then
        extra=
        case " $ALPINE_PLEDGED " in *" $P "*) extra=" alpine_pledged $P \"\$ALPINE_FLATPAK_ENV\";" ;; esac
        [ "$P" != fuse3 ] || extra=" alpine_fusermount;"
        echo "do_install() { alpine_unpack \"\$CIG_VAR/sources/$file\" \"\$alpine_sum\" \"\$DEST\";$extra }"
    else
        ! alpine_top "$P" || shares=$(alpine_shares "$deps")
        echo "nostrip=1"
        echo "do_install() {"
        echo "    alpine_unpack \"\$CIG_VAR/sources/$file\" \"\$alpine_sum\" \"\$WORK/apk\""
        echo "    apart_place \"\$WORK/apk\" $loader${shares:+ \"$shares\"}"
        [ "$P" != musl ] || echo "    ln -s ld-musl-x86_64.so.1 \"\$DEST$ALPINE_ROOT/lib/ldp.so\""
        ! alpine_top "$P" || echo "    apart_programs"
        echo "}"
        ! alpine_top "$P" || case " $ALPINE_OWN_SANDBOX " in
            *" $P "*)
                echo "copy_files=\"${ALPINE_ROOT#/}/lib/$P/$P\""
                apart_caches | sed "s|^post_install() {\$|&\n    chown root:root $ALPINE_ROOT/lib/$P/chrome-sandbox \&\& chmod 4755 $ALPINE_ROOT/lib/$P/chrome-sandbox \|\| return 1|" ;;
            *) apart_caches ;;
        esac
    fi >> "${ALPINE_OUT:-$CIG_VAR/local/packages}/$n/recipe"
    if [ -n "$keep" ]; then
        mkdir -p "$keep"; echo "$deps" > "$keep/deps"; echo "$walk" > "$keep/walk"; cp "$ALPINE_OUT/$n/recipe" "$keep/recipe"
    fi
    # in an update one line for each program instead (alpine_refresh): hundreds of these looked like a new system
    [ -n "$ALPINE_KEPT" ] || info "$n: recipe $CIG_VAR/local/packages/$n/recipe (depends: ${deps:-nothing})"
}

# alpine_set <name>: several packages that belong together (alpine-sets: Plasma's), as the one package
# alpine-set-<name>, which only names them. All of them apart, whatever they are: SDDM has no menu
# entry, and would get cig's libraries. No commands in /usr/bin: cig's own package starts them. But a
# set's programs ("program" in alpine-sets) are the packages that smoke add gives: one copy of each.
# A "system" set is not apart: what smoke add <package> gives, and no caches for desktop programs
alpine_set() {
    local n=alpine-set-$1 list p extra deps= apart=1 out="${ALPINE_OUT:-$CIG_VAR/local/packages}" version
    list=$(awk -v s="$1" '!/^#/ && $1 == s { print $2 }' "$CIG_REPO/alpine-sets")
    [ -n "$list" ] || die "$1: no such set (alpine-sets)"
    ALPINE_TOP=$(awk -v s="$1" '!/^#/ && $1 == s && $3 == "program" { printf "%s ", $2 }' "$CIG_REPO/alpine-sets")
    ! awk -v s="$1" '!/^#/ && $1 == s && $3 == "system" { f = 1 } END { exit !f }' "$CIG_REPO/alpine-sets" || apart=
    ALPINE_DONE=" " ALPINE_APART=$apart ALPINE_DEPS=()
    [ -z "$apart" ] || apart_loader_recipe
    for p in $list; do alpine_import "$p"; deps="$deps $(alpine_name "$p")"; done
    while [ -n "$apart" ] && extra=$(alpine_extras | sed -n 1p) && [ -n "$extra" ]; do
        alpine_import "$extra"; deps="$deps $(alpine_name "$extra")"
    done
    deps=$(tr ' ' '\n' <<< "$deps" | awk 'NF && !s[$0]++' | tr '\n' ' ' | sed 's/ $//')
    # its version changes with any of theirs: then what cig prepares from their files is made again
    version=$(for p in "${!ALPINE_DEPS[@]}"; do echo "$p $(sed -n 's/^version=//p' "$out/$p/recipe")"; done | sort | cksum | cut -d' ' -f1)
    ALPINE_DEPS[$n]=$deps
    mkdir -p "$out/$n"
    {
        echo "# $n - ${#ALPINE_DEPS[@]} packages from Alpine Linux that belong together (alpine-sets, docs/alpine.md)"
        printf 'name=%s\nversion=%s\nrel=%s\nlicense="-"\nsource=""\ndepends="%s"\nstyle=custom\n' "$n" "$version" "$ALPINE_REL" "$deps"
        echo 'do_build() { :; }'
        echo 'do_install() { :; }'
        [ -z "$apart" ] || apart_caches
    } > "$out/$n/recipe"
    alpine_settle "$n"
    info "$n: ${#ALPINE_DEPS[@]} packages"
}

# alpine_outdated: "<package> <installed> <Alpine's>" for each installed one that Alpine's index has
# in another version or that an older cig placed; "-" as Alpine's: it is no longer there. What
# nothing needs any more is left out: no program names it, so it would be outdated for ever. The
# index is signed and never older than the last one, so another version is the one to have
alpine_outdated() {
    local r idx=()
    for r in $ALPINE_REPOS; do idx+=("$CIG_VAR/alpine/$ALPINE_BRANCH/$r/APKINDEX"); done
    awk -v rel="$ALPINE_REL" -v more=" $ALPINE_REL_MORE " '
        /^P:/ { p = tolower(substr($0, 3)) }
        /^V:/ { if (!(p in v)) { v[p] = substr($0, 3); gsub(/-/, "_", v[p]) } }
        FILENAME ~ /INVENTORY$/ && !/^#/ { have[$1] = $2; needs[$1] = $4; order[++c] = $1; if ($3 != "dependency") todo[++t] = $1 }
        END {
            for (k = 1; k <= t; k++) if (!(todo[k] in used)) {
                used[todo[k]]; m = split(needs[todo[k]], d, ",")
                for (j = 1; j <= m; j++) if (d[j] in have) todo[++t] = d[j]
            }
            for (k = 1; k <= c; k++) {
                p = order[k]
                if (p !~ /^alpine-/ || p ~ /^alpine-(app-loader$|set-)/ || !(p in used)) continue
                n = substr(p, 8)
                if (!(n in v) && n ~ /^app-/) n = substr(n, 5)
                else if (n ~ /^app-/ && substr(n, 5) in v) n = substr(n, 5)
                r = rel + (index(more, " " n " ") > 0)
                if (!(n in v)) print p, have[p], "-"
                else if (have[p] != v[n] "-" r) print p, have[p], v[n] "-" r
            }
        }' "${idx[@]}" "${SMOKE_ROOT:-}/usr/pkg/INVENTORY"
}

# alpine_touched: of the programs and sets installed, those that are in alpine_outdated's list (stdin) or need one
# that is; and a set that alpine-sets now gives another package. Only they are read again: one program's new
# rel had the hundreds of Plasma's read, and a line for each, as if the whole system were updated (0.7.0)
alpine_touched() {
    awk '
        FILENAME == "-" { if ($3 != "-") hit[$1]; next }
        /^#/ { next }
        FILENAME ~ /alpine-sets$/ { lists[$1] = lists[$1] " " $2; next }
        { needs[$1] = $4; if ($1 ~ /^alpine-set-/ || ($1 ~ /^alpine-/ && $1 !~ /^alpine-app-/ && $3 == "explicit")) top[++c] = $1 }
        function touched(t,    todo, seen, n, k, j, m, d) {
            todo[n = 1] = t; seen[t]
            for (k = 1; k <= n; k++) {
                if (todo[k] in hit) return 1
                m = split(needs[todo[k]], d, ",")
                for (j = 1; j <= m; j++) if (!(d[j] in seen)) { seen[d[j]]; todo[++n] = d[j] }
            }
            if (t !~ /^alpine-set-/) return 0
            m = split(tolower(lists[substr(t, 12)]), d, " ")
            for (j = 1; j <= m; j++) if (index("," needs[t] ",", ",alpine-" d[j] ",") + index("," needs[t] ",", ",alpine-app-" d[j] ",") == 0) return 1
            return 0
        }
        END { for (k = 1; k <= c; k++) if (touched(top[k])) print substr(top[k], 8) }
    ' - "$CIG_REPO/alpine-sets" "${SMOKE_ROOT:-}/usr/pkg/INVENTORY"
}

# alpine_refresh [--check]: for smoke update. The recipes of the installed programs from Alpine as
# Alpine has them today; smoke then updates what differs. A program that cannot be read any more
# (gone from Alpine) keeps the recipes it has
alpine_refresh() {
    local r p top list out keep=
    for r in $ALPINE_REPOS; do alpine_index "$r"; done
    list=$(alpine_outdated)
    if [ -z "$list" ]; then info "programs from Alpine: up to date"; return 0; fi
    while read -r p r top; do
        [ "$top" != - ] || warn "$p: no longer in Alpine $ALPINE_BRANCH: it stays as it is and gets no updates"
    done <<< "$list"
    grep -qv ' -$' <<< "$list" || return 0
    if [ "${1:-}" = --check ]; then
        echo "Programs from Alpine that would be updated:"
        awk '$3 != "-" { if ($1 ~ /^alpine-app-/) n++; else print "  " $1, $2, "->", $3 }
             END { if (n) print "  and", n, "of their libraries" }' <<< "$list"
        return 0
    fi
    mkdir -p "$CIG_VAR/local"; ALPINE_KEPT=$(mktemp -d "$CIG_VAR/local/refresh.XXXXXX")
    for top in $(alpine_touched <<< "$list"); do
        case "$top" in set-*) p=$top ;; *)
        p=$(for r in $ALPINE_REPOS; do sed -n 's/^P://p' "$CIG_VAR/alpine/$ALPINE_BRANCH/$r/APKINDEX"; done |
            awk -v n="$top" '!f && tolower($0) == n { print; f = 1 }')   # to the end: sed must not lose its reader
        [ -n "$p" ] || continue ;;
        esac
        info "$top: reading its recipes and those of what it needs again (nothing is installed yet)"
        # beside the recipes in use: all of a program's are taken over, or none
        out=$(mktemp -d "$CIG_VAR/local/refresh.XXXXXX")
        if ( ALPINE_OUT=$out; alpine_read "$p" ); then
            mkdir -p "$CIG_VAR/local/packages"
            for r in "$out"/*; do   # each recipe whole, by a rename: a full disk or a power cut leaves no half ones
                rm -rf "$CIG_VAR/local/packages/${r##*/}"
                mv "$r" "$CIG_VAR/local/packages/"
            done
        else
            keep="$keep alpine-$top"
        fi
        rm -rf "$out"
    done
    rm -rf "$ALPINE_KEPT"; ALPINE_KEPT=
    [ -z "$keep" ] || warn "not read (above), they stay as they are:$keep"
}

# alpine_read <Alpine's name | set-<name>>: the recipes of a program, or a set, and all it needs
alpine_read() {
    case "$1" in set-*) alpine_set "${1#set-}"; return ;; esac
    ALPINE_DONE=" " ALPINE_APART= ALPINE_TOP=$1 ALPINE_DEPS=()
    alpine_import "$1" && alpine_settle "alpine-$(tr 'A-Z' 'a-z' <<< "$1")"
}

alpine_main() {
    local p r
    command -v openssl > /dev/null || die "cigbuild alpine needs openssl (smoke add openssl)"
    if [ "$1" = --index ]; then   # only the indexes, checked: what smoke search reads
        for r in $ALPINE_REPOS; do
            alpine_index "$r"
            info "Alpine $ALPINE_BRANCH $r: $(grep -c '^P:' "$ALPINE_IDX") packages, index verified"
        done
        return 0
    fi
    if [ "$1" = --refresh ]; then shift; alpine_refresh "$@"; return; fi
    for p in "$@"; do alpine_read "$p"; done
    for p in "$@"; do pkg_build "alpine-$(tr 'A-Z' 'a-z' <<< "$p")"; done
    [ -n "${CIG_ALPINE_QUIET:-}" ] ||   # smoke add installs it itself
        echo "Install with: smoke add$(for p in "$@"; do printf ' alpine-%s' "$(tr 'A-Z' 'a-z' <<< "$p")"; done)"
}
