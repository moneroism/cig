#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# pledge's tests (make test): sh test/run.sh <folder with pledge, pledge.so and test/api>.
# Needs seccomp and Landlock in the running kernel.
D=$1
P="$D/pledge"
A="$D/test/api"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fails=0
count=0

# expect ok|killed|failed <what> -- command...   (killed = SIGSYS from the filter: 128 + 31)
expect() {
    want=$1 what=$2
    shift 3
    "$@" > "$T/out" 2>&1
    st=$?
    case $st in 0) got=ok ;; 159) got=killed ;; *) got=failed ;; esac
    count=$((count + 1))
    if [ "$got" = "$want" ]; then
        echo "ok    $what"
    else
        echo "FAIL  $what: $got ($st), wanted $want"
        sed 's/^/      /' "$T/out" | head -5
        fails=$((fails + 1))
    fi
}

echo hello > "$T/file"
cp "$A" "$T/mytrue"   # a program of our own: BusyBox may run its applets without exec
abi=$("$P" -V -v r:/ -- true 2>&1 | sed -n 's/.*Landlock ABI \(-*[0-9]*\).*/\1/p')
echo "Landlock ABI: ${abi:-?}"

# pledge, through the command (dynamic programs: pledge.so). sh may be bash: it looks up the
# user (getpw) and opens /dev/tty read-write (wpath; OpenBSD's tty allows that path alone)
SH="stdio rpath wpath getpw tty"
expect ok     "stdio rpath: true runs" -- "$P" -p "stdio rpath" -- true
expect killed "stdio: reading a file needs rpath" -- "$P" -p stdio -- cat "$T/file"
expect ok     "stdio rpath: cat reads" -- "$P" -p "stdio rpath" -- cat "$T/file"
expect killed "stdio rpath: creating a file needs cpath" -- "$P" -p "stdio rpath" -- sh -c "echo x > $T/new"
expect ok     "stdio rpath wpath cpath: creates" -- "$P" -p "stdio rpath wpath cpath" -- sh -c "echo x > $T/new"
expect ok     "sh runs" -- "$P" -p "$SH" -- sh -c "echo x"
expect killed "fork needs proc" -- "$P" -p "$SH" -- sh -c "cat $T/file | cat"
expect killed "proc without exec: no exec" -- "$P" -p "$SH proc" -- sh -c "$A execpromises | cat"
expect ok     "proc exec: a pipeline runs" -- "$P" -p "$SH proc exec" -- sh -c "$A execpromises | cat"
expect failed "error: ENOSYS instead of being killed" -- "$P" -p "stdio error" -- cat "$T/file"
expect ok     "children do not inherit pledge.so" -- sh -c "'$P' -p '$SH proc exec' -- sh -c 'env; echo END' > '$T/env' 2>&1; grep -q END '$T/env' && ! grep -q -E '^(CIG_PLEDGE|LD_PRELOAD)=' '$T/env'"
if command -v bash > /dev/null; then
    expect ok     "bash: a pipeline runs" -- "$P" -p "$SH proc exec" -- bash -c "$A execpromises | cat"
fi
expect ok     "io_uring: ENOSYS, not killed" -- "$A" io_uring
expect ok     "-d names the refused call" -- sh -c "'$P' -d -p stdio -- cat '$T/file' 2>&1 | grep 'refused system call'"
expect ok     "-d: also a call the loader phase refuses" -- sh -c "'$P' -d -p stdio -- '$A' socket-plain 2>&1 | grep 'refused system call 41'"
if [ "${abi:-0}" -ge 4 ]; then
    expect ok     "dns without inet: TCP to port 9 refused" -- "$P" -p "stdio dns" -- "$A" connect9
    expect failed "inet: TCP to port 9 tried (refused by nobody)" -- "$P" -p "stdio inet" -- "$A" connect9
fi
expect killed "dns: no MPTCP (Landlock's port rule is TCP only)" -- "$P" -p "stdio dns" -- "$A" mptcp
expect failed "unknown promise refused" -- "$P" -p "stdio audio" -- true
# learning (seccomp user notification)
expect ok     "-L: cat learns rpath" -- sh -c "'$P' -L -o - -- cat '$T/file' 2>/dev/null | grep -qx 'promises stdio rpath'"
expect ok     "-L: inside a ceiling, a socket is refused" -- sh -c "'$P' -L -p 'stdio rpath' -- '$A' socket-plain 2>&1 | grep -q 'refused while learning.* 41 '"
expect ok     "-L: no namespace even with every promise" -- sh -c "'$P' -L -- '$A' unshare-plain 2>&1 | grep -q 'refused while learning.* 272 '"
expect ok     "-L: a file name with a line break writes no line of the profile" -- sh -c "'$P' -L -o - -- cat '$T/x
promises stdio inet' 2>/dev/null | grep -c '^promises' | grep -qx 1"
expect failed "-L: unveil holds while learning" -- "$P" -L -v "r:$T" -v "r:$D" -- cat /etc/passwd
expect ok     "-a: no profile, no default: runs as it is" -- "$P" -a -- true
expect ok     "a profile applies under a pledged parent (narrowing is always allowed)" -- "$P" -p "stdio rpath proc exec" -- "$P" -p "stdio rpath" -- true
expect ok     "-L: a socket learns inet, never dns" -- sh -c "'$P' -L -o - -- '$A' socket-plain 2>/dev/null | grep -qx 'promises stdio inet'"
# sandbox: what bubblewrap needs, and nothing else that namespaces open up
expect killed "namespaces need sandbox" -- "$P" -p "stdio rpath proc exec" -- "$A" userns-plain
if "$A" userns-plain 2>/dev/null; then
    expect ok     "sandbox: a user namespace" -- "$P" -p "stdio rpath proc exec sandbox" -- "$A" userns-plain
else
    echo "skip  sandbox: this kernel gives users no namespaces"
fi
expect ok     "sandbox: nf_tables' socket stays refused" -- sh -c "'$P' -p 'stdio rpath route sandbox error' -- '$A' nft-plain"
expect killed "sandbox: joining a network namespace refused" -- "$P" -p "stdio rpath sandbox" -- "$A" setns-net
expect ok     "sandbox: joining a user namespace is let through" -- "$P" -p "stdio rpath sandbox" -- "$A" setns-user
expect ok     "sandbox: joining a mount namespace is let through" -- "$P" -p "stdio rpath sandbox" -- "$A" setns-mnt
expect killed "a mount namespace needs sandbox" -- "$P" -p "stdio rpath proc exec" -- "$A" setns-mnt
# pledge(), called by the program
expect ok     "a program closes itself to debuggers" -- "$A" undumpable
expect killed "and cannot open itself again" -- "$A" dumpable
expect killed "no new executable memory" -- "$A" anonexec
expect ok     "prot_exec: executable memory" -- "$A" anonexec-ok
expect killed "executable mapping of a file needs prot_exec" -- "$A" fileexec "$A"
expect ok     "prot_exec: executable mapping of a file" -- "$A" fileexec-ok "$A"
expect killed "a memfd is a file too: needs prot_exec" -- "$A" memfdexec
expect killed "anonymous mapping with an fd: still refused" -- "$A" anonexec-fd "$A"
expect killed "mprotect to executable refused" -- "$A" mprotect
expect killed "socket needs inet" -- "$A" socket
expect ok     "inet: socket" -- "$A" socket-inet
expect killed "netlink: no promise allows it" -- "$A" socket-netlink
expect ok     "route: a netlink route socket" -- "$A" sock "stdio route" 16 3 0
expect killed "route: no other netlink protocol (audit)" -- "$A" sock "stdio route" 16 3 9
expect ok     "the kernel's device messages (uevents): refused, not killed" -- "$A" uevent
expect killed "a packet socket needs bpf" -- "$A" sock "stdio inet route" 17 3 768
expect ok     "bpf: a packet socket (refused later without root)" -- "$A" sock "stdio bpf" 17 3 768
expect ok     "route: reading an interface (SIOCGIFINDEX)" -- "$A" ioctl "stdio route" 8933
expect killed "route: no changes (SIOCSIFMTU needs wroute; -d: trapped)" -- "$P" -d -p "stdio route" -- "$A" ioctl-plain 8922 < /dev/null
expect ok     "wroute: SIOCSIFMTU" -- "$A" ioctl "stdio wroute" 8922
expect killed "a DRM ioctl needs drm (-d: trapped)" -- "$P" -d -p "stdio tty" -- "$A" ioctl-plain c0406400 < /dev/null
expect ok     "an unlisted ioctl fails with ENOTTY, not killed" -- sh -c "'$A' ioctl-errno 'stdio tty' c0406400 | grep -qx 25"
expect ok     "drm: DRM_IOCTL_VERSION" -- "$A" ioctl "stdio drm" c0406400
expect ok     "vt: VT_GETSTATE through the command" -- "$P" -d -p "stdio vt" -- "$A" ioctl-plain 5603 < /dev/null
expect killed "a VT ioctl needs vt (-d: trapped)" -- "$P" -d -p "stdio tty" -- "$A" ioctl-plain 5603 < /dev/null
expect ok     "vt: VT_GETSTATE" -- "$A" ioctl "stdio vt" 5603
expect ok     "vt: KDGKBMODE" -- "$A" ioctl "stdio vt" 4b44
expect ok     "vt: EVIOCREVOKE" -- "$A" ioctl "stdio vt" 40044591
expect killed "vt: no other evdev ioctl (-d: trapped)" -- "$P" -d -p "stdio vt" -- "$A" ioctl-plain 80ff4506 < /dev/null
expect ok     "stdio rpath: inotify" -- "$A" inotify "$T/file"
expect killed "no new user namespace, even with proc" -- "$A" userns
expect ok     "libseccomp's questions are answered" -- "$A" libseccomp
expect ok     "System V shared memory: an error, not the end" -- "$A" sysv
expect killed "x32 system calls refused" -- "$A" x32
expect killed "setrlimit needs proc or id" -- "$A" setrlimit
expect ok     "tty: no TIOCSTI (ENOTTY)" -- "$A" tiocsti < /dev/null
expect ok     "execpromises refused (EINVAL)" -- "$A" execpromises
# unveil
expect ok     "unveil(): the file only" -- "$A" unveil "$T/file"
expect ok     "unveil: inside readable" -- "$P" -v "r:$T" -- cat "$T/file"
expect failed "unveil: outside unreachable" -- "$P" -v "r:$T" -- cat /etc/passwd
expect failed "unveil: r does not write" -- "$P" -v "r:$T" -- sh -c "echo x > $T/w"
expect ok     "unveil: rwc writes" -- "$P" -v "rwc:$T" -- sh -c "echo x > $T/w"
if "$T/mytrue" execpromises 2>/dev/null; then
    expect failed "unveil: no x, no exec" -- "$P" -v "rwc:$T" -- sh -c "$T/mytrue execpromises"
    expect ok     "unveil: x executes" -- "$P" -v "rxc:$T" -- sh -c "$T/mytrue execpromises"
else
    echo "skip  unveil x: $T is mounted noexec"
fi
expect failed "pledge.so outside the unveiled paths: refused" -- "$P" -p "stdio rpath" -v "r:$T" -- cat "$T/file"
expect ok     "pledge.so unveiled: runs" -- "$P" -p "stdio rpath" -v "r:$T" -v "r:$D" -- cat "$T/file"
expect failed "unveil -n: not even the command" -- "$P" -n -v "r:$T" -- true
expect ok     "unveil + exec: commands in /usr start" -- "$P" -p "$SH proc exec" -v "r:$T" -v "r:$D" -- sh -c "/usr/bin/env true"
expect failed "unveil without exec: /usr is not executable" -- "$P" -v "r:$T" -- sh -c "/usr/bin/env true"
if [ "${abi:-0}" -ge 6 ]; then
    expect failed "signals stay inside without proc" -- "$P" -p "stdio rpath" -- kill -0 $$
    expect ok     "proc: signals outside" -- "$P" -p "stdio rpath proc" -- kill -0 $$
fi
echo "$((count - fails)) of $count passed"
[ "$fails" -eq 0 ]
