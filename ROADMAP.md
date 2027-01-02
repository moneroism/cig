# cig – goals and roadmap

Reference document. It states what cig is meant to be and in which order
things get done. Phases are ordered, not dated: a phase starts when the
previous one has met its exit criteria. Anything that depends on real
hardware waits until cig has booted on real hardware.

## Goals

| Goal | Meaning |
|---|---|
| Minimal attack surface | Small implementations, unused features compiled out, nothing running that isn't needed |
| Every source verified | GPG signatures checked with gpgv on every device against the recipe's pinned keys (`keys=`, `keys/`); SHA256 pinned only where there is no detached signature or signed checksum file; sources only from forges and projects' own sites (`lib/hosts`); unsigned sources marked openly |
| Compiled on the machine | Kernel and packages built for the machine they run on; every install gets its own module signing key |
| Nothing hardcoded | Hardware choices are detected or chosen, every optional component can be deselected |
| Upstream defaults | Nothing themed by default; users configure their own system |
| Auditable | One readable inventory says what is installed and why; the system can be checked against it |
| For others, not one machine | Installer, install media and documentation are part of the project |
| Minimal installed system | Everything beyond the base is the user's choice, at install time or later. The installer and install media may be large; the installed system may not |
| Small footprint | An installed system with dwl uses **100 MB of RAM or less** after boot |

## Versions

| Version | Meaning |
|---|---|
| **X**.y.z | a large step; the first, 1.0.0, is still to come |
| x.**Y**.z | a release: one more step reached. Stable since 0.7.0; those before it were betas |
| x.y.**Z** | patch: hotfixes and small additions to that release, not working towards the next version (0.7.1, 1.0.1) |

The current version is in `VERSION` in the repository root; `cig-base` writes it
into `/usr/lib/os-release` of every installed system.

| Version | Reached when |
|---|---|
| 0.1.0 | Phase 0 + 1: boots in QEMU, fully managed by smoke |
| 0.2.0 | Phase 2: the installer installs a bootable system |
| 0.2.1 | partition editor and swap, signature URLs, fixes |
| 0.3.0 | Phase 3: install media (ISO) and first bare-metal install |
| 0.4.0 | Phase 4: optional components (built and installed on the laptop; not published) |
| 0.4.1 | netinstall medium and the signed package pool; the first signed release |
| 0.5.0 | Phase 5: security layers |
| 0.6.0 | Phase 6 work: pledge for every user program, hardened_malloc, unprivileged builds |
| 0.6.1 | fixes: Intel WiFi firmware and USB tethering (issue #3), security fixes for musl and BusyBox, the idle lock locks again (0.6.0's default pledge profile stopped it), smoke plans an install or update before it changes anything, faster boot, updates |
| 0.7.0 | Phase 6 work: privacy tools (Tor, I2P, WireGuard, programs from Alpine), smoke finds file conflicts first and can undo an update, an installer that asks about skipped steps, cig's own kernel configuration; the first stable release |
| 0.7.1 | fixes: `smoke update` works without gawk (0.7.0 refused every update as older) and reads again only what changed; SuperTuxKart and Chromium on Plasma, kitty beside Alpine's desktops, the installer tries failed components again; fatfetch ← current |
| 1.0.0 | to be decided |

## Names

| Name | What it is |
|---|---|
| cig | the distribution |
| cigbuild | build tool: recipe → verified source → package |
| smoke | package manager: install, remove, inventory, audit |

cig is an independent distribution built from scratch. The bootstrap method
(cross toolchain → temporary tools → chroot → final system) was inspired by
LFS and Musl-LFS; cig does not follow either book.

## Phases

### Phase 0 – Foundation ✅ done (0.1.0)

- musl toolchain, BusyBox userland, sinit + runit, EFISTUB boot
- networking, OpenSSL, curl, git, wpa_supplicant
- Wayland desktop: wlroots, dwl, foot (CPU rendering)
- `cigbuild` with recipes for every package, signature-checked pinning
- linux-hardened kernel recipe: per-machine config, signed modules, lockdown
- linux-firmware recipe: only the firmware the machine's drivers request
- bootstrap components as recipes (musl, gcc, binutils, busybox, sinit, …)

**Exit criteria (met):** the whole system rebuilds from recipes and boots in QEMU.

### Phase 1 – smoke ✅ done (0.1.0)

- packages installed into `/usr/pkg/<name>/<version>/`, linked into `/usr` (symlink farm)
- inventory as a plain text file: name, version, reason (`explicit` / `dependency`),
  needed-by, source checksum
- removing a package also removes dependencies nothing else needs
- `smoke audit`: reports software outside the inventory, files in `/usr` that are not
  links into `/usr/pkg`, broken links, changed checksums, orphans
- the inventory protected (root-owned, own checksum)
- recipes unchanged; cigbuild builds, smoke installs

**Exit criteria:** the running system is fully managed by smoke and `smoke audit` is clean.

### Phase 2 – Installer (shell TUI) ✅ done (0.2.0)

Numbered menus and `[x]` checkboxes, no extra dependencies. Menus are built
from recipe data (group, default), not from a fixed list.

| Screen | Content |
|---|---|
| Disk | choose disk; auto layout or partition editor; confirmation before writing; GPT: ESP, `cig-root`, optional `cig-swap`, `cig-home` |
| Identity | hostname, user, passwords; user in `wheel`, `audio`, `video`, `users` (not `input`, 2026-11-17) |
| Components | desktop, launcher, sound, Bluetooth … (from recipes) |
| Hardware | detected devices and the firmware they need; adjustable |
| Security | allowlist layers 1–3 (see Phase 5) (selectable since 0.5.0) |
| Build mode | compile on this machine (default) or prebuilt packages |
| Summary | all choices, last chance to go back |

Install: partition, format, build and install the selected packages with
smoke, compile the kernel for the detected hardware, write fstab, create users.
First boot path: UEFI fallback (`EFI/BOOT/BOOTX64.EFI`).

Testing: in QEMU, the running VM installs onto a second, empty disk.

**Exit criteria:** an install onto an empty VM disk boots on its own.

### Phase 3 – Install media (ISO) and first bare-metal install ✅ done (0.3.0)

Decisions (after Phase 2):
- **Installer default: compile everything on the machine.** Kernel: compiled for this
  machine (default) or a **generic kernel** as an option, with a warning (all drivers,
  shared prebuilt module key).
- **Compiling happens on the target disk** (`/var/cig` of the new system), not in the
  live system's RAM; sources and packages stay on the installed system.
- **Build tools are off by default** on installed systems; the first compile asks for them.
- **smoke = Obtainium for Linux** (design: [`docs/smoke.md`](docs/smoke.md)): no central
  repository; `smoke add <name|url>` adds *and* installs (`smoke install` is the same command),
  asks "compile on device?" (`-c` = yes) and "install package?"; a signed name file maps
  words to official links and key fingerprints; unsigned upstreams install with a warning.
- **cig updates** come from the cig repository (GitHub, later Codeberg), compiled and
  verified on the device; tags signed by the project key.
- **DNS** is an installer choice: unbound + DoT by default (provider list editable),
  a local recursive resolver (no third parties), or plain DHCP DNS.
- **Route to bare metal: an ISO written to a USB stick.**

- **The installer is feature-heavy, the installed system is not** (2026-10-05): the
  installer and the media may carry anything they need; an installed system contains only
  what the user chose. Nothing is copied to the target only to be deleted later; instead
  the install ends with `smoke audit` against the target, and anything not in the
  inventory fails the install loudly.
- **Languages** (2026-10-05): **smoke is rewritten in C** (security-critical, runs as root,
  parses packages and the inventory; C adds no dependency, gcc and musl are already the
  base). **The installer is rewritten in C with ncurses**, archinstall-style: a main menu
  with every section and its current value, arrow keys, Enter to edit, Install at the
  bottom. ncurses goes on the media only. **cigbuild stays shell**: recipes are shell and
  run configure/make anyway. Rust and Go are out (toolchain size); Hare was considered
  (young, few libraries). Phase 7's strict flags, sanitizers and fuzzing apply to both.

Work, first block (before the ISO):
- ~~split `cig-tools`: smoke + cigbuild + recipes on installed systems, the installer only
  on the media~~ (done: `cig-installer`)
- ~~installer copies to the target only the sources of the chosen packages (and only when
  compiling) and no prebuilt packages that were not chosen; final `smoke audit` check~~
  (done: `CIG_SOURCE_MIRROR` / `CIG_PKG_MIRROR`, copied only when needed)
- ~~smoke in C: same commands, inventory format and package format as the shell version,
  so both can be tested against each other on the same system~~ (done: `src/smoke`,
  `test/compare.sh`); remaining: test on a real install, then retire the shell version
- installer in C + ncurses with the same screens and features as the shell version
  (partition editor included), then the shell installer is removed: written
  (`src/installer`), auto layout installed and booted in the VM (2026-10-05); remaining:
  VM test of the partition editor keeping /home, then remove `cig-install-sh` and the shell smoke

Work:
- ~~xorriso recipe; hybrid ISO bootable from USB and optical media via UEFI~~ (written
  2026-10-07, to be tested)
- ~~live mode in `rc.init`: read-only root, `/etc` `/var` `/home` `/root` `/mnt` in RAM~~ (done)
- `cig-live` (media only, no `group=`): logins `root` / `ciglinux` (for the installer) and
  `cig` / `ciglinux` (doas), created at boot; a login banner (`/etc/issue`) from
  `assets/live-issue.txt` (the cigarette logo beside the login hints; plain ASCII,
  <= 80 columns, `{VERSION}` filled in and backslashes escaped at build time). Nothing on the
  live system listens on the network, so the known passwords only matter at the keyboard
  (it starts only the logins and seatd, 2026-11-17)
- media kernel: broad drivers, ISO9660 built in, root by its own partition name
  (never confused with an installed `cig-root`)
- media contents: base system, build tools, cigbuild/smoke/installer, all sources
  (offline compiling), prebuilt generic kernel
- ~~`scripts/build-media.sh` → `cig-<version>.img`~~ (done 2026-10-05: a bootable USB image,
  ESP + `cig-media`; installed from it in QEMU, the target boots). Replaced 2026-10-07 by
  the hybrid ISO (`cig-<version>.iso`: UEFI from CD/DVD and USB, xorriso, an initramfs built
  into the medium's generic all-drivers kernel only); to verify: boot as CD and as disk
- ~~installer: compile-by-default, generic-kernel option with warning, builds on the target~~ (done)
- ~~installer: auto partitioning with optional swap, partition editor~~ (done)
- ~~smoke: `add` (replaces `install`) with the compile/install questions, `-c`, the
  build-tools prompt, the unsigned warning~~ (done); name-file lookup (local file first; done 2026-10-16: /etc/smoke/names, then cig's own `names`; the signed online list comes with `smoke sync`)
- ~~unbound recipe; DNS choice in the installer~~ (done 2026-10-06: DNS over TLS to Quad9 and
  Cloudflare by default, unbound as its own resolver, or DHCP DNS; servers in
  `/etc/unbound/unbound.conf.d/forward-tls.conf`)
- basic usability, all optional: sound (ALSA), ~~clipboard (wl-clipboard), screenshots
  (grim, slurp)~~ (done). No browser yet, so no full day of use (moved to Phase 6)
- install on the laptop (decided 2026-10-05, not the development PC); verify boot, WiFi,
  display, input, sound, suspend, poweroff

**Exit criteria:** cig installed from the ISO on the laptop, and the checks above work there
(a short session, not a full day: without a browser that is not possible, see Phase 6); an
installed system with dwl uses ≤ 100 MB RAM after boot (measured with `free -m`); the bugs
found are the input for 0.3.x.

Status (2026-11-03): every VM test of the ISO passes (CD, USB disk, compiled and generic
kernel installs). The laptop install waits for a web browser (Phase 6): without one a test on
real hardware says too little. Phase 4 and later work goes on meanwhile, tested in QEMU.

Status (2026-11-08, 0.3.0): installed from the ISO on the laptop (ASUS E210MA, eMMC):
kernel compiled for the machine, prebuilt packages, audit clean, boots on its own, dwl runs;
cig-check on the medium found WiFi, Bluetooth, display, touchpad, keyboard; 6 firmware files. Open for 0.3.x: 118 MB
RAM used with dwl + foot (over the 100 MB target), sound and suspend not yet tested there,
~~the WiFi password is asked twice and there is no list of networks to pick from~~ (0.3.1:
networks from a scan, hidden ones typed, the password once; WPA2 and WPA3).

### 0.3.x – GPU acceleration (after the first bare-metal install)

Mesa **without LLVM**: RADV (Vulkan, ACO shader compiler) for AMD, Zink for OpenGL on
top of Vulkan; wlroots renders through Vulkan. GPU drivers follow the detected hardware
(`lib/hardware.sh`). New recipes: Vulkan headers and loader, glslang, CMake, Python
mako/PyYAML (build-only). Tested on the PC's RX570 (the VM has no AMD GPU).
Optional in the installer; the RAM target must still hold.

Status (2026-10-06): the recipes are done (Mesa 26.2 with RADV and Zink, no LLVM, no
softpipe; Vulkan loader; glslang); wlroots gets its GLES2/Vulkan renderers when an AMD GPU
is detected, and everything else renders with pixman. Not yet tested on the RX570.

Status (2026-11-27, 0.4.1): Intel too (the laptop's GPU): Mesa builds Iris (OpenGL/GLES) and
ANV (Vulkan) when an Intel GPU is detected, still without LLVM on the installed system (Intel's
shader library is compiled at build time by mesa-clc, a build tool that needs LLVM; it is never
installed). Chromium ran on the laptop without GPU acceleration in 0.4.0 (Mesa had no Intel driver
then); a GPU test with 0.4.1's Mesa is still open.



### Phase 4 – Optional components ✅ done (0.4.0, 0.4.1)

- **package catalog** in the installer (a Packages screen: categories such as desktop,
  window managers, terminals, editors, development, network, sound; each package with its
  description, size and whether its upstream signs releases; sizes done 2026-11-03) and the same catalog in smoke (`smoke list -a`: sizes and the
  unsigned marker too, 2026-11-03)
  on installed systems. Categories come from the recipes. **Wayland only** (decided
  2026-10-05): sway, labwc, wayfire and friends instead of X11 window managers; X11 may come
  later as an optional recipe. First wave of easy recipes: sway, labwc, nano, vim, htop
  (done, plus tmux, tree, jq, rsync, strace, fastfetch, pixel; labwc 2026-10-16; clock, cig's
  own, 2026-11-17). The
  component list marks packages whose upstream signs nothing (done 2026-10-16).
  Second wave (decided 2026-11-12: terminal first, the desktop basics before a browser):
  swayidle, swaylock (setuid without PAM; drops root after reading the hash), yambar (+ libyaml),
  nnn (done 2026-11-12, run in a headless dwl session); then (2026-11-12, developer's choices):
  yambar ships cig's default bar (/etc/xdg/yambar, read when ~/.config has none: wifi,
  bluetooth and sound open their tools in foot, a caffeine toggle that holds swayidle's lock,
  battery, memory, clock), startdwl starts the bar, mako and swayidle when installed;
  mako (+ basu) and iwd optional, off: they need D-Bus (mako a session bus, which startdwl
  starts only with mako; iwd replaces wpa_supplicant's service); brightnessctl not setuid:
  rc.init makes the brightness files writable for video/input. Component sweep in QEMU
  (2026-11-12): all 43 optional components install one after another on the dev image,
  `smoke audit` clean; CLI tools run, chrony syncs, unbound resolves, curl fetches over TLS,
  sshd (new: an off-by-default service) answers, PipeWire + WirePlumber run, dwl, sway and
  labwc start headless with foot, the clipboard and screenshots. Not testable headless:
  wmenu and slurp (no keyboard/pointer there), sound and WiFi hardware. Then the browser
  (Chromium, optional, off by default: built 2026-11-16, Chromium 157, Wayland only, its sandbox
  works on musl; tested in a headless dwl session, not yet on the laptop) and the laptop install.
  Chromium rel 2 (libgcc linked statically: rel 1 needed gcc's libgcc_s, found by
  build-media's dependency check 2026-11-17): done 2026-11-25 by relinking only chrome and
  chrome_crashpad_handler in the rel 1 tree (minutes instead of a clean ~2-day build; the
  regenerated ninja files had changed every compile command only because the trial tree's
  compat header path differed); installer component again (desktop, off). A clean build from
  the recipe is still open. Later: a gcc-libs runtime package (libgcc_s, libstdc++) when more C++ programs
  need it (decided 2026-11-17; needs a takeover rule in smoke for systems that have gcc).
  After the 0.3.0 audit fixes (decided 2026-11-17): cava, the terminal audio visualizer
  (needs fftw and iniparser, both new recipes; upstream signs nothing, flagged like the others;
  done 2026-11-25: cava 1.0.0 with the PipeWire and ALSA inputs, so it pulls in PipeWire
  (developer's choice); installer component in "sound", off; built and installed with
  `smoke add -c` in a throwaway dev VM, audit clean, spectrum from a FIFO, PipeWire input
  connects; real sound only on hardware)

- components as recipes, offered in the installer:
  PipeWire (optional, off by default: done 2026-11-03, with WirePlumber and its PulseAudio
  server, no D-Bus; Bluetooth audio: `pipewire-bluetooth`, optional, with SBC, 2026-11-03), Bluetooth = BlueZ + D-Bus (optional, off by default: done
  2026-10-16), network time = chrony with NTS (on by default: done 2026-10-16),
  wmenu (default on, can be unchecked: done 2026-11-03, dwl's menu key runs it); ALSA moves to Phase 3
- ~~UEFI boot entries instead of only the fallback path~~ (done 2026-10-07: the installer writes
  the entry itself through efivarfs, no efibootmgr; the kernel stays at the fallback path)
- **libre-meter** in the installer, right before the final summary: how libre the
  installed system will be, and which software changes would make it more libre
  - assesses every part cig installs: packages (recipe `license=`), kernel and
    kernel config, and each firmware file (license from linux-firmware's `WHENCE`);
    states openly what lies outside cig (UEFI firmware, Intel ME / AMD PSP, device
    firmware already on the hardware, microcode inside the UEFI firmware)
  - suggests software changes first: a free alternative for a non-free package,
    free firmware where it exists for the device (e.g. open `ath9k_htc` firmware,
    a free driver instead of one that needs a blob), dropping firmware no device
    uses, a kernel config without blob-loading for a subsystem that doesn't need it;
    each with its cost (lost function, performance). Hardware changes come last,
    as information only
  - two scores: **libre overall** (share of free parts in what will be installed) and
    **libre vs. possible** (overall score compared with the best score this hardware
    can reach with free software), so a machine that cannot run without blobs is not
    judged against an ideal it cannot meet
  - nothing changes without the user choosing it; suggestions link to the screen
    (components, hardware) where they can be applied
  - needs `license=` in every recipe (done 2026-10-16: SPDX, also in .PKGINFO) and a list
    of free alternatives per non-free item
  - first version done 2026-11-03 (developer's choices: the FSF's list, items not bytes, the
    installer and `smoke libre`, the kernel not free while it loads blobs, a reviewed
    supplement for licenses SPDX does not flag). Firmware a driver names for other hardware
    generations (amdgpu names every GPU's) is left out: the installer keeps only the files the
    medium's kernel logged as loaded (826a1cf, tested with a fake log; QEMU emulates no device
    whose driver loads firmware, so a real test needs hardware). Still to come: more free
    alternatives (the list has only ath9k_htc's open firmware); no hardware advice (developer, 2026-11-25): the report names each driver
    without a free replacement ("no free drivers available for X", done)

**Exit criteria:** every component installs and works on the PC.

Status (2026-11-27, 0.4.1): the component sweep passes in QEMU (all optional components install
one after another, `smoke audit` clean; graphical ones run in a headless session), and the laptop
(ASUS E210MA) was installed from the 0.4.1 medium over WiFi with prebuilt packages: WiFi and
Chromium work, about 100 MB of RAM with dwl; `smoke audit` reported only dbus's launch helper
(unreadable to users, so a user's audit could not check it: since then the audit says so, and the
helper, unused on cig, is no longer installed). 0.4.1 made the medium a
**netinstall** medium: prebuilt packages come from cig's package pool (one index signed by a
release key, every file's SHA256 in it), sources from their upstreams, and the ISO shrank from
7.2 GiB to 3 GB (1.4 GB compressed). 0.4.1 is the first signed release (signed tag, signed SHA256SUMS,
`cig-release.tar.gz` for `smoke update`). Open from the laptop: the internal microphone (playback
not heard in the test), GPU acceleration with the new Intel driver, dead keys (no X11 Compose
data yet). Added since: rofi (with gdk-pixbuf, PNG only), a clean Chromium build from the recipe
(rel 3).

### Phase 5 – Security layers ✅ layers done (0.5.0); the rest moved to Phase 6

Each layer is optional in the installer.

| Layer | What it does |
|---|---|
| 1 – Only packaged programs run | executables only under `/usr/pkg`; `/home`, `/tmp`, `/var`, `/run`, `/dev/shm` mounted `noexec`; `vm.memfd_noexec=2` |
| 2 – Only listed software starts | services and session autostart only from the inventory; `smoke audit` at boot |
| 3 – Kernel-enforced allowlist | IMA appraisal: the kernel runs only files whose hashes smoke has signed |

Known limits, stated openly: interpreters can run scripts from writable places;
the inventory must be protected (read-only `/usr`, since 2027-01-02).

Status (2026-11-29): **Layer 1 done** (developer's decisions: on by default; `/var/cig` stays
executable, since compiling on the device runs the programs it builds there and only root writes
it). rc.init applies it when `/etc/cig/noexec` exists (the installer's Security section writes it):
`/home`, `/tmp`, `/run`, `/dev/shm`, `/var` noexec (bind-mounted onto themselves where they are no
mount point), `vm.memfd_noexec=2`. Tested in the dev VM: a copied binary in `/home`, `/var` or
`/run/user` is refused, also through `ld-musl`; `sh script` runs; `/var/cig` executes. Then a real
unattended install with it on (prebuilt, generic kernel): the installed system boots with the same
results, foot runs on dwl, `smoke audit` clean, 67 MB at the console. The module lock
after boot is an installer option too (off by default). smoke asks doas itself for the commands that
need root (developer, 2026-11-29).

**Layer 2 done** (developer's decisions: strict, with a question at boot; a failed boot audit only
warns). rc.init with `/etc/cig/listed-services`: `smoke services --boot` links into `/run/service`
(runsvdir's folder then) only services whose `/etc/sv` folder is a package's, unchanged; any
other one is asked about on the console (y this boot, a always: `/etc/cig/services.allow` with a
digest of the folder, no answer in 30 s: not started); smoke's changes start or stop package
services by themselves; `smoke audit` in the background at every boot, problems on the console
and at login. Session autostart is not checked: it is the user's own configuration, and with
Layer 1 it can only start installed programs. Tested on the installed VM target: package
services start, a service of our own is asked about (no answer: stopped; `a`: remembered and
started; changed afterwards: asked again), `smoke hooks` restarts a package service, the boot
audit reports changed package files. Then a fresh unattended install with both layers (Layer 2
by default): every service from a package, nothing asked, boot audit clean, 69 MB at the console;
a changed package file is reported at login.

**Layer 3 begun** (kernel side; developer, 2026-11-30: the owner's key signs the hashes). The
kernel has IMA appraisal built in, inert until a policy is loaded; the policy can be written once
and no boot parameter turns appraisal off. IMA trusts only keys the kernel build vouches for: with
`CIG_KERNEL_IMA_KEY=<public key>` the build signs a certificate for it with its throwaway
module-signing key (`/etc/keys/x509_ima.der`, loaded before init; no permanent CA exists). Tested
in the dev VM with a throwaway key: package files signed (1,168 files, 7 s), policy `appraise`
for every program start and every executable mapping (`appraise_type=imasig`), loaded by rc.init
before anything else runs; the system boots with every service, serial login, foot on dwl and
PipeWire work, 53 MB. Refused: an unsigned copy of a binary (also through `ld-musl`), a signed
script changed afterwards, a library loaded with `ctypes`, anything compiled after signing.
Decided 2026-12-02: **a device key** (developer). Each device makes its own key at install time,
protected by a passphrase; its kernel is compiled there with that key (`CIG_KERNEL_IMA_KEY`), so
Layer 3 needs the kernel compiled for the machine, not the generic one. **Builds** (my choice, as
asked): `/var/cig/build` becomes a filesystem of its own, root-only, `nosuid,nodev`, which the
policy exempts by its UUID (`dont_appraise fsuuid=`); smoke signs what it installs into
`/usr/pkg`. A build user instead would mean running cigbuild unprivileged first, a bigger change.
**Layer 3 done** (2026-12-03; developer: off by default, OpenSSL, the passphrase mode a choice,
builds on their own filesystem, then signed into /usr/pkg). Installer Security: Layer 3 with its
passphrase mode (every smoke change / once per boot, in root's kernel keyring / none); the install
makes the key (RSA-3072, AES-256 with the passphrase, `/etc/cig/ima/device.key`), compiles the
kernel with it, creates `/var/cig/build.img` (sparse ext4, mounted by rc.init after Layer 1's bind
mounts), writes the policy (`dont_appraise fsuuid=` of it, `appraise` for program starts and
executable mappings, `imasig`), signs everything (`smoke sign --all`) and turns signing on
(`/etc/cig/ima/active`). smoke (src/smoke/ima.c, libcrypto) signs package files before they are
linked and every real copy before it is in place. Tested on an installed VM target: policy loaded
at boot, unsigned copy refused, the same on the build filesystem runs, wrong passphrase refused,
`smoke sign` by the owner, an Alpine package imported and installed after boot (signed, runs),
once-per-boot mode, audit clean, 62 MB. A second install (no passphrase, Layer 1 off, build
tools): `tree` compiled on the machine (on the build filesystem), signed by smoke, runs; a kernel
update there (`cigbuild rebuild linux`, no key given) vouches for the same key (same key id),
and after the reboot the policy is loaded and the old signatures still hold.

**Packages from Alpine Linux** in the installer too (developer, 2026-12-02: "yes, marked"), and
search: `smoke search <word>` / `smoke list -a <word>` and the installer list Alpine's packages
after cig's own (`cigbuild alpine --index`).

**pledge and unveil** (2026-11-30, developer's request): `pledge` in cig-tools runs a program
under OpenBSD's promises (seccomp, with argument checks) and unveiled paths (Landlock, also
signal/abstract-socket scoping and the dns-only TCP port). Dynamic programs are narrowed by
`pledge.so` before `main()`. 42 tests pass with glibc and with musl/BusyBox/bash; the
differences from OpenBSD are in `docs/pledge.md`. Next: promises for cig's own services.
Attacked on purpose 2026-12-02 (host and dev VM): `stdio` alone could run new code through a
memfd mapped executable, and MPTCP sockets passed the TCP-port-53 rule of `dns`. Both fixed
(`PROT_EXEC` needs `prot_exec`, as on OpenBSD; `dns` sockets plain TCP/UDP), 47 tests. Landlock
limits found (documented): named unix sockets and chmod/chown are not confined by unveil;
`/proc/self/mem` writes need `CONFIG_PROC_MEM_FORCE_PTRACE` (linux rel 3, not built yet).
**cig's services under pledge** (2026-12-04, developer: Linux-only promises under OpenBSD's
names): `route` (netlink route sockets, interface ioctls that read), `wroute` (those that
change), `bpf` (packet sockets), `drm` (graphics ioctls), `vt` (Linux's own: VT/KD ioctls and
EVIOCREVOKE, for seatd); inotify in `stdio`/`rpath`. udhcpc (with its script), seatd and dbus
run under pledge and unveil (docs/pledge.md, "cig's services"); tested in the dev VM: a lease
with address, route and resolv.conf; dwl through seatd (card and input devices opened and
closed, the VT released); the system bus answers. 62 tests. Not yet: wpa_supplicant,
bluetoothd, iwd, chrony, unbound, sshd.
**Profiles, learning and `pledge -i`** (2026-12-04, developer: "every process under pledge, at
least non-root ones; pledge -i to see and manage them in a TUI"): `/etc/pledge/<name>` with a
link in `/etc/pledge/bin` (first in PATH) starts `/usr/bin/<name>` under the profile; `pledge -L`
learns the promises (seccomp user notification, unprivileged) and, as root with `-u <user>`, the
paths; `pledge -i` (ncurses, `/usr/lib/cig/pledge-ui`) lists processes with their seccomp state
and edits, toggles and learns profiles. Off by default, per program. Limits stated in
docs/pledge.md: a profile contains an attacked program but does not stop its user from running
`/usr/bin/<name>` directly, and a pledged program's children keep its promises. Tested in the
dev VM: curl learned as root for a user, then started through PATH: writing outside the
unveiled folders refused; the TUI turns profiles on and off, edits and learns them; read-only
for users.
**Every user program under pledge** (2026-12-04, developer: "every app launches with pledge if
possible", and learning must not run unrestricted): learning runs inside a ceiling (-p, -v;
default every promise, so ptrace, mounts, namespaces, ... are refused while learning too);
seccomp and Landlock calls always allowed (they only narrow), so profiles stack on a pledged
parent; `/etc/pledge/default` (cig-base, on) for every program a user starts by name or from
fuzzel/rofi (`pledge -a`), never for root, with skip lines for shells, terminals, compositors,
launchers, doas/su, cig's tools, debuggers and Chromium (no_new_privs: nothing under pledge
becomes root); `pledge -U` links every eligible /usr/bin program (not setuid/capabilities, not
BusyBox applets; at install and every boot). Unlisted ioctls fail with ENOTTY, io_uring_setup
with ENOSYS (probing programs go on). Filter rebuilt short (1,500 -> 470 instructions for the
default; start cost on cig's hardened JIT 14 ms -> 3.5 ms). Tested in the dev VM as a user: all
491 linked programs started (--version) without a kill; git, gcc (compile and link), python,
curl, xz, meson under the default. Next: filesystem isolation beyond Landlock (decision).

**Packages from Alpine Linux** (2026-11-30, developer's request): `cigbuild alpine <name>` checks
an Alpine package against Alpine's signed index (and its own signature and data hash), writes a
local recipe `alpine-<name>` (`$CIG_VAR/local/packages`, read by cigbuild and smoke after cig's
own) and builds it; `smoke add -p` installs it. Missing libraries come from Alpine too. Alpine's
binaries, not compiled on the device: stated in `docs/alpine.md`. No Alpine key is trusted until
the developer adds one to `keys/alpine/`. Since 2026-12-04 `smoke add <name>` (or `smoke install`)
does it all for a name cig has no recipe for, after a notice that the package is from Alpine's
pool and not independently verified.

**0.5.0 netinstall medium** (2026-12-03): built in the chroot (`cig-0.5.0.iso`, 3.6 GB) and
tested in QEMU: the live system at 58 MB; an unattended install (prebuilt from the pool, generic
kernel, Alpine's ncdu) in 1.5 minutes; the installed system boots, dwl starts after login on tty1,
tty2 stays a console, 67 MB with dwl, `smoke audit` clean, noexec, `hidepid=invisible`,
`memfd_noexec=2`, pledge and unveil work. (The 0.5.0 packages not yet in the pool were given to the
installer locally.) Found: every system without Layer 3 showed `integrity: Unable to open file:
/etc/keys/x509_ima.der` above the login; linux rel 4 leaves the certificate loading out of
kernels built without a device key. The medium rebuilt with it and the changed packages
published to the pool, the test again with every package from the pool: no `integrity` line on
the live or the installed system, linux 6.18.65.hardened1-4, 63 MB with dwl, audit clean.

Moved to Phase 6 (2026-12-24), not done yet:
- ~~read-only root filesystem~~ (written 2027-01-02, as a read-only `/usr`, on by default in the installer: programs,
  libraries and the inventory; `/etc` and `/var` have to stay writable. Only smoke writes there, in a mount
  namespace of its own)
- cig's own kernel base config: ~~replacing Alpine's~~ (0.7.0: frozen from it, without kexec, crash dumps,
  hibernation, kprobes and debugfs, and since 2026-12-25 without in-kernel file servers, InfiniBand, TV and
  radio receivers and eleven old or flash filesystems: 276 modules fewer). Reviewed group by group 2027-01-02:
  another 234 modules and 153 built-in options fewer (servers, clusters, tracing, security modules cig does not
  start), with the next kernel build; hardening options that cost speed are still to be decided. LoadPin (modules
  and firmware only from the system's own filesystem) is switched on since 2027-01-02, with the next kernel build; before, it
  was named in the kernel's list but not built in. SafeSetID is left out: it limits programs that may change their user
  without being root, and cig has none
- ~~module loading locked after boot as an installer option~~ (done, 0.5.0)
- ~~the install medium verified before it starts~~ (written 2027-01-02, in the next ISO): `src/medium` seals the ISO with a
  hash tree, and the kernel compares every block it reads from the medium with it (dm-verity). Tried with the sealed ISO
  of 0.7.0 as a CD and as a USB stick: it starts, another medium is refused, and one changed bit gives a read error

**Exit criteria:** each layer can be enabled at install time and is documented. Met with 0.5.0.

### Phase 6 – cig as a daily system – in progress (since 0.6.0)

- ~~read-only root~~, cig's own kernel base config, ~~a medium that verifies itself~~ (from Phase 5, see there)
- ~~smoke: conflicts found before anything changes, an interrupted update can be finished or undone~~
  (done: 0.7.0, see [`docs/dependencies.md`](docs/dependencies.md))
- ~~web browser as an optional component~~ (done: Chromium, 0.4.0; the notes from before: Firefox-class; needs Rust, LLVM/clang, Node.js
  to build, glibc compatibility would allow upstream binaries instead)
- **cig as a daily system:** used for a full day or more on the laptop (moved here from
  Phase 3 on 2026-10-16: without a browser it can't be used for more than a short session)
- hardened_malloc (2026-12-04: optional component `hardened-malloc`, on by default; musl's
  dynamic linker loads what `/etc/ld-musl-x86_64.preload` lists (cig's patch, like glibc's
  `/etc/ld.so.preload`), so every dynamically linked program uses it, setuid ones and services
  too; static programs keep musl's allocator. Upstream's light variant is preloaded (the default
  variant costs ~40 MB and ~70% build time), the default one installed beside it; source from
  the SSH-signed tag)
- sandboxing and privilege separation
- smoke over the network (see docs/smoke.md): `smoke sync` against a separate recipe
  repository, `gpgv` on the device (done 2026-10-07 for cigbuild: every signed source is
  checked on the device; ticked by default; unticking warns), optional signed
  prebuilt packages with reproducible builds, no mirrors
- smoke: `update`, name-file recipes and generated recipe drafts (done 2026-12-04: `smoke add
  <url>`, `cigbuild draft`), builds as an unprivileged
  user (done 2026-12-04: `_cigbuild`), recipe diffs on update (done 2026-12-04), on-device signature checks (gpgv: done; signed checksum
  files too since 2026-11-03; signed tags need git on the device and stay pinned; later
  minisign/signify: done 2026-12-04, checked with openssl; SSH-signed git tags: done 2026-12-04,
  checked on the host with ssh-keygen),
  ~~optional glibc compatibility for prebuilt upstream binaries~~ (decided 2026-12-04: none)
- ~~`sudo` compatibility command that calls doas~~ (done 2026-12-04: optional component
  `doas-sudo`; other sudo options stop with a message)
- ~~user power helper (poweroff/reboot without doas)~~ (done 2026-12-04: `nopass` doas rules for
  wheel; the wrappers call doas themselves, so a user types `poweroff`)
- Python removed from finished systems (build tool only) (2026-12-04: build-tools no longer
  pulls in Python and meson; recipes that need them name them in makedepends, and smoke add /
  update remove packages installed only to compile something afterwards, unless
  /etc/cig/keep-build-deps exists)

**0.7.0: Tor and I2P** (developer's request 2026-12-24; recipes and installer part written). Both optional,
never ticked by default, in a Privacy category of the installer's component screen, listed first in it.
- Tor 0.4.9.18: C; needs openssl, zlib and libevent, which cig has recipes for. Signed upstream: a signed
  checksum file (`sums=`). Alpine ships the same version on musl.
- I2P: i2pd 3.0.0.1, the C++ router (the original one needs Java). Its git tag is signed (`tag=`). Needs
  gcc-libs, openssl, zlib and, to compile, Boost (program_options only, linked in: no installed system
  carries Boost; no signature found on its release page). Built without miniupnpc (it opens ports on the
  home router) and without the torrent client.
- Memory, Alpine's builds in the dev VM without a network (Tor 0.4.9.18, i2pd 2.60.0): 46 MB and 15 MB
  resident. Connected, both use more: not measured.
- What the descriptions have to say: neither makes the whole system anonymous, only programs that are
  told to use its proxy; Tor reaches normal websites and onion services, I2P is mainly a network of its
  own; a network's operator can see that they are used; i2pd passes on other people's traffic by default.
- The Privacy category also has unbound, torsocks and wireguard-tools (upstream's wg-quick with iproute2, nftables,
  openresolv, for Mullvad's, Proton's or an own server's file), and from Alpine, labelled so: KeePassXC,
  Thunderbird, LibreWolf, with their libraries apart from cig's in `/usr/lib/alpine` (decided 2026-12-24; nothing ticked by default except unbound).
  GNOME's image loaders run shut in without user namespaces (2026-12-25, `src/pledge/glycin.c`: Landlock, no sockets, glycin's own filter).
- Decided (2026-12-24): both in 0.7.0, Boost comes in as a library for i2pd, flagged in `docs/sources.md`. The
  installer asks whether a ticked one starts at every boot. unbound moves into Privacy too, with other
  privacy tools; packages from Alpine carry a small "alpine" label wherever the installer lists them.
- Maintenance: Tor has frequent security releases, so its recipe has to follow within days.

**0.7.0: WiFi after the installation** (issue #4)
- `wpa_cli`, upstream's own program, which is installed with WiFi anyway; the steps are in the README. A menu of cig's
  own (`cig-wifi`) was built and taken out again before its release (decided 2026-12-26: fewer `cig-` commands).
- The steps are tested against simulated access points (mac80211_hwsim and hostapd): WPA2, WPA3, open and hidden
  networks, a wrong password, switching, after a restart. Not yet on real hardware.

**0.7.0: Flatpak and Flathub as an option** (a user's wish; developer, 2026-12-26; `packages/flatpak`,
[`docs/flatpak.md`](docs/flatpak.md)): Alpine's build, under pledge (promise `sandbox`), user namespaces only where it is
installed. `packages/flatpak-portals`, separate: file dialogs, links and screen sharing (asked each time) without setuid
root. Open: a real call, Plasma's own portals.

**0.7.0: Hyprland as an option** (developer, 2026-12-26; `packages/hyprland`, [`docs/hyprland.md`](docs/hyprland.md))
- Alpine's build with Alpine's Mesa, apart from cig's files; its own default settings with cig's terminal and launcher.
  Open: a real graphics card (tried in a VM, which draws in software).

**0.7.0: Alacritty next to kitty** (developer, 2026-12-26; `packages/alacritty`)
- Both optional, foot stays the default. They draw with the graphics card, for which cig's Mesa has AMD's and Intel's
  drivers only: the installer says so. Open: a real graphics card.

**0.7.0: KDE Plasma as an option** (developer, 2026-12-25/26; `packages/plasma`, `packages/elogind`,
`alpine-sets`, [`docs/plasma.md`](docs/plasma.md))
- Alpine's build, apart from cig's files; elogind built by cig; PAM, polkit and SDDM only with Plasma.
- Tested in a VM: login, logout, lock screen (wrong and right password), shutdown, cold boot,
  the restored session; installed alone from the ISO (2026-12-27), four hard restarts. Not yet: a real graphics card, a laptop
  (brightness keys, battery, suspend), sway and labwc started from SDDM.

**0.7.0: GNOME as an option** (developer, 2026-12-26/27; `packages/gnome`, `packages/desktop-services`,
[`docs/gnome.md`](docs/gnome.md))
- Alpine's build with GDM and NetworkManager; no location service, online accounts or file index.
- Tested in a VM: login, lock screen (wrong and right password), logout, sound, network, screen recording, sharing the
  screen with a Flatpak app (asked each time), Plasma from GDM; installed alone from the ISO (2026-12-27), four hard restarts;
  suspend. Not yet: WiFi, a real graphics card, a laptop (battery, brightness, suspend).

**0.7.0: the installer forgives accidents** (developer's request 2026-12-24; built, `src/installer/skipped.c`,
tested in VMs: `screens.py`, `live.py`)
- Leaving an important step unfinished asks once: what was skipped, what follows from it,
  `[ Go back ] [ Continue anyway ]`. Going back keeps everything entered.
- Three kinds of steps: required (disk, user and password, time zone: they cannot be skipped; developer 2026-12-27),
  important (asked about once; decided 2026-12-24: no WiFi network on a computer with a WiFi card and no
  cable, firmware of a detected device unticked, no desktop chosen, a section left with Esc),
  optional (never asked about: Alpine packages, libre-meter, the build choices).
- The confirmation before installing lists what was skipped or is incomplete, with its consequence.
- The component screen chooses what a component needs along with it (`[+]`, with the reason), including the question or
  warning that belongs to it: Flatpak's with flatpak-portals, Tor's start at boot with torsocks (developer 2026-12-27).
- The last screen names the packages whose setup failed and the command to run it again (2026-12-25; before, only the log did).
- In the code: one table of checks (section, whether it applies on this computer, whether
  it is done, the text), used by the walk through the sections, the main menu and the last confirmation; one
  "continue anyway" mark per check in `struct state`, cleared when the step is done after all.
  An answers file asks nothing: the same checks are printed as notes.

**0.7.0: next to Windows and other systems** (developer's request 2026-12-26; built, `src/installer/diskui.c`, `disk.c`,
`osprobe.c`, [`docs/dual-boot.md`](docs/dual-boot.md))
- Erase, alongside (existing free space), existing partitions, by hand. sfdisk stays the tool: it can check a
  table without writing it, and writes the whole table in one step.
- cig gets an ESP of its own next to others, so their boot files are never touched.
- The menu is Limine (developer's choice 2026-12-26: a real boot manager, not a command of cig's), only where another
  system stays; `smoke` finds the systems, at the install and with every new kernel. The kernel stays `BOOTX64.EFI`.
- Not in 0.7.0, a milestone of its own: **making partitions smaller** from the installer. Each filesystem needs its own
  tool (NTFS: ntfsresize, ext4: resize2fs, Btrfs; XFS cannot shrink), a check before, and a way through a power
  failure in the middle; BitLocker and LUKS cannot be done from outside. Until then the other system does it.

**Before 0.7.0 is released** (released 2026-12-31; settled 2027-01-02)
- [x] every package at its newest version: all on 2026-12-28. By hand, the script cannot: go, rust, libisofs, xorriso, torsocks
- [x] Python 3.14 (developer 2026-12-27): 3.13 is the last series with GPG-signed releases, but gets its fixes later, and Python is no
  longer only a build tool: kitty runs on it. Listed as unsigned
- [x] the pool's index: a warning when it was signed more than 60 days ago; publish-packages.sh signs it again on every run
- [x] the power button (developer 2026-12-27). It did nothing anywhere: the kernel had two drivers for it and the wrong one won, elogind
  waited for udev's tags, and elogind 255 refused GNOME 50's suspend. BusyBox' acpid shuts down where no desktop decides. Tested: text
  login, dwl, Plasma (login screen and session), GNOME (suspends at the login screen, in the session and from its menu; wakes up
  locked, network and sound are there). With the new kernel
  (2026-12-29): text login, dwl, GNOME and Plasma, the last two asleep and back, locked
- [x] fuzzing (2026-12-28): ten targets, an hour or more each, 376 million runs. One bug: the time zone search read one byte
  past the list of countries (harmless with the real list; fixed, and that target ran another hour on the fixed code: nothing)
- [x] cig's own programs under AddressSanitizer (2026-12-28): smoke's suites for dependencies, Alpine's programs, going back and
  boxes, pledge's for boxes, and every input the fuzzer kept (`test/fuzz/run.sh asan`): no error besides that one. shellcheck
  over the scripts: under pipefail a long output of gpg or a list could turn a match into none (`cigbuild pin`,
  publish-packages.sh; fixed, two tests), the other warnings read one by one, none a fault
- [x] a final ISO, with the live system chosen by the recipes. All of the installer's tests ran on the ISO before it
  (2026-12-31: 209 cases of its screens, 24 installs); the released one was installed once from the real package pool
- [x] dwl, GNOME and Plasma each installed alone from an ISO (2026-12-31); the update from 0.6.1 (2026-12-28 and 29)
- [ ] real hardware: one laptop so far (dwl, then Plasma; WiFi works, sound does not). A graphics card, battery, brightness,
  suspend and a Flatpak call with microphone are open: Phase 6
- [x] the code review (bugs, security, scripts that can go, speed): [`docs/security-review-0.7.0.md`](docs/security-review-0.7.0.md)

### Phase 7 – Code quality – begun

After everything is running:

- run packages and cig's own tools under sanitizers (AddressSanitizer,
  UndefinedBehaviorSanitizer, LeakSanitizer) in a separate test build
- compile with strict warning flags (`-Wall -Wextra`, selected `-Werror`) and fix or
  document what they find
- additional hardening flags where they don't break software
  (`-fstack-clash-protection`, `-fcf-protection`, `-ftrivial-auto-var-init=zero`)
- static analysis of cig's own code (shellcheck for the scripts)
- memory leak and fuzz testing of the parts exposed to input (network, file parsers): `test/fuzz`, since 2026-12-27 ten
  targets for everything the installer, smoke and pledge read from outside; GCC's analyzer over all C code: 16 reports, read
  one by one, none a fault

**Exit criteria:** every package has a recorded sanitizer/strict-flags result.

### Phase 8 – NVIDIA graphics – written, needs testers (0.8.0)

Decided 2027-01-02: cig draws on NVIDIA cards too, with Mesa's own driver. Until then such a computer starts, and dwl and sway are
drawn by the processor; kitty, Alacritty, SwayFX and the desktops that need a graphics card do not work there.

- The driver is **NVK** (Vulkan) with Zink on top (OpenGL), on the kernel's `nouveau`. Mesa supports GeForce 600 and newer; from
  GeForce 16 and RTX 20 on, NVK with Zink is its default for OpenGL.
- Not NVIDIA's own driver (proprietary, made for glibc), and not nvdriver (looked at 2027-01-02: it replaces only the kernel's
  half and needs NVIDIA's proprietary libraries to draw; its authors say it is not for daily use yet).
- [x] Mesa: NVK where `has_gpu nvidia` (and in the prebuilt packages). Its shader compiler is written in Rust: new are six small
  crates, pinned like rust-bindgen's, and `cbindgen` (a build tool, 72 crates). Only to build Mesa: nothing of it is installed on a system
- [x] `nouveau` in the kernel: a module of cig's configuration, with what NVK asks for; from GeForce 16 on with NVIDIA's GSP firmware
- [x] firmware: GeForce 16 and RTX need that GSP firmware (not free: 29 MB for the first two generations, 64 MB for later ones, from
  linux-firmware). Nothing to write: found by driver like all firmware, shown by the libre-meter, and it can be left out
- [x] older cards (GeForce 8 to GTX 10): Mesa gives them OpenGL only through nouveau's own driver, so that one is built too. GTX 900 and
  GTX 10 stay slow with it: NVIDIA lets nobody else's driver raise their clock
- [x] wlroots draws with them, and the notices of kitty, Alacritty and SwayFX say so
- [x] tried without a card (2027-01-02): Mesa's own stand-in for the kernel's side answers as twelve cards did, from GeForce GT 240 to
  RTX 5080. Vulkan and OpenGL (GTX 480 and older: OpenGL alone) start, and compile and link shaders, on every one; nothing is drawn that way
- [ ] tested on real cards, one old and one of the RTX series, before it is called supported: the developer has none, so testers are needed

**Exit criteria:** dwl, GNOME and Plasma start on an NVIDIA card with the graphics card doing the drawing.

## Housekeeping (whenever convenient)

- ~~a PID 1 of cig's own~~ (written 2027-01-02: `src/sinit`, in place of suckless sinit, whose source had no signature)
- rewrite the bootstrap scripts as part of the install media build (2027-01-02: what they shared is in one
  file, and the base system is made by the packages' own recipes; they still build from a host, not from the medium)
- git: stay on 2.x (`NO_RUST=1`) while it is maintained; Rust only once 2.x is no longer maintained
