# Review before 0.7.0

2026-12-30. The whole code of cig (smoke, installer, pledge, cigbuild, services, build and release scripts) was
read by Claude and, separately, by Codex; then the built system was attacked in throwaway VMs. Codex only read
and reported. The report before this one: [security-review-0.6.1.md](security-review-0.6.1.md).

## Read

About 80 findings, checked one by one against the code. All were fixed, except four, and a part of a fifth, that were rejected with a reason.
None let somebody from outside in. The ones that mattered most:

| Found | Was | Now |
|---|---|---|
| Power cut during an update | links could point at files not yet written; a half switched package was not rolled back | everything is on the disk before a link changes; the rollback takes such packages along |
| Two `smoke` at once | could write the inventory over each other | the second one waits |
| A package's setup script | written by the build user, run as root: a hostile *build* could have become root | root writes it from the recipe |
| Kernel made by `smoke update` | started the partition *named* `cig-root`: with two cigs in one computer, perhaps the other one | the exact partition |
| Signed checksum lists | one that could not be fetched was only a warning | the build ends |
| `pledge -L` | a file name with a line break could add lines to a profile | refused |
| `cig-check` reports | could contain MAC addresses, serial numbers, UUIDs | cleaned |

## Attacked

| What | How | Result |
|---|---|---|
| A normal user wants to become root | 30 attempts on an installed system: password files, keys, other processes, kernel log and settings, modules, mounts, own programs in `/tmp` and `/home`, services, `doas`, raw disks, keyboard devices, other consoles | dwl: 30 of 30 stopped, with and without the desktop open. Plasma: 30 of 30. GNOME with Flatpak: 29; user namespaces are allowed there, on purpose (the installer says so) |
| A hostile package recipe | its build reads secrets, writes into `/usr`, `/etc`, the recipe and cig's own code, makes setuid and device files, links to `/etc/shadow`, replaces the setup script, leaves a process that goes on writing | 13 of 13 stopped |
| `pledge` | its test suite: programs in a box, files, network, sockets, signals | 50 of 50 for boxes, the rest passes |
| Packages, releases, sources, the pool's index | `test/trust/run.sh`: tampered, unsigned, wrongly signed, older ones | 38 of 38 refused |
| Installer | 23 installs that are disturbed: `kill -9`, Ctrl-C, disk full, no network, damaged packages, next to Windows and another Linux | 23 of 23: nothing else on the disk changed |
| Update and back | the released 0.6.1 updated in two steps with a signed test pool and release, kernel made on the computer, restarted; rolled back, restarted | works both ways, after the fix below |
| Ports | `netstat` on dwl, GNOME, Plasma | only the DNS resolver, on this computer's own address |
| Setuid files | the installed systems | `doas`; with Plasma also `unix_chkpwd` (its lock screen's password check) |

## Found by the tests, not by reading

- **The system message bus died at every start with GNOME and Plasma.** The login services asked whether elogind was
  there; that question told the bus to start it, which `pledge` forbids, so the bus was ended and everything began
  again, up to 38 times. A normal user could have ended the bus the same way. The bus no longer offers services to
  start (runit starts them). GNOME's and Plasma's login screens now come 10 to 12 seconds after the start; Plasma's took about 45.
- `smoke rollback` across a kernel update went back to the old packages, but the computer went on starting the new kernel,
  whose modules were gone: no network. smoke now puts the kernel it goes back to in place by its name.
- `libtasn1` deleted three of its programs on the installed system instead of leaving them out of the package.
- `smoke audit` now notices a missing file of a package, and its quick check of a system with Plasma takes 15 seconds instead of 23 to 41.

## Known holes in packages

`scripts/check-cves.sh` against Alpine's list. musl has the two fixes published on 2026-12-29 (netlink messages of
other programs, OVE-20261229-0001; a rest of CVE-2026-107891 in `regcomp`). The reports for `flatpak` are false: that
recipe's number 1 is its own, inside is Alpine's current one.

## Open

- **Not tested: real hardware**, WiFi with NetworkManager, a real graphics card and battery, Windows itself (only its
  files were there). The laptop test comes before the release.
- **Unsigned upstreams**: listed in [sources.md](sources.md); new in 0.7.0 are SwayFX and scenefx.
- **User namespaces** are on where Flatpak is installed. They have been the way into many kernel holes; whoever does not
  need Flatpak should leave it out.
- `STATIC_USERMODEHELPER`, `EFI_DISABLE_PCI_DMA` and a strict IOMMU still need tests on real hardware.
