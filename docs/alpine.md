# Packages from Alpine Linux

cig compiles its packages on the device from recipes. For a program that has no cig recipe yet,
`cigbuild alpine` takes Alpine Linux's build of it. Alpine also builds for musl, so its x86_64
programs run on cig: musl's loader treats Alpine's `libc.musl-x86_64.so.1` as itself.

```
cigbuild alpine jq                 # checks it, writes a local recipe, builds the cig package
smoke add -p alpine-jq             # installs it (smoke remove alpine-jq removes it)
```

**These are Alpine's binaries, not compiled on the device.** This is the one place cig accepts
that. Alpine's signing key vouches for them, not a source signature checked on the device.
smoke shows them as `alpine-<name>`, so they are never mistaken for cig's own packages.

Finding a package: `cigbuild alpine --index` fetches and checks Alpine's indexes (about 22,000
packages in `community`, 6,000 in `main`). `smoke search <word>` then lists Alpine's matches
after cig's own. Names cig has a recipe for, and Alpine's parts of packages (`-doc`, `-dev`,
completions, …), are left out.

## In the installer

The installer's section **Alpine packages** searches Alpine's index (fetched and checked when the
section opens) and ticks packages in a list, marked "prebuilt by Alpine, not compiled here". They
are imported with `cigbuild alpine` and installed after cig's own packages, for the new system:
its libraries decide what else comes from Alpine, and the local recipes stay in its
`/var/cig/local/packages`. One that fails is skipped and named at the end, like a component.
Answers file: `alpine = jq htop`. Both need Alpine's key on the medium and a network connection
during the install.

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
| `pc:…` | ignored (only for building) |

Alpine's install scripts (`.pre-install`, `.post-install`, …) are **not run**. cigbuild names
them, so you can see what a package expected: usually a system user, sometimes a cache to build.

Local recipes never replace cig's own: a recipe in `packages/` wins. smoke and cigbuild look in
`$CIG_VAR/local/packages` only for names cig has no recipe for.

## Trusting Alpine's keys (developer / owner)

`keys/alpine/` starts empty: `cigbuild alpine` refuses every package until a key is there. The
index names its key, e.g. `alpine-devel@lists.alpinelinux.org-6165ee59.rsa.pub` (Alpine 3.24,
2026-11). To add it:

1. Download it from Alpine's own site, `https://alpinelinux.org/keys/<name>`.
2. Compare it with the copy in Alpine's `alpine-keys` package in aports
   (`gitlab.alpinelinux.org/alpine/aports`, `main/alpine-keys/`), and with an older Alpine
   system's `/etc/apk/keys/` if you have one.
3. Copy it to `keys/alpine/<name>` and commit it.

The key the tests used, as fetched on 2026-11-30:
- `sha256sum` of the file: `207e4696d3c05f7cb05966aee557307151f1f00217af4143c1bcaf33b8df733f`
- `sha256` of the key in DER form: `8a70fc55f1a6fb2a392ad5a3e71aff82a637b2b33659c046f6b6a909bb5d1ab7`

These are **for comparison only**. They are not a statement that the key is Alpine's.

## Settings

| Variable | Default |
|---|---|
| `CIG_ALPINE_BRANCH` | `v3.24` |
| `CIG_ALPINE_REPOS` | `main community` |
| `CIG_ALPINE_MIRROR` | `https://dl-cdn.alpinelinux.org/alpine` (a host in `lib/hosts`) |
| `CIG_ALPINE_KEYS` | `keys/alpine` in cig's tools |

A newer Alpine version of a package: run `cigbuild alpine <name>` again, then `smoke update`.

## Limits

- x86_64 and `noarch` packages only.
- Alpine's libraries can clash with cig's: two packages may not ship the same file. If cig has
  the library, cig's is used, so this happens only with a package that bundles one.
- Alpine builds with its own options: none of cig's (no LLVM in Mesa, curl HTTP(S) only, …).
- Layer 3 (when it signs files) will treat these like any other package files.
- Needs `openssl` (installed with `curl`).

Tested 2026-11-30 in the dev VM: `jq` from Alpine 3.24, with `oniguruma` imported for its
library. Both checked, built and installed, jq runs, the audit is clean. Both were then removed
(`smoke remove`, `smoke autoremove`).
