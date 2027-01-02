#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# test/apart.sh [<smoke>]: Alpine's desktop programs kept apart (lib/alpine.sh, src/smoke/apart.c):
# where the files of a made-up Alpine package go, and what is changed in them. Needs cc
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); CIG_REPO=$(cd "$HERE/../../.." && pwd)
SMOKE=${1:-$HERE/../smoke}; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
n=0 ok=0
is() { n=$((n + 1)); if [ "$2" = "$3" ]; then ok=$((ok + 1)); else echo "FAIL $1: got '$2', want '$3'"; fi; }
die() { echo "die: $*"; exit 1; }
. "$CIG_REPO/lib/fixlinks.sh"; . "$CIG_REPO/lib/alpine.sh"
name=test DEST=$T/dest F=$T/from R=$T/dest/usr/lib/alpine
mkdir -p "$F"/usr/{bin,lib/app,share/applications,share/man,libexec} "$F"/lib "$F"/usr/share/glycin-loaders/2/conf.d
cat > "$T/p.c" <<'C'
#include <stdio.h>
__attribute__((used)) static const __CHAR16_TYPE__ w[] = u"x\0/usr/lib/qt\0/usr/libexec\0/usr/share/own/w\0/usr/share/other/w\0/usr/local/lib\0/usr/libexec/h%1\0/usr/bin/w\0/usr/bin/prog\0/usr/sbin/prog\0/usr/bin/prog9";
int main(void) { puts("/usr/lib/gbm /usr/lib /usr/share/x"); puts("/usr/share/own/data"); puts("/usr/share/own"); puts("/usr/share/owner/y"); puts("/usr/share/fonts"); puts("'/usr/share/own'"); puts("/usr/libexec/own/help"); puts("/usr/lib"); puts("/usr/libexec"); puts("/usr/sbin/unix_chkpwd"); return 0; }
C
cc -o "$F/usr/bin/prog" "$T/p.c" -Wl,--dynamic-linker=/lib/ld-musl-x86_64.so.1 -Wl,-rpath,/usr/lib/app || exit 1
echo lib > "$F/lib/liba.so.1"; ln -s ../../lib/liba.so.1 "$F/usr/lib/liba.so"; ln -s liba.so.1 "$F/lib/liba.so.0"
ln -s other "$F/usr/bin/other-too"   # what it leads to is in another package
ln -s /usr/bin/prog "$F/usr/lib/app/prog"; echo '/usr/lib/text' > "$F/usr/share/plain"; chmod 755 "$F/usr/share/plain"
printf '#!/bin/sh\nexec /usr/lib/app/prog /usr/share/y /usr/local/z "$@"\n' > "$F/usr/bin/script"; chmod 755 "$F/usr/bin/script"
mkdir -p "$F/usr/share/own" "$F/usr/share/thumbnailers"; printf 'TryExec=/usr/bin/th\nExec=/usr/bin/th %%u\n' > "$F/usr/share/thumbnailers/t.thumbnailer"
mkdir -p "$F/usr/share/faces/one/contents" "$F/usr/share/icons/i"; : > "$F/usr/share/faces/one/metadata.json"; : > "$F/usr/share/faces/one/contents/f"   # a package of KDE's
: > "$F/usr/share/icons/i/metadata.json"
mkdir -p "$F/usr/share/kglobalaccel"; printf 'Exec=/usr/bin/runner\n' > "$F/usr/share/kglobalaccel/k.desktop"   # KRunner's: Alt+Space
echo 'Exec=/usr/libexec/loader' > "$F/usr/share/glycin-loaders/2/conf.d/a.conf"
printf '[Desktop Entry]\nExec=/usr/bin/prog %%u\nTryExec=/usr/bin/prog\nDBusActivatable=true\n' > "$F/usr/share/applications/p.desktop"
# Firefox's: the program in its folder, not its command
printf '[Desktop Action new]\nExec=/usr/lib/app/prog --new\n[Desktop Action helper]\nExec=/usr/lib/app/helper\n' >> "$F/usr/share/applications/p.desktop"
ln "$F/usr/bin/prog" "$F/usr/bin/prog2"   # one file, two names (unzip, zipinfo)
mkdir -p "$F/usr/share/app"; printf '#!/usr/bin/gjs -m\nf({prefix: %s, libdir: "/usr/lib", x: %s})\n' "'/usr'" "'/usr/local'" > "$F/usr/share/app/js"; chmod 755 "$F/usr/share/app/js"
ln -s ../share/app/js "$F/usr/bin/js"; printf '#!/usr/bin/env python3\n' > "$F/usr/bin/py"; chmod 755 "$F/usr/bin/py"
mkdir -p "$F/usr/lib/python3.14"; echo python > "$F/usr/bin/python3.14"; echo no > "$F/usr/bin/python3.14-config"; ln -s python3.14 "$F/usr/bin/python3"
mkdir -p "$F/usr/sbin"; printf '#!/bin/sh\n' > "$F/usr/sbin/unix_chkpwd"; chmod 755 "$F/usr/sbin/unix_chkpwd"   # Alpine's, without rights here
printf 'the program\n' > "$F/usr/bin/adm"; ln -s /usr/bin/adm "$F/usr/sbin/adm"; printf 'the daemon\n' > "$F/usr/sbin/dmn"; ln -s ../sbin/dmn "$F/usr/bin/dmn"   # eudev's udevadm
for x in own.gresource own.data; do printf "GVariant--------------------------------------------------------'/usr/share/own' '/usr/share/fonts' '/usr/libexec'\n" > "$F/usr/share/own/$x"; done
mkdir -p "$F/etc/own" "$F/etc/fonts"; echo set > "$F/etc/own/rc"; : > "$F/etc/fonts/x"
size=$(stat -c %s "$F/usr/bin/prog")
alpine_desktop "$F"; is "a desktop program" $? 0
mkdir -p "$T/nomenu/usr/bin" "$T/nomenu/usr/lib"; : > "$T/nomenu/usr/bin/bar"; tk() { alpine_desktop "$T/nomenu" "$1" && echo yes || echo no; }
is "without a menu entry: built on GTK or Qt" "$(tk 'so:libfmt.so.12 so:libgtk-3.so.0')$(tk 'so:libgtk-4.so.1')$(tk 'so:libQt6Gui.so.6')$(tk 'so:libgtk4-layer-shell.so.0')" yesyesyesyes
is "without a menu entry: draws with OpenGL" "$(tk 'so:libEGL.so.1')$(tk 'so:libGLESv2.so.2')$(tk 'x so:libGL.so.1')" yesyesyes
is "without a menu entry: anything else" "$(tk 'so:libc.musl-x86_64.so.1 so:libglib-2.0.so.0')$(tk 'so:libgtk-frdp.so')$(tk '')" nonono
rm "$T/nomenu/usr/bin/bar"; is "a library built on GTK, no program with it" "$(tk 'so:libgtk-4.so.1')" no
apart_place "$F" /lib/alpine/lib/ld.so
is "Qt's strings, two bytes a character" "$(strings -el "$R/bin/prog" | grep ^/ | tr '\n' ' ')" "/lib/lib/qt /lib/libexec /lib/share/own/w /usr/share/other/w /usr/local/lib /lib/libexec/h%1 /usr/bin/w /lib/bin/prog /lib/sbin/prog /usr/bin/prog9 "
is "the password helper stays where cig's is" "$(strings "$R/bin/prog" | grep chkpwd | tr '\n' ' ')" "/usr/sbin/unix_chkpwd "
is "one program in both of its folders" "$(cat "$R/bin/adm" "$R/bin/dmn" 2>&1 | tr '\n' ' ')" "the program the daemon "
is "GNOME's packed scripts: its own data, nothing else, no other file" "$(tr -d -- - < "$R/share/own/own.gresource") $(tr -d -- - < "$R/share/own/own.data")" "GVariant'/lib/share/own' '/usr/share/fonts' '/usr/libexec' GVariant'/usr/share/own' '/usr/share/fonts' '/usr/libexec'"
is "loader" "$(readelf -l "$R/bin/prog" | sed -n 's/.*interpreter: \(.*\)]/\1/p')" /lib/alpine/lib/ld.so
is "a second name of the same file" "$(readelf -l "$R/bin/prog2" | sed -n 's/.*interpreter: \(.*\)]/\1/p')" /lib/alpine/lib/ld.so
is "rpath" "$(readelf -d "$R/bin/prog" | sed -n 's/.*\[\(.*app\)\]/\1/p')" /lib/lib/app
is "strings" "$(strings "$R/bin/prog" | grep gbm)" "/lib/lib/gbm /usr/lib /usr/share/x"
is "its own data" "$(strings "$R/bin/prog" | grep -E '^/(usr/share|lib/share)/' | tr '\n' ' ')" "/lib/share/own/data /lib/share/own /usr/share/owner/y /usr/share/fonts "
# only "usr" -> "lib" (and the loader's path): the end of a string can be a word of its own (GTK's "lib" in "/usr/lib")
is "nothing else is changed" "$(cmp -l "$F/usr/bin/prog" "$R/bin/prog" | awk '{print $2 ">" $3}' | sort | uniq -c | awk '$1 > 3 {print $2}' | sort | tr '\n' ' ')" "162>142 163>151 165>154 "
is "whole strings" "$(strings "$R/bin/prog" | grep -E "^/(usr/lib|usr/libexec|lib/lib|lib/libexec)$" | sort | tr '\n' ' ')" "/lib/lib /lib/libexec "
is "a script's interpreter" "$(head -n 1 "$R/share/app/js") $(head -n 1 "$R/bin/py") $(head -n 1 "$R/bin/script")" "#!/usr/lib/alpine/bin/gjs -m #!/usr/lib/alpine/bin/python3 #!/bin/sh"
is "Python finds the other packages' modules" "$(cd "$R/lib" && grep -rh . python3*/site-packages) $(stat -c %a "$R/lib/python3.14/site-packages/cig.pth") $(ls "$R/lib" | grep -c python)" "/usr/lib/alpine/lib/python3.14/site-packages 644 1"
is "a script's folders" "$(tail -n 1 "$R/share/app/js")" "f({prefix: '/usr/lib/alpine', libdir: \"/usr/lib/alpine/lib\", x: '/usr/local'})"
is "its own data in quotes, its helpers" "$(strings "$R/bin/prog" | grep -E "^'|exec/own" | tr '\n' ' ')" "'/lib/share/own' /lib/libexec/own/help "
# the portals of KDE and GNOME never hear that an app wants its answer remembered; a version without that option: no ScreenCast
portal() { local t=char u=; rm -rf "$T/k" "$T/kd"; mkdir -p "$T/k/usr/libexec" "$T/k/usr/share/xdg-desktop-portal/portals"
        echo 'Interfaces=org.freedesktop.impl.portal.FileChooser;org.freedesktop.impl.portal.ScreenCast;org.freedesktop.impl.portal.Settings;' > "$T/k/usr/share/xdg-desktop-portal/portals/$1.portal"
        [ "$1" != kde ] || t=__CHAR16_TYPE__ u=u
        printf '__attribute__((used)) static const %s w[] = %s"x\\0%s\\0restore_data"; int main(void) { return 0; }\n' $t "$u" "$2" > "$T/k.c"
        cc -o "$T/k/usr/libexec/xdg-desktop-portal-$1" "$T/k.c" -Wl,--dynamic-linker=/lib/ld-musl-x86_64.so.1
        (DEST=$T/kd; warn() { :; }; apart_place "$T/k" /lib/alpine/lib/ld.so); K=$T/kd/usr/lib/alpine
        tr -d '\000' < "$K/libexec/xdg-desktop-portal-$1" | grep -ao 'persist[a-z]*_*[a-z]*restore_data'; grep -o 'FileChooser;.*' "$K/share/xdg-desktop-portal/portals/$1.portal" | sed 's/org.freedesktop.impl.portal.//g'; ls -A "$T/kd"; }
for x in kde gnome; do
    is "$x's portal: an answer is not remembered" "$(portal $x persist_mode | tr '\n' ' ')" "persist_nonerestore_data FileChooser;ScreenCast;Settings; usr "
    is "$x's portal, another version: no screen for apps, the rest stays" "$(portal $x persistence | tr '\n' ' ')" "persistencerestore_data FileChooser;Settings; usr "
done
is "previews" "$(cat "$R/share/thumbnailers/t.thumbnailer" | tr '\n' ' ')" "TryExec=/usr/lib/alpine/bin/th Exec=/usr/lib/alpine/bin/th %u "
is "same size" "$(stat -c %s "$R/bin/prog")" "$size"
is "/lib and /usr/lib are one" "$(cat "$R/lib/liba.so.1")" lib
# built for Qt 6 and Qt 5 (Breeze): only the first half; a package for Qt 5 alone stays whole
# as cigbuild runs it: a library alone, no share folder (pciutils-libs: the build ended without a word)
bare() ( set -euo pipefail; mkdir -p "$T/ba/usr/lib"; echo x > "$T/ba/usr/lib/libx.so.1"; DEST=$T/bad SMOKE=true link_dirs=; apart_place "$T/ba" x; echo "done$link_dirs" )
is "a library without a share folder" "$(bare)" "done "
qt() { rm -rf "$T/q" "$T/qd"; mkdir -p "$T/q/usr/lib"; for x in "$@"; do echo "libQt${x}Core.so.$x" > "$T/q/usr/lib/s$x"; done; (DEST=$T/qd; SMOKE=true; apart_place "$T/q" x); ls "$T/qd/usr/lib/alpine/lib" | tr '\n' ' '; }
is "Qt 6 and Qt 5" "$(qt 5 6)" "s6 "
is "Qt 5 alone" "$(qt 5)" "s5 "
is "relative link to /lib" "$(readlink "$R/lib/liba.so")" /usr/lib/alpine/lib/liba.so.1
is "link next to it, into another package" "$(readlink "$R/bin/other-too")" /usr/lib/alpine/bin/other
is "link next to it" "$(readlink "$R/lib/liba.so.0")" liba.so.1
is "absolute link" "$(readlink "$R/lib/app/prog")" /usr/lib/alpine/bin/prog
is "script" "$(tail -n 1 "$R/bin/script")" 'exec /usr/lib/alpine/lib/app/prog /usr/lib/alpine/share/y /usr/local/z "$@"'
is "a text file stays" "$(cat "$R/share/plain")" /usr/lib/text
is "a package of KDE's is one link" "$(echo $link_dirs)" usr/lib/alpine/share/faces/one
is "KDE's shortcuts" "$(cat "$R/share/kglobalaccel/k.desktop")" Exec=/usr/lib/alpine/bin/runner
is "image loaders" "$(cat "$R"/share/glycin-loaders/2/conf.d/a.conf)" Exec=/usr/lib/alpine/libexec/loader
is "no manual pages" "$([ -e "$R/share/man" ] && echo there)" ""
mv "$R/lib" "$T/lib"; (set -e; apart_programs); is "a package without libraries" $? 0; mv "$T/lib" "$R/lib"
mv "$DEST/usr/share/applications" "$R/share/"; apart_programs
is "its own settings, not those of all" "$(cat "$DEST/etc/own/rc") $([ -e "$DEST/etc/fonts" ] || echo none) $(ls "$R/etc" | tr '\n' ' ')" "set none fonts "
is "start script" "$(tail -n 1 "$DEST/usr/bin/prog")" 'exec pledge -B test -- $A/bin/prog "$@"'
is "start script of a program behind a link" "$(tail -n 1 "$DEST/usr/bin/js")" 'exec pledge -B test -- $A/bin/js "$@"'
is "no library folder of its own" "$(grep -c LD_LIBRARY_PATH "$DEST/usr/bin/prog")" 0
mkdir -p "$R/lib/moz"; : > "$R/lib/moz/libxul.so"; mkdir -p "$R/share/applications"; cp "$F/usr/share/applications/p.desktop" "$R/share/applications/"; rm -r "$DEST/usr/share/applications"; apart_programs
is "Mozilla's own folder" "$(grep LD_LIBRARY_PATH "$DEST/usr/bin/prog")" 'export LD_LIBRARY_PATH=$A/lib/moz'
is "and no user namespaces, which Flatpak turns on" "$(grep -c '^export MOZ_ASSUME_USER_NS=0$' "$DEST/usr/bin/prog")" 1
sh -n "$DEST/usr/bin/prog"; is "start script is valid" $? 0
printf '#!/bin/sh\necho "$QML_IMPORT_PATH $GI_TYPELIB_PATH $XDG_CONFIG_DIRS"\n' > "$R/bin/env"; chmod 755 "$R/bin/env"; apart_programs; sed -i "s,^A=/usr/lib/alpine,A=/A R=$R,; s,exec .* \$A,exec \$R," "$DEST/usr/bin/env"
is "where Qt's and GNOME's modules are" "$(env -u XDG_CONFIG_DIRS sh "$DEST/usr/bin/env")" "/A/lib/qt6/qml /A/lib/girepository-1.0 /A/etc/xdg:/var/lib/alpine-apps/xdg:/etc/xdg"
printf '#!/bin/sh\necho "$PATH"\n' > "$R/bin/path"; chmod 755 "$R/bin/path"; apart_programs; sed -i "s,^A=/usr/lib/alpine,A=$R,; s,pledge -[Bb] test -- ,," "$DEST/usr/bin/path"
is "image loaders' bwrap, before Flatpak's" "$(PATH=/usr/bin:/bin sh "$DEST/usr/bin/path")" /usr/lib/cig/glycin:/usr/bin:/bin
is "and only once" "$(PATH=/usr/lib/cig/glycin:/usr/bin:/bin sh "$DEST/usr/bin/path")" /usr/lib/cig/glycin:/usr/bin:/bin
# ICU's data: the start script says where it is, and nothing when there is none
printf '#!/bin/sh\necho "$ICU_DATA"\n' > "$R/bin/icu"; chmod 755 "$R/bin/icu"; apart_programs
sed -i "s,^A=/usr/lib/alpine,A=$R,; s,pledge -[Bb] test -- ,," "$DEST/usr/bin/icu"
is "no ICU data" "$(env -u ICU_DATA sh "$DEST/usr/bin/icu")" ""
mkdir -p "$R/share/icu/78.1"; : > "$R/share/icu/78.1/icudt78l.dat"
is "ICU data" "$(sh "$DEST/usr/bin/icu")" "$R/share/icu/78.1"
# the setup says so when GTK's settings could not be compiled (no build user yet: 0.7.0's installer)
mkdir -p "$R/share/glib-2.0/schemas" "$R/share/mime/packages"
printf '#!/bin/sh\nexit 1\n' > "$R/bin/glib-compile-schemas"; cp "$R/bin/glib-compile-schemas" "$R/bin/update-mime-database"; chmod 755 "$R/bin/glib-compile-schemas" "$R/bin/update-mime-database"
caches() (
    eval "$(apart_caches | sed "s,A=/usr/lib/alpine V=/var/lib/alpine-apps,A=$R V=$T/var,")"
    # as smoke has it: post_install alone, read back from a file
    declare -f post_install > "$T/INSTALL"; unset -f post_install apart_types; . "$T/INSTALL"
    local owner=$1 tools=$2
    chown() { return $owner; }
    smoke() { [ $tools = 0 ] || return 1; case "$*" in *mime*) mkdir "$t/mime"; echo m > "$t/mime/mime.cache" ;; *) echo s > "$t/gschemas.compiled" ;; esac; }
    post_install
)
caches 1 0; is "setup without a build user" $? 1
caches 0 1; is "setup whose tools fail" $? 1
caches 0 0; is "setup" "$? $(cat "$T/var/schemas/gschemas.compiled" "$T/var/share/mime/mime.cache" | tr -d '\n')" "0 sm"
(CIG_VAR=$T/cv; apart_loader_recipe; . "$T/cv/local/packages/alpine-app-loader/recipe"; DEST=$T/ld; do_install)
is "the short name leads to the folder for all" "$(readlink "$T/ld/usr/lib/lib")" /usr/lib/alpine/lib
# packages that need each other: no circle left, the program names all of it
circle() { printf 'top b lib\nb c lib\nc d\nd b lib\nlib\n' | alpine_uncircle top; }
is "a circle" "$(circle | tr '\n' ';')" "top b lib c d;b lib;c;d lib;lib;"
is "a circle, asked from another side" "$(printf 'a d\nd b lib\nc d\nb c lib\nlib\n' | alpine_uncircle a | sort | tr '\n' ';')" "a d c b;b lib;c;d lib;lib;"
is "no circle" "$(printf 'a b c\nb c\nc\n' | alpine_uncircle a | tr '\n' ';')" "a b c;b c;c;"
is "menu entry" "$(grep -c '^\(Try\)\{0,1\}Exec=prog\( %u\)\{0,1\}$' "$DEST/usr/share/applications/p.desktop")" 2
is "menu entry that names the program in its folder" "$(grep '^Exec=.*\(new\|helper\)' "$DEST/usr/share/applications/p.desktop" | tr '\n' ';')" "Exec=prog --new;Exec=/usr/lib/app/helper;"
is "not through D-Bus" "$(grep -c DBusActivatable "$DEST/usr/share/applications/p.desktop")" 0
# which program opens a file: the list GNOME's programs read
eval "$(apart_caches)"; mkdir -p "$T/m"; printf '[Desktop Entry]\nMimeType=image/png;image/jpeg;image/png\n[Desktop Action new]\nMimeType=text/x-no;\n' > "$T/m/a.desktop"
printf '[Desktop Entry]\nMimeType=image/png;$(id);\n' > "$T/m/b.desktop"; printf '[Desktop Entry]\nExec=c\n' > "$T/m/c.desktop"
eval "$(declare -f post_install | sed "s,/var/lib/alpine-apps,$T/v,; s,/usr/share/applications/,$T/m/,; s,A=/usr/lib/alpine,A=$T/none,; s,chown _cigbuild,true,")"; post_install
is "what opens a file" "$(tr '\n' ' ' < "$T/v/share/applications/mimeinfo.cache")" "[MIME Cache] image/png=a.desktop;b.desktop; image/jpeg=a.desktop; "
is "a menu for KDE's programs" "$(grep -c '<Include><All/></Include>' "$T/v/xdg/menus/applications.menu") $(stat -c %a "$T/v/xdg/menus/applications.menu")" "1 644"
# the file types: all files, but nothing that is a link
eval "$(declare -f apart_types | sed 's/chown -R 0:0/true/')"; mkdir -p "$T/y/image" "$T/y/packages" "$T/w"; echo c > "$T/y/mime.cache"; echo x > "$T/y/image/avif.xml"; chmod 700 "$T/y/image"
apart_types "$T/y" "$T/w"; is "file types" "$? $(cd "$T/w/mime" && echo *) $(stat -c %a "$T/w/mime/image")" "0 image mime.cache 755"
ln -s /etc/passwd "$T/y/image/evil.xml"; apart_types "$T/y" "$T/w"; is "a link among them is refused, the old ones stay" "$? $(ls "$T/w") $(ls "$T/w/mime/image")" "1 mime avif.xml"
# a box by default (docs/box.md): desktop programs; file managers, terminals and a desktop's own parts not
k=0; box() { rm -rf "$T/b"; mkdir -p "$T/b/share/applications"; for x in "$@"; do printf "[Desktop Entry]\n$x\n" > "$T/b/share/applications/$((k += 1)).desktop"; done; apart_box "$T/b"; }
is "box: a program" "$(box 'Categories=Graphics;Viewer;')" B
is "box: with a hidden entry too" "$(box 'NoDisplay=true' 'Categories=Network;')" B
is "box: a file manager" "$(box 'Categories=Qt;KDE;System;FileManager;')" b
is "box: a file manager with other entries" "$(box 'Categories=FileManager;Core;' 'Categories=Utility;')" b
is "box: a terminal" "$(box 'Categories=TerminalEmulator')" b
is "box: only a desktop's own part" "$(box 'NoDisplay=true')" b
is "box: for the terminal, or no entry" "$(box 'Terminal=true')$(box)" bb
printf 'Terminal=true\n' >> "$F/usr/share/applications/p.desktop"
alpine_desktop "$F"; is "a terminal program is none" $? 1
alpine_desktop "$F" "so:libgtk-3.so.0"; is "its menu entry counts more than its libraries" $? 1
sum=$(cd "$R" && find . -type f -exec sha256sum {} + | sort | sha256sum); "$SMOKE" _apart "$R" /lib/alpine/lib/ld.so
is "a second time changes nothing" "$? $(cd "$R" && find . -type f -exec sha256sum {} + | sort | sha256sum)" "0 $sum"
# smoke update: what Alpine has in another version, or an older cig placed (rel)
upd() (
    CIG_VAR=$T/up SMOKE_ROOT=$T/upr ALPINE_REPOS="main community" ALPINE_BRANCH=v0
    rm -rf "$CIG_VAR" "$SMOKE_ROOT"; mkdir -p "$CIG_VAR/alpine/v0/main" "$CIG_VAR/alpine/v0/community" "$SMOKE_ROOT/usr/pkg"
    printf 'P:qt\nV:6-r1\nt:50\n\nP:app-x\nV:1-r0\nt:90\n\n' > "$CIG_VAR/alpine/v0/main/APKINDEX"
    printf 'P:Prog\nV:2.0-r3\nt:70\n\nP:qt\nV:9-r9\nt:1\n\n' > "$CIG_VAR/alpine/v0/community/APKINDEX"
    printf '%s\n' "$@" > "$SMOKE_ROOT/usr/pkg/INVENTORY"
    alpine_outdated | tr '\n' ';'
)
R2=$ALPINE_REL
is "update: nothing to do" "$(upd "alpine-prog 2.0_r3-$R2 explicit" "alpine-app-qt 6_r1-$R2 dependency -" "alpine-app-loader 1-1 dependency" "musl 1-1 explicit")" ""
is "update: another version, the first repository's" "$(upd "alpine-prog 1.9_r0-$R2 explicit alpine-app-qt" "alpine-app-qt 5_r0-$R2 dependency")" "alpine-prog 1.9_r0-$R2 2.0_r3-$R2;alpine-app-qt 5_r0-$R2 6_r1-$R2;"
is "update: the same version placed by an older cig" "$(upd "alpine-prog 2.0_r3-1 explicit")" "alpine-prog 2.0_r3-1 2.0_r3-$R2;"
is "update: gone from Alpine" "$(upd "alpine-old 1_r0-$R2 explicit")" "alpine-old 1_r0-$R2 -;"
is "update: a package whose own name starts with app-" "$(upd "alpine-app-x 1_r0-$R2 explicit")" ""
# the whole step, in cigbuild's strict mode, with an index as long as Alpine's: programs are read again
# under their real name; one that fails keeps its recipe, the others get theirs
refresh() (
    set -euo pipefail; CIG_VAR=$T/up SMOKE_ROOT=$T/upr ALPINE_REPOS="main community" ALPINE_BRANCH=v0
    upd "alpine-prog 1.9_r0-$R2 explicit" "alpine-bad 1_r0-$R2 explicit" "alpine-app-qt 6_r1-$R2 dependency -" > /dev/null
    { printf 'P:bad\nV:2-r0\n\n'; seq 1 30000 | sed 's/.*/P:filler-&\nV:1-r0\n/'; } >> "$CIG_VAR/alpine/v0/community/APKINDEX"
    mkdir -p "$CIG_VAR/local/packages/alpine-bad"; echo old > "$CIG_VAR/local/packages/alpine-bad/recipe"
    alpine_index() { :; }; alpine_settle() { :; }; warn() { :; }
    alpine_import() { mkdir -p "$ALPINE_OUT/alpine-${1,,}"; echo "new $1" > "$ALPINE_OUT/alpine-${1,,}/recipe"; [ "$1" != bad ] || exit 1; }
    info() { :; }
    alpine_refresh
)
refresh; is "update: programs are read again, one that fails stays" \
    "$? $(cat "$T/up/local/packages/alpine-prog/recipe" "$T/up/local/packages/alpine-bad/recipe" | tr '\n' ' ')$(ls "$T/up/local")" "0 new Prog old packages"
is "update: what nothing needs any more is left out" "$(upd "alpine-prog 2.0_r3-$R2 explicit musl" "alpine-app-qt 5_r0-$R2 dependency -")" ""
is "update: a library of a library is not" "$(upd "a 1-1 explicit b,musl" "b 1-1 dependency alpine-app-qt" "alpine-app-qt 5_r0-$R2 dependency -")" "alpine-app-qt 5_r0-$R2 6_r1-$R2;"
# a program for the terminal: its library and helper, installed from Alpine, are read again too; cig's are not
again() (
    set -euo pipefail; CIG_VAR=$T/up SMOKE_ROOT=$T/upr ALPINE_REPOS="main community" ALPINE_BRANCH=v0
    upd "alpine-tool 1_r0-$R2 explicit alpine-liba,alpine-helper,own" "alpine-liba 1_r0-$R2 dependency musl" "alpine-helper 1_r0-$R2 dependency musl" "own 1-1 explicit -" > /dev/null
    c="A:x86_64\nC:Q1abcd=\nL:MIT\nT:x"
    printf "P:tool\nV:2-r0\n$c\nD:so:liba.so.1 cmd:helper so:libown.so.1\n\nP:liba\nV:2-r0\n$c\np:so:liba.so.1=1\n\nP:helper\nV:2-r0\n$c\np:cmd:helper=1\n\n" >> "$CIG_VAR/alpine/v0/main/APKINDEX"
    mkdir -p "$SMOKE_ROOT/usr/lib" "$SMOKE_ROOT/usr/bin" "$CIG_VAR/sources"
    ln -s /usr/pkg/alpine-liba/1/lib/liba.so.1 "$SMOKE_ROOT/usr/lib/liba.so.1"; ln -s /usr/pkg/own/1/lib/libown.so.1 "$SMOKE_ROOT/usr/lib/libown.so.1"
    ln -s /usr/pkg/alpine-helper/h "$SMOKE_ROOT/usr/bin/helper"
    alpine_index() { ALPINE_IDX=$CIG_VAR/alpine/v0/$1/APKINDEX; }; fetch() { echo "$1" > "$2"; }; alpine_unpack() { :; }; alpine_desktop() { return 1; }; info() { :; }
    alpine_refresh && cd "$CIG_VAR/local/packages" && for r in alpine-*; do echo "$r $(sed -n 's/^version=//p' $r/recipe) $(sed -n 's/^depends="\(.*\)"/\1/p' $r/recipe);"; done | tr -d '\n'
)
is "update: a library and a helper of a terminal program too" "$(again)" "alpine-helper 2_r0 ;alpine-liba 2_r0 ;alpine-tool 2_r0 alpine-liba alpine-helper own;"
# a set: its parts are alpine-app-*, but its programs the very packages that smoke add gives, once each
set_of() (
    set -euo pipefail; CIG_VAR=$T/set SMOKE_ROOT=$T/setr ALPINE_REPOS=main ALPINE_BRANCH=v0 CIG_REPO=$T/setrepo
    mkdir -p "$CIG_REPO/packages" "$CIG_VAR/sources" "$CIG_VAR/alpine/v0/main" "$SMOKE_ROOT/usr/pkg"
    printf 'desk shell\ndesk Files program\n' > "$CIG_REPO/alpine-sets"
    c="A:x86_64\nC:Q1abcd=\nL:MIT\nT:x"
    printf "P:shell\nV:1-r0\n$c\nD:Files\n\nP:Files\nV:1-r0\n$c\nD:so:libf.so.1\n\nP:flib\nV:1-r0\n$c\np:so:libf.so.1=1\n\n" > "$CIG_VAR/alpine/v0/main/APKINDEX"
    alpine_index() { ALPINE_IDX=$CIG_VAR/alpine/v0/$1/APKINDEX; }; fetch() { echo "$1" > "$2"; }; alpine_unpack() { :; }; info() { :; }
    apart_loader_recipe() { :; }; alpine_settle() { :; }
    alpine_read set-desk && cd "$CIG_VAR/local/packages" && for r in alpine-*; do echo "$r $(sed -n 's/^depends="\(.*\)"/\1/p' $r/recipe) $(grep -c apart_programs $r/recipe || true);"; done | tr -d '\n'
)
is "a set, and a program of it" "$(set_of)" "alpine-app-flib musl alpine-app-loader 0;alpine-app-shell musl alpine-app-loader alpine-files 0;alpine-files musl alpine-app-loader alpine-app-flib 1;alpine-set-desk alpine-app-shell alpine-files 0;"
# what Alpine adds by itself to a set (install_if): the first of a long list, whose end nobody waits for. head closed
# the pipe, pipefail made that a failure, and a set lost some of its packages, depending on the moment
set_extra() (
    set -euo pipefail; CIG_VAR=$T/xset SMOKE_ROOT=$T/xsetr ALPINE_REPOS=main ALPINE_BRANCH=v0 CIG_REPO=$T/xsetrepo
    mkdir -p "$CIG_REPO/packages" "$CIG_VAR/sources" "$CIG_VAR/alpine/v0/main" "$SMOKE_ROOT/usr/pkg"
    echo "bare flib" > "$CIG_REPO/alpine-sets"
    c="A:x86_64\nC:Q1abcd=\nL:MIT\nT:x"
    { printf "P:flib\nV:1-r0\n$c\n\nP:first\nV:1-r0\n$c\ni:flib\n\nP:second\nV:1-r0\n$c\ni:first flib\n\n"; seq 1 9000 | sed 's/.*/P:unwanted-&\ni:nothing\n/'; } > "$CIG_VAR/alpine/v0/main/APKINDEX"
    alpine_index() { ALPINE_IDX=$CIG_VAR/alpine/v0/$1/APKINDEX; }; fetch() { echo "$1" > "$2"; }; alpine_unpack() { :; }; info() { :; }
    apart_loader_recipe() { :; }; alpine_settle() { :; }
    eval "real_$(declare -f alpine_extras)"; alpine_extras() { local x; x=$(real_alpine_extras); [ -z "$x" ] || { echo "$x"; seq 1 40000; }; }
    alpine_read set-bare && sed -n 's/^depends="\(.*\)"/\1/p' "$CIG_VAR/local/packages/alpine-set-bare/recipe"
)
is "a set, with what Alpine adds by itself" "$(set_extra)" "alpine-app-flib alpine-app-first alpine-app-second"
# a "system" set: in the usual places, no loader of its own, no caches for desktops; Flatpak behind pledge
sys_set() (
    set -euo pipefail; CIG_VAR=$T/sset SMOKE_ROOT=$T/ssetr ALPINE_REPOS=main ALPINE_BRANCH=v0 CIG_REPO=$T/ssetrepo
    mkdir -p "$CIG_REPO/packages" "$CIG_VAR/sources" "$CIG_VAR/alpine/v0/main" "$SMOKE_ROOT/usr/pkg"
    echo "flatpak flatpak system" > "$CIG_REPO/alpine-sets"
    c="A:x86_64\nC:Q1abcd=\nL:MIT\nT:x"
    printf "P:flatpak\nV:1-r0\n$c\nD:so:libf.so.1\n\nP:flib\nV:1-r0\n$c\np:so:libf.so.1=1\n\n" > "$CIG_VAR/alpine/v0/main/APKINDEX"
    alpine_index() { ALPINE_IDX=$CIG_VAR/alpine/v0/$1/APKINDEX; }; fetch() { echo "$1" > "$2"; }; alpine_unpack() { :; }; info() { :; }
    alpine_settle() { :; }
    alpine_read set-flatpak && cd "$CIG_VAR/local/packages" && for r in alpine-*; do echo "$r $(sed -n 's/^depends="\(.*\)"/\1/p' $r/recipe) $(grep -cE 'apart_|post_install' $r/recipe || true) $(grep -c 'alpine_pledged flatpak' $r/recipe || true);"; done | tr -d '\n'
)
is "a set for the usual places" "$(sys_set)" "alpine-flatpak alpine-flib 0 1;alpine-flib  0 0;alpine-set-flatpak alpine-flatpak 0 0;"
pledged_prog() (
    DEST=$T/plg; mkdir -p "$DEST/usr/bin" "$DEST/usr/libexec" "$DEST/usr/share/dbus-1/services"; echo prog > "$DEST/usr/bin/tool"
    printf '[D-BUS Service]\nName=x\nExec=/usr/libexec/helper --x\n' > "$DEST/usr/share/dbus-1/services/x.service"
    alpine_pledged tool; cat "$DEST/usr/libexec/tool"; tail -n 1 "$DEST/usr/bin/tool"; grep Exec "$DEST/usr/share/dbus-1/services/x.service"
)
is "its program and services start under pledge" "$(pledged_prog | tr '\n' ';')" 'prog;exec /usr/bin/pledge -a -- /usr/libexec/tool "$@";Exec=/usr/bin/pledge -a -- /usr/libexec/helper --x;'
upd "x 1 1" > /dev/null; is "the age of an index" "$(alpine_newest "$T/up/alpine/v0/main/APKINDEX")" 90
("$SMOKE" _apart "$R" /lib/other/ld.so) 2> /dev/null; is "another loader on top is refused" $? 1
"$SMOKE" _apart "$R" /a/path/that/is/too/long/for/it 2> /dev/null; is "a loader's path too long" $? 1
echo "$ok of $n passed"; [ $ok = $n ]
