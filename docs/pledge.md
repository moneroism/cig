# pledge and unveil on cig

OpenBSD's `pledge(2)` lets a program promise which kinds of system calls it will make. Its
`unveil(2)` hides every path except the ones it names. Linux has neither, but two kernel features
come close:

- **seccomp** filters system calls by number and by their plain arguments.
- **Landlock** restricts filesystem access below given paths. It can also limit TCP ports
  and keep signals and abstract unix sockets inside the sandbox.

`pledge` (in `cig-tools`, source `src/pledge`) puts the two together. It runs a program under
OpenBSD's promise names and unveil permissions, as far as Linux allows. The differences are
listed below.

```
pledge [-p promises] [-v perms:path]... [-n] [-V] [-d] -- command [argument...]
pledge -l                      the promises and the system calls each allows

pledge -p "stdio rpath inet dns" -v r:/etc -- curl -s https://example.org
pledge -p "stdio rpath wpath cpath" -v r:/etc -v rwc:/var/lib/foo -- foo
```

| Option | Meaning |
|---|---|
| `-p` | promises, separated by spaces (see below). Without `-p`, no system call filter is applied, only unveil. |
| `-v perms:path` | unveil: `r` read, `w` write, `x` execute, `c` create/remove; `-` for none. As soon as one `-v` is given, nothing outside the unveiled paths can be opened. |
| `-n` | no automatic unveils. By default, with `-v`, pledge also adds `rx` for the command, its script interpreter and its loader, and `r` for `/usr` (`rx` with the promise `exec`). Every package's files live in `/usr`, and `/usr`'s links lead into `/usr/pkg`. |
| `-V` | tell what is applied |
| `-d` | debugging: a refused call is named with its first arguments, e.g. `pledge: refused system call 41 (0x2, 0x80001, 0, 0)`. Works for dynamically linked programs that keep SIGSYS's default. |

A refused call kills the program with SIGSYS: exit status 159 in the shell. The kernel logs it
with the call's number (`dmesg`: `type=1326 ... syscall=41`). With the promise `error`, the call
fails with ENOSYS instead.

## Promises

`pledge -l` prints the exact list of system calls. A `*` marks calls allowed only with certain
arguments.

| Promise | Allows |
|---|---|
| `stdio` | Work on open files and sockets: read/write, memory, signals, time, poll/epoll, inotify (OpenBSD: kqueue), pipes, threads (`clone` with `CLONE_THREAD` and no new namespaces), `getrandom`, `futex`, sending and receiving on open sockets. No executable memory: `mmap` and `mprotect` with `PROT_EXEC` need `prot_exec`, as on OpenBSD, even for a file (a memfd is a file). ioctl: `FIONREAD FIONBIO FIOCLEX FIONCLEX TCGETS TIOCGWINSZ TIOCGPGRP`. fcntl: no locks. |
| `rpath` | Read-only `open`/`openat`, `stat`, `access`, `readlink`, `getdents`, `chdir`, `getcwd`, `statfs`, reading xattrs, inotify watches |
| `wpath` | Opening for writing, without creating; `truncate` |
| `cpath` | Creating and removing: `open` with `O_CREAT`, `mkdir`, `rmdir`, `unlink`, `rename`, `link`, `symlink` |
| `tmppath` | The same as `cpath` here (OpenBSD dropped it): unveil decides the place |
| `dpath` | `mknod` |
| `fattr` | `chmod`, `utimes` |
| `chown` | `chown` |
| `flock` | `flock`, fcntl locks |
| `unix` | `socket(AF_UNIX)` and connect, bind, listen, accept, socket options |
| `inet` | `socket(AF_INET/AF_INET6)` and the same calls |
| `dns` | The resolver's sockets (plain TCP and UDP, not MPTCP or SCTP), and read-only opens (for `resolv.conf` and `hosts`). Without `inet`, TCP only to port 53. |
| `getpw` | Read-only opens (for `passwd`, `group`). musl's nscd socket fails quietly. |
| `proc` | `fork`, `vfork`, `clone` without new namespaces, `setsid`, `setpgid`, priorities, `setrlimit`; signals to processes outside the sandbox |
| `exec` | `execve`, and mapping files executable (the new program's loader maps its libraries) |
| `id` | `setuid`, `setgid`, `setgroups` and their kin, `setrlimit` |
| `tty` | Terminal ioctls: `TCSETS*`, `TIOCSWINSZ`, `TIOCSPGRP`, pty ioctls. Never `TIOCSTI`. |
| `prot_exec` | Executable memory: JIT compilers, and libraries loaded after the start with `dlopen()` (Python's C modules, Mesa's drivers) |
| `settime` | `settimeofday`, `clock_settime`, `adjtimex` |
| `unveil` | The Landlock calls (the program restricts itself further) |
| `error` | A refused call fails with ENOSYS instead of killing |
| `route` | Netlink route sockets (`ip`) and the interface ioctls that read (`SIOCGIF*`); a unix datagram socket for musl's `if_nametoindex()` |
| `wroute` | The interface ioctls that change (`SIOCSIF*`, `SIOCADDRT`, `SIOCDELRT`) |
| `bpf` | Packet sockets (`AF_PACKET`; OpenBSD: `/dev/bpf`), e.g. a DHCP client |
| `drm` | The graphics card's ioctls (type `d`) |
| `vt` | Linux only: the virtual terminal ioctls (`VT_*`, `KD*`) and taking an input device back from a session (`EVIOCREVOKE`), for a seat manager (seatd) |
| `sendfd recvfd ps vminfo mcast` | Accepted; nothing more to allow on Linux |

Always allowed: `exit`, `exit_group`, `rt_sigreturn`, `restart_syscall`. `clone3` and `openat2`
always fail with ENOSYS. seccomp cannot see the flags they take (behind a pointer), and the C
library then falls back to `clone` and `openat`.

Refused whatever is promised: new namespaces, x32 system calls, `TIOCSTI`, sockets of other
families (netlink other than route, Bluetooth, …), `ptrace`, the `bpf()` system call, `io_uring`,
module loading, and everything else not listed. Unsupported OpenBSD promises (`audio`, `video`,
`pf`, `vmm`, `disklabel`) are refused by name: pledge does not start the program.

## How it works

1. **unveil:** `-v` paths, plus the automatic ones, become one Landlock ruleset. Every
   filesystem right Landlock knows is restricted: read, write, execute, create, remove,
   truncate, device ioctls.
   - Signals to processes outside the sandbox are refused unless `proc` is promised; abstract
     unix sockets unless `unix` is promised (Landlock ABI 6).
   - With `dns` but no `inet`, TCP is allowed only to port 53 (ABI 4).
2. **pledge:** the promises become one seccomp filter. `no_new_privs` is set: a setuid program
   started under pledge gains nothing.
3. **Static programs:** the filter is the promises.
4. **Dynamically linked programs:** the loader must open and map the libraries before `main()`.
   - Until then, the filter also allows read-only opens, `access`/`stat` and mapping files executable.
   - `pledge.so` (`/usr/lib/cig/pledge.so`, through `LD_PRELOAD`) adds a second filter with the
     promises alone, before `main()` runs.
   - `pledge.so` takes `LD_PRELOAD` and `CIG_PLEDGE` out of the environment, so children do not
     see them.
   - If `pledge.so` cannot be read inside the sandbox, pledge refuses to start the program: fail
     closed. (glibc would just run it without; musl refuses too.)
5. **The one exec:** pledge itself must call `execve` once. Without `exec`, the filter allows only
   that exact call: the same pointer to the command's path. The program cannot start anything
   else.

## Differences from OpenBSD (Linux cannot do these)

- **Paths are unveil's job.** seccomp sees numbers, never what a pointer points to. So `rpath`,
  `wpath` and `cpath` decide by the open flags, and which files they reach is decided only by
  `-v`. On OpenBSD, `tty` may open `/dev/tty` and `getpw` may read `/etc/passwd`. Here they would
  need `wpath`/`rpath` for that. bash opens `/dev/tty` read-write and looks up the user: run it
  with `wpath getpw`.
- **`dns` cannot be held to port 53 for UDP.** Landlock has no UDP rules yet. TCP is held to 53
  when `inet` is not promised.
- **No execpromises.** A seccomp filter stays after exec. Children of a program that promised
  `exec` run under the same promises, and their loader needs `rpath`.
- **Dynamic programs are narrowed slightly later:** library constructors run before
  `pledge.so`'s filter. The command's own code (`main()`) runs only after it.
- **unveil is set once, at the start**, not call by call. Paths must exist. A path unveiled with
  no permissions cannot hide anything below an unveiled parent. Rules follow links: unveiling
  `/usr/bin/foo` unveils the package file it points to.
- **Not filtered by unveil:** Landlock (kernel 6.18) does not restrict these.
  - File metadata: `stat` works everywhere. With `fattr` or `chown`, `chmod`, `chown` and
    `utimes` reach any file the user may change, unveiled or not.
  - Named unix sockets: with `unix`, `connect()` reaches any socket the user may reach
    (Wayland, PipeWire, ssh-agent). Abstract ones are kept in.
  - Files already open before the sandbox.
- **`/proc/self/mem`:** a program that may open it for writing (`wpath`, with no `-v` or with
  `/proc` unveiled `w`) could write into its own code. cig's kernel allows that only to a
  debugger that is attached (`CONFIG_PROC_MEM_FORCE_PTRACE`).
- **`route` can change the network for root.** A netlink message says whether it reads or
  changes, and seccomp cannot see it: what `ip addr add` may do is decided by the process's
  privileges (`CAP_NET_ADMIN`). `wroute` only adds the ioctls that change.
- **inotify watches are not filtered by unveil:** Landlock does not restrict them. A watch on a
  folder tells the names of files changed in it.
- **x86_64 only** (the system call table).

## In a C program

`pledge.h` declares OpenBSD's `pledge(promises, NULL)` and `unveil(path, perms)`. `unveil` calls
collect paths, and `unveil(NULL, NULL)` or the next `pledge` applies them. The code is
`src/pledge/pledge.c`, libc only.

## cig's services

These run under the pledge command (their `run` scripts):

| Service | Promises | Unveiled |
|---|---|---|
| `udhcpc-eth0`, `udhcpc-wlan0` | `stdio rpath wpath cpath inet proc exec route bpf` | `rw:/dev/null`, `rwc:/etc` (resolv.conf) |
| `seatd` | `stdio rpath wpath cpath fattr chown unix tty getpw drm vt` | `rw:/dev`, `rwc:/run`, `r:/etc` |
| `dbus` | `stdio rpath wpath cpath fattr unix getpw id` | `rw:/dev/null`, `r:/etc`, `rwc:/run/dbus`, `r:/var/lib/dbus` |

The DHCP client keeps root, so its limits are what root can no longer do: load modules, mount,
trace, make namespaces, start programs from outside `/usr`, open files outside the unveiled ones.
Not yet: wpa_supplicant (nl80211 needs generic netlink), bluetoothd (Bluetooth sockets), iwd,
chrony, unbound, sshd.

## Example: a service

```
#!/bin/sh
# /etc/sv/foo/run
exec pledge -p "stdio rpath wpath cpath inet dns" \
    -v r:/etc -v rwc:/var/lib/foo -- foo --foreground
```

Find the promises a program needs with `-d` (or `dmesg` for the call numbers). Start with
`stdio`, add one at a time. Layer 2 checks a service folder against its package: a run script
changed this way is asked about at boot, like any other change.

## Tests

`make -C src/pledge test` builds the command, `pledge.so` and a test program in the folder, then
runs 62 cases (`test/run.sh`): promises, the argument checks, unveil, scoping, inheritance and
debugging. They pass with glibc on Void and with musl/BusyBox/bash on cig (2026-12-04; the
unveil x cases are skipped where /tmp is noexec).
