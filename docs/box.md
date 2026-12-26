# Boxes: desktop programs that only believe they see your files

Desktop programs from Alpine Linux ([alpine.md](alpine.md)) run in a box. The idea is GrapheneOS's Storage
Scopes: the program is not told "no", it finds a home folder that is its own and empty, and works as
usual. Your real files are out of its reach.

```
smoke box                                  which programs are boxed, and what each sees
smoke box off keepassxc                    this one without a box (on: with one again; all: every program)
smoke box share librewolf ~/Documents/tax  this one may read and change that folder too (unshare: no more)
```

Changes hold from the program's next start. They are root's (doas), so no boxed program can make them.

**What a boxed program sees**
- `~/.boxes/<program>` as its home folder, with the usual folders in it. Settings, history and downloads stay there; deleting the folder
  resets the program.
- `~/Shared`, the one real folder all boxes see, at the same place in the box. Downloads go there.
- The files and folders you name when you start it: `loupe photo.jpg`, or a click in a file manager. It may
  change these, but not see what lies next to them. A program that is already running does not get more files that
  way: use `~/Shared`, or close it first.
- `/usr`, `/etc`, `/proc` and `/sys` to read, the graphics card and sound, a temporary and a runtime folder of
  its own. No camera and no terminals (`smoke box share librewolf /dev/video0` gives it the camera).

**Which programs**: every desktop program from Alpine. Not file managers and terminals, which are of no use in a
box, and not the parts of a desktop such as Plasma's shell, which start other programs. `smoke box on <program>`
boxes those too. A program started by a boxed one runs in the same box. cig's own programs have none;
`pledge -B <name> -- <command>` puts any command in one.

**How**: the start script in `/usr/bin` runs `pledge -B`, which sets `HOME` and the like and has the kernel
(Landlock) refuse everything else. No user namespaces, nothing setuid, no process that stays. The settings are
`/etc/box/default` and `/etc/box/<program>`.

**A trap it knows.** A boxed program could leave a link in `~/Shared` that looks like a photo and leads to a
key in `~/.ssh`; opening it would hand the key over. Such a link is not opened.

## What a box does not do

- The program can reach the network, the clipboard and, through Wayland and PipeWire, whatever the compositor
  and the sound server allow every program.
- Refusing to connect to a socket with a name needs Landlock's ABI 9; cig's kernel (6.18) is older. A boxed program that knows where
  to look can talk to other programs of yours that listen on one. **In sway this matters most: sway's own
  socket starts programs, outside the box.** dwl and labwc have no such socket. An agent for SSH keys and the session
  bus can be reached too.
- It can find out that a file of yours exists, how large it is, and change its mode and times, but not
  read or change what is in it.
- All boxes share `~/Shared`: what one program puts there, another can read.
- It is your user in the box. A hole in the kernel is a way out, as from any sandbox without a virtual
  machine.
