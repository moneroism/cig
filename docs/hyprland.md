# Hyprland

A tiling Wayland compositor with animations. Optional: choose it in the installer (then it starts after logging in on
tty1), or `smoke add hyprland` and type `start-hyprland`. With Plasma installed its login screen offers it too.

## What is installed

- **Hyprland from Alpine Linux**, with everything it needs from there (about 140 packages, 320 MB, most of it LLVM for
  Mesa), in `/usr/lib/alpine` apart from cig's own files ([alpine.md](alpine.md)). It draws only with OpenGL, and
  Alpine's Mesa has the drivers for AMD, Intel and NVIDIA (nouveau). In a virtual machine it draws with the processor:
  it works, but costs processor time.
- **`packages/hyprland`**: how it starts, and its settings. One library is cig's: libudev-zero, as there is no udev.
- Nothing runs with rights of its own. The screen and the keyboard come from seatd, as with dwl and sway. Hyprland
  itself is outside `pledge`, like every compositor; the programs started from it are under their limits.

## Settings

`/etc/xdg/hypr/hyprland.conf` loads Hyprland's own defaults and changes what does not exist here: Super+q opens foot,
Super+r opens fuzzel (without it wmenu), and mako, swayidle and swaylock start when they are installed (`smoke add mako
fuzzel swayidle swaylock`). It is used until you have a `~/.config/hypr/hyprland.conf`. Copy it there to add to it.
The keys: `cat /usr/share/cig/shortcuts/hyprland`. PipeWire, if installed, is started by `start-hyprland`: settings
from elsewhere need no line for it.

## Not there

- hyprlock, hypridle, hyprpaper, hyprlauncher, hyprland-guiutils and xdg-desktop-portal-hyprland: Alpine has no
  packages of them. swaylock, swayidle, swaybg and fuzzel do the same work.
- X11 programs (Xwayland) and screen sharing with `flatpak-portals` have not been tried with it.
