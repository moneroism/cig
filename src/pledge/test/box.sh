#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# box.c's test (make test): sh test/box.sh <test/box/pledge> <its folder>. A shell in a box tries what a
# program taken over would. Needs Landlock; not for root.
P=$1 D=$2; n=0 bad=0; umask 077
rm -rf "$D"; mkdir -p "$D/etc" "$D/home/Pictures" "$D/run" "$D/more"; chmod 755 "$D/etc"
name=cigtest$$; trap 'rm -rf "$D" "/tmp/box-$(id -u)/$name" "/tmp/box-$(id -u)/other"; rmdir "/tmp/box-$(id -u)" 2> /dev/null' EXIT
is() { n=$((n + 1)); [ "$2" = "$3" ] || { bad=$((bad + 1)); echo "FAIL  $1: '$2', wanted '$3'"; }; }
set_() { printf '%s\n' "$2" > "$D/etc/$1"; chmod 644 "$D/etc/$1"; }
H=$D/home; export TEST_HOME=$H HOME=$H XDG_RUNTIME_DIR=$D/run SWAYSOCK=x XDG_CONFIG_HOME=$H/.config; unset CIG_BOX
unset WAYLAND_DISPLAY PIPEWIRE_REMOTE PULSE_SERVER
box() { "$P" -B $name -- "$@" 2>&1; }
sh_() { c=$1; shift; box /bin/sh -c "$c" x "$@"; }
try() { sh_ "if { $1; } > /dev/null 2>&1; then echo yes; else echo no; fi"; }
echo secret > "$H/secret"; echo pic > "$H/Pictures/a b.jpg"; echo pic2 > "$H/Pictures/c.jpg"; echo far > "$D/more/f"
set_ default 'unveil rwc ~/Shared'; B=$H/.boxes/$name
is "its home" "$(sh_ 'echo $HOME; pwd')" "$B
$B"
is "its environment" "$(sh_ 'echo $CIG_BOX $TMPDIR $XDG_RUNTIME_DIR $WAYLAND_DISPLAY ${SWAYSOCK:-none} ${XDG_CONFIG_HOME:-none}')" \
   "$name /tmp/box-$(id -u)/$name $D/run/box/$name $D/run/wayland-0 none none"
is "a usual home folder" "$(ls "$B" | tr "\n" " ")" "Documents Music Pictures Shared Videos "
is "writes at home" "$(try 'echo x > ~/f && cat ~/f && mkdir -p ~/.config/p && rm ~/f')" yes
is "writes temporary files" "$(try 'echo x > $TMPDIR/f && echo x > $XDG_RUNTIME_DIR/f')" yes
is "the real home" "$(try "cat $H/secret")" no
is "the real home's list" "$(try "ls $H/")" no
is "a new file there" "$(try "echo x > $H/new")" no
is "other boxes" "$("$P" -B other -- /bin/sh -c 'echo o > ~/o'; try "cat $H/.boxes/other/o")" no
is "the list of boxes" "$(try "ls $H/.boxes/")" no
is "everyone's /tmp" "$(try 'ls /tmp/')" no
is "the session's runtime folder" "$(try "ls $D/run/")" no
is "another place" "$(try "cat $D/more/f")" no
is "terminals" "$(try 'ls /dev/pts/')" no
is "signals to others" "$(try "kill -0 $$")" no
is "Shared, seen in both" "$(sh_ 'echo hello > ~/Shared/f'; cat "$H/Shared/f")" hello
is "downloads go there" "$(cat "$B/.config/user-dirs.dirs")" 'XDG_DOWNLOAD_DIR="$HOME/Shared"'
is "a file it is given" "$(sh_ 'cat "$1"; echo more >> "$1"' "$H/Pictures/a b.jpg"; tail -n 1 "$H/Pictures/a b.jpg")" "pic
more"
is "as an address" "$(cd "$H"; sh_ "cat '$H/Pictures/c.jpg'" "file://$H/Pictures/c%2ejpg")" pic2
is "by its name here" "$(cd "$H/Pictures"; sh_ 'cat "$1"' c.jpg)" pic2
is "not what lies next to it" "$(sh_ "cat $H/Pictures/c.jpg 2> /dev/null || echo no" "$H/Pictures/a b.jpg")" no
ln -s "$H/secret" "$H/Shared/photo.jpg"; ln -s "$H" "$H/Shared/album"; ln -s "$H/Pictures/c.jpg" "$H/mine.jpg"; ln -s "$H/secret" "$B/own.jpg"
for f in Shared/photo.jpg Shared/album/secret ".boxes/$name/own.jpg" ".boxes/$name/Shared/photo.jpg"; do
    is "a link it left: $f" "$(sh_ 'cat "$1" 2> /dev/null || echo no' "$H/$f" | tail -n 1)" no
    is "the same by its name here" "$(cd "$H/${f%/*}"; sh_ 'cat "$1" 2> /dev/null || echo no' "${f##*/}" | tail -n 1)" no
done
is "a link of the user's" "$(sh_ 'cat "$1"' "$H/mine.jpg")" pic2
rm "$H/Shared/photo.jpg" "$H/Shared/album" "$B/own.jpg"
is "a folder it is given" "$(sh_ 'cat "$1/c.jpg"' "$H/Pictures")" pic2
is "never the home itself" "$(sh_ "cat $H/secret 2> /dev/null || echo no" "$H")" no
is "nor what holds it" "$(sh_ "cat $H/secret 2> /dev/null || echo no" "$D" /)" no
is "nor another box" "$(sh_ "cat $H/.boxes/other/o 2> /dev/null || echo no" "$H/.boxes/other")" no
set_ $name "unveil rx ${P%/*}"
is "a box in a box" "$(sh_ "'$P' -B other -- /bin/sh -c 'echo \$CIG_BOX \$HOME'")" "$name $B"
set_ $name "unveil r $D/more
unveil rwc ~/Docs/work"
is "more for one program" "$(sh_ "cat $D/more/f; echo w > ~/Docs/work/w; echo x 2> /dev/null > $D/more/n || echo ro"; cat "$H/Docs/work/w")" "far
ro
w"
is "only for that one" "$("$P" -B other -- /bin/sh -c "cat $H/Docs/work/w 2> /dev/null || echo no")" no
# a share that ends takes its link along, and nothing else
set_ $name 'unveil rwc ~/Docs/work
unveil rwc ~/Docs/b'
sh_ true > /dev/null; rm "$B/Docs/b"; echo mine > "$B/Docs/b"; ln -s "$H/Docs/work" "$H/work"
set_ $name on; is "a share that has ended" "$(sh_ 'ls ~/Docs; cat ~/Docs/b')" "b
mine"
is "the real folder stays" "$(cat "$H/Docs/work/w")" w
is "the list of links" "$(cat "$H/.boxes/.$name.links"; try "cat $H/.boxes/.$name.links")" "Shared
no"
set_ $name 'unveil rwc ~/Docs/work'; sh_ true > /dev/null; rm -rf "$B/Docs"; ln -s "$H" "$B/Docs"
set_ $name on; sh_ true > /dev/null; is "nothing outside of the box goes" "$(readlink "$H/work")" "$H/Docs/work"
rm "$H/work" "$B/Docs"
set_ $name "unveil r $D/more
unveil rwc ~/Docs/work"
# what a program leaves in its box must not lead the next start out of it
rm -rf "$B/Docs" "$B/.config"; ln -s "$H" "$B/Docs"; ln -s "$H/Pictures" "$B/.config"; sh_ true > /dev/null
is "links it left are not followed" "$(ls "$H/work" "$H/Pictures/user-dirs.dirs" 2> /dev/null; echo none)" none
rm "$B/Docs" "$B/.config" "$B/Shared"; mkdir "$B/Shared"; echo keep > "$B/Shared/k"
is "its own files stay" "$(sh_ true > /dev/null; cat "$B/Shared/k")" keep
rm -rf "$B"; ln -s "$H/Pictures" "$B"; sh_ true > /dev/null; is "a link as the box" $? 127; rm "$B"
set_ $name off; is "off" "$(sh_ 'echo $HOME; cat ~/secret')" "$H
secret"
rm "$D/etc/$name"; is "-b: none by itself" "$("$P" -b $name -- /bin/sh -c 'echo ${CIG_BOX:-none}')" none
set_ $name on; is "-b: when told" "$("$P" -b $name -- /bin/sh -c 'echo $CIG_BOX')" $name
rm "$D/etc/$name"; set_ default off; is "all off" "$(sh_ 'echo ${CIG_BOX:-none}')" none
set_ default 'unveil rwx'; box /bin/true > /dev/null; is "settings it cannot read" $? 127
set_ default on; chmod 666 "$D/etc/default"; box /bin/true > /dev/null; is "settings others can change" $? 127
echo "box: $((n - bad)) of $n passed"; [ $bad = 0 ]
