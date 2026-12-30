# smoke – design

smoke is cig's package manager: Obtainium for Linux, with hardening.
Software comes from its upstream source (GitHub, Codeberg, project sites),
not from a central repository. smoke verifies what it can, builds on the
device by default, records everything in one readable inventory, and checks
the system against it.

Status markers: **(done)** works today, **(planned)** designed, not built yet.

## Principles

- **No central repository.** Every package comes from its upstream.
- **Verify on the device, trust as little as possible.** Signatures and
  checksums are checked on the machine that installs; the cig developer is
  not a trusted party for anything that can be verified.
- **Security-oriented, not opinionated.** Secure defaults; the user can
  change every one of them.
- **Auditable.** One inventory says what is installed and why.

## Commands

```
smoke add <name|url>...       add and install                          (done for cig's recipes;
                                                                       names/links planned)
smoke add -c <name|url>...    compile on this device without asking    (done)
smoke add -p <name|url>...    use a prebuilt package without asking    (done)
smoke add -y ...              no questions (scripts, the installer)    (done)
smoke remove <pkg>...         remove, and its orphaned dependencies    (done)
                              (musl, busybox, linux, ...: only with --essential)
smoke update [<pkg>...]       fetch cig's newest update (signed),       (done; applying
                              rebuild what its recipes changed, report   upstream releases on
                              new upstream releases (--check: report;    the device: planned)
                              -l: installed recipes only, no download)
smoke rollback                undo the last update as a whole (off by default)
smoke list [-a [<word>]]      packages, reason, who needs them          (done)
smoke search <word>           cig's recipes and Alpine's packages       (done)
                              (-a: every recipe by category, with its size and
                              whether its upstream signs; <word> searches)
smoke why <pkg>               why a package is installed                (done)
smoke files <pkg>             files of a package                        (done)
smoke mark <reason> <pkg>     explicit | dependency | build             (done)
smoke autoremove              remove every orphaned dependency,        (done)
                              and build tools a failed add left
smoke audit [--quick]         check the system against the inventory    (done; --quick
                              skips checksums and unlisted package files)
smoke seal                    accept an inventory changed outside smoke (done; shows
                              the change, asks)
smoke hooks <pkg>... | --all  run a package's setup again               (done)
smoke libre                   how much of the system is free software   (done; see README,
                              (FSF's definition), with suggestions        "Libre-meter")
smoke sign --all | <file>...  Layer 3: sign files for the kernel        (done)
smoke boot-menu               the systems of this computer, found again,  (done; package limine,
                              and the menu at its start written          docs/dual-boot.md)
smoke box                     which of Alpine's desktop programs run in  (done; see box.md)
                              a box; on|off <program>, share|unshare
                              <program> <path> change that
smoke services                which enabled services a package made;    (done; see "Layer 2"
                              with Layer 2 on, starts those and asks      below)
                              about the others
```

Recipes: cig's own (`packages/` in cig's tools), then local ones in `$CIG_VAR/local/packages`,
which `smoke add <name>` (through `cigbuild alpine <name>`) writes for Alpine's packages (`alpine-<name>`, `docs/alpine.md`).
cig's recipe wins when both have the name.

Adding an app *is* installing it: `smoke install <pkg>` is only another name for `smoke add`.
A name with no cig recipe and no entry in the name file is looked up in Alpine Linux's pool
(`docs/alpine.md`): smoke shows a notice that it is not independently verified, then asks.

### `smoke add foo`

1. **Resolve** `foo`: a full link is used as-is; a name is looked up in the
   name file (below).
2. **Compile on device?** `[Y/n]` – skipped (yes) with `-c`.
   - yes: every missing dependency is compiled too (prebuilt packages are used only for
     prebuilt installs). If build tools are missing, smoke asks whether to install them
     first (prebuilt: nothing could compile them).
   - `-p`: the prebuilt package from cig's package pool (below), checked against the pool's
     signed index.
   - no: use a prebuilt release from upstream (must run on musl; glibc
     compatibility is planned as an option).
3. **Show** source link, version, signature status, and the recipe if it was
   generated or changed.
   - not signed → `warning: <foo> is not signed by its upstream`
   - key differs from the one seen before → loud warning, default answer *no*
4. **Install package?** `[y/N]`
5. Build (if compiling), install, record in the inventory, run the package's setup.

## The name file

Maps plain words to official links – "DNS for packages".

```
# name        link                                                      key fingerprint
example       https://codeberg.org/someone/example                      <40-hex-digit fingerprint of the upstream signing key>
foot          https://codeberg.org/dnkl/foot                            -
dwl           https://codeberg.org/dwl/dwl                              -
```

- `-` = upstream doesn't sign; smoke warns on install.
- An entry may point to a reviewed recipe (see "Recipes").
- **Local file:** `/etc/smoke/names`, the user's own entries and overrides;
  checked first, not signed (the user trusts themselves). (done)
- **cig's file:** `/usr/share/cig/names` (`names` in the repository), shipped with the
  recipes in cig-tools and trusted like them; for now only words for what cig itself
  needs, each pointing at a recipe (`doas` -> `opendoas`). (done)
- **Online list** (planned): every package, signed by the cig project
  key (`names.sig`, arriving with the release archive `smoke update` verifies); smoke refuses it when the signature doesn't match.
- A word that names a recipe is used as it is; a target is always a recipe or a link,
  never another word. A link is drafted into a recipe (see "Recipes"), unless a cig recipe
  builds from that repository.

The project key is the one point of trust in the cig developer. It only maps
names to links; every link and key is shown before installing and can be
overridden locally.

## Trust model

| Check | How |
|---|---|
| Source integrity | SHA256 pinned in the recipe; mismatch = abort, file deleted (done) |
| Upstream signature | verified on the device with `gpgv`: detached signatures and signed checksum files (signed tags through the pin checked on the host); minisign and signify signatures with openssl (since 2026-12-04) |
| Which key is valid | the fingerprint from the name file; the key itself may come from anywhere (keyserver, project site) – only a key with that fingerprint is accepted |
| Apps added by link | key remembered on first install (trust on first use); a later change is a loud warning |
| Unsigned upstream | allowed, with a warning on every install |
| Name file | signed by the cig project key |
| cig itself | git tags signed by the cig project key |

## Recipes

How to build a package (format: see `README.md`, "Recipe format").
Where a recipe comes from, in order:

1. **cig's recipe** – reviewed, in cig's release. `smoke add <url>` of a repository a cig recipe
   builds from (its `source=` or `upstream=`) uses that recipe. (done)
2. **Local recipe** – in `$CIG_VAR/local/packages`: written by the user, by `cigbuild alpine`,
   or a draft (below); used for names cig has no recipe for. (done)
3. **Generated draft** (done 2026-12-04) – `smoke add <url>` of a forge repository (GitHub,
   Codeberg, GitLab, sourcehut), or a name-file word that names one: `cigbuild draft`
   (lib/draft.sh) takes the newest stable tag's archive, reads its build files without
   unpacking it, and writes a local recipe marked as not reviewed. smoke shows it, then asks
   like any `add`; it is always compiled here.
   - `meson.build` → meson, `CMakeLists.txt` → CMake, `configure` → autotools (only
     `configure.ac`: autoreconf first), `Cargo.toml` → Rust, `go.mod` → Go, `Makefile` → make
   - dependencies from meson's `dependency()` (optional ones when this system has them),
     CMake's `pkg_check_modules` and autoconf's `PKG_CHECK_MODULES` (pkg-config names → the
     installed package with that `.pc` file, or a recipe named like it); `find_package` and
     anything unresolved stop with a clear message instead of a guess. systemd, logind and
     X11 are left out with a warning: cig has none of them
   - the license is guessed from the license files (SPDX, `-only` forms: check)
   - a forge's archive has no signature: the source is trusted on first use (its sha256 is
     kept, a later change is refused)

cig's own system packages are recipes in the cig repository.

## Builds

- **As an unprivileged build user** (done 2026-12-04): root fetches and checks the sources and
  installs what a build needs; the build itself (unpack, compile, install into the package
  folder, tidy it) runs as `_cigbuild` (cig-base makes it): its own uid and group, no other
  groups, `no_new_privs`, its own empty `$WORK`. A build script cannot write the system, read
  root's files or keep running: everything left as `_cigbuild` afterwards is killed. Then root
  makes every file root's, removes write access for others and every setuid/setgid bit (a
  package's setup sets one where meant, like doas), and packs it. `CIG_BUILD_USER=root` builds as
  root; without the user (an older cig-base) or with an older smoke, cigbuild builds as root
  and says so. Only installing needs root.
- Build tools (gcc, make, meson, Python, …) are **not installed by default**;
  the first compile asks for them.
- On upgrade, a recipe that changed is **shown as a diff** before building (done 2026-12-04:
  every package keeps the recipe folder it was built from, recipe and `files/`, in
  `.meta/RECIPE`; `smoke update` and `--check` show `diff -ruN` against the new one; builds from
  before fall back to the installed cig-tools' recipes).

## Updates

- **Plan first:** what an add, remove or update does is worked out, shown and checked before the first
  change; a circle, a missing recipe or a prebuilt package that cannot be had leaves the system as it was
  (`docs/dependencies.md`: cases, tests, limits). (done, 0.6.1)
- **Apps:** `smoke update` rebuilds every package whose recipe is newer than the
  installed build (version or rel), dependencies first, through the same questions as
  `add`, and lists newer upstream releases (`cigbuild latest`: git tags, download pages,
  PyPI; `track=` keeps a recipe in its series). It ends with audit's library check: a
  package that was not rebuilt but needs a library version the update replaced fails the
  update (fix: declare the dependency in its recipe, bump its rel). (done)
- **Programs from Alpine:** the same `smoke update` compares them, and the libraries they brought
  along, with Alpine's signed index and packs the newer ones on this machine (since 0.6.2). cig's
  own packages are looked for first: when one is missing, nothing is packed and nothing changes.
- **From 0.6.1 and older to 0.7.0: two steps.** The smoke of those releases refuses a file that moves
  from one package to another, and 0.7.0 moves gcc's runtime libraries into `gcc-libs`. So the new release
  offers an old smoke only cig-tools and what it needs, and says so; `smoke update` once more, now with
  the new smoke, updates the rest (`_step_one` in lib/common.sh, `src/smoke/test/twostep.sh`). Later
  updates need one step.
- **New upstream releases on the device** (planned): the recipe is updated on the device
  (new version, pinned SHA256, the signature checked with `gpgv` against the key seen
  before; a different key is a loud warning, default *no*), then built like any update.
  Until then, new releases arrive as updated recipes from cig.
- **cig itself, without a new version (since 0.7.0):** any change can reach users as soon as it is
  tested: a fixed recipe, a newer package, a fix in smoke. `smoke update` first fetches cig's newest
  update (`cigbuild sync`, lib/sync.sh), one file, `cig-update.tar`, from the release `updates` of
  moneroism/cig. In it are `cig-release.tar.gz`, cig's repository as it was at that commit with the file
  `UPDATE` (when it was made: 202612281405), and its signature. It is used only when gpgv finds a
  valid signature by a key in the installed `release-key` (public halves in `keys/`), and never when
  it is older, by version and then by `UPDATE`, than what is installed (an old one served again).
  It shows which recipes it adds, changes or removes, then plans with them; only packages whose
  version or `rel` changed are updated, after the same question as always (`-y` skips it, `--check`
  only reports and keeps nothing). One that does not verify stops the update; no release key, no
  gpgv or no network leave the installed recipes (a warning). A checkout given as `CIG_REPO`
  (development) and `smoke update --local` skip the download (`--local` uses no network at all to look for updates). A new release key arrives in an
  update signed by a key that is already trusted.
  - cig-tools (smoke, cigbuild, the recipes) is new with each of them: `0.7.0-39.202612281405`. When only
    recipes changed nothing is compiled: the programs are taken from the installed package, or, if
    their source changed, from the package pool's build of it (`can_repack` in its recipe; prebuilt
    packages only, `-c` compiles).
  - One part of cig alone: `smoke update smoke` (the name leads to cig-tools), `smoke update cig-base`,
    `smoke update clock`. The rest stays as installed, except what the part itself needs newer. On an ISO
    only, not updated on a system: the installer and the live system (cig-installer, cig-live).
  - What this does not tell: that a newer update exists and is being held back. The date of the
    installed one is in `/usr/share/cig/UPDATE`.
  - Publishing (the developer): commit, `git push`, `scripts/publish-packages.sh`, then
    `scripts/publish-update.sh`. It refuses while a package of that commit is missing in the pool.
    It also refuses when a package's files or source changed but not its version or `rel`
    (`scripts/check-rel.sh`): `smoke update` would never offer that change.
  - The version releases still carry `cig-release.tar.gz` and its signature: cig 0.6 and older
    updates from GitHub's latest release.

## Over the network (decided 2026-10-05, planned)

- **Recipes** come with cig's signed updates: `smoke update` fetches the newest one with curl and verifies its
  detached signature by the cig project key before anything is used (no git needed on the
  device; done 2026-11-25, see Updates).
- **Signature checks on the device: `gpgv`** (GnuPG's verify-only tool), because upstreams
  sign with OpenPGP. It is a package that the installer's package screen has ticked by
  default; unticking it shows a warning (yes / no) explaining that downloads can then only
  be checked against their pinned SHA256, not against their authors' keys.
- **Prebuilt packages** are optional and come from cig's **package pool**: the release
  `packages` of github.com/moneroism/pool. One index, `INDEX`, lists every package file with
  its SHA256 and the date it was made; it is signed by a cig release key (`INDEX.sig`, the
  same keys as cig's own updates, `release-key`). A package is used only when its file matches
  the verified index; an index older than the last one this system verified is refused, and one
  signed more than 60 days ago is used with a warning: somebody may be holding back a newer one
  (`lib/pool.sh`; `cigbuild pool` checks it, `scripts/publish-packages.sh` publishes). A second
  file, `DEPENDS`, says what each package needs, so `smoke add -p` shows the whole plan before it
  downloads anything; the signed index holds its SHA256, and no other list is used.
  Planned: **reproducible builds**
  make them checkable: anyone can rebuild a recipe and compare the checksum, so trusting
  the prebuilt package never means trusting the cig developer. Compiling on the device
  stays the default.
- **No source mirrors.** Sources come from their upstreams; cig's own downloads from its
  release pages (recipes: moneroism/cig, prebuilt packages: moneroism/pool). HTTPS only, and nothing is used before
  its signature or pinned checksum has been verified.

## Layout

```
/usr/pkg/<name>/<version>-<rel>-<id>/     a package's files
/usr/pkg/<name>/<...>/.meta/              file list, checksums, setup hook, pristine /etc files
/usr/bin, /usr/lib, ...                   links into /usr/pkg
/etc                                      real files (editable; kept on updates, new version as *.new)
/usr/pkg/INVENTORY                        what is installed and why (sealed with a checksum)
```

Install reasons: **explicit** (asked for), **dependency** (removed automatically
when nothing needs it), **build** (installed only to compile something: after `smoke add` and
`smoke update`, removed again when nothing installed needs it, so Python and meson are on a
finished system only while it compiles; the package files stay in `/var/cig/pkgs`.
`/etc/cig/keep-build-deps` keeps them, e.g. on a development system). With build tools chosen,
the installer leaves the medium's meson and Python package files in `/var/cig/pkgs` (not
installed), so the first build that needs them does not compile Python.

## Audit

`smoke audit` reports package folders outside the inventory, modified package
files, files in a package folder that the package does not list, files in `/usr` that
aren't links into `/usr/pkg`, a package's link that points anywhere but at its own file,
broken links, links replaced by real files, changed configuration, orphans, and a hand-edited
inventory. It also reads every installed ELF file's needed libraries (`DT_NEEDED`) and
reports any that no installed package provides, so a missing runtime library shows up
before a program fails with "Error relocating" (links are resolved inside `SMOKE_ROOT`).
smoke runs the audit as root (see below), so it reads every file; with `SMOKE_ROOT` set it
audits as the calling user, and a package file that user may not read is reported as
unreadable, not modified.

**Root without typing doas:** every command that changes the system (`add`, `remove`,
`autoremove`, `update`, `mark`, `seal`, `hooks`), `audit` and `services` run as root: called by a user,
smoke starts itself again through `doas` (with `persist` in `/etc/doas.conf`, the password is
asked once per terminal for five minutes). smoke is not setuid. It runs its own absolute path
and passes on only the variables it reads (`CIG_VAR`, `CIG_REPO`, `CIGBUILD`, `CIG_PKG_MIRROR`)
when they are set; a doas rule that permits only smoke (`permit persist :wheel cmd
/usr/bin/smoke`) works as long as none is. `list`, `why`, `files`, `libre` and
`update --check` run as the user.

The inventory is sealed: `INVENTORY.sha256` holds its checksum, and smoke installs and
removes nothing while the two disagree (a guard against hand edits and half-written
files, not against root, who can write both). The way back is `smoke seal`, run after
`smoke audit` showed what the inventory now claims: it prints the lines that changed
since smoke last wrote the file (`INVENTORY.sealed` is the copy it keeps for that; an
inventory sealed by an older smoke has none, and the change cannot be shown), asks, and
seals the file as it is. Without a terminal it seals nothing; a file smoke could not
work with (a line without its six fields, an unknown reason, a package twice) is
refused.
(done)

The optional allowlisting layers (see `ROADMAP.md`, Phase 5) build on the
inventory: only software it lists may run or start. On-device compiling needs
an exception for the build directory while a build runs.

## Layer 2: only services from packages start

With `/etc/cig/listed-services` (the installer's Security section, on by default), runsvdir
supervises `/run/service` instead of `/etc/service`, and `smoke services --boot` fills it
before any service starts. A service enabled in `/etc/service` is linked there only when
an installed package made it: the entry points at a folder in `/etc/sv`, and every file in
that folder (`run`, `finish`, `log/run`, ...) is the same as the copy the package installed
(the pristine copy smoke keeps in the package's `.meta/root`). runsv's `supervise` folders
and a `down` file are not counted.

Anything else (a service of your own, a package's service whose `run` you edited) is asked
about on the console: `y` starts it for this boot, `a` always (remembered with a digest of
the folder in `/etc/cig/services.allow`, root-only; once the folder changes it is asked about
again), `n` or no answer within 30 seconds leaves it stopped. Boot waits for the answer.
`smoke services` shows the same check at any time and asks the same question (without the
time limit) about every service not running yet; that is also how a service you enabled
after boot starts. A package's own service starts by itself: `smoke add`, `update`, `remove`,
`autoremove` and `hooks` link what became listed and unlink what was disabled. With no
service left (smoke failed), rc.init still starts `getty-tty1`, so a login remains.

After that, `smoke audit` checks the whole system in the background at every boot
(`/var/log/cig-audit.log`). Problems are only reported, never acted on: a line on the
console, and one at every login while the boot lasts.

Limits: root can still change `/etc/sv`, the packages' pristine copies and the allow file;
Layer 2 keeps what starts at boot to what packages made, it does not defend against root.
Programs a session starts (labwc's autostart, `dwl -s`) are your own configuration and are
not checked: with Layer 1 only installed programs run there anyway.
