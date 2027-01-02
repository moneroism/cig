#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# run.sh - build and run the fuzz targets for cig's own C code (see fuzz.c). Builds outside
# the checkout; corpus and findings in $FUZZ_OUT (default ~/.cache/cig/fuzz). Normal user only.
#   test/fuzz/run.sh build                      build every target: what each reads is said at the top of its t_*.c
#   test/fuzz/run.sh <target> [seconds]         fuzz one target (default 600 s)
#   test/fuzz/run.sh all [seconds]              every target, one after another
#   test/fuzz/run.sh repro <target> <file>...   run saved inputs once (no fork)
#   test/fuzz/run.sh asan [<target>...]         the corpus, seeds and findings once under AddressSanitizer
#                                               (needs libasan): it sees reads the fuzzer's malloc misses
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")
repo=$(readlink -f "$here/../..")
out=${FUZZ_OUT:-$HOME/.cache/cig/fuzz}
bin=$out/bin
src=$repo/src
targets="answers pkginfo elf license disk wifi other symbols menu profile"

[ "$(id -u)" != 0 ] || { echo "run.sh: not as root" >&2; exit 2; }

CFLAGS="-std=gnu17 -D_DEFAULT_SOURCE -O1 -g -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter
        -fsanitize=undefined,bounds -fsanitize-trap=all -fsanitize-coverage=trace-pc
        -fstack-protector-all -D_FORTIFY_SOURCE=3"
LDFLAGS="-Wl,--wrap=exit"
DFLAGS=

build_one() {
    local t=$1 f skip=
    # every source file of the program but its main.c and the one the target includes itself: a
    # new file must not stop the fuzzing (it did, twice)
    local objs=("$src/libre/libre.c" "$src/efi/efi.c" "$src/mem/mem.c" "$src/apk/apk.c") dir=
    case $t in
        answers|other) dir=installer ;;
        wifi)    dir=installer skip=wifi ;;
        pkginfo) dir=smoke skip=install ;;
        elf)     dir=smoke skip=audit ;;
        symbols) dir=smoke skip=symbols ;;
        menu)    dir=smoke skip=bootmenu ;;
        license) objs=("$src/mem/mem.c") ;;
        disk)    objs=("$src/installer/disk.c" "$src/mem/mem.c") ;;
        profile) objs=("$src/pledge/learn.c") ;;
        *) echo "run.sh: unknown target $t (one of: $targets)" >&2; exit 2 ;;
    esac
    for f in ${dir:+"$src/$dir"/*.c}; do
        case ${f##*/} in main.c|"$skip.c") ;; *) objs+=("$f") ;; esac
    done
    local d=$bin/$t.o
    rm -rf "$d"; mkdir -p "$d"
    # shellcheck disable=SC2086
    cc -std=gnu17 -O2 -g -Wall -Wextra $DFLAGS -c -o "$d/driver.o" "$here/fuzz.c"   # the driver: no coverage, no sanitizers (its allocator works outside object bounds on purpose)
    cc $CFLAGS -I"$here" -c -o "$d/target.o" "$here/t_$t.c"
    # the screens call back into main.c; the fuzzer has a main of its own
    # the profile target's unveil() shuts nothing in: the real one goes by another name
    case $t in
        other|wifi) cc $CFLAGS -Dmain=program_main -c -o "$d/main.o" "$src/installer/main.c" ;;
        profile)    cc $CFLAGS -Dunveil=real_unveil -Dpledge_errmsg=real_errmsg -c -o "$d/pledge.o" "$src/pledge/pledge.c" ;;
    esac
    for f in "${objs[@]}"; do
        cc $CFLAGS -c -o "$d/$(basename "$(dirname "$f")")-$(basename "$f" .c).o" "$f"
    done
    local libs=()
    case $t in answers|other|wifi) libs=(-lncursesw) ;; pkginfo|elf|symbols|menu) libs=(-lcrypto) ;; esac
    cc $CFLAGS $LDFLAGS -o "$bin/fuzz-$t" "$d"/*.o "${libs[@]}"
    echo "built $bin/fuzz-$t"
}

seed() {   # starting inputs for an empty corpus
    local t=$1 c=$out/corpus/$1
    mkdir -p "$c"
    [ -z "$(ls -A "$c")" ] || return 0
    [ ! -d "$here/seeds/$t" ] || cp "$here/seeds/$t"/* "$c/"
    case $t in
        elf|symbols)   # small real programs: DT_NEEDED, RUNPATH, a copy relocation (stdout)
            printf 'int main(void){return 0;}\n' > "$out/seed.c"
            cc -Os -s -o "$c/plain" "$out/seed.c"
            cc -Os -s -Wl,-rpath,/usr/lib/a:/opt/b -Wl,--enable-new-dtags -o "$c/runpath" "$out/seed.c" -lm
            cc -Os -s -Wl,-rpath,/x -Wl,--disable-new-dtags -o "$c/rpath" "$out/seed.c" -lm
            printf '#include <stdio.h>\nint main(void){return fputs("x", stdout);}\n' > "$out/seed.c"
            cc -Os -s -no-pie -fno-pie -o "$c/copy" "$out/seed.c"
            rm -f "$out/seed.c" ;;
        disk)
            { cat "$src/installer/test/fixture.dump"; printf '\n%%%%\n1G rest 512M 40G\n%%%%\n'
              printf '\x00\x01\x28\x02\x01\x00\x00\x00\x01\x02\x01\x00\x03\x01\x01\x00\x06\x00\x00\x00'; } > "$c/fixture" ;;
    esac
}

fuzz_one() {
    local t=$1 secs=${2:-600}
    build_one "$t"   # every time: a binary from before a fix goes on finding what was fixed
    seed "$t"
    mkdir -p "$out/findings/$t"
    echo "== $t ($secs s): corpus $out/corpus/$t, findings $out/findings/$t"
    # the scratch folder is the working directory: nothing relative lands in the repository
    mkdir -p "$out/work/$t"
    (cd "$out/work/$t" && FUZZ_REPO=$repo "$bin/fuzz-$t" "$out/corpus/$t" "$out/findings/$t" "$secs") || true
    ls "$out/findings/$t"
}

asan_one() {
    local t=$1 f files=()
    build_one "$t" > /dev/null
    for f in "$out/corpus/$t"/* "$here/seeds/$t"/* "$out/findings/$t"/*; do [ ! -f "$f" ] || files+=("$f"); done
    mkdir -p "$out/work/$t"
    if (cd "$out/work/$t" && FUZZ_REPO=$repo ASAN_OPTIONS=detect_leaks=0 "$bin/fuzz-$t" -r "${files[@]}") > "$bin/$t.log" 2>&1; then
        echo "$t: ${#files[@]} inputs, no error"
    else
        echo "$t: FAIL, the last input in $bin/$t.log:"; grep '^fuzz: ' "$bin/$t.log" | tail -n 1
        grep -m 6 -E 'ERROR|runtime error|^ *#[0-4] ' "$bin/$t.log" || true; return 1
    fi
}

case ${1:-} in
    asan)  shift; [ $# -gt 0 ] || set -- $targets
           bin=$out/asan-bin CFLAGS="${CFLAGS/-fsanitize=undefined,bounds -fsanitize-trap=all -fsanitize-coverage=trace-pc/-fsanitize=address,undefined -fno-sanitize-recover=all}"
           CFLAGS=${CFLAGS/-D_FORTIFY_SOURCE=3/} DFLAGS="-DFUZZ_ASAN -fsanitize=address"
           bad=0; for t in "$@"; do asan_one "$t" || bad=1; done; exit $bad ;;
    build) for t in $targets; do build_one "$t"; done ;;
    all)   for t in $targets; do fuzz_one "$t" "${2:-600}"; done ;;
    repro) shift; t=$1; shift; build_one "$t"
           FUZZ_REPO=$repo "$bin/fuzz-$t" -r "$@" ;;
    "")    sed -n '4,11p' "$0"; exit 2 ;;
    *)     fuzz_one "$1" "${2:-600}" ;;
esac
