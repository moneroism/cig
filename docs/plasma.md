# KDE Plasma

Plasma is the one complete desktop environment cig offers, besides the small compositors (dwl, sway, labwc). It is
optional and off by default: choose it in the installer, or later:

```
smoke add plasma
```

It is Alpine Linux's build of Plasma ([alpine.md](alpine.md)): several hundred packages, over 1 GB installed, checked
by Alpine's signatures and not compiled from source. They lie apart from cig's own files. cig adds the package
`plasma` (services, session, login) and builds `elogind` itself from its signed source.

After installing it the computer starts with a graphical login (SDDM). It offers every installed desktop, so dwl
or sway can be started from there too. The text logins stay on Ctrl+Alt+F1 and F2.

## What only a system with Plasma has

The rest of cig does without these. They come with Plasma because it does not work without them:

| What | Why | Where it comes from |
|---|---|---|
| D-Bus system bus | Plasma's parts talk over it | cig |
| elogind | gives KWin the screen, keyboard and mouse; ends the session | cig, from source |
| PAM | SDDM and the lock screen check the password with it | Alpine |
| polkit | asks for the password when a program wants something only an administrator may do | Alpine |
| UPower | battery in the panel | Alpine |
| PipeWire, WirePlumber | sound and screen sharing; started with the session | Alpine |

**Two more setuid programs**, both cig's own and a few lines long (`packages/plasma/files/suid.c`). Each clears its
environment, closes the caller's files and starts one fixed helper of Alpine's:

- `/usr/sbin/unix_chkpwd`: the lock screen asks it whether the user's own password is right.
- `/usr/lib/polkit-1/polkit-agent-helper-1`: polkit's window asks it whether an administrator's (group `wheel`) is.

Alpine's own files are never setuid on cig.

**Processes stay hidden.** On cig a user sees only their own processes (`hidepid`). polkit must know who asks it, so
its service, and nobody else, is exempt: the group `polkitd`, which has no members. cig's elogind library has a small
patch (`hidden-pid1.patch`), because the original finds no session where users do not see PID 1.

## Settings

- `/etc/sddm.conf.d/`: SDDM. Put your own settings into a file whose name sorts after `cig.conf`.
- `/etc/pam.d/`: `kde` (lock screen), `polkit-1`. Fingerprint and smartcard readers are not supported; the lock
  screen does not offer them.
- To start with the text login instead: `doas rm /etc/service/sddm`. With the link back
  (`doas ln -s /etc/sv/sddm /etc/service/`) SDDM starts again.
- Logs: `/var/log/sddm`, `/var/log/polkitd`, `/var/log/elogind`, and `~/.local/share/sddm/wayland-session.log`.

Desktop programs run in their boxes here too ([box.md](box.md)); Plasma's own parts do not.

## What does not work

- WiFi in Plasma's settings: it needs NetworkManager, which cig does not run. Use `cig-wifi`.
- Settings that Plasma changes through a root helper of its own over D-Bus, such as battery charge limits: cig has
  no program that starts such helpers.
- Disks are not mounted by a click (no UDisks).
- No volume control in the panel.
- A mouse or keyboard plugged in after logging in is only noticed at the next login.

Memory: about 390 MB used at the login screen and 750 MB in Plasma, in a virtual machine without a graphics card
(dwl: under 100 MB).
