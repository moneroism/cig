<h1 align="center">cig</h1>

<p align="center">
  <b>A minimal, hardened GNU/Linux distribution, built from source on the machine it runs on.</b><br>
  musl · BusyBox · sinit + runit · linux-hardened · EFISTUB · Wayland
</p>

<p align="center">
  <a href="https://ciglinux.org"><b>ciglinux.org</b></a> · <a href="https://ciglinux.org/wiki/">Wiki</a> · <a href="https://ciglinux.org/wiki/install.html">Install</a> · <a href="https://ciglinux.org/faq.html">FAQ</a>
</p>

<p align="center">
  <a href="https://github.com/moneroism/cig/releases"><img alt="release" src="https://img.shields.io/github/v/release/moneroism/cig?include_prereleases&label=release"></a>
  <a href="LICENSE"><img alt="license" src="https://img.shields.io/github/license/moneroism/cig"></a>
  <a href="https://github.com/moneroism/cig/commits/main"><img alt="last commit" src="https://img.shields.io/github/last-commit/moneroism/cig"></a>
  <a href="https://github.com/moneroism/cig/graphs/commit-activity"><img alt="commit activity" src="https://img.shields.io/github/commit-activity/m/moneroism/cig"></a>
  <a href="https://github.com/moneroism/cig/issues"><img alt="issues" src="https://img.shields.io/github/issues/moneroism/cig"></a>
  <a href="docs/sources.md"><img alt="sources" src="https://img.shields.io/badge/sources-pinned%20%2B%20audited-informational"></a>
</p>

<p align="center">
  <img src="docs/images/desktop.png" alt="cig 0.6.1, the black and white session: fastfetch, htop and cava in foot, under a thin bar" width="900">
  <br><sub>cig 0.6.1, themed by hand for the picture: fastfetch, htop and cava in foot, dwl. The theme is not part
  of cig, which ships upstream defaults (see the stock look below).</sub>
</p>

In the spirit of GrapheneOS, but for the PC: as little code as possible, every source verified,
nothing running that isn't needed, and nothing hardcoded to one machine.

| | |
|---|---|
| **Base** | musl, BusyBox, sinit (PID 1, cig's own, ~160 lines) + BusyBox runit, mdev, no systemd / udev / logind / X11 |
| **Kernel** | linux-hardened 6.18 LTS, configured for the machine it runs on, signed modules, lockdown, booted by EFISTUB |
| **Desktop** | Wayland: dwl + foot by default; sway, SwayFX, labwc, Hyprland, Alacritty, kitty, PipeWire, Bluetooth, launchers (wmenu, fuzzel, rofi) and more as optional components |
| **Packages** | `cigbuild` builds from recipes, `smoke` installs, audits and updates; every source pinned and, where upstream signs, GPG-checked |
| **Footprint** | about 100 MB of RAM after boot with dwl |

> **Status:** 0.7.1, **stable** since 0.7.0 and daily driveable: Tor, I2P, WireGuard and other privacy tools as optional components, updates that
> can be undone (`smoke rollback`), file conflicts found before anything changes, cig's own kernel
> configuration. Signed releases since 0.4.1.
> The netinstall medium (hybrid ISO: CD/DVD or USB stick) runs a live system, and its installer
> installs a system that boots on its own with its own linux-hardened kernel, signed modules and
> lockdown, and a Wayland desktop with the components chosen (sway, labwc, PipeWire, Bluetooth,
> ...): prebuilt packages from cig's signed package pool, or compiled on the machine; browsers (Firefox,
> Chromium, LibreWolf) come from Alpine Linux.
> Tested in QEMU (UEFI) and installed on a laptop (ASUS E210MA, eMMC: WiFi, Chromium, about 100 MB
> of RAM with dwl). Installed systems update themselves from signed updates, without waiting for a release (`smoke update`).
> What is still open is in [`ROADMAP.md`](ROADMAP.md).

## Screenshots

<p align="center">
  <img src="docs/images/demo.gif" alt="a themed desktop: menu, cava, htop, fastfetch, smoke libre and the lock screen" width="900">
  <br><sub>25 seconds of the same desktop in a VM: menu, terminals, <code>smoke libre</code>, lock screen.</sub>
</p>

<table>
  <tr>
    <td width="50%"><img src="docs/images/stock.png" alt="the stock look: dwl and foot with upstream defaults, cig's plain bar"></td>
    <td width="50%"><img src="docs/images/smoke-add.png" alt="smoke list and smoke add showing a package's source and signature status before installing"></td>
  </tr>
  <tr>
    <td><sub>The stock look: dwl and foot with their upstream defaults and cig's plain bar (fastfetch, smoke list).</sub></td>
    <td><sub><code>smoke add</code> shows the source, its signature status and how it will be built, then asks.</sub></td>
  </tr>
  <tr>
    <td><img src="docs/images/smoke-libre.png" alt="smoke libre showing the libre-meter"></td>
    <td valign="top"><sub><code>smoke libre</code>, the libre-meter: how much of the installed system is free software, and
    what could change that.</sub></td>
  </tr>
</table>

## Principles

- **Minimal attack surface.** Small implementations are preferred (musl,
  BusyBox, sinit, samurai); features nobody uses are compiled out.
- **Every source verified.** Recipes pin a SHA256; `cigbuild pin` checks the
  upstream GPG signature before a checksum is pinned, and only from the keys the
  recipe names (`keys=`, recorded on first use): a signature by any other key stops
  the pin. Sources without an upstream signature are marked as trust-on-first-use, openly.
- **Compiled on the machine.** The kernel is configured for the hardware it
  runs on, with a module signing key that is generated during the build and
  deleted afterwards, so every installation has its own key.
- **Nothing hardcoded.** Hardware-dependent choices (GPU drivers, kernel
  drivers, firmware) are detected or chosen, never fixed to one machine.
  Every optional component can be deselected.
- **Upstream defaults.** Nothing is themed: how it looks is up to you.
- **Auditable.** One readable inventory says what is installed and why;
  `smoke audit` checks the whole system against it.

## Versions

A version is `X.Y.Z`:

| Part | Meaning | Example |
|---|---|---|
| **X**.y.z | a large step; the first, 1.0.0, is still to come | 1.0.0, 2.0.0 |
| x.**Y**.z | a release: one more step on the [roadmap](ROADMAP.md). **Stable since 0.7.0**; those before it were betas | 0.7.0, 0.8.0 |
| x.y.**Z** | a **patch** to that release: fixes and small additions that don't work towards the next version (like a hotfix) | 0.7.1, 1.0.1 |

The current version is in [`VERSION`](VERSION); every installed system has it in
`/usr/lib/os-release`, and the install medium is `cig-<version>.iso`. Which phase each
version reached is listed in [`ROADMAP.md`](ROADMAP.md#versions).

## Design

| Area | Choice |
|---|---|
| Kernel | [linux-hardened](https://github.com/anthraxx/linux-hardened) 6.18 LTS, configured per machine |
| C library | musl |
| Userland | BusyBox (trimmed: no network daemons, no `su`, no setuid, no BusyBox TLS) |
| Init | sinit (PID 1, cig's own since 2.0, ~160 lines of C, `src/sinit`; suckless sinit before) + BusyBox runit applets for supervision. It starts the supervisor again if it ever ends, tries again when no process can be started, and powers off or restarts even when a shutdown script hangs (after 5 minutes). At boot `rc.init` checks the root filesystem while it is read-only (`fsck.<type> -p`; fstab's pass column, 0 = never), then mounts it read-write with its options from `/etc/fstab`. Errors the check cannot repair stop the boot with a message: root's password gives a shell there; with root locked (the default) Enter boots on, and the repair is done from the install medium |
| Devices | devtmpfs + BusyBox mdev, libudev-zero, seatd (no udev, no logind) |
| Boot | EFISTUB, no bootloader; the command line is compiled in |
| Admin | doas, for members of `wheel` (the only setuid program; the optional swaylock is one too, to check the password, and Alpine's Chromium brings one for its sandbox). `/etc/doas.conf` says `persist`: after a password the same terminal is not asked again for five minutes – a choice for usability; remove the word to be asked every time. `poweroff` and `reboot` need no password for `wheel` (two `nopass` rules there). `sudo` (optional component `doas-sudo`) runs doas, translating `-u`, `-n`, `-s`, `-i`, `-k`, `-v` |
| Packages | `cigbuild` builds, `smoke` installs: every package in its own folder under `/usr/pkg` |
| TLS | OpenSSL 3.5 LTS |
| Desktop | Wayland: dwl, foot (sway or SwayFX, its version with blur, shadows and rounded corners, and labwc optional; Hyprland with Alpine's Mesa, `docs/hyprland.md`; Plasma and GNOME, Alpine's builds). GPU drivers from Mesa without LLVM for the detected GPU (AMD: RADV + Zink; Intel: Iris + ANV; NVIDIA: NVK + Zink, older cards nouveau, not tried on real cards yet), otherwise CPU rendering (pixman). No X11. |
| D-Bus | only with optional components that cannot work without it, all off by default: Bluetooth (BlueZ), the iwd WiFi daemon and the mako notification daemon (a session bus; the desktop starts one at login when `dbus`, or a program from Alpine that uses it, is installed); the system bus service runs only with BlueZ or iwd. Without BlueZ the Bluetooth drivers stay unloaded too (`cig-modload`; BlueZ installed later loads them when its service starts). PipeWire's Bluetooth audio is its own optional component (`pipewire-bluetooth`) for the same reason |
| Sound | ALSA; PipeWire optional (off by default): WirePlumber, PulseAudio and ALSA compatibility, started per desktop session by `pipewire-launcher` (no systemd user units, no D-Bus); with it installed, ALSA programs play through PipeWire, so they need a running session |
| Time | chrony with NTS (authenticated) to Netnod and PTB; Cloudflare only if neither answers within 60 s. Optional: off, no time server sees the machine. The clock runs in UTC; the time zone it is shown in is asked by the installer. Later: `doas ln -sf /usr/share/zoneinfo/Europe/Paris /etc/localtime` (the lists of names: `/usr/share/zoneinfo/zone.tab`); programs already running keep the old one until they start again. The names and rules are on the disk, from IANA's signed data (`tzdata`) |

### Hardening

- Module signing enforced; the private key is deleted after the build.
- Kernel lockdown (integrity); optional runtime lock of module loading
  (`/etc/lock-modules`).
- Layer 1 (`/etc/cig/noexec`, on by default since 0.5): no program runs from a place users or
  services write (noexec `/home`, `/tmp`, `/run`, `/dev/shm`, `/var`; `vm.memfd_noexec=2`); the
  dynamic loader cannot be used to get around it (`ld-musl ./program` is refused too).
- Layer 2 (`/etc/cig/listed-services`, on by default since 0.5): only services that installed
  packages made, unchanged, start at boot; any other one is asked about on the console (no
  answer: not started). `smoke audit` checks the system at every boot and reports problems at
  login (see `docs/smoke.md`, "Layer 2").
- Layer 3 (`/etc/cig/ima/policy`, off by default): the kernel's IMA appraisal runs and maps
  executable only files signed by the machine's own key, which only exists on that machine and
  is protected by a passphrase. smoke signs what it installs (`smoke sign <file>` for a file of
  your own); compiling happens on a filesystem of its own the policy exempts. rc.init loads the
  policy only when the running kernel holds the key, so another kernel never locks the system out.
- Read-only `/usr` (`/etc/cig/readonly`, on by default for systems installed since 0.8): programs, libraries and the
  inventory are mounted read-only for everything that runs, services with root's rights too. Only smoke
  writes there, in a view of the mounts of its own. It stops mistakes and programs that were broken into, not
  someone who is root and knows about it: root can mount it writable (`doas mount -o remount,bind,rw /usr`,
  until the next boot). `/etc` and `/var` stay writable.
- `pledge` (in `cig-tools`): OpenBSD-style pledge and unveil for any program, on seccomp and
  Landlock (`pledge -p "stdio rpath inet dns" -v r:/etc -- curl ...`). Every program a user
  starts by name or from a launcher runs under its profile in `/etc/pledge` or the default one
  (shells, terminals, compositors, doas and cig's tools excepted; never for root). `pledge -L`
  learns a profile inside a ceiling, `pledge -i` shows and edits them (a TUI). What Linux
  cannot do like OpenBSD is in `docs/pledge.md`.
- Desktop programs from Alpine run in a box: each believes a folder of its own is your home and cannot open
  your real files, except `~/Shared` and what you open with it (`smoke box`, `docs/box.md`).
- KDE Plasma and GNOME as options, never installed by default: complete desktops with a graphical login, Alpine's
  builds. They alone bring elogind, PAM and polkit, GNOME also NetworkManager, and nothing setuid (`docs/plasma.md`,
  `docs/gnome.md`).
- Flatpak with Flathub is optional too (0.7.0): apps cig does not have, under pledge. It turns on user
  namespaces for the whole system, and says so before it is installed (`docs/flatpak.md`). File dialogs and
  screen sharing for these apps are a package of their own, without setuid root.
- GCC hardening plugins of linux-hardened (latent_entropy, stackleak, randstruct;
  the last two since linux rel 3: kernels built before have only latent_entropy).
- Protocol families nothing on cig uses are not built (RDS, TIPC, ATM, X.25, Phonet,
  RxRPC, IEEE 802.15.4, CAN, vsock, SCTP, AppleTalk, NFC, L2TP, PPPoE, mISDN): as modules,
  any user's `socket()` call would load them.
- Built-in command line: `slab_nomerge`, `init_on_alloc`, `init_on_free`,
  `page_alloc.shuffle`, `randomize_kstack_offset`, `vsyscall=none`.
- Not in the kernel at all: kexec, crash dumps, hibernation, kprobes, debugfs; file servers inside the kernel
  (NFS, SMB, iSCSI; connecting to one works), InfiniBand, TV and radio receivers, and the filesystems HFS, HFS+,
  JFS, UFS, EFS, Minix, OMFS, ROMFS, NILFS2, JFFS2, UBIFS. From the next kernel on also not: tracing (ftrace,
  uprobes), SELinux and AppArmor (cig starts neither), Multipath TCP, TLS inside the kernel, AF_XDP, cluster
  filesystems and disks over the network (Ceph, OCFS2, GFS2, OrangeFS, DRBD, NBD, iSCSI, Fibre Channel),
  eCryptfs, Open vSwitch, MPLS, IPVS, server monitoring (IPMI, EDAC, NVDIMM), raw flash chips, and Xen's host side.
- sysctl: restricted kernel pointers and dmesg, ptrace scope 2, no unprivileged
  BPF or user namespaces, no SysRq, IPv6 privacy addresses
  (`/etc/sysctl.conf`, additions in `/etc/sysctl.d/`).
- Everything compiled with PIE and stack protector by default; full RELRO.
- `/tmp`, `/run` and `/dev/shm` in RAM with `noexec`; `/home` with `nosuid,nodev`; the EFI partition
  is not mounted during normal use.
- No CPU microcode is ever shipped. Firmware: only the files the machine's
  drivers load (installer), and never a non-free file that has a free replacement.
- Known vulnerabilities: `scripts/check-cves.sh` compares every recipe with Alpine Linux's list of
  security fixes, also those upstream has no release with yet; such fixes are in the recipe's
  `files/security` (musl and BusyBox since 0.6.1).
- curl: HTTP(S) and FILE only. wpa_supplicant: WPA2/WPA3-Personal only (no WPS,
  EAP or D-Bus), MAC randomization.

## Repository

```
cigbuild            build tool: recipe -> verified source -> package (shell, as recipes are)
lib/                cigbuild's shared code (recipes, build styles, hardware detection,
                    Alpine's packages: alpine.sh)
src/smoke/          smoke, the package manager (C; package cig-tools)
src/installer/      cig-install, the installer (C, ncurses; package cig-installer, media only);
                    test/run.sh checks the partition logic against reference results
src/pixel/          pixel, terminal animations (C; package pixel)
src/clock/          clock, the time in large digits for the terminal (C; package clock)
src/lib/            what several of them share: mem (memory and strings), efi (the firmware's boot
                    entries), apk (Alpine's packages), libre (the libre-meter), term (the terminal)
src/pledge/         pledge and pledge.so, OpenBSD-style pledge/unveil (C; package cig-tools);
                    glycin.c starts GNOME's image loaders shut in (docs/alpine.md)
packages/<name>/    one recipe per package (+ files/ for extra files)
man/                cig's manual pages (mdoc): cig(7), smoke(8), cigbuild(8), cig-recipe(5),
                    pledge(1), pledge(5) (cig-tools) and cig-install(8) (cig-installer)
assets/             logos and banners (ASCII and braille), with their size and colour rules
scripts/            bootstrap, the install media (build-media.sh), release signing and VM helpers
VERSION             the cig release (see "Versions")
docs/               design documents: smoke, sources (how every source is authenticated),
                    pledge (what Linux allows of pledge and unveil), alpine (Alpine's packages)
kernel/             earlier kernel configs (reference)
ROADMAP.md          goals and phases
```

## cigbuild

Builds packages. Runs inside cig itself (chroot, installer, installed
system); needs only bash, curl and BusyBox. Pinning with signature checks
needs gpg, so it is done on the host.

```
cigbuild build   <pkg>...   fetch + verify + build a package (dependencies via smoke)
cigbuild install <pkg>...   same as: smoke add -c -y
cigbuild rebuild <pkg>...   build again from source; smoke switches to the new build
cigbuild pin     <pkg>...   verify upstream signature, pin the SHA256
cigbuild sig     <pkg> <url|->...  check pinned sources against upstream signatures, record the URLs
cigbuild keys    <pkg>...   check pinned sources again, record their signing keys (keys=)
cigbuild trust   <pkg> <fpr>  accept one more signing key (only after checking it independently)
cigbuild info    <pkg>      show a recipe
cigbuild pkgfile <pkg>      path of the package file for the current recipe
```

Builds run as the unprivileged user `_cigbuild`, not root: a build script cannot change the
system (root fetches, checks and packs; `CIG_BUILD_USER=root` builds as root).
Packages are tarballs with a file list and checksum in `/var/cig/pkgs/`. They ship no
documentation, except manual pages: cig's own (cig-tools) always, every package's when
`/etc/cig/man-pages` exists when it is built (`man cig`; `smoke add mandoc` reads them).
All package contents are owned by root. After `/bin`, `/sbin` and `/lib` are
merged into `/usr`, relative links that would point outside the package are
rewritten automatically.

### Recipe format

```sh
name=dwl
version=0.8
license="GPL-3.0-or-later AND MIT AND CC0-1.0"   # SPDX expression (the libre-meter reads it)
source="https://codeberg.org/dwl/dwl/releases/download/v$version/dwl-v$version.tar.gz"
signature=""                 # signature URL per source, or "-"
keys=""                      # fingerprints allowed to sign (filled in by pin/sig/keys; new ones: cigbuild trust)
sha256=""                    # filled in by: cigbuild pin dwl (a signed source is checked against
                             # both on every device: the signature with gpgv, then this hash)
depends="wlroots libinput libxkbcommon wayland"
makedepends="wayland-protocols pkgconf"
style=make                   # gnu | meson | make | custom
```

Optional: `rel`, `configure_args`, `meson_args`, `make_args`, `wrksrc`,
`keep_static` (keep `*.a`, e.g. gcc's libgcc.a, musl's stubs), `nostrip`,
`noextract` (the recipe unpacks its sources itself, e.g. linux-firmware),
`config_files`, `link_dirs` (link a whole directory, e.g. kernel modules),
`ondevice` (each computer makes its own, no finished package is published: the kernel, firmware),
`notice` (what the package changes for the whole system: shown before it is installed), `instead` (a package with
the same files: the installer lets you choose only one of the two),
`copy_files` (install as a real copy, e.g. python), `split` (one build, several
packages: gcc and gcc-libs; the other recipe has `split_from` and `split_files`), and the functions
`pre_build`, `do_build`, `do_install`, `post_install`. Sources may be written as
`filename::url`. Meson options that a package version doesn't define are
dropped and reported in the build log.

### Hardware-dependent builds

| Variable | Effect |
|---|---|
| `CIG_GPUS="amd intel"` | GPU vendors to build for (default: detected from `/sys`) |
| `CIG_PROFILE=generic` | build for all common hardware (prebuilt packages, install media) |
| `CIG_KERNEL_PROFILE=local\|generic` | kernel drivers: this machine (`lsmod`, and what the installed kernel has) or everything (default: as the installed kernel) |
| `CIG_KERNEL_LSMOD=<file>` | a kernel for this machine with the drivers of this list only (`lsmod` format) |
| `CIG_KERNEL_IWD=yes\|no` | the crypto interface iwd needs, in a kernel for this machine (default: if iwd is installed) |
| `CIG_KERNEL_WIREGUARD=yes\|no` | WireGuard and the firewall modules `wg-quick` uses, in a kernel for this machine (default: if wireguard-tools is installed) |
| `CIG_KERNEL_BLUETOOTH=yes\|no`, `CIG_KERNEL_FUSE=yes\|no` | Bluetooth; FUSE for Flatpak's document portal, in a kernel for this machine (default: if bluez, flatpak-portals are installed) |
| `CIG_KERNEL_EXTRA_MODULES` | include these kernel modules too; later updates keep them |
| `CIG_KERNEL_CMDLINE_EXTRA` | appended to the built-in command line |
| `CIG_ROOT` | root device (default `PARTLABEL=cig-root`) |
| `CIG_FIRMWARE=all` | install all firmware instead of the detected set |
| `/etc/cig/firmware.list` | explicit firmware list (the installer writes this) |
| `/etc/cig/efi-fallback` | only for kernels built before 2026-10-07: also install as `EFI/BOOT/BOOTX64.EFI` (newer kernels always go there) |

The kernel config is cig's own: `packages/linux/files/base.config` (every driver and feature of the
generic kernel; it began as Alpine's `linux-lts` config, frozen in 0.7.0 and trimmed since) with the
settings cig insists on, each with its reason, from `packages/linux/files/cig.config` on top.

## smoke

Installs, removes and audits packages.

```
/usr/pkg/<name>/<version>-<rel>-<id>/     the package's files
/usr/pkg/<name>/<...>/.meta/              file list, checksums, install hook, pristine /etc files
/usr/bin, /usr/lib, ...                   links into /usr/pkg
/etc                                      real files (editable)
/usr/pkg/INVENTORY                        what is installed and why (sealed with a checksum)
```

```
smoke add [-c|-p] [-y] <pkg>.. add and install: asks "compile on this device?" (-c yes, also
                               every missing dependency; -p use prebuilt packages) and
                               "install?" (-y no questions); a name cig has no recipe for
                               comes from Alpine Linux's pool, after a notice (docs/alpine.md)
smoke add [-c] [-y] <url>      a forge repository: cig's recipe for it, or a drafted recipe
                               (not reviewed, shown first; docs/smoke.md "Recipes")
smoke install ...              the same as smoke add
smoke remove  <pkg>...         remove, then its own dependencies nothing needs any more
                               (musl, busybox, linux, ...: only with --essential)
smoke autoremove               remove every orphaned dependency, and build tools a failed add left
smoke update [-c|-p] [-y] [<pkg>...]
                               rebuild packages whose recipe changed (dependencies first),
                               report newer upstream releases, then check that every
                               program still finds its libraries; --check only reports
smoke rollback [-y]            undo the last update as a whole; off by default: rollback=yes in
                               /etc/smoke/smoke.conf (keeps the replaced versions)
smoke list [-a [<word>]]       packages, reason, who needs them (-a: every available recipe
                               by category; a word searches name, description and category,
                               and Alpine's packages once `cigbuild alpine --index` ran)
smoke search <word>            the same as smoke list -a <word>
smoke why     <pkg>            why a package is installed
smoke files   <pkg>            files of a package
smoke mark    <reason> <pkg>   explicit | dependency | build
smoke audit [--quick]          check the system against the inventory
smoke seal                     accept an inventory changed outside smoke (shows the change, asks)
smoke hooks   <pkg>... | --all run a package's setup again
smoke libre                    how much of this system is free software (libre-meter)
smoke sign --all | <file>...   Layer 3: sign for the kernel (smoke signs what it installs)
smoke services                 which enabled services a package made (Layer 2: starts those,
                               asks about the others)
```

No `doas smoke ...`: called by a user, smoke asks doas itself for the commands that need root
(changes, the audit and `services`); `list`, `why`, `files`, `libre` and `update --check` run as the user.

Install reasons: **explicit** (asked for), **dependency** (needed by another
package; removed automatically when nothing needs it), **build** (build tools;
never removed automatically).

Every build gets its own folder, so links switch atomically: even the running C
library or shell is replaced safely, and the old build is removed afterwards.
Config files changed by the user are kept; the new version is saved as `*.new`.

`smoke audit` reports: package folders not in the inventory, modified package
files, files in `/usr` that are not links into `/usr/pkg`, broken links, links
replaced by real files, libraries a program cannot find or takes from a package
its own does not depend on (it would break with another selection), changed
configuration, orphaned dependencies, and a hand-edited inventory. smoke then refuses to install or remove anything
until `smoke seal` accepted it: it prints the lines that changed since smoke last
wrote the file (it keeps a copy, `INVENTORY.sealed`), asks, and seals the file as it is.
`--quick` skips the package checksums. Paths in `/etc/smoke/audit.ignore` are
skipped.

Upstream releases: `cigbuild latest <pkg>...` finds each recipe's newest stable release
(git tags, download pages, PyPI); `scripts/check-updates.sh` prints the table for all
recipes. A recipe may limit it with `track=` (a version series, e.g. the kernel's LTS),
`stable=` (a pattern) or point it elsewhere with `upstream=` / `upstream_version()`.

## Installing

`cig-install` (run as root on the install medium's live system) walks through the sections
in order: finishing one opens the next. Esc goes to the main menu, which shows every section and
its current value, like archinstall: arrow keys move, Enter edits a section (and walks on from
there), Install is at the bottom and never starts by itself.

| Section | |
|---|---|
| Disk | target disk, with the systems found on it (the running system's disk is not offered); **erase** (ESP 512M, system, optional swap and `/home`), **alongside** (the same into free space, everything else stays), **existing partitions** (choose what each is for) or **by hand** (keep, delete, add, format, mount points, folders for data); swap as a partition or a file; the disk before and after; which system starts by itself, with a menu (Limine) or without. [`docs/dual-boot.md`](docs/dual-boot.md) |
| Identity | hostname, user (in `wheel`, `audio`, `video`, `users`; not in `input`, whose members can read every key typed on the machine: the compositors get their input through seatd. A program that opens `/dev/input` itself needs `addgroup <user> input`), root locked or with password |
| Time zone | the one of a system already on the disk is suggested; otherwise by city, by country, or UTC. "Detect it over the network" is a line of its own: only then `www.cloudflare.com` is asked which country this internet address is in. It is asked for whichever way is chosen: this step, Disk and Identity cannot be skipped |
| Components | from the recipes' `group=` / `default=`, under category headings; what a component needs is chosen with it (`[+]`, and a line says for which one) and goes when nothing needs it any more (Privacy: Tor and I2P first, never ticked by default; whether they start at every boot is asked; `docs/privacy.md`), `/` searches; each with its installed size (itself and the dependencies the base does not have; `size=` in each package's `.PKGINFO`, collected by build-media into `/var/cig/pkgs/sizes`) and whether its upstream signs releases; the selection's total in the main menu; base packages always. Below, under a wide line, programs built by Alpine Linux: well-known ones by category (`alpine-popular`), and all of them (about 28,000) when "SHOW ALL" is chosen, which fetches Alpine's signed index; installed after cig's own (needs a network; `docs/alpine.md`). Then the desktop that starts by itself after logging in on tty1 (the first chosen by default, or the console; `/etc/cig/session`, `profile.d/zz-cig-session.sh`; tty2 stays a console) |
| Hardware, network | detected GPU and network, firmware per driver (toggle; only the files each driver loaded on the medium, not its whole `firmware=` list: amdgpu names every GPU generation's; a driver that loaded none is unchecked, and checking it installs its whole list), optional WiFi network (picked from a scan, or typed for a hidden one; WPA2/WPA3-Personal, the password typed once); DNS: **encrypted** (DNS over TLS to Quad9 and Cloudflare through unbound, default), unbound as its **own resolver** (no third party), or the **network's** DHCP DNS |
| Security | **Layer 1, only installed programs run** (on by default): `/home`, `/tmp`, `/run`, `/dev/shm` and `/var` are noexec and memfd files cannot be made executable, so nothing a user or a service downloads or writes can be started (`sh script` still runs a script: interpreters are a stated limit; `/var/cig` stays executable for builds, only root writes it); **Layer 2, only services from packages start** (on by default): a service no installed package made, or whose files were changed, is asked about at boot (no answer within 30 s: not started), and `smoke audit` runs at every boot (problems shown at login); **Layer 3, only signed files run** (off by default): a key made for this machine (RSA, with a passphrase asked at every smoke change, once per boot, or none) signs every installed program and library; the kernel, compiled here with that key, runs and maps executable nothing else (IMA appraisal); compiling uses its own filesystem (`/var/cig/build.img`, exempt by its UUID); the **module lock** (off by default): no kernel module loads after boot; **read-only `/usr`** (on by default): only smoke changes programs and libraries |
| Build | packages compiled here or prebuilt; kernel compiled for this machine (default) or the medium's generic kernel (with a warning) |

Nothing is written before the summary and typing the disk name; the summary
lists every partition and what happens to it. The installer writes the
partition table in one step (GPT: ESP, `cig-root`, optional `cig-swap` and
`cig-home`; kept partitions keep their place and IDs, so an existing `/home` or
another system's ESP can stay), formats, writes fstab by UUID,
installs the packages with smoke, compiles the kernel for the detected hardware
(root found by PARTUUID, its own module signing key), runs the package setup,
creates the users, and enables networking. An optional component that fails to build is
skipped and listed at the end (a base package stops the install). The medium is a
**netinstall** medium (since 0.4.1): before it changes the disk, the installer connects (a
network cable, or the WiFi network chosen at the start) and, for prebuilt packages,
checks cig's package pool (its index must carry a valid signature by a cig release key; see
docs/smoke.md). Prebuilt packages come from the pool, sources from their upstreams, and the
machine's firmware files from the live system's firmware (no download). Later, `smoke add -p`
fetches a package from the pool when it is added. It ends with `smoke audit` against the new
system: it must contain exactly what was chosen. Log: `/var/log/cig-install.log`.

The kernel is installed as `EFI/BOOT/BOOTX64.EFI`, the path every UEFI firmware finds
(some find no other), and the installer also adds a firmware boot entry "cig" for that
file. The previous kernel stays as `EFI/cig/vmlinuz-old.efi`. With `rollback=yes` in
`/etc/smoke/smoke.conf` it also has an entry in the firmware's boot menu ("cig previous
kernel") and keeps its modules until the next update.

To change the firmware's boot entries by hand: `smoke add efibootmgr` (Alpine's), then
`doas mount -t efivarfs efivarfs /sys/firmware/efi/efivars` and `doas efibootmgr`. cig does not keep that folder
mounted, because root can change the firmware's settings through it; it is gone again after a restart. The installer
and smoke mount it only while they need it.

### Libre-meter

Before installing (main menu, "Libre-meter") and on an installed system (`smoke libre`),
cig reports how much of the system is free software by the FSF's definition. Every
package, every firmware file and the kernel count as one part each:

- **Libre overall**: the share of free parts.
- **Libre vs. possible**: that share compared with the best one this hardware can reach
  with free software, so a machine that needs a blob is not judged against an ideal it
  cannot meet.

A package is free when its `license=` (SPDX) is on the FSF's list: the licenses the SPDX
license list marks `isFsfLibre` (`libre/licenses-fsf`, written by
`scripts/update-libre-licenses.sh <version>`), plus `libre/licenses-cig`, reviewed matches of
entries on gnu.org's list that SPDX does not flag. A license on neither list is shown as
"not reviewed". A firmware file is free when linux-firmware's WHENCE gives it a free
licence and includes its source, or when `libre/firmware` names where its source is
kept. Anything else is non-free, including firmware with a free licence but no source. The
kernel counts as not free while it loads non-free firmware. Suggestions come first as
software changes. A non-free file with a free replacement that loses no function
(`libre/alternatives`, e.g. ath9k_htc's open 1.4.0 firmware, which the driver tries first)
is never installed: linux-firmware installs the free one instead. Leaving out a driver's firmware is possible on
the firmware screen, at the cost of that device. What lies outside cig is named but not
counted: the UEFI firmware, Intel ME / AMD PSP, firmware stored on the devices, and CPU
microcode inside the UEFI firmware. `make -C src/lib test` checks the license logic.

### The install medium

`scripts/build-media.sh` (in the dev chroot, as root) builds `cig-<version>.iso`, a hybrid
ISO that boots through UEFI from CD/DVD and from a USB stick it was written to: the live
system as ISO 9660 with Rock Ridge, and an EFI system partition (the medium's kernel as
`EFI/BOOT/BOOTX64.EFI`) used for El Torito and appended as a GPT partition. Only the
medium's kernel has an initramfs (`scripts/initramfs/init`, built into it): it finds the
ISO by its volume label `CIG_<version>`, mounts it and starts the live system. It boots as a live system: the medium stays read-only, `/etc`, `/var`, `/home`, `/root`
and `/mnt` live in RAM; the medium carries the live system (all of linux-firmware,
zstd-compressed), the installer and the generic install kernel, no packages or sources. Logins: `root` and `cig`, password `ciglinux` (nothing on the
live system listens on the network; it starts only the logins and seatd). If more than one
device carries the label, it stops and names them: a disk with a copy of the ISO is not
started by mistake. Write it to a USB stick with
`xzcat cig-<version>.iso.xz | dd of=/dev/<the stick> bs=4M conv=fsync` (or Etcher / Rufus).

The ISO also starts from a [Ventoy](https://www.ventoy.net) stick (from 0.7.0 on): copy the unpacked
`.iso` onto it, in any folder, under any name, next to other ISOs. No device carries the label then,
because Ventoy's virtual drive exists only in the firmware: the initramfs reads from Ventoy's EFI
variable which file on which partition was started and uses exactly that one. The stick's
filesystem can be exFAT, NTFS, FAT32, UDF, XFS or ext4 (not Btrfs); Ventoy's normal mode, UEFI
only, like cig itself (its memdisk mode cannot work, its GRUB2 mode has nothing to start).
When the medium is not found, the screen says why, lists the disks the kernel sees and gives a shell.

The medium checks itself while it runs: every block read from it is compared with a hash tree on the
medium, whose root hash lies beside its kernel (dm-verity, `src/medium`). A damaged stick, or another
disk that carries the same label, is refused or gives read errors instead of wrong programs. This does
not replace checking the download: whoever can change the whole ISO can change its kernel too.

On a USB stick the image also has a small writable FAT partition, `CIG-DATA`. `cig-check`
(log in as root on the live system) checks the machine's hardware and stress-tests it:
devices and drivers, kernel errors, firmware, graphics, storage (read only), WiFi, Bluetooth,
sound, touchpad, backlight, battery, a 60 s CPU load, a memory pattern test and suspend. It
asks a few yes/no questions at the keyboard (`--no-ask` skips them, `--quick` skips the stress
and suspend tests) and saves its report to `CIG-DATA`, without MAC addresses, network names or
serial numbers. It never writes to the machine's disks. The installer runs it once before
partitioning (`--quick --no-ask`) and keeps the report in its log. cig-check is temporary, its
own package (`packages/cig-check`). It is also a component (Tools, off by default), so an
installed system can check itself (`doas cig-check`: RAM with a breakdown, the WiFi connection,
sound, suspend); the report goes to `CIG-DATA` when the stick is plugged in, else to /root.

### Verifying a release

Since 0.4.1, every release has a signed git tag `v<version>` and, next
to the ISO, `SHA256SUMS` with its detached signature `SHA256SUMS.asc` (both by the release
key, `CD38EABE19D767349A620576BFD64F1940F00EA2`, in `release-key` and `keys/`). The ISO is
published compressed, `cig-<version>.iso.xz` (Etcher and Rufus write it directly). With the
release key imported:

```
gpg --verify SHA256SUMS.asc SHA256SUMS && sha256sum -c --ignore-missing SHA256SUMS
xz -d cig-<version>.iso.xz                                          # the ISO (also listed)
git verify-tag v<version>                                           # the source
```

Each release also carries `cig-release.tar.gz` (the tag's tree) and its signature
`cig-release.tar.gz.sig`. cig 0.6 and older updates itself from it. From 0.7.0 on `smoke update` does not
wait for the next version: it takes cig's newest signed update, published whenever something was
fixed (`scripts/publish-update.sh`; docs/smoke.md, "Updates"). Either is accepted only with a valid
signature by a key listed in `release-key`, and never when it is older than what is installed.

Coming from 0.6.1 or older to 0.7.0, run `smoke update` twice: the first run updates only smoke, the second
the rest (it says so; why: docs/smoke.md, "Updates").

0.7.0 without `gawk` refused the updates of that version as "older than the installed cig"; 0.7.1 it takes by itself.

With finished packages (`smoke update -p`) two are still made on your computer, because each computer has its own: the kernel,
which is compiled, and `linux-firmware` (a large download; only the files this computer needs are kept). smoke says so before
it asks. They come last, after everything else is updated; the build tools for the kernel are removed again. If the kernel cannot
be made, the rest stays updated, the old kernel goes on starting, and `smoke update -p` continues there.

A kernel for this machine has the drivers that were in use when it was made. A new device may need one more: plug in what you
use and give the driver's name, for example `doas env CIG_KERNEL_EXTRA_MODULES="xpad" cigbuild rebuild linux`. Updates keep every
driver the installed kernel has, whether its device is plugged in or not, and a generic kernel stays generic (compiling all
drivers takes much longer; `CIG_KERNEL_PROFILE=local` makes the next one for this machine).

The developer signs with `CIG_SIGNING_KEY=<fingerprint> scripts/sign-release.sh
cig-<version>.iso` (the key must be listed in `release-key` with its public half in
`keys/<fingerprint>.gpg`, both committed; makes or checks the tag on the current commit,
writes `cig-<version>.iso.xz`, writes and signs `cig-release.tar.gz` and `SHA256SUMS`,
verifies them, pushes and uploads nothing). The release must be GitHub's "latest" release: `smoke update`
of cig 0.6 and older fetches `releases/latest/download/`. Publish it as an update too, for the others. `v0.2.0` and `v0.3.0` are unsigned; 0.4.0 was not published (0.4.1,
the netinstall medium, replaced it).

### Testing in QEMU

```
qemu-img create -f raw ~/cig-target.img 40G
CIG_CDROM=~/cig/cig-<version>.iso CIG_TARGET=~/cig-target.img scripts/run-vm.sh   # the ISO as a CD
CIG_IMG=~/cig/cig-<version>.iso CIG_TARGET=~/cig-target.img scripts/run-vm.sh     # as a disk (like a USB stick)
# in the VM, as root:  cig-install
CIG_IMG=~/cig-target.img scripts/run-vm.sh      # boot the installed disk alone
```

`CIG_VM_MONITOR=<socket>` adds a QEMU monitor on a unix socket: `screendump <file> -f png`
and `sendkey` let a test run without a person at the VM window.

Boot an installed target disk alone, never together with the dev image: both
contain a partition named `cig-root`. Recreate the target image for each test.

## Building

Host: Void Linux (x86_64). The bootstrap creates a disk image with a musl
toolchain and a minimal system; from there `cigbuild` builds everything.

| # | Step | Where |
|---|---|---|
| 1 | `scripts/build-toolchain.sh`, `scripts/build-temp.sh` | host: versions and signing keys from the recipes (`keys/`), sources checked with gpgv |
| 2 | `scripts/enter-chroot.sh [-c "<command>"]` | host (sudo), mounts the repo at `/cig`; `cigbuild` from the repo, the installed C `smoke` with the repo's recipes |
| 3 | `scripts/build-base.sh` | chroot |
| 4 | `cigbuild pin ...` | host (gpg) |
| 5 | `smoke add -c <packages>` | chroot |
| 6 | `scripts/build-media.sh` | chroot: the install medium (after the media kernel and firmware, see the script) |
| 7 | `scripts/run-vm.sh` | host: boot an image in QEMU (UEFI) |

The bootstrap scripts will be replaced by building from the install medium.

cig is an independent distribution built from scratch. The bootstrap method
(cross toolchain → temporary tools → chroot → final system) was inspired by
Linux From Scratch and Musl-LFS; cig does not follow either book.

### An empty screen after logging in

That is dwl, the default desktop: it starts empty, and nothing on it says how to go on. Its keys:

| Keys | What they do |
|---|---|
| Alt+Shift+Enter | open a terminal (foot) |
| Alt+p | start a program: type its name, Enter |
| Alt+j, Alt+k | the next, the previous window |
| Alt+Enter | swap the window with the large one |
| Alt+Shift+c | close the window |
| Alt+1 … Alt+9 | another workspace (with Shift: move the window there) |
| Alt+Shift+q | leave the desktop |

These are dwl's own defaults. In sway and labwc Super+Enter opens a terminal, in Hyprland Super+q (Super is the Windows key).
At the first login a terminal opens with these keys by itself; the lists for dwl, sway, labwc and Hyprland are text
files in `/usr/share/cig/shortcuts`. Ctrl+Alt+F2 is a text console with a login of its own, whatever
the desktop does.

### The power button

A press shuts the computer down properly. With GNOME or Plasma the desktop decides (their settings); everywhere else
BusyBox' `acpid` runs `/etc/acpi/power-button`, a script of one line that is yours to change: `exit 0` in it turns
the button off.

### Another shell (zsh, fish)

bash is the login shell. `smoke add zsh` or `smoke add fish` adds another one (Alpine's builds; also in the installer
under Components, "Shells"). Installing it does not switch to it. Try it first by typing its name, then, for the user
`ann`:

```
doas sed -i '/^ann:/s|[^:]*$|/usr/bin/zsh|' /etc/passwd     # or /usr/bin/fish; back: /bin/bash
grep ^ann: /etc/passwd                                      # the line must end in a program that exists
```

It counts from the next login. Leave root on bash, and go back to bash before removing the shell: a user whose
shell is gone cannot log in. The desktop, `PATH` and pledge work the same with all three; in fish
`/etc/fish/conf.d/00-cig-profile.fish` sees to that, because fish does not read `/etc/profile`.

### No network after booting

The installer sets up a network cable (`eth0`), WiFi (`wlan0`) and USB tethering (`usb0`: an Android
phone with "USB tethering" switched on) when it finds them. By hand, as root (`doas sh`):

```
ip link                          # which interfaces there are
ip link set usb0 up              # a phone; eth0 for a cable
udhcpc -i usb0                   # address, route and DNS by DHCP (BusyBox; there is no dhcpcd)
ln -s /etc/sv/udhcpc-usb0 /etc/service/     # do it at every boot, from the next one on
```

`wlan0` is there but nothing connects: the system has no saved WiFi network (none was chosen in the
installer). Start `doas wpa_cli` and type, one line at a time (messages in between are normal):

```
scan
scan_results                                  # a few seconds later: the networks in range
add_network                                   # answers with a number, 0 for the first: use it below
set_network 0 ssid "network name"             # with the quotes; the name is case-sensitive
set_network 0 psk "password"
set_network 0 key_mgmt WPA-PSK SAE            # WPA2 and WPA3
set_network 0 ieee80211w 1
enable_network 0                              # CTRL-EVENT-CONNECTED: connected; the address follows by itself
save_config                                   # only now it is kept for the next start
quit
```

- `Failed to connect to ... wpa_supplicant`: use `doas`; or its service is off, because the installer saw no WiFi card. Switch it on
  and restart (`/etc/service` is read at the start): `doas ln -sfn /etc/sv/wpa_supplicant /etc/service/wpa_supplicant`, then
  `doas ln -sfn /etc/sv/udhcpc-wlan0 /etc/service/udhcpc-wlan0`.
- Without a password: `set_network 0 key_mgmt NONE` instead of the three lines from `psk` on.
- A network that hides its name also needs `set_network 0 scan_ssid 1`.
- `pre-shared key may be incorrect`: the password is wrong; set `psk` again, then `enable_network 0`.
- Later: `list_networks` shows the saved ones, `remove_network <number>` and `save_config` forget one, `status`
  shows the connection and its address.
- `select_network <number>` changes to another one by switching the rest off. To keep them for the next start, do
  not `save_config` after it, or type `enable_network all` first.

Type the password only inside `wpa_cli`, not behind it on the command line, or the shell's history keeps it.
With iwd installed instead: `iwctl station wlan0 connect "network name"`.

No `wlan0` usually means the WiFi chip's firmware is missing: `dmesg | grep -i firmware` (as root) names
the file. Up to 0.6.0 Intel WiFi was installed without most of its firmware (issue #3). On such a
system get online with a cable or a phone, update, and add the firmware the driver asks for:

```
smoke update
dmesg | grep iwlwifi             # the names it could not load
echo 'iwlwifi-<name>.ucode' >> /etc/cig/firmware.list     # each name exactly as printed there
cigbuild rebuild linux-firmware && reboot
```

**Broadcom cards** with the driver `b43` (`dmesg | grep b43` says `firmware file "b43/ucode…" not found`): cig has the
driver, but not the firmware. Broadcom never allowed anyone to pass it on, so it is not in cig, nor in
linux-firmware. With a cable or a phone (USB tethering): `doas smoke add b43-firmware`, then restart. It fetches
two of Broadcom's own driver files (21 MB) and cuts the firmware out on your computer, as Debian does. The
installer has it too (Components, Network), and needs the cable or phone for it. The WiFi service is still off
then, because the installer saw no card: switch it on as above. Cards that need `b43legacy` (BCM4301, the
first BCM4306) or Broadcom's closed driver (BCM4360 and others) do not work; the command says so.

An iPhone's USB tethering needs a pairing daemon cig does not have: use its WiFi hotspot instead.

## Pinned versions and why

| Package | Pin | Reason |
|---|---|---|
| gawk | 5.3.x | gawk 5.4 makes GCC 16's option generator produce broken output |
| git | 2.x, `NO_RUST=1` | git 2.54+ builds Rust by default; git 3.0 makes Rust mandatory |
| Python | 3.14.x | unsigned (docs/sources.md): 3.13, the last series with GPG-signed releases, gets its fixes later |
| make, flex, gmp, mpfr, mpc | built as C17 | pre-C23 code; GCC 15+ defaults to C23 |
| ninja | samurai | same job in C, ~4k lines |
| musl | provides `ldd` | autoconf's `config.guess` detects musl via `ldd --version` |
| gcc, binutils | explicit `x86_64-pc-linux-musl` | never let the build guess the system type |

## Roadmap

See [`ROADMAP.md`](ROADMAP.md). In short:

- [x] Phase 0 – Foundation: toolchain, userland, init, desktop, cigbuild, kernel, firmware
- [x] Phase 1 – smoke: symlink farm, inventory with install reasons, autoremove, audit
- [x] Phase 2 – Installer (TUI), tested in QEMU (0.2.0)
- [x] Phase 3 – Install media (ISO), first bare-metal install, basic usability (ALSA, clipboard, screenshots, DNS) (0.3.0)
- [ ] 0.3.x – GPU acceleration: Mesa without LLVM (AMD: RADV + Zink; Intel: Iris + ANV since 0.4.1); built, GPU rendering not yet confirmed on hardware
- [x] Phase 4 – Optional components (PipeWire, Bluetooth, sway, labwc, Chromium, ...), libre-meter, `smoke update` from signed releases, netinstall medium with a signed package pool (0.4.0, 0.4.1)
- [x] Phase 5 – Security layers 1–3 (only installed programs, listed services, signed files), pledge and unveil, unprivileged builds (0.5.0, 0.6.0). Moved to Phase 6: read-only root, own kernel base config, medium that verifies itself
- [ ] **Phase 6 – cig as a daily system (now, since 0.6.0)**: done: Chromium, hardened_malloc, every user program under pledge, smoke plans before it changes anything, updates that can be undone (`smoke rollback`). Open: a full day of use on hardware, and what moved here from Phase 5
- [ ] Phase 7 – Code quality: strict flags and fuzzing of cig's own parsers exist; sanitizer results per package are open

## LLMs, and who decides

Much of cig is written and reviewed with the help of LLMs. The developer decides what cig is, what goes into it and
how it works, and tests it. A few people have audited parts of the project on their own, and say it is not "vibe
coding": the developer plays a big part in it. Nobody independent has audited all of it yet, so reports are welcome:
[issues](https://github.com/moneroism/cig/issues). What the reviews found: [0.7.0](docs/security-review-0.7.0.md),
[0.6.1](docs/security-review-0.6.1.md).

## License

```
cig - a minimal, hardened GNU/Linux distribution.
Copyright (C) 2026 moneroism

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see https://www.gnu.org/licenses/.
```

The full license text is in [`LICENSE`](LICENSE).
