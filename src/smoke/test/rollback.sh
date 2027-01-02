#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# rollback.sh <smoke> - smoke rollback against made-up packages in a throwaway root
# (make -C src/smoke test). No root rights, no network
set -uo pipefail
. "$(dirname "$(readlink -f "$0")")/common.sh"
R=$T/r
on() { mkdir -p "$R/etc/smoke"; echo "rollback=${1:-yes}" > "$R/etc/smoke/smoke.conf"; }
ver() { awk -v p="$1" '$1 == p { print $2 }' "$R/usr/pkg/INVENTORY"; }
builds() { find "$R/usr/pkg/$1" -mindepth 1 -maxdepth 1 2>/dev/null | wc -l; }
says() { local l; l=$(readlink "$R/usr/share/$1"); cat "$R$l"; }     # what the program's link leads to
clean() { s audit; ! grep -q '!!\|stale\|broken\|not managed' "$T/out"; }
snap() { ( cd "$R" && { find usr etc -type l | while read -r l; do echo "$l -> $(readlink "$l")"; done; find usr etc -type f ! -path 'usr/pkg/INVENTORY*'; } | sort; grep -v '^#' usr/pkg/INVENTORY | sort ); }

new; on; pkg a 'depends="b"'; pkg b; s add -p -y a; before=$(snap)
pkg a version=2 'depends="b c"' 'files="usr/share/a usr/share/a2"'; pkg b version=2; pkg c; s update -p -y; st=$?
ok "an update with rollback on keeps the old builds" '[ $st = 0 ] && [ "$(ver a) $(ver b)" = "2-1 2-1" ] && [ "$(builds a) $(builds b)" = "2 2" ]'
ok "the audit knows them" clean
s rollback < /dev/null
ok "it shows what goes back and asks" 'grep -q "a .*2-1 -> 1-1" "$T/out" && grep -q "c .*removed again" "$T/out" && grep -q "security fixes" "$T/out" && [ "$(ver a)" = 2-1 ]'
s rollback -y; st=$?
ok "everything is as before the update" '[ $st = 0 ] && [ "$(snap)" = "$before" ] && [ "$(says a)" = "a 1" ]'
ok "and clean" clean
s rollback -y; st=$?
ok "a second time: nothing to go back to" '[ $st != 0 ] && grep -q "nothing to go back to" "$T/out" && [ "$(ver a)" = 1-1 ]'
s update -p -y
ok "the update can be done again" '[ "$(ver a) $(ver b) $(ver c)" = "2-1 2-1 1-1" ]'

new; on no; pkg a; s add -p -y a; pkg a version=2; s update -p -y
ok "off: nothing is kept" '[ "$(builds a)" = 1 ] && [ ! -e "$R/usr/pkg/ROLLBACK" ]'
s rollback -y; st=$?
ok "off: it says how to switch it on" '[ $st != 0 ] && grep -q "rollback=yes" "$T/out"'

new; on; pkg a; pkg b; s add -p -y a; s add -p -y b
pkg a version=2; s update -p -y; pkg b version=2; s update -p -y
ok "only the last update is kept" '[ "$(builds a) $(builds b)" = "1 2" ] && [ ! -e "$R/usr/pkg/ROLLBACK.prev" ]'
s rollback -y
ok "only the last update is undone" '[ "$(ver a) $(ver b)" = "2-1 1-1" ]'

new; on; pkg a; s add -p -y a; pkg a version=2; s update -p -y; on no; pkg a version=3; s update -p -y
ok "switched off: the next update deletes the copies" '[ "$(builds a)" = 1 ] && [ ! -e "$R/usr/pkg/ROLLBACK" ]'

# an update that fails halfway (compiled: found out only while it runs)
new; on; pkg a; pkg b 'depends="a"'; s add -p -y b; pkg a version=2; s update -p -y; one=$(snap)
pkg a version=3; pkg b version=2 'depends="a"' broken=1; s update -c -y; st=$?
ok "a failed update leaves both records" '[ $st != 0 ] && [ "$(ver a) $(ver b)" = "3-1 1-1" ] && [ -e "$R/usr/pkg/ROLLBACK.prev" ]'
s rollback -y; st=$?
ok "it can be undone" '[ $st = 0 ] && [ "$(ver a)" = 2-1 ] && [ ! -e "$R/usr/pkg/PENDING" ] && [ "$(snap)" = "$one" ]'
s rollback -y
ok "and then the one before it" '[ "$(ver a)" = 1-1 ]'
new; on; pkg a; pkg b 'depends="a"'; s add -p -y b
pkg a version=3; pkg b version=2 'depends="a"' broken=1; s update -c -y
pkg b version=2 'depends="a"'; s update -c -y; st=$?
ok "a failed update that is finished later is one update" '[ $st = 0 ] && [ "$(ver a) $(ver b)" = "3-1 2-1" ] && s rollback -y && [ "$(ver a) $(ver b)" = "1-1 1-1" ] && clean'

# power cut in the middle of going back: the record and the note are there, one package is back
new; on; pkg a; pkg b; s add -p -y a; s add -p -y b; pkg a version=2; pkg b version=2; s update -p -y
cp "$R/usr/pkg/ROLLBACK" "$T/rec"; cp -a "$R/usr/pkg/a" "$T/a.keep"; s rollback -y
ok "both are back" '[ "$(ver a) $(ver b)" = "1-1 1-1" ]'
cp "$T/rec" "$R/usr/pkg/ROLLBACK"; printf 'smoke rollback\na\nb\n' > "$R/usr/pkg/PENDING"
s audit; ok "a rollback that was cut off is reported" 'grep -q "smoke rollback goes on" "$T/out"'
s autoremove; ok "autoremove waits for it" 'grep -q "smoke rollback first" "$T/out"'
s rollback -y; ok "and finished by the same command" '[ ! -e "$R/usr/pkg/PENDING" ] && [ ! -e "$R/usr/pkg/ROLLBACK" ]'

# a file that moves to another package (a service that two desktops share): the old owner's update does not take it
new; on; pkg a 'files="usr/share/a etc/a.conf etc/sv/x/run"'; s add -p -y a; before=$(snap)
pkg a version=2 'depends="b"' 'files="usr/share/a etc/a.conf"'; pkg b 'files="usr/share/b etc/sv/x/run"'; s update -p -y; st=$?
ok "a file in /etc goes over to another package" '[ $st = 0 ] && [ -f "$R/etc/sv/x/run" ] && [ "$(ver a) $(ver b)" = "2-1 1-1" ]'
ok "and the audit is clean" clean
s rollback -y; st=$?
ok "and back again" '[ $st = 0 ] && [ -f "$R/etc/sv/x/run" ] && [ "$(snap)" = "$before" ]'

# refused as a whole, before anything changes
new; on; pkg a; pkg b; s add -p -y a; s add -p -y b; pkg a version=2; pkg b version=2; s update -p -y
f=$(ls -d "$R"/usr/pkg/a/1-1-*); echo x >> "$f/share/a"; now=$(snap); s rollback -y; st=$?
ok "a kept file that was changed: refused, nothing changes" '[ $st != 0 ] && grep -q "nothing changed" "$T/out" && [ "$(snap)" = "$now" ]'
new; on; pkg a 'depends="x"'; pkg x; s add -p -y a; pkg a version=2; s update -p -y; s autoremove
now=$(snap); s rollback -y; st=$?
ok "a dependency removed since: refused, and it says what to add" '[ $st != 0 ] && grep -q "smoke add x" "$T/out" && [ "$(snap)" = "$now" ]'
s add -p -y x; s rollback -y
ok "after adding it, it works" '[ "$(ver a)" = 1-1 ]'

# a file that moved to a package of its own goes back (gcc's libraries to gcc-libs)
new; on; pkg g 'files="usr/bin/g usr/lib/libg"'; s add -p -y g; before=$(snap)
pkg g version=2 'files="usr/bin/g"' 'depends="gl"'; pkg gl 'files="usr/lib/libg"'; s update -p -y
ok "the file moved" '[ "$(have)" = "g gl" ] && readlink "$R/usr/lib/libg" | grep -q /gl/'
s rollback -y
ok "and is back" '[ "$(snap)" = "$before" ]'
s update -p -y; pkg z 'depends="gl"'; s add -p -y z; now=$(snap); s rollback -y; st=$?
ok "not when something added since needs its new place" '[ $st != 0 ] && grep -q "belongs to gl now" "$T/out" && [ "$(snap)" = "$now" ]'

# removing a package removes its old build
new; on; pkg a; pkg b; s add -p -y a; s add -p -y b; pkg a version=2; pkg b version=2; s update -p -y; s remove a
ok "remove takes the kept build too" '[ ! -e "$R/usr/pkg/a" ] && clean'
s rollback -y
ok "and rollback leaves it alone" '[ "$(have)" = b ] && [ "$(ver b)" = 1-1 ]'

# the kernel before keeps its modules (whole-folder links), the next update takes them
new; on; pkg linux ondevice=1 'linkdirs="usr/lib/modules/*"' 'files="usr/lib/modules/1/k usr/lib/modules/1/m"'; pkg o; s add -p -y linux; s add -p -y o
pkg linux ondevice=1 version=2 'linkdirs="usr/lib/modules/*"' 'files="usr/lib/modules/2/k usr/lib/modules/2/m"'; s update -p -y
ok "the old kernel's modules stay" '[ -L "$R/usr/lib/modules/1" ] && [ -L "$R/usr/lib/modules/2" ] && clean'
pkg o version=2; s update -p -y
ok "until the next update" '[ ! -L "$R/usr/lib/modules/1" ] && [ -L "$R/usr/lib/modules/2" ] && [ "$(builds linux)" = 1 ] && clean'
new; pkg linux ondevice=1 'linkdirs="usr/lib/modules/*"' 'files="usr/lib/modules/1/k"'; s add -p -y linux
pkg linux ondevice=1 version=2 'linkdirs="usr/lib/modules/*"' 'files="usr/lib/modules/2/k"'; s update -p -y
ok "off: they go at once, as before" '[ ! -L "$R/usr/lib/modules/1" ] && clean'

# an update in which cig's library took over from Alpine's: what goes back needs cig's from then on
L=usr/lib/libz9.so.1
new; on; pkg alpine-f 'depends="alpine-z9"'; pkg alpine-z9 "files=\"$L $L.1\""; pkg q; s add -p -y alpine-f; s add -p -y q
pkg alpine-f version=2 'depends="alpine-z9"'; pkg q version=2 'depends="z9"'; pkg z9 "files=\"$L $L.2\""; s update -p -y; st=$?
ok "an update brings cig's library in place of Alpine's" '[ $st = 0 ] && [ "$(have)" = "alpine-f q z9" ]'
s rollback -y; st=$?
ok "going back keeps the library for the older program" '[ $st = 0 ] && [ "$(ver alpine-f) $(ver q)" = "1-1 1-1" ] && [ "$(have)" = "alpine-f q z9" ] && [ -e "$R/usr/pkg/z9" ] && grep -q "^alpine-f 1-1 [^ ]* z9 " "$R/usr/pkg/INVENTORY"'
ok "and clean" clean

# the kernel is not in the pool: made on this computer at the end of an update, it goes back like the rest
new; on; pkg linux ondevice=1 'linkdirs="usr/lib/modules/*"' 'files="usr/lib/modules/1/k"'; pkg o; s add -p -y linux; s add -p -y o; before=$(snap)
pkg linux ondevice=1 version=2 nopool=1 'linkdirs="usr/lib/modules/*"' 'files="usr/lib/modules/2/k"'; pkg o version=2; s update -p -y; st=$?
ok "a kernel made here: the one before it is kept" '[ $st = 0 ] && [ "$(ver linux)" = 2-1 ] && [ "$(builds linux)" = 2 ] && [ -L "$R/usr/lib/modules/1" ]'
s rollback -y; st=$?
ok "and goes back" '[ $st = 0 ] && [ "$(ver linux) $(ver o)" = "1-1 1-1" ] && [ "$(snap)" = "$before" ]'

# cut off while a package's links were being switched: the inventory still has the old build
new; on; pkg a 'files="usr/share/a usr/share/a1"'; pkg o; s add -p -y a; s add -p -y o; before=$(snap); cp "$R/usr/pkg/INVENTORY" "$T/inv"; cp "$R/usr/pkg/INVENTORY.sha256" "$T/inv.sum"; cp "$R/usr/pkg/INVENTORY.sealed" "$T/inv.sealed"
pkg a version=2 'files="usr/share/a usr/share/a2"' 'depends="n"'; pkg n; s update -p -y
new2=$(basename "$(ls -d "$R"/usr/pkg/a/2-1-*)")
cp "$T/inv" "$R/usr/pkg/INVENTORY"; cp "$T/inv.sum" "$R/usr/pkg/INVENTORY.sha256"; cp "$T/inv.sealed" "$R/usr/pkg/INVENTORY.sealed"
printf 'smoke update\na\no\n' > "$R/usr/pkg/PENDING"; printf 'a %s\nn %s\n' "$new2" "$(ls "$R/usr/pkg/n")" > "$R/usr/pkg/PLACING"
s rollback -y; st=$?
ok "cut off between two links: rollback puts the old ones back" '[ $st = 0 ] && [ "$(says a)" = "a 1" ] && [ "$(snap)" = "$before" ] && [ ! -e "$R/usr/pkg/PLACING" ]'
ok "and nothing is left of the new one" 'clean && [ "$(builds a) $(builds n)" = "1 0" ]'

# the kept build lost its file list
new; on; pkg a; s add -p -y a; pkg a version=2; s update -p -y; f=$(ls -d "$R"/usr/pkg/a/1-1-*); : > "$f/.meta/FILES"; now=$(snap)
s rollback -y; st=$?
ok "a kept build without its file list: refused, nothing changes" '[ $st != 0 ] && [ "$(snap)" = "$now" ] && [ "$(says a)" = "a 2" ]'

# the inventory was written, a power cut came before its checksum; and a change that is not smoke's
new; pkg a; s add -p -y a; cp "$R/usr/pkg/INVENTORY" "$T/inv"; pkg b; cp "$R/usr/pkg/INVENTORY.sha256" "$T/inv.sum"; s add -p -y b
cp "$T/inv.sum" "$R/usr/pkg/INVENTORY.sha256"; cp "$R/usr/pkg/INVENTORY" "$R/usr/pkg/INVENTORY.next"; pkg c; s add -p -y c; st=$?
ok "an inventory without its checksum yet: smoke goes on" '[ $st = 0 ] && [ "$(have)" = "a b c" ] && [ ! -e "$R/usr/pkg/INVENTORY.next" ]'
echo "# x" >> "$R/usr/pkg/INVENTORY"; pkg d; s add -p -y d; st=$?
ok "one changed by hand is still refused" '[ $st != 0 ] && [ "$(have)" = "a b c" ]'

# a program whose link is gone
new; pkg a 'files="usr/bin/a usr/share/a"'; s add -p -y a; rm "$R/usr/bin/a"; s audit
ok "the audit names a file that is missing in /usr" 'grep -q "/usr/bin/a.*missing" "$T/out"'

echo "$((count - fails)) of $count passed"
[ $fails = 0 ]
