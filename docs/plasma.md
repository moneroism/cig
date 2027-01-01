# KDE Plasma

Plasma is one of the two complete desktop environments cig offers ([GNOME](gnome.md) is the other), besides the small
compositors (dwl, sway, labwc, Hyprland). It is optional and off by default: choose it in the installer, or later:

```
smoke add plasma
```

It is Alpine Linux's build of Plasma ([alpine.md](alpine.md)): several hundred packages, over 1 GB installed, checked
by Alpine's signatures and not compiled from source. They lie apart from cig's own files. cig adds the package
`plasma` (services, session, login) and builds `elogind` itself from its signed source.

After installing it the computer starts with a graphical login (SDDM; with GNOME installed too, GNOME's GDM). It offers every installed desktop, so dwl
or sway can be started from there too. The text logins stay on Ctrl+Alt+F1 and F2.

## What only a system with Plasma has

The rest of cig does without these. They come with Plasma because it does not work without them:

| What | Why | Where it comes from |
|---|---|---|
| D-Bus system bus | Plasma's parts talk over it | cig |
| elogind | gives KWin the screen, keyboard and mouse; ends the session | cig, from source |
| PAM | SDDM and the lock screen check the password with it | Alpine |
| polkit | decides what a program may ask of a system service: whoever sits at the screen may shut down or suspend | Alpine |
| UPower | battery in the panel | Alpine |
| PipeWire, WirePlumber | sound, the volume control and screen sharing; started with the session | Alpine |

**Nothing setuid.** The lock screen asks `/usr/sbin/unix_chkpwd` whether the password is right, and that needs to read
`/etc/shadow`. It does so with the group `shadow`, which has no members and may read this one file (`root:shadow`, 0640;
Debian does the same). It never is root. cig's part is a few lines (`packages/desktop-services/files/chkpwd.c`): it clears the environment,
closes the caller's files and starts Alpine's helper. Alpine's own files are never setuid or setgid on cig.

**The login screen always comes.** SDDM has a race when it switches to its console: a signal of the kernel's that comes a
moment late ends the login screen or the session just started, and SDDM leaves it at that. On cig it starts them
through a small program that keeps these signals away (`packages/plasma/files/vt-signals.c`).

polkit has no password window: what needs an administrator is refused. On cig that is nothing you need every day (the
services that ask do not run here); use `doas` in a terminal.

**Processes stay hidden.** On cig a user sees only their own processes (`hidepid`). polkit must know who asks it, so
its service, and nobody else, is exempt: the group `polkitd`, which has no members. cig's elogind library has a small
patch (`hidden-pid1.patch`), because the original finds no session where users do not see PID 1.

## Settings

- `/etc/sddm.conf.d/`: SDDM. Put your own settings into a file whose name sorts after `cig.conf`.
- `/etc/pam.d/`: `kde` (lock screen). Fingerprint and smartcard readers are not supported; the lock
  screen does not offer them.
- To start with the text login instead: `doas rm /etc/service/sddm`. With the link back
  (`doas ln -s /etc/sv/sddm /etc/service/`) SDDM starts again.
- Logs: `/var/log/sddm`, `/var/log/polkitd`, `/var/log/elogind`, and `~/.local/share/sddm/wayland-session.log`.

Konsole and Dolphin come along, the same packages as from `smoke add` (`alpine-konsole`, `alpine-dolphin`). KDE's shop for
programs, Discover, does not: `smoke` does that here.

Desktop programs run in their boxes here too ([box.md](box.md)); Plasma's own parts do not.

## What does not work

- WiFi in Plasma's settings: it needs NetworkManager, which cig does not run. With iwd: `iwctl` (`station wlan0 scan`, `station wlan0 connect "<name>"`); with wpa_supplicant: `doas wpa_cli` (the steps: README, "No network after booting").
- Settings for the whole system, which would need an administrator's password: Plasma has no window for it here.
- Settings that Plasma changes through a root helper of its own over D-Bus, such as battery charge limits: cig has
  no program that starts such helpers.
- Disks are not mounted by a click, in Dolphin either (no UDisks).

Memory: about 390 MB used at the login screen and 750 MB in Plasma, in a virtual machine without a graphics card
(dwl: under 100 MB).
