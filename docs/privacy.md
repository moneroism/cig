# Privacy tools

The installer lists these under **Components: privacy**. Except unbound, nothing is ticked by
default. None of them makes a computer anonymous by being installed.

| Package | What it does | What it does not do |
|---|---|---|
| `tor` | hides the sites you visit, for programs set to use its proxy (SOCKS, 127.0.0.1:9050) | other programs go out directly; the network's operator sees that Tor is used |
| `i2pd` | I2P, a hidden network of its own (HTTP proxy 127.0.0.1:4444, console 127.0.0.1:7070) | no way to normal websites; it passes on other users' traffic (`notransit = true` in `/etc/i2pd/i2pd.conf` stops that) |
| `torsocks` | `torsocks <program>`: sends a program without a proxy setting through Tor | programs that make their own system calls (Go) or are linked statically go around it |
| `wireguard-tools` | VPN from a provider's or your own config file | the provider sees what your network's operator saw before |
| `unbound` | local DNS resolver with DNSSEC, by default DNS over TLS | the DNS server it asks still sees the names |
| `keepassxc`, `thunderbird`, `librewolf` | passwords and authenticator codes, mail, browser | from Alpine Linux, not compiled by cig ([alpine.md](alpine.md)); Alpine's stable release can be months behind on the last two, security fixes included. LibreWolf runs without hardened_malloc: it crashes with it |

Tor and I2P run in the background. The installer asks whether a chosen one starts at every boot.
Later: `ln -s /etc/sv/tor /etc/service/` starts it at every boot, from the next one on; removing that link ends it.

## Mullvad, Proton and other WireGuard VPNs

The providers' own programs are not needed. Download a WireGuard configuration file from your
account on their website, then as root:

```
install -m 600 <file> /etc/wireguard/vpn.conf
wg-quick up vpn          # all traffic and DNS as the file says
wg-quick down vpn
```

A kernel compiled on the device has WireGuard only if wireguard-tools was there first; otherwise
its setup says so, and `cigbuild rebuild linux` and a restart add it.

## Not offered, and why (looked at on 2026-12-24)

- **Signal**: Alpine has it only in its testing branch, behind upstream, and with Electron and
  everything else it needs it takes up to about 900 MB.
- **SimpleX**: upstream offers Ubuntu packages and an AppImage, made for glibc; cig uses musl. Compiling it
  needs a Haskell compiler, which cig does not have.
- **Tuta**: the desktop program is an AppImage for glibc too. The website works in a browser.
- **Mullvad Browser, Tor Browser**: their builds are made for glibc. A build of cig's own would work against
  their purpose: its few users would stand out from everyone else. Another browser through Tor's proxy
  hides the address, but it does not look like Tor Browser to a website.
- **Numberstation** (authenticator codes): Alpine's build did not start on cig; KeePassXC shows such codes too.
  For codes apart from the passwords, use a second KeePass file.
- **KeePassDX, K-9 Mail** are Android apps; KeePassXC and Thunderbird are the desktop counterparts.
