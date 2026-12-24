#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# deps.sh <smoke> - dependency resolution against made-up packages in a throwaway root
# (make -C src/smoke test). No root rights, no network; a stand-in for cigbuild packs a recipe
# folder's few lines, so only smoke's own logic is tested.
set -uo pipefail
SMOKE=$(realpath "${1:?usage: deps.sh <smoke>}")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0 count=0

cat > "$T/cigbuild" <<'CB'
#!/bin/bash
# the few cigbuild commands smoke uses, for recipes made of version, depends, files, broken
set -euo pipefail
cmd=$1 p=${2:-}
r=$CIG_REPO/packages/$p/recipe
load() { version=1 rel=1 depends= files="usr/share/$p" broken= pkgdepends= makedepends= linkdirs= copyfiles= nested=; [ -f "$r" ] || { echo "no recipe: $p" >&2; exit 1; }; . "$r"; f=$CIG_VAR/pkgs/$p-$version-$rel.tar.gz; }
case $cmd in
    pkgfile) load; echo "$f" ;;
    info) load; printf 'name:     %s\nversion:  %s-%s\ndepends:  %s\nsource:   \nsignature: -\n' "$p" "$version" "$rel" "${depends:--}" ;;
    depends)
        shift; list=; case $1 in -m) shift ;; -p) shift; [ ! -e "$CIG_VAR/pool-list" ] || list=1 ;; esac
        seen=" "
        while [ $# -gt 0 ]; do
            p=$1; shift; r=$CIG_REPO/packages/$p/recipe
            case "$seen" in *" $p "*) continue ;; esac
            seen="$seen$p "
            [ -f "$r" ] || { echo "$p ?"; continue; }
            load; [ -z "$list" ] || depends="$depends ${pkgdepends:-}"   # the pool's signed list has it
            echo "$p $version-$rel ${f##*/} $depends | ${makedepends:-}"; set -- "$@" $depends ${makedepends:-}
        done ;;
    build|prebuilt)
        load; [ -f "$f" ] && exit 0
        echo "$cmd $p" >> "$CIG_VAR/log"
        for x in ${nested:-}; do "$SMOKE_UNDER_TEST" install --as dependency "$x"; done   # like the real one
        [ -z "${powercut:-}" ] || kill -9 $PPID
        [ -z "$broken" ] || exit 1
        d=$(mktemp -d); mkdir -p "$CIG_VAR/pkgs"
        depends="$depends ${pkgdepends:-}"   # the package needs more than the recipe says here
        for x in $files; do mkdir -p "$d/$(dirname "$x")"; echo "$p $version" > "$d/$x"; done
        printf 'name=%s\nversion=%s\nrel=%s\ndepends="%s"\nconfig_files=""\nlink_dirs="%s"\ncopy_files="%s"\n' "$p" "$version" "$rel" "$depends" "$linkdirs" "$copyfiles" > "$d/.PKGINFO"
        ( cd "$d" && find usr -type f | sort ) > "$d/.FILES"
        tar -C "$d" -czf "$f" .; rm -rf "$d" ;;
    latest) : ;;
    *) exit 2 ;;
esac
CB
chmod +x "$T/cigbuild"

new() { rm -rf "$T/r" "$T/repo" "$T/var"; mkdir -p "$T/r/usr/pkg" "$T/repo/packages" "$T/var/pkgs" "$T/var/build"; }
pkg() { mkdir -p "$T/repo/packages/$1"; printf '%s\n' "${@:2}" > "$T/repo/packages/$1/recipe"; }   # pkg <name> <line>...
# against runaway recursion; not where hardened_malloc is preloaded (cig), it reserves far more
limit=2000000; ( ulimit -v $limit; "$SMOKE" list ) > /dev/null 2>&1 || limit=unlimited
s() { ( ulimit -v $limit; SMOKE_UNDER_TEST=$SMOKE SMOKE_ROOT=$T/r CIG_REPO=$T/repo CIGBUILD=$T/cigbuild CIG_VAR=$T/var timeout 10 "$SMOKE" "$@" ) > "$T/out" 2>&1 < /dev/null; }
have() { local n; n=$(grep -v '^#' "$T/r/usr/pkg/INVENTORY" 2>/dev/null | cut -d' ' -f1 | sort | tr '\n' ' '); echo "${n% }"; }
ok() { count=$((count + 1)); if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; sed 's/^/     | /' "$T/out" | head -8; echo "     installed: $(have)"; fails=$((fails + 1)); fi; }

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
new; so usr/lib/libh.so libh.so 'void trim(void){}'; cp "$T/r/usr/lib/libh.so" "$T/h.so"; so usr/lib/libe.so libh2.so 'void trim(void){}'; so usr/lib/libh.so libh.so 'void none(void){}'
mkdir -p "$T/r/etc"; echo /usr/lib/libe.so > "$T/r/etc/ld-musl-x86_64.preload"; elfp 'void trim(void); void _start(void){trim();}' -fPIE -pie "$T/h.so"
ok "what is preloaded counts" 'grep -q "installed (explicit)" "$T/out" && ! grep -q "does not" "$T/out"'

new; s update --check; st=$?
ok "update with nothing installed" '[ $st = 0 ]'

new; pkg p0
for i in $(seq 1 60); do pkg p$i "depends=\"p$((i-1)) p$((i > 1 ? i-2 : 0))\""; done
t=$(date +%s%N); s add -p -y p60; st=$?; t=$((($(date +%s%N) - t) / 1000000))
ok "a chain of 61 packages, each needing the two before it (${t} ms)" '[ $st = 0 ] && [ "$(have | wc -w)" = 61 ]'

echo "$((count - fails)) of $count passed"
[ $fails = 0 ]
