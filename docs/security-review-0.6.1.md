# Security review before 0.6.1

2026-12-23, on the built packages and an installed system in a VM. "Baseline" means the
recommendations of the Kernel Self-Protection Project and the usual CIS-style checks for a workstation.

## Checked

| What | How | Result |
|---|---|---|
| Known CVEs | `scripts/check-cves.sh`: every recipe against Alpine's security database | nothing open in the base system or the desktop; see "Open" for build tools |
| Compiler hardening | every ELF file of 163 packages (894 files): PIE, RELRO, executable stack, writable+executable segments, text relocations, stack protector | no executable stack, no W+X segment, no text relocation. Fixed: sinit is now static-PIE; git and mandoc full RELRO |
| File permissions | the same packages, and the installed system | the only setuid file is `doas` (and `swaylock`, if chosen); nothing world-writable; everything owned by root |
| Mounts | `/proc/mounts` | `/home /var /tmp /run /dev/shm`: nosuid, nodev, noexec; `/proc` hidepid; `/var/cig` may execute (builds run there) |
| Kernel settings | 33 sysctls | as wanted; fixed: `secure_redirects` off |
| Kernel options | about 50 options | see "Open" |
| Listening services | `netstat` | unbound on 127.0.0.1 and ::1 only. No other service listens |
| Accounts | passwd, shadow, doas.conf | root locked, service users without a shell; `doas` asks for the password except for poweroff and reboot |
| Signatures and pins | `test/trust/run.sh`: 22 cases with throwaway keys | tampered, unsigned, wrongly signed and *older* pool indexes, packages, releases and sources are all refused |
| Earlier fixes | tests of pledge, modload, firmware, installer, smoke, libre | pass |

## Open, and what it means for the release

None of these blocks 0.6.1.

- **Kernel options.** `KEXEC`, `HIBERNATION`, `KPROBES`, `DEBUG_FS`, `IA32_EMULATION`, `BINFMT_MISC` are built in or
  modules, because the config starts from Alpine's. kexec is switched off by sysctl, debugfs by the kernel
  command line; kprobes need root. Changing them means a new kernel for medium and installs: 0.7.0, with
  cig's own config. `STATIC_USERMODEHELPER`, `EFI_DISABLE_PCI_DMA` and a strict IOMMU need tests on real
  hardware first.
- **linux-hardened is at 6.18.69** while upstream 6.18 is at .71: cig follows the hardened patch set.
- **Python 3.13** is the newest 3.13 release. Alpine's list only names fixes in 3.14; whether each of them
  is in 3.13.18 (or matters there) was not checked one by one. It is a build tool: installed only while something compiles, with cig's own recipes as input. Moved to 3.14: 0.7.0.
- **nodejs and go** are behind their security releases. Only compiling Chromium uses them, as build tools, on
  pinned sources.
- **Chromium 157.0.8103.50** was built in November and not since: assume that it misses security fixes. It is an
  optional component. Anybody who browses with it should know that.
- **perl, nss, gcc's libraries** have partial RELRO (build tools, and Chromium's TLS library).
- **The pool index has no expiry date.** An old index is refused once a newer one was seen, but somebody who
  controls the network can keep serving the last one a device knows. 0.7.0 warns when the index was signed more
  than 60 days ago (developer's choice: a warning, the packages stay usable).
- **Not tested: real hardware.** Everything above ran in QEMU.
