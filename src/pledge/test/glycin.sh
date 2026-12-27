#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# glycin.c's test (make test): sh test/glycin.sh <folder with bwrap>. A stand-in for an image
# loader tries what a loader taken over by a bad image would. Needs cc, seccomp and Landlock.
B=$1/bwrap; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; n=0 bad=0
is() { n=$((n + 1)); [ "$2" = "$3" ] || { bad=$((bad + 1)); echo "FAIL  $1: '$2', wanted '$3'"; }; }
L=$T/libexec/glycin-loaders/2+/try; mkdir -p "${L%/*}"; echo secret > "$T/secret"; mkdir "$T/cache"
cat > "$T/try.c" <<'C'
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>
static void t(const char *w, int r) { printf("%s=%s ", w, r < 0 ? strerror(errno) : "yes"); }
int main(int c, char **v) {
    char p[4096], d[64]; int s = 0;
    snprintf(p, sizeof p, "%s/secret", v[1]); t("read", open(p, O_RDONLY));
    snprintf(p, sizeof p, "%s/new", v[1]); t("create", open(p, O_WRONLY | O_CREAT, 0600));
    snprintf(p, sizeof p, "%s/cache/new", v[1]); t("cache", open(p, O_WRONLY | O_CREAT, 0600));
    t("etc", open("/etc/passwd", O_RDONLY)); t("proc", open("/proc/self/maps", O_RDONLY));
    t("usr", open("/usr", O_RDONLY)); t("null", open("/dev/null", O_RDWR));
    t("unix", socket(AF_UNIX, SOCK_STREAM, 0)); t("inet", socket(AF_INET, SOCK_STREAM, 0));
    t("signal", kill(getppid(), 0));
    prctl(PR_GET_PDEATHSIG, &s); getcwd(d, sizeof d);
    printf("dies=%d cwd=%s A=%s HOME=%s USER=%s args=%d\n", s == SIGKILL, d, getenv("A"), getenv("HOME"), getenv("USER") ? "there" : "gone", c);
    return 0;
}
C
cc -o "$L" "$T/try.c" || exit 1
printf '\006\000\000\000\000\000\377\177' > "$T/all"                       # lets every call through
run() { f=$1; shift; USER=x "$B" --unshare-all --die-with-parent --chdir / --ro-bind /usr /usr --dev /dev \
    --ro-bind-try /etc/ld.so.cache /etc/ld.so.cache --tmpfs /tmp-home --clearenv --setenv HOME /tmp-home --setenv A 1 --setenv A 2 \
    --symlink usr/lib /lib --ro-bind "$T/libexec" "$T/libexec" --bind-try "$T/cache" "$T/cache" --ro-bind-try /none /none --seccomp 9 "$@" 9< "$f" 2> "$T/err"; }
is "a loader shut in" "$(run "$T/all" "$L" "$T")" \
   "read=Permission denied create=Permission denied cache=yes etc=Permission denied proc=Permission denied usr=yes null=yes unix=Permission denied inet=Permission denied signal=Operation not permitted dies=1 cwd=/ A=2 HOME=/tmp-home USER=gone args=2"
run "$T/all" /usr/bin/true; is "glycin's trial" $? 0
run "$T/all" /usr/bin/id > "$T/out"; is "another program" "$? $(cat "$T/out")" "1 "
run "$T/all" "$T/libexec/glycin-loaders/../../secret" > "$T/out"; is "a way out of the folder" $? 1
printf 'x' > "$T/odd"; run "$T/odd" "$L" "$T" > "$T/out"; is "a broken filter" "$? $(cat "$T/out")" "1 "
: > "$T/empty"; run "$T/empty" "$L" "$T" > "$T/out"; is "an empty filter" "$? $(cat "$T/out")" "1 "
"$B" --ro-bind /usr /usr "$L" "$T" > "$T/out" 2> /dev/null; is "no filter" "$? $(cat "$T/out")" "1 "
"$B" --share-net --seccomp 9 "$L" "$T" 9< "$T/all" > "$T/out" 2> /dev/null; is "an unknown option" "$? $(cat "$T/out")" "1 "
"$B" --bind-try /usr /home --seccomp 9 "$L" "$T" 9< "$T/all" > "$T/out" 2> /dev/null; is "a folder under another name" "$? $(cat "$T/out")" "1 "
"$B" --seccomp > /dev/null 2>&1; is "a value missing" $? 1
# a file manager's preview: the picture and its own folder, under the names it knows
D=$(mktemp -d /tmp/gnome-desktop-thumbnailer-XXXXXX); trap 'rm -rf "$T" "$D"' EXIT; echo pixels > "$T/a b.jpg"
printf '#!/bin/sh\n[ "$K" = kept ] || exit 5\nread l < "$1" || exit 3\necho "$l $2 $3" > "$4"\n(read x < "%s") 2> /dev/null && exit 4\nexit 0\n' "$T/secret" > "$T/libexec/thumb"; chmod 755 "$T/libexec/thumb"
pre() { K=kept "$B" --ro-bind /usr /usr --symlink /usr//bin /bin --ro-bind-try /none /none --proc /proc --dev /dev --chdir / --setenv GIO_USE_VFS local \
    --unshare-all --die-with-parent --bind "$1" /tmp --ro-bind "$T/a b.jpg" /tmp/gnome-desktop-file-to-thumbnail.jpg --seccomp 9 \
    /usr/bin/sh -c "$(cat "$T/libexec/thumb")" x /tmp/gnome-desktop-file-to-thumbnail.jpg file:///tmp/gnome-desktop-file-to-thumbnail.jpg 128 /tmp/gnome-desktop-thumbnailer.png 9< "$T/all" > "$T/out" 2>&1; }
pre "$D"; is "a preview" "$? $(cat "$D/gnome-desktop-thumbnailer.png")" "0 pixels file://$D/gnome-desktop-file-to-thumbnail.jpg 128"
pre "$T"; is "a preview with another folder as /tmp" $? 1
# glycin limits its memory before it starts this: no loader, no library, nothing that reserves more
is "static" "$(LC_ALL=C readelf -lW "$B" | grep -c INTERP)" 0
# glycin's filter is in force: this one ends the program at its first socket (not at a write:
# musl's printf calls writev, glibc's write)
printf '\040\000\000\000\000\000\000\000\025\000\000\001\051\000\000\000\006\000\000\000\000\000\000\200\006\000\000\000\000\000\377\177' > "$T/kill"
run "$T/kill" "$L" "$T" > "$T/out"; is "glycin's filter" "$? $(cat "$T/out")" "159 "
echo "glycin: $((n - bad)) of $n passed"; [ $bad = 0 ]
