#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# deps.sh <smoke> - dependency resolution against made-up packages in a throwaway root
# (make -C src/smoke test). No root rights, no network; a stand-in for cigbuild packs a recipe
# folder's few lines, so only smoke's own logic is tested.
set -uo pipefail
. "$(dirname "$(readlink -f "$0")")/common.sh"

new; pkg a 'depends="b c"'; pkg b 'depends="d"'; pkg c 'depends="d"'; pkg d
s add -p -y a; st=$?
ok "a diamond of dependencies is installed once each" '[ $st = 0 ] && [ "$(have)" = "a b c d" ]'
ok "dependencies come before what needs them" '[ "$(grep -o "^==> [a-d] .*installed" "$T/out" | cut -d" " -f2 | tr -d "\n")" = dbca ]'

new; pkg a 'depends="b"'; pkg b
s add -p a
ok "the packages that come along are shown before the question" 'grep -q "also.* b" "$T/out"'

new; pkg a 'depends="b"'; pkg b 'depends="a"'
s add -p -y a; st=$?
ok "circular dependencies: refused with the circle named, nothing installed" '[ $st = 1 ] && grep -q "a -> b -> a" "$T/out" && [ -z "$(have)" ]'

new; pkg a 'depends="b c"'; pkg b; pkg c 'depends="gone"'
s add -p -y a; st=$?
ok "a missing dependency: refused with the path to it, nothing installed" '[ $st = 1 ] && grep -q "a -> c -> gone" "$T/out" && [ -z "$(have)" ]'

new; pkg a 'depends="b c"'; pkg b; pkg c 'broken=1'
s add -p -y a; st=$?
ok "a dependency that cannot be had: nothing installed" '[ $st = 1 ] && [ -z "$(have)" ]'

new; pkg a 'depends="b"' 'pkgdepends="c"'; pkg b; pkg c 'depends="d"'; pkg d
s add -p -y a; st=$?
ok "a prebuilt package that needs more than its recipe: shown and installed" '[ $st = 0 ] && grep -q "also need: c 1-1, d 1-1" "$T/out" && [ "$(have)" = "a b c d" ]'
new; pkg a 'depends="b"' 'pkgdepends="c"'; pkg b; pkg c 'depends="d"'; pkg d; : > "$T/var/pool-list"
s add -p a
ok "with the pool's list: shown before any of them is fetched" 'grep -q "also installs: .*d 1-1, c 1-1" "$T/out" && ! grep -q " [bcd]\$" "$T/var/log" && [ -z "$(have)" ]'
s add -p -y a; st=$?
ok "and nothing more turns up afterwards" '[ $st = 0 ] && ! grep -q "also need" "$T/out" && [ "$(have)" = "a b c d" ]'
new; pkg a 'depends="b"' 'pkgdepends="c"'; pkg b; pkg c 'broken=1'
s add -p -y a; st=$?
ok "the same, but it cannot be had: nothing installed" '[ $st = 1 ] && [ -z "$(have)" ]'

new; pkg a 'depends="alpine-x z"'; pkg alpine-x; pkg z 'broken=1'; : > "$T/var/log"
s add -p -y a; st=$?
ok "one of cig's own that cannot be had: nothing from Alpine is packed first" '[ $st = 1 ] && [ -z "$(have)" ] && ! ls "$T/var/pkgs" | grep -q alpine'
new; pkg a 'depends="alpine-x z"'; pkg alpine-x 'depends="alpine-y c"'; pkg alpine-y; pkg c; pkg z
s add -p -y a; st=$?
ok "from Alpine and cig's own, mixed: all go in" '[ $st = 0 ] && [ "$(have)" = "a alpine-x alpine-y c z" ]'

new; pkg a 'depends="b"'; pkg b 'files="usr/share/x"'; pkg z 'files="usr/share/x"'
s add -p -y z; s add -p -y a; st=$?
ok "a file conflict names both packages and leaves the owner alone" '[ $st = 1 ] && grep -q "b: /usr/share/x already belongs to z" "$T/out" && [ "$(have)" = z ]'

new; pkg a 'depends="b"'; pkg b 'depends="c"'; pkg c; pkg e 'depends="c"'
s add -p -y a; s add -p -y e; s remove c; st=$?
ok "a needed package is not removed" '[ $st = 1 ] && grep -q "c is needed by" "$T/out" && [ "$(have)" = "a b c e" ]'
s remove a
ok "removing takes its own orphans, not what others need" '[ "$(have)" = "c e" ]'

new; pkg a 'depends="b"'; pkg b
s add -p -y b; s add -p -y a; s remove b a; st=$?
ok "remove b a: the order of the names does not matter" '[ $st = 0 ] && [ -z "$(have)" ]'

new; pkg a 'depends="b"'; pkg b; pkg q
for p in q a; do s add -p -y $p; done; s remove q b; st=$?
ok "remove with one refused: nothing is removed" '[ $st = 1 ] && [ "$(have)" = "a b q" ]'
s remove q nothere; st=$?
ok "remove with an unknown name: nothing is removed" '[ $st = 1 ] && [ "$(have)" = "a b q" ]'

new; pkg a 'depends="b"'; pkg b; pkg c
s add -p -y a; pkg a 'version=2' 'depends="c"'; s update -p -y; st=$?
ok "update: a new dependency comes in" '[ $st = 0 ] && have | grep -q c'
ok "update: a dependency no longer needed is named" 'grep -q "b.*autoremove\|autoremove.*b\|no longer need.* b" "$T/out"'
s autoremove
ok "autoremove takes it" '[ "$(have)" = "a c" ]'

new; pkg a 'depends="b"'; pkg b
s add -p -y a; pkg a 'version=2' 'depends="b"'; pkg b 'version=2'; : > "$T/var/log"; s update -p -y; st=$?
ok "update: dependencies first" '[ $st = 0 ] && [ "$(grep -o "^==> [ab] 2-1: installed" "$T/out" | cut -d" " -f2 | tr -d "\n")" = ba ]'

new; pkg a 'depends="b"'; pkg b; pkg c
s add -p -y c; s add -p -y a; pkg a 'version=2' 'depends="b"' 'broken=1'; pkg b 'version=2'; pkg c 'version=2'
s update -p -y; st=$?
ok "update: a package that cannot be had stops it before anything changes" '[ $st = 1 ] && ! grep -v "^#" "$T/r/usr/pkg/INVENTORY" | grep -q " 2-1 "'

new; pkg a 'depends="b"'; pkg b
s add -p -y a; pkg a 'version=2' 'depends="b"'; pkg b 'version=2'; s update -p -y a; st=$?
ok "update a: the newer recipe of what it needs comes too" '[ $st = 0 ] && grep -q "^b 2-1 " "$T/r/usr/pkg/INVENTORY"'

new; pkg a 'depends="b"'; pkg b 'depends="a2"'; pkg a2
s add -p -y a; pkg a2 'depends="b"' 'version=2'; s update -p -y; st=$?
ok "update: recipes that became circular are refused" '[ $st = 1 ] && grep -q "circular" "$T/out" && grep -q "^a2 1-1 " "$T/r/usr/pkg/INVENTORY"'

new; pkg a 'depends="b"'; pkg b; pkg c
for p in c a b; do s add -p -y $p; done
pkg a 'version=2' 'depends="b"'; pkg b 'version=2' 'pkgdepends="c"'; pkg c 'version=2'; s update -p -y; st=$?
ok "update: the order follows what the packages themselves need" '[ $st = 0 ] && [ "$(grep -o "^==> [abc] 2-1: installed" "$T/out" | cut -d" " -f2 | tr -d "\n")" = cba ]'

new; pkg a; pkg b 'makedepends="z"'; pkg z
for p in a b z; do s add -p -y $p; done
pkg b 'version=2' 'makedepends="z"'; pkg z 'version=2'; mkdir -p "$T/bin"; ln -sf /bin/true "$T/bin/cc"; PATH=$PATH:$T/bin s update -c -y b; st=$?
ok "update -c: an installed build tool is updated before what it compiles" '[ $st = 0 ] && [ "$(grep -o "^==> [bz] 2-1: installed" "$T/out" | cut -d" " -f2 | tr -d "\n")" = zb ]'

new; pkg a; pkg b
for p in a b; do s add -p -y $p; done
pkg a 'version=2'; pkg b 'version=2' 'broken=1'; s update -p -y; st=$?
ok "update: a failed one leaves no fetched packages behind for a later -c" '[ $st = 1 ] && ! ls "$T"/var/pkgs/*-2-1.tar.gz > /dev/null 2>&1'

new; pkg a 'files="usr/share/x/old/deep/f usr/share/x/keep"'; pkg b 'files="usr/share/x/old/b"'
s add -p -y a; s add -p -y b; pkg a 'version=2' 'files="usr/share/x/keep"'; s update -p -y a
ok "update: folders it emptied go, shared ones stay" '[ ! -e "$T/r/usr/share/x/old/deep" ] && [ -L "$T/r/usr/share/x/old/b" ] && [ -L "$T/r/usr/share/x/keep" ]'
s remove b
ok "remove: the same" '[ ! -e "$T/r/usr/share/x/old" ] && [ -d "$T/r/usr/share/x" ]'

new; pkg musl; pkg bash; pkg a
for p in musl bash a; do s add -p -y $p; done; s remove a musl; st=$?
ok "remove musl: refused, nothing removed" '[ $st = 1 ] && grep -q "musl: without it" "$T/out" && [ "$(have)" = "a bash musl" ]'
s mark dependency bash; s autoremove
ok "autoremove keeps what the system needs" '[ "$(have)" = "a bash musl" ]'
s remove --essential musl; st=$?
ok "remove --essential: the user decides" '[ $st = 0 ] && [ "$(have)" = "a bash" ]'

new; pkg a 'files="usr/share/f"'; pkg b 'depends="c d"' 'files="usr/share/f usr/share/b"'; pkg c; pkg d
s add -p -y a; s add -p -y b; st=$?
ok "a file of another package: refused before its dependencies go in" '[ $st = 1 ] && grep -q "b: /usr/share/f already belongs to a" "$T/out" && [ "$(have)" = a ] && [ ! -e "$T/r/usr/pkg/b" ]'

new; pkg a 'depends="b c"'; pkg b 'files="usr/share/f"'; pkg c 'files="usr/share/f"'
s add -p -y a; st=$?
ok "two new packages with the same file: refused, nothing installed" '[ $st = 1 ] && grep -q "/usr/share/f is in both b and c" "$T/out" && [ -z "$(have)" ]'

new; pkg a 'files="usr/share/f usr/share/a"'; pkg b 'files="usr/share/b"'; s add -p -y a; s add -p -y b
pkg a 'version=2' 'files="usr/share/a"'; pkg b 'version=2' 'files="usr/share/b usr/share/f"' 'depends=a'
s update -p -y; st=$?
ok "update: a file may move from one package to another" '[ $st = 0 ] && [ "$(readlink "$T/r/usr/share/f" | cut -d/ -f4)" = b ]'

new; pkg a 'files="usr/share/f usr/share/a"'; pkg b; pkg c; s add -p -y a; s add -p -y b
pkg a 'version=2' 'files="usr/share/a"' 'depends=b'; pkg b 'version=2' 'files="usr/share/b usr/share/f"' 'depends=c'
s update -p -y; st=$?
ok "update: the same when the new owner goes in first" '[ $st = 0 ] && [ "$(readlink "$T/r/usr/share/f" | cut -d/ -f4)" = b ] && [ -L "$T/r/usr/share/a" ] && [ "$(have)" = "a b c" ]'

new; pkg a 'files="usr/share/x/f"'; pkg b; s add -p -y a; s add -p -y b
pkg a 'version=2' 'files="usr/share/a"'; pkg b 'version=2' 'files="usr/share/x"' 'depends=a'
s update -p -y; st=$?
ok "update: a folder one package leaves may become another's file" '[ $st = 0 ] && [ "$(readlink "$T/r/usr/share/x" | cut -d/ -f4)" = b ]'

new; pkg a 'depends="b c"'; pkg b 'files="usr/share/x"'; pkg c 'files="usr/share/x/y"'
s add -p -y a; st=$?
ok "a file and a file below it: refused, nothing installed" '[ $st = 1 ] && [ -z "$(have)" ]'

new; pkg a 'files="usr/lib/m/1/extra/foo"'; pkg b 'files="usr/lib/m/1/bar"' 'linkdirs="usr/lib/m/*"'
s add -p -y a; s add -p -y b; st=$?
ok "a whole-folder link does not replace another package's files" '[ $st = 1 ] && [ "$(have)" = a ] && [ -L "$T/r/usr/lib/m/1/extra/foo" ]'

new; pkg a 'files="usr/bin/p"' 'copyfiles="usr/bin/p"'; pkg b 'files="usr/bin/p"'
s add -p -y a; s add -p -y b; st=$?
ok "a real copy belongs to its package too" '[ $st = 1 ] && [ "$(have)" = a ] && grep -q "^a 1" "$T/r/usr/bin/p"'

new; pkg b 'files="usr/share/x"'; mkdir -p "$T/r/usr/share/x"; echo mine > "$T/r/usr/share/x/mine"
s add -p -y b; st=$?
ok "a folder with a file no package owns is not replaced" '[ $st = 1 ] && [ -z "$(have)" ] && [ -e "$T/r/usr/share/x/mine" ]'

info='name=p\nversion=1\nrel=1\ndepends=""\nconfig_files=""\nlink_dirs=""\ncopy_files=""\n'
new; pkg p; rm -rf "$T/p"; mkdir -p "$T/p/usr/share"; printf "$info" > "$T/p/.PKGINFO"
echo 1 > "$T/p/usr/share/x"$'\t'1; echo 2 > "$T/p/usr/share/x"$'\t'2; ( cd "$T/p" && find usr -type f | sort > .FILES ); tar -C "$T/p" -czf "$T/var/pkgs/p-1-1.tar.gz" .
s add -p -y p; st=$?
ok "tabs in file names: no conflict with itself" '[ $st = 0 ] && [ "$(have)" = p ]'

new; pkg a 'depends="b p"'; pkg b; pkg p; rm -rf "$T/p"; mkdir -p "$T/p"; printf "$info" > "$T/p/.PKGINFO"
tar -C "$T/p" -czf "$T/var/pkgs/p-1-1.tar.gz" ./.PKGINFO; s add -p -y a; st=$?
ok "a package without its file list: refused, nothing installed" '[ $st = 1 ] && [ -z "$(have)" ]'

new; pkg a; s add -p -y a; pkg b 'depends=a'; s add -p -y b; pkg a 'version=2' 'depends=b'; s add -p -y a; s why a; st=$?
ok "why: a circle among installed packages ends" '[ $st = 0 ] && grep -q "see above" "$T/out" && [ "$(wc -l < "$T/out")" -lt 9 ]'

new; pkg a 'depends=b'; pkg b 'depends=c'; pkg c; s add -p -y a; s why c
ok "why: one line per step, indented" 'grep -q "^    needed by a (explicit)" "$T/out" && ! grep -q "needed by .*needed by" "$T/out"'

new; pkg a 'depends="b c"'; pkg b; pkg c 'broken=1'; s add -c -y a; st=$?
ok "a failed compile: what it left is named" '[ $st = 1 ] && grep -q "needed by nothing now: b " "$T/out" && [ ! -e "$T/r/usr/pkg/PENDING" ] && [ "$(have)" = b ]'
s autoremove; st=$?
ok "autoremove takes it away" '[ $st = 0 ] && [ -z "$(have)" ]'

die_in='[ "$cmd" != build ] || [ $version = 1 ] || kill -9 $PPID'   # the recipe ends smoke, like a power cut
new; pkg a; pkg b 'depends=a'; s add -c -y b
pkg a 'version=2'; pkg b 'version=2' 'depends=a' "$die_in"; { s update -c -y; st=$?; } 2> /dev/null
ok "an update cut off halfway leaves a note" '[ $st = 137 ] && [ "$(head -1 "$T/r/usr/pkg/PENDING")" = "smoke update" ]'
s audit; st=$?
ok "audit reports it" '[ $st = 1 ] && grep -q "smoke update. did not finish" "$T/out"'
pkg c; s add -c -y c; st=$?
ok "an add in between works and keeps the note" '[ $st = 0 ] && [ "$(have)" = "a b c" ] && [ -e "$T/r/usr/pkg/PENDING" ]'
pkg b 'version=2' 'depends=a'; s update -c -y; st=$?
ok "the next update finishes it" '[ $st = 0 ] && [ ! -e "$T/r/usr/pkg/PENDING" ] && readlink "$T/r/usr/share/b" | grep -q "/b/2-1-"'
s audit; ! grep -q "did not finish" "$T/out"; st=$?
ok "and audit is quiet again" '[ $st = 0 ]'

# a program whose library has the right name but lacks a function, made with the host's compiler
elf() {   # elf <functions the library has>...: package l (the library) and p (needs f and g)
    rm -rf "$T/e"; mkdir -p "$T/e/l/usr/lib" "$T/e/p/usr/bin"
    printf 'void f(void){} void g(void){}' | cc -shared -fPIC -nostdlib -x c - -Wl,-soname,liba.so -o "$T/e/full.so"
    printf 'void %s(void){} ' "$@" | cc -shared -fPIC -nostdlib -x c - -Wl,-soname,liba.so -o "$T/e/l/usr/lib/liba.so"
    printf 'void f(void); void g(void); void _start(void){f(); g();}' | cc -nostdlib -fPIE -pie -x c - -x none "$T/e/full.so" -o "$T/e/p/usr/bin/p"
    for x in l p; do
        d=; [ $x = l ] || d=l
        printf 'name=%s\nversion=1\nrel=1\ndepends="%s"\nconfig_files=""\nlink_dirs=""\ncopy_files=""\n' $x "$d" > "$T/e/$x/.PKGINFO"
        ( cd "$T/e/$x" && find usr -type f | sort > .FILES ); tar -C "$T/e/$x" -czf "$T/var/pkgs/$x-1-1.tar.gz" .
    done
}
new; pkg l; pkg p 'depends=l'; elf f g; s add -p -y p; st=$?
ok "a program that finds all its functions: nothing said" '[ $st = 0 ] && ! grep -q "does not" "$T/out"'
new; pkg m; pkg l 'depends=m'; pkg p 'depends=l'; elf f g; mkdir -p "$T/e/m/usr/lib"   # l needs h from m, and has over 1 MB of names
echo 'void h(void){}' | cc -shared -fPIC -nostdlib -x c - -Wl,-soname,libm2.so -o "$T/e/m/usr/lib/libm2.so"
{ echo 'void h(void); void f(void){h();} void g(void){}'; awk 'BEGIN { x = sprintf("%200s", ""); gsub(/ /, "x", x); for (i = 0; i < 6000; i++) print "int " x i ";" }'; } | cc -shared -fPIC -nostdlib -x c - -x none "$T/e/m/usr/lib/libm2.so" -Wl,-soname,liba.so -o "$T/e/l/usr/lib/liba.so"
for x in l m; do printf 'name=%s\nversion=1\nrel=1\ndepends="%s"\nconfig_files=""\nlink_dirs=""\ncopy_files=""\n' $x "$([ $x = m ] || echo m)" > "$T/e/$x/.PKGINFO"
    ( cd "$T/e/$x" && find usr -type f | sort > .FILES ); tar -C "$T/e/$x" -czf "$T/var/pkgs/$x-1-1.tar.gz" .; done
s add -p -y p; st=$?
ok "a library with very many names (LLVM) is read whole" '[ $st = 0 ] && [ "$(have)" = "l m p" ] && ! grep -q "does not" "$T/out"'
new; pkg l; pkg p 'depends=l'; elf f; s add -p -y p; st=$?
ok "a library without a function the program needs: said" '[ $st = 0 ] && grep -q "/usr/bin/p does not start: its libraries lack g$\|/p/1-1-.*/bin/p does not start: its libraries lack g" "$T/out"'

new; pkg a 'depends="b c"' 'nested=b' 'broken=1'; pkg b; pkg c; s add -c -y a; st=$?
ok "a failed compile: also what cigbuild put in" '[ $st = 1 ] && grep -q "needed by nothing now:.* b" "$T/out"'

new; pkg a 'files="usr/share/f usr/share/a"'; pkg b; s add -c -y a; s add -c -y b
pkg a 'version=2' 'files="usr/share/f usr/share/a"' 'depends=b'; pkg b 'version=2' 'files="usr/share/b usr/share/f"'
s update -c -y; st=$?
ok "update -c: a file is not taken from a package that may keep it" '[ $st = 1 ] && [ "$(readlink "$T/r/usr/share/f" | cut -d/ -f4)" = a ]'
s autoremove; st=$?
ok "autoremove waits for an update that did not finish" '[ $st = 1 ] && [ "$(have)" = "a b" ]'

new; pkg a; pkg b; pkg c; s add -c -y a; s add -c -y b; s add -c -y c
pkg a 'version=2'; pkg b 'version=2' "$die_in"; pkg c 'version=2'; { s update -c -y a b; } 2> /dev/null
pkg b 'version=2'; s update -c -y a b; st=$?
ok "the same update again clears its note" '[ $st = 0 ] && [ ! -e "$T/r/usr/pkg/PENDING" ]'

new; pkg b; pkg a 'depends=b' 'nested=b' 'powercut=1'; { s add -c -y a; } 2> /dev/null
s update -l; st=$?
ok "an update with nothing to do names what an add left" '[ $st = 0 ] && grep -q "smoke add a. did not finish" "$T/out" && grep -q "needed by nothing now: b " "$T/out" && [ "$(have)" = b ]'
s autoremove; st=$?
ok "and autoremove cleans that up" '[ $st = 0 ] && [ -z "$(have)" ] && [ ! -e "$T/r/usr/pkg/PENDING" ]'

new; pkg a 'files="usr/share/f"'; pkg b 'files="usr/share/f"'; s add -p -y a; rm -f "$T"/r/usr/pkg/a/*/.meta/FILES
s add -p -y b; st=$?
ok "a lost file list: nothing else goes in" '[ $st = 1 ] && [ "$(have)" = a ] && [ "$(readlink "$T/r/usr/share/f" | cut -d/ -f4)" = a ]'
s add -p -y a; s add -p -y b; st=$?
ok "adding it again restores the list" '[ $st = 1 ] && grep -q "already belongs to a" "$T/out"'

new; pkg a; pkg b 'files="usr/share/a"'; pkg c; s add -p -y a; ( SMOKE_UNDER_TEST= CIG_REPO=$T/repo CIG_VAR=$T/var bash "$T/cigbuild" prebuilt c )
pkg c 'depends=b'; s add -p -y c; st=$?
ok "a prebuilt package's own needs count, not its recipe's" '[ $st = 0 ] && [ "$(have)" = "a c" ]'

new; pkg a 'files="usr/share/f"'; pkg b 'files="usr/share/f"'; s add -p -y a; : > "$(echo "$T"/r/usr/pkg/a/*/.meta/FILES)"
s add -p -y b; st=$?
ok "an emptied file list counts as lost" '[ $st = 1 ] && [ "$(have)" = a ]'
s add -p -y a; st=$?
ok "the same build put in again: whole, nothing left over" '[ $st = 0 ] && [ "$(ls "$T/r/usr/pkg/a" | wc -l)" = 1 ] && [ "$(cat "$T"/r/usr/pkg/a/*/share/f)" = "a 1" ] && [ -s "$(echo "$T"/r/usr/pkg/a/*/.meta/FILES)" ]'

new; pkg a; pkg b; pkg c 'depends=b'; s add -p -y a; s add -p -y c; { echo "smoke update"; echo a; } > "$T/r/usr/pkg/PENDING"
s remove c; st=$?
ok "remove keeps its orphans while an update is unfinished" '[ $st = 0 ] && [ "$(have)" = "a b" ]'
{ echo "smoke update a"; echo a; } > "$T/r/usr/pkg/PENDING"; s update -p -y b; s update -p -y a; st=$?
ok "the same update with nothing left to do clears its note" '[ $st = 0 ] && [ ! -e "$T/r/usr/pkg/PENDING" ]'

# gcc and gcc-libs: one build makes both, a file moves from the installed package into the new one
packed() { SMOKE_UNDER_TEST=$SMOKE CIG_REPO=$T/repo CIG_VAR=$T/var "$T/cigbuild" build "$1"; }
new; pkg a 'files="usr/lib/x usr/bin/y"'; s add -p -y a; pkg a 'version=2' 'depends=b' 'files="usr/bin/y"'; pkg b 'files="usr/lib/x"'; packed a; packed b
s update -c -y; st=$?
ok "update -c: a file moves to a package of the same build" '[ $st = 0 ] && [ "$(have)" = "a b" ] && [ "$(readlink "$T/r/usr/lib/x" | cut -d/ -f4)" = b ] && [ "$(readlink "$T/r/usr/bin/y" | cut -d/ -f4-5 | cut -c1-5)" = a/2-1 ]'
new; pkg a 'files="usr/lib/x usr/bin/y"'; s add -p -y a; pkg a 'version=2' 'depends=b' 'files="usr/lib/x"'; pkg b 'files="usr/lib/x"'; packed a; packed b
s update -c -y; st=$?
ok "update -c: not when the new build still has it" '[ $st = 1 ] && [ "$(readlink "$T/r/usr/lib/x" | cut -d/ -f4)" = a ]'

new; pkg a 'files="usr/bin/m"' 'nested=m'; pkg m 'files="usr/bin/m"'; s add -c -y a; st=$?
ok "a file of a tool cigbuild put in meanwhile is not taken" '[ $st = 1 ] && [ "$(have)" = m ]'

new; pkg alpine-x; s add -p -y alpine-x; s why x; st=$?
ok "why x finds alpine-x" '[ $st = 0 ] && grep -q "^alpine-x (explicit)" "$T/out"'
s remove x; st=$?
ok "remove x removes alpine-x" '[ $st = 0 ] && [ -z "$(have)" ]'

new; pkg cig-t; pkg o; echo "smoke cig-t" > "$T/repo/names"; s add -p -y cig-t; s add -p -y o; pkg cig-t version=2; pkg o version=2; s update -p -y smoke; st=$?
ok "update smoke: one component by its usual name, nothing else" '[ $st = 0 ] && grep -q "^cig-t 2-1 " "$T/r/usr/pkg/INVENTORY" && grep -q "^o 1-1 " "$T/r/usr/pkg/INVENTORY"'
s why smoke; ok "why smoke, too" 'grep -q "^cig-t " "$T/out"'
rm -f "$T/repo/names"

# programs against libraries put into the root by hand: elfp <program source> <libraries to link>
so() { mkdir -p "$(dirname "$T/r/$1")"; echo "$3" | cc -shared -fPIC -nostdlib -x c - -x none -Wl,-soname,"$2" -o "$T/r/$1" ${4:-}; }
elfp() {
    rm -rf "$T/e"; mkdir -p "$T/e/usr/bin"; echo "$1" | cc -nostdlib -x c - -x none -o "$T/e/usr/bin/p" "${@:2}" 2> /dev/null
    printf 'name=p\nversion=1\nrel=1\ndepends=""\nconfig_files=""\nlink_dirs=""\ncopy_files=""\n' > "$T/e/.PKGINFO"; echo usr/bin/p > "$T/e/.FILES"
    tar -C "$T/e" -czf "$T/var/pkgs/p-1-1.tar.gz" .; pkg p; s add -p -y p
}
new; so usr/lib/libd.so libd.so 'int d = 1;'; cp "$T/r/usr/lib/libd.so" "$T/d.so"; so usr/lib/libd.so libd.so 'int other = 1;'
elfp 'extern int d; int _start(void){return d;}' -fno-pie -no-pie "$T/d.so"
ok "data copied from a library that lacks it: said" 'grep -q "does not start: its libraries lack d" "$T/out"'
new; so usr/lib/libq.so libq.so 'void q(void){}'; so usr/lib/libw.so libw.so 'void q(void); void w(void){q();}' "$T/r/usr/lib/libq.so"
so opt/libq.so libq.so 'void not_q(void){}'
elfp 'void w(void); void _start(void){w();}' -fPIE -pie "$T/r/usr/lib/libw.so" "-Wl,--allow-shlib-undefined,-rpath,/opt"
ok "a library's own needs, seen from the program's folders" 'grep -q "lack q (for libw.so)" "$T/out"'
new; so usr/lib/libc.so libc.so 'void open(void){} void open64(void){}'; cp "$T/r/usr/lib/libc.so" "$T/c.so"; so usr/lib/libc.so libc.so 'void open(void){}'
elfp 'void open64(void); void _start(void){open64();}' -fno-builtin -fPIE -pie "$T/c.so"
ok "open64 is musl's open: nothing said" 'grep -q "installed (explicit)" "$T/out" && ! grep -q "does not" "$T/out"'
# an absolute link to a folder, in the middle of the path: it means the new system's, not this one's (the installer)
new; so usr/far/libz9.so libz9.so 'void z(void){}'; mkdir -p "$T/r/usr/lib"; ln -s /usr/far "$T/r/usr/lib/lib"
elfp 'void z(void); void _start(void){z();}' -fPIE -pie "$T/r/usr/far/libz9.so" "-Wl,-rpath,/lib/lib"; ln -sfn usr/lib "$T/r/lib"; s audit
# the same for a link a package brings itself
rm -rf "$T/e"; mkdir -p "$T/e/usr/lib"; ln -s /usr/far "$T/e/usr/lib/near"; ln -s /usr/nowhere "$T/e/usr/lib/lost"; cp "$T/out" "$T/out1"
printf 'name=n\nversion=1\nrel=1\ndepends=""\nconfig_files=""\nlink_dirs=""\ncopy_files=""\n' > "$T/e/.PKGINFO"; printf 'usr/lib/near\nusr/lib/lost\n' > "$T/e/.FILES"
tar -C "$T/e" -czf "$T/var/pkgs/n-1-1.tar.gz" .; pkg n; s add -p -y n; s audit
ok "and so is the folder a package's link names" 'grep -q "lost.*broken link" "$T/out" && ! grep -q "near.*broken link" "$T/out"'
cp "$T/out1" "$T/out"
ok "a library behind a link to a folder is found in the new system" 'grep -q "^-- libraries" "$T/out" && ! grep -q "needs libz9" "$T/out"'
new; so usr/lib/libh.so libh.so 'void trim(void){}'; cp "$T/r/usr/lib/libh.so" "$T/h.so"; so usr/lib/libe.so libh2.so 'void trim(void){}'; so usr/lib/libh.so libh.so 'void none(void){}'
mkdir -p "$T/r/etc"; echo /usr/lib/libe.so > "$T/r/etc/ld-musl-x86_64.preload"; elfp 'void trim(void); void _start(void){trim();}' -fPIE -pie "$T/h.so"
ok "what is preloaded counts" 'grep -q "installed (explicit)" "$T/out" && ! grep -q "does not" "$T/out"'

# the kernel and the firmware have no finished packages: update -p makes them here, last
kern() { new; for x in linux linux-firmware; do pkg $x ondevice=1; done; pkg zz; s add -p -y linux; s add -p -y linux-firmware; s add -p -y zz
         pkg linux ondevice=1 version=2 nopool=1 "$1"; pkg linux-firmware ondevice=1 version=2 nopool=1; pkg zz version=2 "$2"; : > "$T/var/log"; s update -p -y; st=$?; }
at() { grep "^$1 " "$T/r/usr/pkg/INVENTORY" | cut -d' ' -f2; }
kern "" ""
ok "update -p: kernel and firmware are made here, after the rest" '[ $st = 0 ] && [ "$(at linux) $(at linux-firmware) $(at zz)" = "2-1 2-1 2-1" ] && grep "^build" "$T/var/log" | sort | tr "\n" , | grep -qx "build linux,build linux-firmware," && [ "$(grep -o "^==> [a-z-]* .*installed" "$T/out" | head -1 | cut -d" " -f2)" = zz ] && grep -q "linux: made on this computer" "$T/out" && [ ! -e "$T/r/usr/pkg/PENDING" ]'
kern "" nopool=1
ok "update -p: another without a finished package still stops, before anything is made" '[ $st = 1 ] && [ "$(at linux) $(at zz)" = "1-1 1-1" ] && ! grep -q "^build" "$T/var/log" && [ ! -e "$T/r/usr/pkg/PENDING" ]'
kern broken=1 ""
ok "update -p: the kernel cannot be made: the rest is in, and a note says so" '[ $st = 1 ] && [ "$(at linux) $(at zz)" = "1-1 2-1" ] && [ -e "$T/r/usr/pkg/PENDING" ]'
pkg linux ondevice=1 version=2 nopool=1; s update -p -y; st=$?
ok "and the next update goes on there" '[ $st = 0 ] && [ "$(at linux) $(at linux-firmware)" = "2-1 2-1" ] && [ ! -e "$T/r/usr/pkg/PENDING" ]'
kern "" ""; pkg linux ondevice=1 version=3; s update -p -y; st=$?
ok "update -p: a finished kernel is taken when there is one" '[ $st = 0 ] && [ "$(at linux)" = 3-1 ] && ! grep -q "^build linux$" <(tail -1 "$T/var/log")'

new; s update --check; st=$?
ok "update with nothing installed" '[ $st = 0 ]'

new; pkg p0
for i in $(seq 1 60); do pkg p$i "depends=\"p$((i-1)) p$((i > 1 ? i-2 : 0))\""; done
t=$(date +%s%N); s add -p -y p60; st=$?; t=$((($(date +%s%N) - t) / 1000000))
ok "a chain of 61 packages, each needing the two before it (${t} ms)" '[ $st = 0 ] && [ "$(have | wc -w)" = 61 ]'

new; pkg g 'files="usr/bin/g usr/lib/libg"'; pkg x 'depends="g"'; s add -p -y x
pkg g version=2 'files="usr/bin/g"' 'depends="gl"'; pkg gl 'files="usr/lib/libg"'; s install --as keep g; st=$?
ok "a rebuilt package hands files to its new dependency (cigbuild rebuild)" '[ $st = 0 ] && [ "$(have)" = "g gl x" ] && readlink "$T/r/usr/lib/libg" | grep -q /gl/'
new; pkg g 'files="usr/bin/g usr/lib/libg"'; pkg gl 'files="usr/lib/libg"'; s add -p -y g; pkg g version=2 'files="usr/bin/g usr/lib/libg"' 'depends="gl"'; s install --as keep g; st=$?
ok "but not a file it still has" '[ $st != 0 ] && [ "$(have)" = g ]'

# one library, from Alpine and from cig: ffmpeg brought alpine-xz-libs, then python needs cig's xz
L=usr/lib/liblzma.so.5
alz() { pkg alpine-ff 'depends="alpine-xz-libs"'; pkg alpine-xz-libs "files=\"$L $L.8.4 ${*:-}\""; }
own() { pkg xz version=5 "files=\"usr/bin/xz $L $L.${1:-8.5}\""; pkg py 'depends="xz"'; }
dep() { awk -v p="$1" '$1 == p { print $4 }' "$T/r/usr/pkg/INVENTORY"; }
swapped() { [ "$st" = 0 ] && [ "$(have)" = "$1" ] && [ "$(dep alpine-ff)" = xz ] && readlink "$T/r/$L" | grep -q /xz/ && [ ! -L "$T/r/$L.8.4" ] && [ ! -e "$T/r/usr/pkg/alpine-xz-libs" ]; }
for how in p c; do
    new; alz; own; s add -p -y alpine-ff; s add -$how -y py; st=$?
    ok "cig's library takes the place of Alpine's (add -$how)" 'swapped "alpine-ff py xz"'
done
s audit; ok "and the audit finds nothing" '! grep -q "!!\|stale\|broken\|not managed\|missing" "$T/out"'
s add -p -y alpine-ff; s remove py; st=$?
ok "what Alpine's program needs now stays with it" 'swapped "alpine-ff xz"'
new; alz; own; pkg a 'depends="alpine-ff py"'; s add -p -y a; st=$?
ok "both at once, Alpine's first" 'swapped "a alpine-ff py xz"'
new; alz; own; pkg a 'depends="py alpine-ff"'; s add -p -y a; st=$?
ok "both at once, cig's first" 'swapped "a alpine-ff py xz"'
new; alz; own; s add -p -y py; s add -p -y alpine-ff; st=$?
ok "cig's is there already: Alpine's is not needed" 'swapped "alpine-ff py xz"'
new; alz; own; s add -p -y alpine-ff; s install --as keep py; st=$?
ok "from a build (cigbuild rebuild)" 'swapped "alpine-ff py xz"'
new; alz; own; pkg q; s add -p -y alpine-ff; s add -p -y q; pkg q version=2 'depends="py"'; pkg alpine-xz-libs version=2 "files=\"$L $L.8.4\""; s update -p -y; st=$?
ok "an update brings both" 'swapped "alpine-ff py q xz"'
new; alz; own; pkg q; s add -p -y alpine-ff; s add -p -y q; pkg q version=2 'depends="py"'; pkg alpine-xz-libs version=2 "files=\"$L $L.8.4\""; s update -c -y; st=$?
ok "an update brings both (compiled)" 'swapped "alpine-ff py q xz"'
new; alz; own; s add -p -y alpine-xz-libs; s add -p -y xz; st=$?
ok "Alpine's library asked for by name: cig's stays as asked for" '[ $st = 0 ] && [ "$(have)" = xz ] && grep -q "^xz [^ ]* explicit " "$T/r/usr/pkg/INVENTORY"'
kept() { [ $st != 0 ] && [ "$(have)" = "alpine-ff alpine-xz-libs" ] && readlink "$T/r/$L" | grep -q /alpine-xz-libs/ && grep -q "nothing changed" "$T/out"; }
new; alz; own 8.3; s add -p -y alpine-ff; s add -p -y py; st=$?
ok "an older one does not take over" kept
new; alz usr/lib/libmore.so.1; own; s add -p -y alpine-ff; s add -p -y py; st=$?
ok "nor one that lacks a library" kept
new; alz usr/share/lzma.conf; own; s add -p -y alpine-ff; s add -p -y py; st=$?
ok "nor one that lacks a file" kept
new; alz; pkg xz 'files="usr/lib/liblzma.so.6 usr/lib/liblzma.so.6.0"'; s add -p -y alpine-ff; s add -p -y xz; st=$?
ok "another version for programs: both stay" '[ $st = 0 ] && [ "$(have)" = "alpine-ff alpine-xz-libs xz" ]'

# made on this computer (ondevice=): no finished package of it anywhere. Its tool goes onto the system that makes
# it, listed and removed like a compiler's only there: not in a root like this one
new; pkg tool; pkg fw ondevice=1 nopool=1 makedepends=tool; pkg other nopool=1; s add -y fw; st=$?
ok "made on this computer: nothing is asked about compiling, its tool comes finished" '[ $st = 0 ] && [ "$(at fw)" = 1-1 ] && grep -q "made on this computer" "$T/out" && ! grep -qi "compile" "$T/out" && grep -qx "build fw" "$T/var/log"'
s add -p -y other; st=$?
ok "another without a finished package is still refused" '[ $st = 1 ] && [ -z "$(at other)" ] && grep -q "no prebuilt package" "$T/out"'
pkg fw ondevice=1 nopool=1 makedepends=tool version=2; s update -p -y; st=$?
ok "its update is made here too" '[ $st = 0 ] && [ "$(at fw)" = 2-1 ] && grep -q "fw: made on this computer.*unpacked at the end" "$T/out"'
new; pkg fw ondevice=1 nopool=1 broken=1; s add -y fw; st=$?
ok "it cannot be made: said, nothing installed" '[ $st = 1 ] && [ -z "$(have)" ]'

# an icon theme has 60,000 files: the time grew with the square of their number (s ends it after 10 seconds)
new; pkg m many=40000; s add -p -y m; st=$?; d=$(echo "$T"/r/usr/pkg/m/*)
ok "a package with 40,000 files, in time" '[ $st = 0 ] && [ "$(have)" = m ] && [ "$(wc -l < "$d/.meta/SUMS")" = 40001 ]'
ok "its checksums are right" '( cd "$d" && sha256sum -c .meta/SUMS > /dev/null 2>&1 )'

echo "$((count - fails)) of $count passed"
[ $fails = 0 ]
