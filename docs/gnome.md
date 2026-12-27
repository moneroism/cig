# GNOME

The second complete desktop environment cig offers, next to [Plasma](plasma.md). It is optional and off by default:
choose it in the installer, or later:

```
smoke add gnome
```

It is Alpine Linux's build of GNOME ([alpine.md](alpine.md)): about 500 packages, checked by Alpine's
signatures and not compiled from source. They lie apart from cig's own files. cig adds the package `gnome` (services,
session, login) and builds `elogind` itself from its signed source.

After installing it the computer starts with a graphical login (GDM). It offers every installed desktop. A text
login stays on Ctrl+Alt+F2; the one on the first console comes back when GDM is stopped. With Plasma installed too, GDM is the login for both: GNOME's lock screen
works with GDM only.

## What only a system with GNOME has

GNOME brings more background services than any other desktop here, because its parts do not work without them:

| What | Why | Runs as |
|---|---|---|
| D-Bus system bus, elogind, polkit, UPower, PAM | as with Plasma ([plasma.md](plasma.md)) | |
| GDM | login and lock screen | root; the screen itself as user `gdm` |
| NetworkManager | WiFi and network in the panel and in Settings | root |
| wpa_supplicant (Alpine's) | WiFi for NetworkManager; cig's own has no D-Bus | root |
| accounts-daemon | users and their pictures for GDM and Settings | root |
| colord | colour profiles of screens | user `colord` |
| PipeWire, WirePlumber | sound and screen sharing | your user, with the session |
| gnome-keyring | passwords of programs, opened by the login password | your user |
| evolution-data-server | the calendar in the panel | your user |

**Nothing setuid.** GNOME's window for an administrator's password would need a setuid program, so it does not work:
what needs one is refused, except the network, which members of `wheel` may set up while they sit at the screen
(`50-cig-gnome.rules`). For everything else there is `doas` in a terminal.

**Not started, though GNOME would:** the index of all your files (LocalSearch: Files then finds names only),
online accounts, and the location service (GeoClue). Automatic reports are off. NetworkManager asks nobody
whether there is internet.

In a VM, after login and with nothing open, about 600 MB of memory are in use (Plasma: about 800 MB there; dwl: about 60).

## What cig changes in Alpine's build

Alpine has a newer GNOME Shell than login manager and session manager, as the newer ones need systemd. Two things did not
fit together, and cig mends them on your computer (`/usr/lib/cig/gnome/prepare`, `end-session.js`):

- The shell did not answer when the session was to end: "GNOME Shell: Not responding", and a logout took over a minute.
- GDM did not learn that the session runs, and its login screen stayed in memory (about 350 MB).

GNOME's question before an app sees the screen never remembers the answer (as in Plasma, [flatpak.md](flatpak.md)).

## The network

NetworkManager takes over from cig's own services (`udhcpc-*`, `wpa_supplicant`) at its first start: two would undo each
other's work. WiFi networks that cig knew go along. It is set to be as private as they were: a random
address for every WiFi network and while looking for one, no computer name sent. DNS stays as chosen in the installer: with
encrypted DNS all questions still go through `unbound`. With `iwd` installed NetworkManager uses that instead of
wpa_supplicant.

Back to cig's own services: remove the link `/etc/service/networkmanager`, put those of `udhcpc-eth0` or `wpa_supplicant`
back (README, "No network after booting"), and reboot. GNOME then shows no network.

## Settings

- `/etc/gdm/custom.conf`: GDM. `/etc/NetworkManager/conf.d/`: NetworkManager.
- `/usr/lib/cig/gnome/cig.gschema.override`: the defaults cig changes in GNOME. Your own choice in Settings always wins.
- To start with the text login instead: `doas rm /etc/service/gdm`. Back: `doas ln -s /etc/sv/gdm /etc/service/`.
- Logs: `/var/log/gdm-service`, `/var/log/gdm`, `/var/log/networkmanager`.
