# Flatpak and Flathub

Flatpak runs apps that neither cig nor Alpine has (Discord, for example), each in a
sandbox with its own libraries (glibc included), so nothing of them mixes with the system. It is
optional and never ticked by default: in the installer under Tools, or

```
smoke add flatpak                                     then log in again
doas flatpak install flathub com.discordapp.Discord
flatpak run com.discordapp.Discord                    or from the menu
doas flatpak update                                   smoke update does not update these apps
```

Flathub is set up already: its address and key come with the package (the key, 6E5C05D979C76DAF93C081354184DD4D907A7CAE,
is the same on flathub.org and in Fedora's package). Nothing contacts it before an app is asked for. cig does
not check what is on Flathub, and some of it is proprietary: `flatpak remote-info flathub <app>` shows the
license, `-m` in addition what the app may see.

Flatpak itself is Alpine Linux's build ([alpine.md](alpine.md)), with bubblewrap and OSTree. cig's package adds
the parts below.

## What it costs in security

Said before it is installed, too:

- **User namespaces for the whole system.** bubblewrap builds a sandbox from them, and since version 0.12 it
  has no other way (setuid root is gone). cig refuses them otherwise, as they let a program without rights reach parts of
  the kernel meant for root, where many holes were found. `/etc/sysctl.d/flatpak.conf` turns them on.
- What that means here, measured: programs started by name or from a menu still get none (the default
  [pledge](pledge.md) profile). Programs started by their full path or by a script get them, and with them for
  example nf_tables. So a malicious program that already runs as the user has more to attack.
- `/var/lib/flatpak` may hold programs that run (Layer 1 refuses that for the rest of `/var`). Only root writes there.

What limits Flatpak and its apps:

- **Flatpak runs under pledge**, however it is started: `/usr/bin/flatpak` starts it under its profile, and so do the menu
  entries and the D-Bus services of its portal. Its promise `sandbox` allows new namespaces and mounts and
  nothing else that namespaces open up. Everything it starts inherits that: inside every app io_uring, bpf(),
  ptrace, perf, keyrings, userfaultfd and nf_tables are refused.
- Flatpak's own sandbox: an app sees only the files, devices and sockets its permissions name, and cannot make
  namespaces of its own. `flatpak override` changes them for one app.

## Sound and microphone

Apps reach both only through PipeWire, which comes along (`pipewire`; the dwl, sway and labwc sessions start it). An app
started while PipeWire does not run has neither, even if it is started later: start the app again. To look:
`wpctl status` lists the outputs (Sinks) and microphones (Sources), `*` is the one in use.

Tried with Discord from Flathub in a virtual machine: it starts from dwl's menu, its voice module is loaded, and a tone played and
recorded inside its sandbox came back unchanged. Not tried: a call, a real microphone.

## File dialogs, links, sharing the screen

```
smoke add flatpak-portals                             then log in again
```

A separate package, as it is large (over 300 MB of Alpine's packages, unless Plasma is there) and opens one more thing to every user:
`/dev/fuse`. For dwl, sway, labwc and Hyprland; Plasma is described below. Its programs start when an app asks for something, and run
under pledge.

- **Files**: the app gets the file you choose in the dialog, and none beside it. Other apps do not see it.
- **The screen**: a question appears at the top, each time: which screen or window, or no. Escape and Enter at once mean no. The
  question cannot name the app. No app can have the answer remembered. Pictures of the screen (screenshots) and control of mouse and
  keyboard are not offered to apps at all.
- **Links** open in your browser, which then has the limits of the portal that started it.

In Plasma its own dialogs appear (a part of Plasma, so not under pledge). KDE's question before the screen is shared names the app,
and comes each time here too: its box "Allow restoring on future sessions" does nothing on cig, whether it is ticked or not
(`src/smoke/apart.c`). The same in GNOME, whose file is `gnome-portals.conf`. While the screen is shared, a red dot is in the panel. To turn sharing off:
`org.freedesktop.impl.portal.ScreenCast=none` in `/etc/xdg/xdg-desktop-portal/kde-portals.conf`, then log in again.

Elsewhere the folder with the chosen files needs `fusermount3` setuid root. Here nothing is setuid: the folder is mounted
in a user namespace of its own, which each app joins when it starts (`/usr/lib/cig/portals/bwrap`). So a file is visible there
for the apps only, not in `/run/user/<id>/doc` outside.

The part for the screen is built by cig (`xdg-desktop-portal-wlr` 0.9.0): Alpine's 0.8.2 has a mistake that lets an app which was
allowed once see the screen again without a question. It also carries cig's fixes for two crashes of 0.9.0
(`files/crashes.patch`); sharing is tested in dwl and Hyprland.

## Limits

- `flatpak install --user` does not work with Layer 1: the apps would lie in the home folder, where nothing
  may run. Install for all users, as above.
- An app that downloads programs or libraries into its own folder cannot run them, for the same reason. Discord
  does so with a video codec (OpenH264).
- Without the package `flatpak-portals` (next section) an app's file dialog shows only the folders the app may see, links
  in it open nothing and it cannot share the screen. For more folders: `flatpak override --user
  --filesystem=xdg-download <app>`.
- On the graphics side an app brings its own drivers (`org.freedesktop.Platform.GL`).

## Removing it

```
doas flatpak uninstall --all        the apps; else they stay in /var/lib/flatpak
doas smoke remove flatpak           and reboot: user namespaces are refused again (flatpak-portals first, if it is there)
```

Settings of the apps stay in `~/.var/app`.
