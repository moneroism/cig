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
pledge -L [-o profile] [-u user] -- command [argument...]    learn what a program needs
pledge -l                      the promises and the system calls each allows
pledge -i                      profiles and pledged processes (a TUI)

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

A refused call kills the program with SIGSYS: exit status 159 in the shell. Two exceptions
keep programs that probe for a feature running: an ioctl no promise lists fails with `ENOTTY`
("not for this device"), and `io_uring_setup` with `ENOSYS` (libuv falls back to epoll). Neither
call happens. With `-d` they are trapped and named like any other. The kernel logs a kill
with the call's number (`dmesg`: `type=1326 ... syscall=41`). With the promise `error`, the call
fails with ENOSYS instead.

## Promises

`pledge -l` prints the exact list of system calls. A `*` marks calls allowed only with certain
arguments.

| Promise | Allows |
|---|---|
| `stdio` | Work on open files and sockets: read/write, memory, signals, time, poll/epoll, inotify (OpenBSD: kqueue), pipes, threads (`clone` with `CLONE_THREAD` and no new namespaces), `getrandom`, `futex`, sending and receiving on open sockets, closing itself to debuggers and core dumps (`PR_SET_DUMPABLE` 0 only). No executable memory: `mmap` and `mprotect` with `PROT_EXEC` need `prot_exec`, as on OpenBSD, even for a file (a memfd is a file). ioctl: `FIONREAD FIONBIO FIOCLEX FIONCLEX TCGETS TIOCGWINSZ TIOCGPGRP`. fcntl: no locks. Asking for the kernel's device messages (netlink uevents, libusb does) fails with EPROTONOSUPPORT instead of killing. |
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
| `error` | A refused call fails with ENOSYS instead of killing |
| `route` | Netlink route sockets (`ip`) and the interface ioctls that read (`SIOCGIF*`); a unix datagram socket for musl's `if_nametoindex()` |
| `wroute` | The interface ioctls that change (`SIOCSIF*`, `SIOCADDRT`, `SIOCDELRT`) |
| `bpf` | Packet sockets (`AF_PACKET`; OpenBSD: `/dev/bpf`), e.g. a DHCP client |
| `drm` | The graphics card's ioctls (type `d`) |
| `vt` | Linux only: the virtual terminal ioctls (`VT_*`, `KD*`) and taking an input device back from a session (`EVIOCREVOKE`), for a seat manager (seatd) |
| `sandbox` | Linux only: building a sandbox from user namespaces, as bubblewrap does for Flatpak: `clone` and `unshare` with new namespaces, joining a user, pid or mount namespace (`setns`), `mount`, `umount2`, `pivot_root`, `sethostname`, dropping capabilities. What namespaces open up beyond that stays refused, inside the sandbox too: nf_tables and other netlink, `io_uring`, `bpf()`, `ptrace`, perf, keyrings, `userfaultfd`. The kernel must allow users namespaces (`kernel.unprivileged_userns_clone`, off in cig) |
| `sendfd recvfd ps vminfo mcast unveil` | Accepted; nothing more to allow on Linux |

Always allowed: `exit`, `exit_group`, `rt_sigreturn`, `restart_syscall`, and narrowing further:
a new seccomp filter (with `no_new_privs`) and the Landlock calls. Both only take away, as
OpenBSD's `pledge()` may always be called again. So a program with a profile, started by a
pledged one, gets its own profile on top of its parent's limits. `clone3` and `openat2`
always fail with ENOSYS. seccomp cannot see the flags they take (behind a pointer), and the C
library then falls back to `clone` and `openat`. System V shared memory, semaphores and queues fail
with ENOSYS too, as if the kernel had none. libseccomp's questions about what the kernel can do are
answered.

Refused whatever is promised: new namespaces (except with `sandbox`), x32 system calls, `TIOCSTI`, sockets of other
families (netlink other than route, Bluetooth, …), `ptrace`, the `bpf()` system call, `io_uring`,
module loading, and everything else not listed. Unsupported OpenBSD promises (`audio`, `video`,
`pf`, `vmm`, `disklabel`) are refused by name: pledge does not start the program.

## Profiles: programs started under pledge by themselves

A profile is a file `/etc/pledge/<name>`. It applies when a link `/etc/pledge/bin/<name>`
points at `pledge`. `/etc/profile` puts `/etc/pledge/bin` first in `PATH`. So anyone who starts
`<name>` from a shell, a launcher or the compositor gets `/usr/bin/<name>` under the profile.
Launchers start every program with `pledge -a -- <command>`: its own profile, or the default
(fuzzel: `launch-prefix` in `/etc/xdg/fuzzel/fuzzel.ini`; rofi: `run-command` in
`/etc/xdg/rofi.rasi`; a user's own config file replaces these, keep the line there).

**The default profile** `/etc/pledge/default` (cig-base, on) applies to every program a user
starts by name or from a launcher that has no profile of its own:
- Its promises are everything ordinary programs use. What they never need stays out: ptrace,
  mounts, modules, namespaces, io_uring, `bpf()`, keyrings, perf, userfaultfd, packet and other
  socket families, `TIOCSTI`, changing the clock or the network, and becoming root.
- Never for root: root's tools need mounts, modules and the like. A profile of its own applies
  to root too.
- Its `skip` lines (names or `*` patterns) name programs it never applies to: shells,
  terminals, compositors and launchers (everything started from them would inherit it),
  programs that start one of those or a setuid program (`dbus-run-session`, `yambar`,
  `swayidle`: up to 0.6.0 the idle lock never locked, because `swaylock` could not check the
  password under it),
  doas, su and cig's own tools (they need doas), debuggers, and programs with a sandbox of
  their own (Chromium: its helper is setuid root).
- A line `off` in a profile turns it off; an own profile that is off falls back to the default.

**The links.** `pledge -U` (root) makes `/etc/pledge/bin` again: a link for every program in
`/usr/bin` the default may take (not setuid or with file capabilities, not a BusyBox applet,
not skipped) and for every profile of its own; links nothing applies to any more go. cig-base
runs it when installed, smoke after every add, remove and update (new programs are pledged at
once), `rc.init` at every boot (anything installed otherwise), `pledge -i` after every change. A program started through a link gets its real path as `argv[0]`: gcc, Python
and others find their files from it. A link reached by its full path (gcc's collect2 runs
`/etc/pledge/bin/ld` after a PATH search) starts `/usr/bin/<name>` the same way.

**Cost:** a start under the default profile takes about 3.5 ms more on cig's kernel (the
hardened BPF JIT, `bpf_jit_harden=2`, works per instruction: the filter is built short, about
470 instructions for the default's promises), about 1 ms on a usual kernel. BusyBox applets,
which shell scripts call most, are not linked.

```
# /etc/pledge/curl
promises stdio rpath cpath inet
unveil r /etc/ssl
unveil rwc /tmp
unveil r ~/.curlrc          ~ = the home of the user who runs it
program /usr/bin/curl       the default: /usr/bin/<name>, then /usr/sbin/<name>
noauto                      no automatic unveils (as -n)
umask 022                   when root starts it: what it installs, every user can read (Flatpak)
skip doas su smoke cig-*    the default profile only: never these
off                         turned off
```

- Only root's: pledge refuses a profile, or `/etc/pledge`, that another user can change.
- An unveiled path that does not exist is left out: it stays out of reach.
- `/etc/pledge` and `/etc/pledge/bin` must be `0755`. `pledge -i` sets that. A user who cannot
  enter `/etc/pledge/bin` gets the program from `/usr/bin`, unconfined.
- A change applies when the program next starts. A running process keeps its filter.

**What a profile does not do:**
- **It contains, it does not enforce.** A profile limits what a program can do when it is
  attacked (a bad file, a bad web page). A user who wants to run the program without it can
  start `/usr/bin/<name>` by its full path. Enforcing per-program rules against the user
  needs a kernel LSM with profiles (AppArmor, SELinux), a dependency cig does not have.
- **Programs that start others pass their limits on.** A filter can only be added to: a
  program started by a pledged one keeps the parent's limits, plus its own profile.
- **Nothing under pledge becomes root.** `no_new_privs` is inherited: `doas`, `su` and every
  setuid program start without their privileges. So shells, terminals and compositors are
  never pledged (a terminal's shell could not use doas, and smoke asks doas itself), nor is
  anything that calls doas.

## Learning: pledge -L

```
pledge -L -- curl -sO https://example.org/file                what curl needed, on stderr
pledge -L -p "stdio rpath cpath inet" -v rwc:~/dl -- curl ...  learning inside a ceiling
doas pledge -L -u alice -o /etc/pledge/curl -- curl ...       root learns, curl runs as alice
```

Learning never runs a program unrestricted. It runs inside a ceiling: `-p`'s promises (default:
every promise but `sandbox`) and `-v`'s paths, both from the first call on (seccomp and Landlock, as
under pledge). A call outside the ceiling fails with `EPERM`, and so does every call no promise
allows (ptrace, mounts, modules, namespaces, other socket families, `io_uring`, ...). A call
inside the ceiling stops in the kernel until pledge has seen it (seccomp user notification),
then goes on. A dynamic program's loader may open and map its libraries first, as under pledge;
recording starts when `pledge.so` says `main()` is near.

When the program ends, pledge prints the promises that would have allowed every call it made:
the least powerful ones first, `dns` never (its port-53 rule is Landlock's, which learning cannot
see; `inet` covers it). The refused calls are listed by number.

Paths: pledge reads them from the program's memory. On cig only root may do that
(`kernel.yama.ptrace_scope=2`). Run by a user, `-L` learns promises only. With `doas pledge -L
-u <user>`, the program runs as that user and pledge, as root, also learns the paths.
- Files opened become `r` or `rw`.
- Creating or removing becomes `rwc` on the folder.
- A folder with four or more entries used becomes one line.
- `/usr` is left out (unveiled automatically), and the home folder is written as `~`.
- `stat`, `access` and `readlink` are not recorded: Landlock does not restrict them.

Learning sees only the paths the program took that time. Check the result, then use the
program the way it is used day to day. A refused call kills it with SIGSYS (exit status 159);
root sees the call in `dmesg`.

## pledge -i

A TUI (ncurses; `/usr/lib/cig/pledge-ui`):
- **Processes:** every process the user may see (with `hidepid`, a user sees their own), its
  seccomp state (`filter` for pledge and other sandboxes, such as Chromium's) and whether a
  profile starts it.
- **Profiles:** the default first; turn them on and off, edit their promises and paths (and
  the default's skip list), make a new one, learn one (`pledge -L`, as `DOAS_USER` when started
  with doas), make the links again (`u`).

Changing needs root (`doas pledge -i`). Started by a user, it only shows.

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
| `udhcpc-eth0`, `udhcpc-eth1`, `udhcpc-wlan0`, `udhcpc-usb0` | `stdio rpath wpath cpath inet proc exec route bpf` | `rw:/dev/null`, `rwc:/etc` (resolv.conf) |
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
runs 72 cases (`test/run.sh`): promises, the argument checks, unveil, scoping, inheritance,
learning and debugging; `test/default.sh` checks the default profile's skip list. They pass with glibc on Void and with musl/BusyBox/bash on cig (2026-12-04; the
unveil x cases are skipped where /tmp is noexec).
