# Packages from Alpine Linux

cig compiles its packages on the device from recipes. For a program that has no cig recipe yet,
`smoke add` takes Alpine Linux's build of it. Alpine also builds for musl, so its x86_64
programs run on cig: musl's loader treats Alpine's `libc.musl-x86_64.so.1` as itself.

```
smoke add jq                       # (or smoke install jq) no cig recipe: Alpine's jq, as alpine-jq
smoke remove alpine-jq             # removes it
```

smoke shows a notice before it asks, so an Alpine package is never installed by mistake:

```
[===================================================================================]
[NOTICE: this package is from alpine's pool, it has not been independently verified.]
[===================================================================================]
```

Behind it, `cigbuild alpine jq` checks the package, writes a local recipe and builds the cig
package; smoke then installs it. `cigbuild alpine` can still be run alone (it builds, nothing is
installed). `smoke add alpine-jq` installs one already imported, `-c` refuses (there is nothing
to compile), `-y` skips the question but not the notice.

**These are Alpine's binaries, not compiled on the device.** This is the one place cig accepts
that. Alpine's signing key vouches for them, not a source signature checked on the device.
smoke shows them as `alpine-<name>`, so they are never mistaken for cig's own packages.

Finding a package: `cigbuild alpine --index` fetches and checks Alpine's indexes (about 22,000
packages in `community`, 6,000 in `main`). `smoke search <word>` then lists Alpine's matches
after cig's own. Names cig has a recipe for, and Alpine's parts of packages (`-doc`, `-dev`,
completions, …), are left out.

## In the installer

They are on the **Components** page, below cig's own packages and a wide line "ALPINE PACKAGES BELOW" (Tab
goes there): well-known programs by category (`alpine-popular`), none ticked by default. "SHOW ALL"
fetches and checks Alpine's index and adds everything else; it is not fetched by itself, because
Alpine's server then sees the internet address. `/` searches both parts. What is ticked is imported
with `cigbuild alpine` and installed after cig's own packages, for the new system: its libraries
decide what else comes from Alpine, and the local recipes stay in its `/var/cig/local/packages`. One
that fails is skipped and named at the end, like a component. Answers file: `alpine = jq htop`.
Needs Alpine's key on the medium and a network connection during the install.

## What is checked

Everything is checked on the device before it is used:

1. **The index.** `APKINDEX.tar.gz` of the repository (`main`, then `community`), fetched over
   HTTPS from `dl-cdn.alpinelinux.org`. Its RSA signature is checked with a key in `keys/alpine/`.
   cig trusts no Alpine key by itself (see below).
2. **The package.**
   - Its control part must have the SHA-1 the signed index lists (`C:`).
   - The package's own signature is checked with the same keys.
   - Its data part must have the SHA-256 the control part lists (`datahash`).
3. **The local recipe** `$CIG_VAR/local/packages/alpine-<name>/recipe` pins the whole `.apk`'s
   SHA-256. cigbuild downloads and checks it like any source, then unpacks it with the same checks
   again (`alpine_unpack` in `lib/alpine.sh`). It builds a normal cig package from it: merged
   `/usr`, no documentation, `.FILES`, checksums. smoke installs, audits and removes it.

Any mismatch stops with a message, and a package that fails is deleted.

## Dependencies

| Alpine's dependency | What is done |
|---|---|
| `so:libc.musl-*` | cig's `musl` |
| `so:<library>` the system has in `/usr/lib` | the cig package that owns it |
| `so:<library>` the system lacks | Alpine's package that provides it, imported too |
| `cmd:<command>` the system lacks | the same |
| a package name with a cig recipe | cig's package |
| any other package name | Alpine's, imported too |
| a name another package provides (`pkgconfig`: `pkgconf`) | that package |
| `ncurses-terminfo` | cig's `ncurses`, which has the same files |
| `pc:…` | ignored (only for building) |

## Desktop programs are kept apart

A package with a menu entry that is not for a terminal is a desktop program, and so is one without any menu
entry that is built on GTK or Qt (bars, notification centres, menus: waybar, swaync, wofi) or draws with OpenGL
itself (wallpapers: mpvpaper, wpaperd). cig builds the big
desktop libraries (Mesa, cairo, libdrm, ...) with fewer options than Alpine, so such a program does
not work with cig's. It gets all its libraries from Alpine, in a folder of its own:

- Everything it needs is imported as `alpine-app-<name>` and lies in `/usr/lib/alpine`; several
  programs share it. KeePassXC, Thunderbird and LibreWolf together take about 1.1 GB.
  Only musl is cig's.
- The programs in there start with `/lib/alpine/lib/ld.so`: cig's musl under another name, which
  makes musl read the library list `/usr/lib/alpine/etc/ld-musl-x86_64.path`. cig's own programs
  never see these libraries, not even when one of Alpine's programs starts them.
- For that, two things in Alpine's binaries are changed after all checks, when the package is made
  (`src/smoke/apart.c`): the loader's path, and `/usr` becomes `/lib` in `/usr/lib/`,
  `/usr/libexec/` and, where the package itself brings that folder, `/usr/share/<name>`. `/usr/lib/lib`,
  `/usr/lib/libexec` and `/usr/lib/share` are links into `/usr/lib/alpine`. Fonts, time zones and the like
  stay the system's.
- `/usr/bin/<program>` is a small script that sets where GTK, Qt and ICU find their data.
- GTK's settings and the list of file types are compiled into `/var/lib/alpine-apps` at the
  installation, by Alpine's tools running as the build user.
- **LibreWolf, Firefox and Firefox ESR run without hardened_malloc**: they crash with it at the start. They use
  Alpine's own musl, which does not load it. No other program is excepted (`ALPINE_NO_HARDENED_MALLOC` in
  `lib/alpine.sh`); the image loaders below are.
- **Images** (icons, previews, image viewers) in GNOME's and other GTK programs are decoded by glycin, each
  in a small process of its own. glycin starts it with bubblewrap, which needs user namespaces, and cig's
  kernel refuses those: a file dialog ended LibreWolf. `/usr/lib/cig/glycin/bwrap`
  (`src/pledge/glycin.c`) takes bubblewrap's place for these loaders and for file managers' previews, and for
  nothing else. The loader
  can read `/usr` and what else glycin names, and nothing in the home folder; it has no sockets, cannot
  signal other programs, and glycin's own system call filter and memory limit stay as they are.
  That limit is below what hardened_malloc reserves at the start, so the loaders run without it.
  Weaker than bubblewrap in two points: the loader can find out that a file outside exists (not read
  it), and it sees the same process numbers as everyone else (but not `/proc`).
- Packages that need each other (Qt 6 has two) are taken apart: inside such a circle none names another,
  the program names them all.
- Not from Alpine's own dependencies, but added: GTK's icons (`adwaita-icon-theme`), the image loaders for
  HEIC and JPEG XL, the program that makes previews for file managers, and for KDE's previews Qt's plugins for
  webp, tiff, avif, HEIC and JPEG XL.
- The program's own settings in `/etc` lie there as usual; those of its libraries in `/usr/lib/alpine/etc`.
- Many of them use a D-Bus session: KDE's Koko does not start without one, and in Dolphin a file moved to the
  trash stays on the screen. Alpine's D-Bus comes along with such a program, and the desktop then starts it at
  the next login, so log out and in once. cig's own `dbus` is used instead when it is installed.
- **They run in a box** ([box.md](box.md)): each has a home folder of its own and does not see your files, except
  `~/Shared` and what you open with it. File managers and terminals have none.
- **Chromium has no box**: it sees your home folder. It shuts its pages in itself, and for that needs a small helper
  that is setuid root (`chrome-sandbox`, Alpine's build, the only such file from Alpine): cig's kernel gives users no
  namespaces, and under `pledge` the helper would gain nothing. Firefox runs in its box and needs no setuid program.
- **Waydroid (Android's programs) does not work**: cig's kernel has no Binder, and there are no container services.
- **Programs that show pages with WebKit or Qt WebEngine do not work** (tried 2026-12-31: GNOME Web/Epiphany,
  Foliate as soon as a book is opened, Falkon, qutebrowser). WebKit insists on bubblewrap, Qt WebEngine's sandbox
  on namespaces of its own: both need user namespaces, which `pledge` refuses. Firefox, Thunderbird and
  LibreWolf do without them.
- **Whole desktops** are more than one program and have packages of their own: `smoke add plasma` ([plasma.md](plasma.md)),
  `smoke add gnome` ([gnome.md](gnome.md)), `smoke add hyprland` ([hyprland.md](hyprland.md)). Other shells and
  panels that need logind or D-Bus's system bus do not start.
- `smoke update` updates the programs and their libraries together with cig's packages, `smoke update
  --check` lists them. A program that Alpine no longer has stays as it is, and smoke says so.

`src/smoke/test/apart.sh` tests this.

Alpine's install scripts (`.pre-install`, `.post-install`, …) are **not run**. cigbuild names
them, so you can see what a package expected: usually a system user, sometimes a cache to build.

Local recipes never replace cig's own: a recipe in `packages/` wins. smoke and cigbuild look in
`$CIG_VAR/local/packages` only for names cig has no recipe for.

## Trusting Alpine's keys (developer / owner)

cig trusts the keys in `keys/alpine/`, and only those. Trusted since 2026-12-03 (the developer
checked it): `alpine-devel@lists.alpinelinux.org-6165ee59.rsa.pub`, the key of Alpine 3.24's
index (file sha256 `207e4696d3c05f7cb05966aee557307151f1f00217af4143c1bcaf33b8df733f`, key in
DER form sha256 `8a70fc55f1a6fb2a392ad5a3e71aff82a637b2b33659c046f6b6a909bb5d1ab7`). Without a
key there, `cigbuild alpine` refuses every package. When a newer Alpine signs with another key,
the index names it. To add one:

1. Download it from Alpine's own site, `https://alpinelinux.org/keys/<name>`.
2. Compare it with the copy in Alpine's `alpine-keys` package in aports
   (`gitlab.alpinelinux.org/alpine/aports`, `main/alpine-keys/`), and with an older Alpine
   system's `/etc/apk/keys/` if you have one.
3. Copy it to `keys/alpine/<name>` and commit it.


## Settings

| Variable | Default |
|---|---|
| `CIG_ALPINE_BRANCH` | `v3.24` |
| `CIG_ALPINE_REPOS` | `main community` |
| `CIG_ALPINE_MIRROR` | `https://dl-cdn.alpinelinux.org/alpine` (a host in `lib/hosts`) |
| `CIG_ALPINE_KEYS` | `keys/alpine` in cig's tools |

A newer Alpine version of a package: run `smoke add <name>` (or `cigbuild alpine <name>`) again.

## Limits

- x86_64 and `noarch` packages only.
- Alpine's libraries can clash with cig's: two packages may not ship the same file. If cig has
  the library, cig's is used; if it comes later than Alpine's (Python needs cig's `xz`, ffmpeg
  had brought `alpine-xz-libs`), it takes its place, and what needed Alpine's needs cig's from then
  on. Only if cig's has all of its files and is not older. Desktop
  programs cannot clash: they are kept apart.
- Alpine builds with its own options: none of cig's (no LLVM in Mesa, curl HTTP(S) only, …).
- A few programs behave differently with musl or without systemd, in Alpine as in cig: waybar's `"interval": "once"` keeps a
  whole CPU core busy (`"interval": 3600` does not), Plasma's System Monitor has no list of applications and says that
  sensors are missing.
- Layer 3 (when it signs files) will treat these like any other package files.
- Needs `openssl` (installed with `curl`).

Tested 2026-11-30 in the dev VM: `jq` from Alpine 3.24, with `oniguruma` imported for its
library. Both checked, built and installed, jq runs, the audit is clean. Both were then removed
(`smoke remove`, `smoke autoremove`).
