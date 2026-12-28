# Sources and their authenticity

## Policy

cig never treats a hosting domain (SourceForge, GitHub, Codeberg, PyPI, any mirror) as an
authority by itself. A source is **verified** only when its authenticity comes from its
upstream project's own cryptographic statement:

| Method | Recipe entry (`signature=`) | What is checked |
|---|---|---|
| upstream GPG signature | `<url>` | a detached signature of the file itself |
| signed checksum file | `sums=<url>` | a GPG-signed list of checksums (inline, or with `<url>.asc`) that names the file |
| signed git tag | `tag=<git url>#<tag>` | the tag's GPG or SSH signature (`git verify-tag`; SSH with `ssh-keygen` against the recipe's `ssh:` keys only), and the archive holds exactly the tag's tree, file for file |
| minisign signature | `minisign=<url>` | a minisign signature of the file (legacy or prehashed) and of its trusted comment, checked with openssl (Ed25519, BLAKE2b-512) |
| signify signature | `signify=<url>` | OpenBSD's signify: a detached signature of the file, or a signed checksum list (`signify -e`, e.g. `SHA256.sig`) that names it |

Where sources may come from at all is listed in `lib/hosts` (decided 2026-10-07): the forges
(GitHub, GitLab, Codeberg, sourcehut) and each project's own official release site, named
there. cigbuild refuses any other host, plain HTTP, SourceForge, generic download sites and
third-party mirrors.

In every method the signer must be one of the recipe's `keys=` (primary key fingerprints; for
minisign and signify `minisign:<key>` / `signify:<key>`, the base64 line of the project's `.pub`
file; for SSH-signed tags `ssh:<key>`, the base64 field of the key's `.pub` or `allowed_signers`
line. There is no keyserver for those: such a key is added only with `cigbuild trust <pkg>
minisign:<key>` (or `ssh:<key>`) after checking it on the project's own site, and `pin` refuses
a signature by any key not listed).
A keyserver returns whatever key carries the signature's key ID, so a valid signature alone
does not say who signed: `pin` records the keys on first use and refuses any other key
afterwards. A new key is added only with `cigbuild trust <pkg> <fingerprint>`, after the
project announced it on its own site.

Where the check happens: every source has a pinned SHA256, and every device that builds a
source with a detached signature also checks that signature with `gpgv` against the recipe's
keys, whose public halves are in `keys/<fingerprint>.gpg`. Both must match (2026-11-17): the
signature says who made the file, the pin says which file. From 2026-10-07 until then signed
sources carried no pin (`sha256="-"`), and a download host could have served any older release
the same key had signed under the new version's name. All recipes were pinned again on
2026-11-17 (each file's signature checked once more, the hash compared with the cached file
and with the pin the recipe had before 2026-10-07 where the version is the same); a signed
source without a pin is now refused, `cigbuild pin` fills it in. Signed checksum files
are checked the same way since 2026-11-03: gpgv verifies the file (inline-signed, or with its
`<url>.asc`) and the source must match the SHA-256 or SHA-512 it lists. Signed tags need git
on the device, so they keep a pinned SHA256 (checked against the tag on the host), as unsigned
sources do (for them it is the only check). Offline, a checksum file that is not in the source
mirror leaves the pinned SHA256 to decide; a source without one is refused. A source with neither is trusted on first use on each device (`$CIG_VAR/tofu`).

Keys are fetched by ID from public keyservers only, never from the forge that hosts the code.
All checks also run on the host when a source is pinned (`cigbuild pin`, `cigbuild sig`). Every other source is **flagged**: its SHA256 was pinned
on first download (trust on first use), and `smoke add` warns about it on every install.

`scripts/audit-sources.sh` prints the current table (below, as of 2026-12-27).

## Flagged sources and why

| Package | Why authenticity is not established | Way out |
|---|---|---|
| boost | no signature found for its releases (checksum files on the same host only). Compiled into i2pd only: no installed system has the package | a signed release or tag |
| torsocks | its newest tag (2.5.0) carries no signature, and the archive comes from the Tor Project's own GitLab without one | a signed tag, as the project made up to 2.3.0 |
| libpng | release files (SourceForge) unsigned; the git tags are signed, but the current key (1FED507E…B292C64843FF5BCF) is published only on GitHub and not certified by the maintainer's keyserver key (F57A5503…C9E384533403C2F8) | maintainer publishes the key on a keyserver or cross-certifies it |
| libxml2 | GNOME does not sign tarballs; its sha256sum file is on the same host (the pin matches it) | signed git tags with an independently published key |
| glib | GNOME's release tarball is not the signed tag's tree (it bundles subprojects); GNOME does not sign tarballs | build from the signed tag with its subprojects pinned |
| pango, fontconfig, tllist, wmenu, seatd, pkgconf, perl | tags are signed, but the keys are not on public keyservers (or SSH-signed, and no SSH key published on the project's own site yet) | find the keys on an independent source; SSH tag signatures |
| json-c, libxkbcommon, tmux, libffi, samurai, vulkan-headers, labwc, pipewire (+ wireplumber), pipewire-bluetooth | tags unsigned (labwc: matches Alpine's SHA-512; pipewire, wireplumber: each tarball is its tag's tree, whose git archive matches Arch's BLAKE2 sum) (vulkan-headers: annotated but not verifiable), releases unsigned | none upstream |
| inih (compiled into xdg-desktop-portal-wlr) | tags and releases unsigned | none upstream |
| swayfx, scenefx | lightweight tags (cannot be signed), releases unsigned; the signature GitHub shows on SwayFX's commit is GitHub's own | none upstream |
| libyaml | release unsigned (GitHub); the tarball matches Alpine's SHA-512 (main/yaml) | none upstream |
| fftw, cava, iniparser | releases and tags unsigned (fftw.org: only an MD5 file on the same host); fftw and cava match Void's SHA256 and Alpine's SHA-512; iniparser's GitLab archive holds the same tree as the GitHub mirror's, whose SHA256 is in Arch's PKGBUILD | none upstream |
| glslang, fastfetch, wl-clipboard, jq, htop, dwl, vulkan-loader, brightnessctl, rofi | lightweight tags (cannot be signed), releases unsigned (jq: Sigstore attestation, htop: a SHA256 file on the same host) | Sigstore verification for jq |
| go | Go's source releases are not GPG-signed (the pins match go.dev's checksum list, same host); built from source alone, from Go 1.4 (C) up | signed releases |
| nasm | upstream publishes no signatures (the pin matches Arch's checksum); builds limine only, never on an installed system | none upstream |
| gn | no releases or signed tags; gn.googlesource.com generates archives per download (never byte-identical): the pin matches cig's cached copy, a fresh download fails | a git source type pinned by commit |
| nss (+ nspr) | Mozilla publishes only a SHA256SUMS file on the same host (the pin matches it) | signed releases |
| at-spi2-core, gdk-pixbuf | GNOME does not sign tarballs (its .sha256sum on the same host matches the pin) | signed git tags with a published key |
| esbuild | tag archives on GitHub, unsigned; golang.org/x/sys at the commit esbuild's go.mod names | none upstream |
| rust-bindgen, chromium, alacritty (crates) | crates.io has no signatures; every .crate pin matches the checksum in the Cargo.lock that names it (bindgen 71, crubit + gnrt 336, alacritty 288) | crates.io signing (not available) |
| chromium | Google's official tarball is unsigned (a hashes file on the same host matches the pin); crubit is a GitHub commit archive; the musl patches are Alpine's (aports commit 7628bce8) and copium's (157.1), refreshed for patch without fuzz | signed releases |
| rust (patches) | Alpine's musl patches from aports at a pinned commit (the compiler and the seed themselves are signed) | signed aports commits |
| python | since 3.14 upstream signs only with Sigstore; its git tags are unsigned. 3.14.11: the SHA-512 is the one in Alpine's and Gentoo's packages | GPG signatures again, or a Sigstore check cig can do |
| python-mako, -markupsafe, -packaging, -pyyaml | PyPI: no GPG signatures | Sigstore (PEP 740) attestations |
| elfutils (musl patch) | file from Alpine's aports at a pinned commit; the commit's authenticity is not checked | signed aports commits |
| ca-certificates | curl.se's extract of Mozilla's CA store, unsigned | build from Mozilla's certdata at a verified revision |
| freetype | signed (2.14.3), but the key E3067470…BE6C3AAC63AD8E3F ("Werner Lemberg <wl@gnu.org>", 2019) carries only its own signatures: his older key 58E0C111…C1A60EACE707FDA5, the one keys.openpgp.org verified for that address, does not certify it, and freetype.org names no key; trusted by the developer on 2026-11-03 (long-time maintainer, same address) | the maintainer cross-certifies the key or freetype.org publishes it |
| lua, mandoc, sinit, tree, mtdev, font-jetbrains-mono, libudev-zero, musl-fts, musl-obstack, argp-standalone | no signature and no independently published checksum | none upstream |
| spirv-headers, spirv-tools, spirv-llvm-translator | build tools only (they build mesa-clc for Mesa's Intel drivers; never installed on a target): lightweight tags, no release files; spirv-headers and spirv-tools match Void's SHA256, spirv-llvm-translator and the SPIRV-Headers commit it bundles Gentoo's SHA512/BLAKE2B | none upstream |
| kitty (Go modules, symbols font, simde), lcms2, xxhash, shader-slang | kitty itself is signed; its Go modules are checked against the go.sum in it; the Nerd Fonts and simde releases and the other three packages' are unsigned (2026-12-26: Alpine and Void did not have lcms2 2.20 and xxhash 0.8.4 yet to compare with). shader-slang is a build tool, its parts are the commits its tag names | signed releases |

## Current table

| Package | Source host | Authenticity |
|---|---|---|
| alacritty | github.com | signed git tag (archive = tag tree) |
| alacritty | static.crates.io | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| alsa-lib | www.alsa-project.org | upstream GPG signature |
| alsa-utils | www.alsa-project.org | upstream GPG signature |
| argp-standalone | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| at-spi2-core | download.gnome.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| autoconf | ftp.gnu.org | upstream GPG signature |
| automake | ftp.gnu.org | upstream GPG signature |
| bash | ftp.gnu.org | upstream GPG signature |
| basu | git.sr.ht | upstream GPG signature |
| binutils | ftp.gnu.org | upstream GPG signature |
| bison | ftp.gnu.org | upstream GPG signature |
| bluez | cdn.kernel.org | upstream GPG signature |
| boost | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| brightnessctl | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| busybox | busybox.net | upstream GPG signature |
| ca-certificates | curl.se | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| cairo | cairographics.org | signed git tag (archive = tag tree) |
| cava | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| chromium | commondatastorage.googleapis.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| chromium | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| chromium | static.crates.io | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| chrony | chrony-project.org | upstream GPG signature |
| cmake | github.com | signed checksum file |
| compiler-rt | github.com | upstream GPG signature |
| curl | curl.se | upstream GPG signature |
| dbus | dbus.freedesktop.org | upstream GPG signature |
| dosfstools | github.com | upstream GPG signature |
| dwl | codeberg.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| e2fsprogs | cdn.kernel.org | upstream GPG signature |
| elfutils | sourceware.org | upstream GPG signature |
| elfutils | gitlab.alpinelinux.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| elogind | github.com | signed git tag (archive = tag tree) |
| esbuild | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| expat | github.com | upstream GPG signature |
| fastfetch | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| fcft | codeberg.org | signed git tag (archive = tag tree) |
| fftw | www.fftw.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| file | astron.com | upstream GPG signature |
| flex | github.com | upstream GPG signature |
| font-jetbrains-mono | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| fontconfig | gitlab.freedesktop.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| foot | codeberg.org | signed git tag (archive = tag tree) |
| freetype | download.savannah.gnu.org | upstream GPG signature |
| fribidi | github.com | signed git tag (archive = tag tree) |
| fuzzel | codeberg.org | signed git tag (archive = tag tree) |
| gawk | ftp.gnu.org | upstream GPG signature |
| gcc | ftp.gnu.org | upstream GPG signature |
| gdk-pixbuf | download.gnome.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| git | cdn.kernel.org | upstream GPG signature |
| glib | download.gnome.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| glslang | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| gmp | ftp.gnu.org | upstream GPG signature |
| gn | gn.googlesource.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| gnutls | www.gnupg.org | upstream GPG signature |
| go | dl.google.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| gperf | ftp.gnu.org | upstream GPG signature |
| gpgv | gnupg.org | upstream GPG signature |
| grim | gitlab.freedesktop.org | upstream GPG signature |
| hardened-malloc | github.com | signed git tag (archive = tag tree) |
| harfbuzz | github.com | signed git tag (archive = tag tree) |
| htop | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| hwdata | github.com | signed git tag (archive = tag tree) |
| i2pd | github.com | signed git tag (archive = tag tree) |
| iniparser | gitlab.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| iproute2 | cdn.kernel.org | upstream GPG signature |
| iwd | cdn.kernel.org | upstream GPG signature |
| jq | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| json-c | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| kitty | github.com | upstream GPG signature |
| kitty | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| kitty | proxy.golang.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| labwc | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| lcms2 | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| less | www.greenwoodsoftware.com | upstream GPG signature |
| libassuan | gnupg.org | upstream GPG signature |
| libburn | files.libburnia-project.org | upstream GPG signature |
| libcap | cdn.kernel.org | upstream GPG signature |
| libdisplay-info | gitlab.freedesktop.org | signed git tag (archive = tag tree) |
| libdrm | dri.freedesktop.org | upstream GPG signature |
| libevdev | www.freedesktop.org | upstream GPG signature |
| libevent | github.com | upstream GPG signature |
| libffi | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| libgcrypt | gnupg.org | upstream GPG signature |
| libgpg-error | gnupg.org | upstream GPG signature |
| libinput | gitlab.freedesktop.org | signed git tag (archive = tag tree) |
| libisofs | files.libburnia-project.org | upstream GPG signature |
| libjpeg-turbo | github.com | upstream GPG signature |
| libksba | gnupg.org | upstream GPG signature |
| libmnl | www.netfilter.org | upstream GPG signature |
| libnftnl | www.netfilter.org | upstream GPG signature |
| libnl | github.com | upstream GPG signature |
| libpng | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| libtasn1 | ftp.gnu.org | upstream GPG signature |
| libtool | ftp.gnu.org | upstream GPG signature |
| libudev-zero | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| libxkbcommon | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| libxml2 | download.gnome.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| libyaml | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| limine | github.com | upstream GPG signature |
| linux-firmware | cdn.kernel.org | upstream GPG signature |
| linux-headers | cdn.kernel.org | upstream GPG signature |
| linux | cdn.kernel.org | upstream GPG signature |
| linux | github.com | upstream GPG signature |
| llvm | github.com | upstream GPG signature |
| lua | www.lua.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| m4 | ftp.gnu.org | upstream GPG signature |
| make | ftp.gnu.org | upstream GPG signature |
| mako | github.com | upstream GPG signature |
| mandoc | mandoc.bsd.lv | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| mesa-clc | archive.mesa3d.org | upstream GPG signature |
| mesa | archive.mesa3d.org | upstream GPG signature |
| meson | github.com | upstream GPG signature |
| mpc | ftp.gnu.org | upstream GPG signature |
| mpfr | www.mpfr.org | upstream GPG signature |
| mtdev | bitmath.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| musl-fts | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| musl-obstack | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| musl | musl.libc.org | upstream GPG signature |
| nano | www.nano-editor.org | upstream GPG signature |
| nasm | www.nasm.us | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| ncurses | ftp.gnu.org | upstream GPG signature |
| nettle | ftp.gnu.org | upstream GPG signature |
| nftables | www.netfilter.org | upstream GPG signature |
| nnn | github.com | upstream GPG signature |
| nodejs | nodejs.org | signed checksum file |
| npth | gnupg.org | upstream GPG signature |
| nss | archive.mozilla.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| opendoas | github.com | upstream GPG signature |
| openresolv | github.com | upstream GPG signature |
| openssh | cdn.openbsd.org | upstream GPG signature |
| openssl | github.com | upstream GPG signature |
| pango | download.gnome.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| pcre2 | github.com | upstream GPG signature |
| perl | www.cpan.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| pipewire-bluetooth | gitlab.freedesktop.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| pipewire | gitlab.freedesktop.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| pixman | www.x.org | signed checksum file |
| pkgconf | distfiles.ariadne.space | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| python-jinja2 | files.pythonhosted.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| python-mako | files.pythonhosted.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| python-markupsafe | files.pythonhosted.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| python-packaging | files.pythonhosted.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| python-pyyaml | files.pythonhosted.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| python | www.python.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| readline | ftp.gnu.org | upstream GPG signature |
| rofi | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| rsync | download.samba.org | upstream GPG signature |
| rust-bindgen | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| rust-bindgen | static.crates.io | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| rust | static.rust-lang.org | upstream GPG signature |
| rust | gitlab.alpinelinux.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| samurai | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| sbc | cdn.kernel.org | upstream GPG signature |
| scenefx | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| seatd | git.sr.ht | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| shader-slang | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| sinit | dl.suckless.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| slurp | github.com | upstream GPG signature |
| spirv-headers | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| spirv-llvm-translator | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| spirv-tools | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| strace | github.com | upstream GPG signature |
| sway | github.com | upstream GPG signature |
| swaybg | github.com | upstream GPG signature |
| swayfx | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| swayidle | github.com | upstream GPG signature |
| swaylock | github.com | upstream GPG signature |
| tllist | codeberg.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| tmux | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| tor | dist.torproject.org | signed checksum file |
| torsocks | gitlab.torproject.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| tree | oldmanprogrammer.net | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| typescript-go | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| typescript-go | proxy.golang.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| tzdata | data.iana.org | upstream GPG signature |
| unbound | nlnetlabs.nl | upstream GPG signature |
| util-linux | cdn.kernel.org | upstream GPG signature |
| vim | github.com | signed git tag (archive = tag tree) |
| vulkan-headers | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| vulkan-loader | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| wayland-protocols | gitlab.freedesktop.org | upstream GPG signature |
| wayland | gitlab.freedesktop.org | upstream GPG signature |
| wireguard-tools | github.com | signed git tag (archive = tag tree) |
| wireless-regdb | cdn.kernel.org | upstream GPG signature |
| wl-clipboard | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| wlroots | gitlab.freedesktop.org | upstream GPG signature |
| wmenu | codeberg.org | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| wpa_supplicant | w1.fi | upstream GPG signature |
| x11-locale | www.x.org | upstream GPG signature |
| xdg-desktop-portal-wlr | github.com | upstream GPG signature |
| xdg-desktop-portal-wlr | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| xkeyboard-config | www.x.org | upstream GPG signature |
| xorriso | files.libburnia-project.org | upstream GPG signature |
| xxhash | github.com | **UNVERIFIED** (pinned SHA256 only, trusted on first use) |
| xz | github.com | upstream GPG signature |
| yambar | codeberg.org | upstream GPG signature |
| zlib | github.com | upstream GPG signature |
| zstd | github.com | upstream GPG signature |

123 sources verified, 914 flagged.
