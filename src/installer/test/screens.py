#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
"""screens.py - wrong input, odd orders and changed minds on every screen of the real cig-install
(tui.py), and the mistakes of an --answers file. Nothing is installed: no case gives the final
confirmation. As root on the install medium in a QEMU VM with empty disks of 10, 20, 22, 40 and
64 GiB (docs/testing-installer.md):
    screens.py [-p <cig-install>] [text in a case's name]..."""
import multiprocessing, os, pty, re, signal, subprocess, sys, tempfile, time, traceback

from tui import Failed, Installer, only_in_a_vm

PROGRAM = "/usr/bin/cig-install"
CASES = []
DISK = {}   # size in GiB -> name


def case(name, **how):
    def add(f):
        CASES.append((name, f, how))
        return f
    return add


def disks():
    for d in sorted(os.listdir("/sys/block")):
        if d.startswith(("sd", "nvme")):
            g = int(open("/sys/block/%s/size" % d).read()) >> 21
            DISK.setdefault(g, d)


def identity(t, host="cig", user="ann", pw="secret-1"):
    t.open("Identity")
    t.enter(host)
    t.enter(user)
    t.enter(pw)
    t.enter(pw)
    t.pick("locked")


def swap_of(t, size, kind="A partition"):
    """the swap question: none ("0"), or a kind and its size"""
    if size == "0" and "Afterwards" in t.text():   # no room for swap: not asked
        return
    if size == "0":
        t.pick("None")
    else:
        t.pick(kind)
        t.enter(size)


def use(t, starts="cig", menu="Yes"):
    """the review, then which system starts and whether a menu asks (while the 64 G disk's others stay)"""
    t.see("Now:", "Afterwards")
    t.pick("Use this layout")
    if "Which system starts" in t.text():
        t.pick(starts)
        t.see("Show a menu with both systems")
        t.pick(menu)


def auto(t, size=40, home=True, root="20", swap="0", kind="A partition", way="Erase the disk"):
    t.open("Disk")
    t.pick(DISK[size])
    t.pick(way)
    t.pick("Yes" if home else "No")
    if home:
        t.enter(root)
    swap_of(t, swap, kind)
    use(t)


def in_menu_shows(t, section, *texts):
    v = t.value(section)
    for x in texts:
        if x not in v:
            t.fail("%s shows %r, not %r" % (section, v, x))


# ---------------- Identity ----------------

def bad_name(which, text, why, stays=None):
    """a wrong name is explained and asked again; the right one is then taken"""
    def run(t):
        t.open("Identity")
        if which == "user":
            t.enter("cig")
        t.enter(text)
        if "Enter accept" in t.text() and "not taken" in t.text():   # characters left out: Enter again
            t.key("enter")
        t.see(why)
        t.key("enter")
        t.see("Hostname" if which == "host" else "user name")
        if stays:
            t.see(stays)
        t.enter("right-1")
        if which == "host":
            t.see("user name")
            t.enter("ann")
        t.see("Password for")
    return run


for n, a in {
    "a hostname of 300 characters": ("host", "h" * 300, "300 characters"),
    "a hostname of 64 characters": ("host", "h" * 64, "64 characters"),
    "an empty hostname": ("host", "", "empty"),
    "a hostname with a space": ("host", "my pc", "letters, digits and dashes", "my pc"),
    "a hostname with an underscore": ("host", "my_pc", "letters, digits and dashes", "my_pc"),
    "a hostname with a dot": ("host", "pc.home", "letters, digits and dashes", "pc.home"),
    "a hostname starting with a dash": ("host", "-pc", "dash", "-pc"),
    "a hostname ending with a dash": ("host", "pc-", "dash", "pc-"),
    "a hostname of dashes": ("host", "---", "dash"),
    "a hostname with shell characters": ("host", "$(reboot)", "letters, digits and dashes"),
    "a user name of 300 characters": ("user", "u" * 300, "300 characters"),
    "a user name of 33 characters": ("user", "u" * 33, "33 characters"),
    "an empty user name": ("user", "", "empty"),
    "a user name with a space": ("user", "ann lee", "lowercase", "ann lee"),
    "a user name of blanks": ("user", "   ", "lowercase"),
    "a user name with a capital": ("user", "Ann", "lowercase", "Ann"),
    "a user name starting with a digit": ("user", "1ann", "lowercase", "1ann"),
    "a user name starting with a dash": ("user", "-ann", "lowercase"),
    "a user name with a colon": ("user", "ann:0:0", "lowercase"),
    "a user name with a slash": ("user", "../root", "lowercase"),
    "a user name with a dot": ("user", "ann.lee", "lowercase"),
}.items():
    case(n)(bad_name(*a))

for sysname in ("root nobody daemon bin sys tty wheel audio video input users nogroup unbound chrony sshd tor i2pd "
                "messagebus netdev shadow polkitd sddm _cigbuild").split():
    case("a system account as the user: " + sysname)(bad_name("user", sysname, "system account"))


@case("names at their limits: 63 and 32 characters")
def _(t):
    identity(t, "h" * 63, "u" * 32)
    in_menu_shows(t, "Identity", "h" * 63, "u" * 32)


@case("Unicode in a name is said to be left out, never dropped silently")
def _(t):
    t.open("Identity")
    t.enter("cig")
    t.enter("josé")
    t.see("not taken")           # and the name is not accepted by that Enter
    t.see("user name")
    t.enter("jose")
    t.see("Password for jose")


@case("a password with Unicode is refused, not shortened")
def _(t):
    t.open("Identity")
    t.enter("cig")
    t.enter("ann")
    t.enter("пароль12")
    t.see("not taken")
    t.no("The same password")
    t.enter("secret-1")
    t.see("The same password again")


@case("a password of 300 characters is refused, not shortened")
def _(t):
    t.open("Identity")
    t.enter("cig")
    t.enter("ann")
    t.enter("p" * 300)
    t.see("255")
    t.no("The same password")
    t.enter("p" * 255)
    t.see("The same password again")
    t.enter("p" * 255)
    t.see("Root account")


@case("password mistakes: empty, different, then right")
def _(t):
    t.open("Identity")
    t.enter("cig")
    t.enter("ann")
    t.enter("")
    t.see("can't be empty")
    t.key("enter")
    t.enter("secret-1")
    t.enter("secret-2")
    t.see("did not match")
    t.key("enter")
    t.see("Password for ann")
    t.enter("secret-1")
    t.enter("")
    t.see("did not match")
    t.key("enter")
    t.enter("secret-1")
    t.enter("secret-1")
    t.pick("locked")
    in_menu_shows(t, "Identity", "user ann", "root locked")


@case("the root password: mismatch, then right; and locked again")
def _(t):
    t.open("Identity")
    t.enter("cig")
    t.enter("ann")
    t.enter("secret-1")
    t.enter("secret-1")
    t.pick("with its own password")
    t.enter("root-1")
    t.enter("root-2")
    t.see("did not match")
    t.key("enter")
    t.enter("root-1")
    t.enter("root-1")
    in_menu_shows(t, "Identity", "root with password")
    identity(t)
    in_menu_shows(t, "Identity", "root locked")


@case("the hostname changed later: the rest stays")
def _(t):
    identity(t)
    t.open("Identity")
    t.enter("other")
    t.key("esc")
    in_menu_shows(t, "Identity", "host other", "user ann")


# ---------------- the required steps ----------------

@case("disk, user and time zone cannot be skipped")
def _(t):
    t.see("Choose the disk")
    for _i in range(3):
        t.key("esc")
        t.see("This step is required", "Quit the installer")
        t.no("Continue anyway", "The step before")
        t.key("esc")   # no way around it
        t.see("Choose the disk")
    t.key("esc")
    t.pick("Quit the installer")
    t.pick("No")
    t.see("Choose the disk")
    t.key("esc")
    t.required()
    t.see("Hostname")
    t.enter("cig")
    t.enter("ann")
    t.key("esc")
    t.see("This step is required", "nobody could log in")
    t.pick("The step before")
    t.see("Choose the disk")
    t.key("esc")           # the disk is done: on to what is missing
    t.see("Hostname")
    t.key("esc")
    t.required()
    t.see("Time zone", "Detect it over the network")
    t.key("esc")
    t.see("This step is required", "UTC is one of the choices")
    t.pick("Go back to it")
    t.pick("UTC")
    t.see("Components")
    in_menu_shows(t, "Time zone", "UTC")
    in_menu_shows(t, "Disk", DISK[40])


@case("quitting at a required step leaves with nothing changed")
def _(t):
    t.key("esc")
    t.pick("Quit the installer")
    t.pick("Yes")
    if t.code != 0:
        t.fail("exit %s" % t.code)
    t.see("Nothing was changed")


# ---------------- Time zone ----------------

@case("a time zone by city, by country, and wrong words")
def _(t):
    t.open("Time zone")
    t.pick("Choose it by city")
    t.enter("atlantis")
    t.see("No city or country")
    t.key("enter")
    t.enter("kyiv")
    t.see("Europe/Kyiv", "Ukraine")
    t.pick("Europe/Kyiv")
    t.see("there now. Is that right?")
    t.pick("No")
    t.enter("new york")
    t.pick("America/New_York")
    t.pick("Yes")
    in_menu_shows(t, "Time zone", "America/New_York")
    t.open("Time zone")
    t.see("as chosen")
    t.pick("Choose it by city")
    t.enter("")            # the whole list
    t.key("end")
    t.see("Pacific/Wallis")
    t.key("esc", "esc", "esc")
    in_menu_shows(t, "Time zone", "America/New_York")


@case("the time zone of a system that is there is suggested")
def _(t):
    t.pick(DISK[64])
    t.pick("Erase the disk")
    t.pick("Yes")
    t.enter("20")
    t.pick("None")
    use(t)
    t.key("esc")
    t.required()
    t.see("Europe/Paris", "as Void Linux on this computer has it")
    t.key("enter")
    t.see("Europe/Paris", "Is that right?")
    t.key("enter")
    in_menu_shows(t, "Time zone", "Europe/Paris")


# ---------------- Disk ----------------

def number(field, text, why, right="20"):
    """a wrong size is explained and asked again with the disk still chosen"""
    def run(t):
        t.open("Disk")
        t.pick(DISK[40])
        t.pick("Erase the disk")
        t.pick("Yes")
        if field == "swap":
            t.enter("20")
            t.pick("A partition")
        t.enter(text)
        t.see(why)
        t.key("enter")
        t.see("Swap" if field == "swap" else "Size of the system partition")
        t.enter("1" if field == "swap" else right)
        if field == "root":
            t.see("Swap")
            t.pick("None")
        use(t)
        in_menu_shows(t, "Disk", DISK[40], "/ 20G", "/home")
    return run


for n, a in {
    "a system partition of 50 G on a 40 G disk": ("root", "50", "20 to 38"),
    "a system partition as large as the disk": ("root", "40", "20 to 38"),
    "a system partition of 0": ("root", "0", "20 to 38"),
    "a system partition of 19 G": ("root", "19", "20 to 38"),
    "a negative system partition": ("root", "-30", "whole number"),
    "a fractional system partition": ("root", "30.5", "whole number"),
    "a system partition in words": ("root", "thirty", "whole number"),
    "a system partition with rubbish after it": ("root", "30abc", "whole number"),
    "an empty system partition": ("root", "", "whole number"),
    "a system partition of 2^64 + 30": ("root", "18446744073709551646"[:15], "20 to 38"),
    "400 G of swap on a 40 G disk": ("swap", "400", "1 to 18"),
    "negative swap": ("swap", "-1", "whole number"),
    "fractional swap": ("swap", "4.5", "whole number"),
    "swap in words": ("swap", "lots", "whole number"),
    "empty swap": ("swap", "", "whole number"),
    "swap of 2^32 G": ("swap", "4294967296", "1 to 18"),
    "swap of 2^32 + 4 G": ("swap", "4294967300", "1 to 18"),
    "swap that leaves nothing for /home": ("swap", "20", "1 to 18"),
}.items():
    case(n)(number(*a))


@case("sizes with a G are understood")
def _(t):
    auto(t, root="25G", swap="4g")
    in_menu_shows(t, "Disk", "/ 25G", "swap 4G")


@case("the largest sizes the question allows are accepted")
def _(t):
    auto(t, root="38", swap="0")
    in_menu_shows(t, "Disk", "/ 38G")
    auto(t, root="20", swap="18")
    in_menu_shows(t, "Disk", "/ 20G", "swap 18G")


@case("50 G of system on the 20 G disk: the disk is said to be too small")
def _(t):
    t.open("Disk")
    t.pick(DISK[20])
    t.see("too small", "20G", "512M")
    t.key("enter")
    t.see("Choose the disk")
    t.pick(DISK[40])
    t.see("Erase the disk")


@case("a 10 G disk is refused with the reason")
def _(t):
    t.open("Disk")
    t.pick(DISK[10])
    t.see("too small")
    t.key("enter")
    t.see("Choose the disk")


@case("a 22 G disk: the smallest /home, or 1 G of swap")
def _(t):
    t.open("Disk")
    t.pick(DISK[22])
    t.pick("Erase the disk")
    t.pick("Yes")
    t.see("20 to 20")
    t.enter("20")          # no swap question: nothing is left for it
    t.no("Choose the type of swap")
    use(t)
    in_menu_shows(t, "Disk", DISK[22], "/ 20G", "/home 1.5G")
    t.open("Disk")
    t.pick(DISK[22])
    t.pick("Erase the disk")
    t.pick("No")
    t.pick("A partition")
    t.enter("2")
    t.see("from 1 to 1")
    t.key("enter")
    t.enter("1")
    use(t)
    in_menu_shows(t, "Disk", DISK[22], "/ 20.5G", "swap 1G")


@case("Esc at any question of a second visit keeps the finished layout")
def _(t):
    auto(t, root="25", swap="2")
    before = t.value("Disk")
    for steps in (lambda: None, lambda: t.pick(DISK[64]), lambda: (t.pick(DISK[64]), t.pick("Erase the disk")),
                  lambda: (t.pick(DISK[64]), t.pick("Erase the disk"), t.pick("Yes")),
                  lambda: (t.pick(DISK[64]), t.pick("Erase the disk"), t.pick("Yes"), t.enter("30")),
                  lambda: (t.pick(DISK[64]), t.pick("By hand"))):
        t.open("Disk")
        steps()
        t.key("esc")
        after = t.value("Disk")
        if after != before:
            t.fail("the layout was %r, is %r" % (before, after))


@case("another disk, then the first one again")
def _(t):
    auto(t)
    auto(t, size=64, root="40")
    in_menu_shows(t, "Disk", DISK[64], "/ 40G")
    auto(t, home=False)
    in_menu_shows(t, "Disk", DISK[40], "/ 39.5G")


def add(t, kind, size, mount=None):
    t.pick("Add a partition")
    t.pick(kind)
    t.enter(size)
    if mount:
        t.pick(mount)


def custom(t, size=40, empty=True):
    t.open("Disk")
    t.pick(DISK[size])
    t.pick("By hand")
    t.wait_for("Add a partition", 20)
    if empty and any(w in t.text() for w in (" keep ", " create ")):   # an earlier install, or the layout chosen before
        t.pick("Erase all")
        t.pick("Yes")


def wrong_size(text, why):
    def run(t):
        custom(t)
        add(t, "linux", text)
        t.see(why)
        t.key("enter")
        t.see("Size, e.g.")
        t.enter("25G")
        t.see("Where the new system uses")
        t.pick("/ ")
        t.see("25G")
    return run


for n, a in {
    "a partition of 0": ("0G", "whole number"),
    "a negative partition": ("-5G", "whole number"),
    "a fractional partition": ("1.5G", "whole number"),
    "a partition without a unit": ("40", "M, G or T"),
    "a partition of nonsense": ("big", "whole number"),
    "an empty size": ("", "whole number"),
    "a partition with an unknown unit": ("40X", "M, G or T"),
    "a partition of 2^64 G": ("99999999999999999999G", "too large"),
}.items():
    case("custom: " + n)(wrong_size(*a))


@case("custom: 50 G on the 40 G disk, corrected by deleting it")
def _(t):
    custom(t)
    add(t, "ESP", "512M", "/boot")
    add(t, "linux", "50G", "/ ")
    t.see("not enough free space for partition 2 (/, 50G)")
    t.pick("Done")
    t.see("not enough free space")
    t.key("enter")
    t.pick("50G")
    t.pick("Delete")
    add(t, "linux", "rest", "/ ")
    t.pick("Done")
    use(t)
    in_menu_shows(t, "Disk", "/boot", "39.5G")


@case("custom: 400 G of swap on the 40 G disk")
def _(t):
    custom(t)
    add(t, "ESP", "512M", "/boot")
    add(t, "linux", "20G", "/ ")
    add(t, "swap", "400G", "swap")
    t.see("not enough free space for partition 3 (swap, 400G)")


@case("custom: every missing or conflicting part is named, and stays editable")
def _(t):
    custom(t)
    t.pick("Done")
    t.see("exactly one partition must be mounted at /", "exactly one ESP")
    t.key("enter")
    add(t, "ESP", "50M", "/boot")
    add(t, "linux", "5G", "/ ")
    t.pick("Done")
    t.see("needs at least 20G", "the ESP needs at least 100M")
    t.key("enter")
    add(t, "linux", "rest", "/home")
    add(t, "linux", "rest", "not used")
    t.pick("Done")
    t.see("only one partition can take the rest")


@case("custom: a second partition for / takes the place of the first")
def _(t):
    custom(t)
    add(t, "ESP", "512M", "/boot")
    add(t, "linux", "20G", "/ ")
    add(t, "linux", "15G", "/ ")
    n = sum(1 for l in t.lines() if " / " in l and "create" in l)
    if n != 1:
        t.fail("%d partitions are /" % n)


@case("custom: a tiny /home is refused")
def _(t):
    custom(t)
    add(t, "ESP", "512M", "/boot")
    add(t, "linux", "20G", "/ ")
    add(t, "linux", "1M", "/home")
    t.pick("Done")
    t.see("/home needs at least")


@case("custom: visited again, the finished layout is still there to edit")
def _(t):
    custom(t)
    add(t, "ESP", "512M", "/boot")
    add(t, "linux", "25G", "/ ")
    t.pick("Done")
    use(t)
    before = t.value("Disk")
    custom(t, empty=False)
    t.see("25G")
    t.key("esc")
    if t.value("Disk") != before:
        t.fail("the layout changed")


@case("custom: 60 partitions stay usable on a small screen", rows=25, cols=80)
def _(t):
    custom(t, 64)
    for i in range(12):
        add(t, "linux", "1G", "not used")
    t.pick("Done")
    t.see("exactly one")


# ---------------- order, skipping, changing ----------------

@case("a mistake in a section never moves on to the next one")
def _(t):
    t.open("Disk")
    t.pick(DISK[10])
    t.key("enter")
    t.no("Hostname")
    t.open("Identity")
    t.enter("bad name")
    t.key("enter")
    t.see("Hostname")


@case("every section opened and left with Esc, three times over")
def _(t):
    for _i in range(3):
        for s in ("Disk", "Identity", "Time zone", "Components", "Hardware", "Security", "Build", "Libre-meter"):
            t.open(s)
            t.key("esc")
    in_menu_shows(t, "Disk", DISK[40], "/ 20G")
    in_menu_shows(t, "Identity", "user ann")


@case("settings survive walking through everything twice")
def _(t):
    auto(t, root="25", swap="3")
    identity(t, "box", "zoe")
    first = [t.value(s) for s in ("Disk", "Identity", "Time zone", "Components", "Hardware", "Security", "Build")]
    for _i in range(2):
        for s in ("Disk", "Identity", "Components", "Hardware", "Security", "Build", "Libre-meter"):
            t.open(s)
            t.key("esc")
    t.menu()
    last = [t.value(s) for s in ("Disk", "Identity", "Time zone", "Components", "Hardware", "Security", "Build")]
    if first != last:
        t.fail("before %r\nafter %r" % (first, last))


@case("a wrong confirmation changes nothing")
def _(t):
    auto(t)
    identity(t)
    for wrong in ("", "yes", DISK[64], "/dev/" + DISK[40], DISK[40].upper()):
        t.menu()
        t.pick("Install ")
        t.see("WILL BE ERASED")
        t.enter(wrong)
        t.see("Nothing was changed")
        t.key("enter")
    in_menu_shows(t, "Identity", "user ann")


@case("Esc at the confirmation goes back to the menu")
def _(t):
    auto(t)
    identity(t)
    t.menu()
    t.pick("Install ")
    t.key("esc")
    t.see("Nothing was changed")
    t.key("enter")
    in_menu_shows(t, "Disk", DISK[40])


@case("quit: no stays, yes leaves with nothing changed")
def _(t):
    t.menu()
    t.pick("Quit")
    t.pick("No")
    t.see("choose a section")
    t.key("esc")
    t.pick("Yes")
    if t.code != 0:
        t.fail("exit %s" % t.code)
    t.see("Nothing was changed")


@case("a desktop chosen for login and then unticked")
def _(t):
    t.open("Components")
    t.tick("labwc")
    t.key("enter")
    if "start at boot" in t.text():
        t.key("enter")
    t.pick("labwc")
    in_menu_shows(t, "Components", "at login labwc")
    t.open("Components")
    t.tick("labwc")
    t.key("enter")
    if "desktop at login" in t.text():
        t.key("enter")
    if "at login labwc" in t.value("Components"):
        t.fail("the unticked desktop still starts")


@case("desktops of Alpine's packages: Hyprland starts after logging in, Plasma and GNOME have their own login")
def _(t):
    for name, shown in (("hyprland", "at login hyprland"), ("plasma", "at login graphical"),
                        ("gnome", "at login graphical")):
        t.open("Components")
        t.tick(name)
        t.key("enter")
        for _i in range(4):   # the questions after the list
            if "choose a section" in t.text():
                break
            if "desktop at login" in t.text():
                t.pick(name)
            elif "Install gnome?" in t.text():   # its notice: NetworkManager
                t.pick("Yes")
            else:
                t.key("enter")
        in_menu_shows(t, "Components", shown)


@case("a component that changes the whole system: the warning, No, then Yes")
def _(t):
    login = re.search(r"at login \w+", t.value("Components")).group()
    for answer in ("No", "Yes"):
        t.open("Components")
        t.tick("flatpak")
        t.key("enter")
        t.see("user namespaces", "for the whole system")
        t.pick(answer)
        for _ in range(3):   # the questions after the list
            if "choose a section" not in t.text():
                t.key("enter")
        got = t.value("Components")
        if ("flatpak" in got) != (answer == "Yes") or login not in got:
            t.fail("after %s: %s" % (answer, got))
    t.open("Components")   # chosen: not asked again
    t.key("enter")
    t.no("user namespaces")


@case("components: what one needs is chosen with it, and goes with it")
def _(t):
    t.open("Components")
    t.goto("] gnome ")
    t.see("gnome: nothing else here has to be chosen for it")
    t.tick("flatpak-portals")
    t.see("flatpak-portals brings along: ", "[x] flatpak-portals", "[+] flatpak ")
    t.key("up")   # flatpak: the line above
    t.see("flatpak comes along: needed by flatpak-portals")
    t.key("space")   # chosen itself, then not: still needed
    t.see("[x] flatpak ", "flatpak brings along: pipewire")
    t.key("space")
    t.see("[+] flatpak ")
    t.tick("[x] flatpak-portals")
    t.see("[ ] flatpak-portals", "[ ] flatpak ")
    t.key("enter")
    for _i in range(3):
        if "choose a section" not in t.text():
            t.key("enter")
    if "flatpak" in t.value("Components"):
        t.fail("still chosen: " + t.value("Components"))


@case("components: the warning of one that comes along, No, then Yes")
def _(t):
    for answer in ("No", "Yes"):
        t.open("Components")
        t.tick("flatpak-portals")
        t.key("enter")
        for _i in range(3):   # its own question, then Flatpak's
            if "user namespaces" in t.text():
                break
            t.pick("Yes")
        t.see("flatpak-portals needs flatpak", "for the whole system")
        t.pick(answer)
        for _i in range(3):
            if "choose a section" not in t.text():
                t.key("enter")
        got = t.value("Components")
        if ("flatpak" in got) != (answer == "Yes"):
            t.fail("after %s: %s" % (answer, got))


@case("components: Tor comes along with torsocks: started at boot is asked")
def _(t):
    t.open("Components")
    t.tick("torsocks")
    t.see("[+] tor ")
    t.key("enter")
    t.see("start at boot", "[ ] tor")


@case("components: SwayFX takes sway's place: never both")
def _(t):
    t.open("Components")
    for x in ("] sway ", "] swayfx "):
        t.tick(x)
    t.key("enter")
    t.see("Install swayfx?")   # its notice: only with a 3D driver
    t.pick("Yes")
    t.see("Components: one of two", "swayfx is installed instead of sway")
    t.pick("swayfx")
    t.menu()
    in_menu_shows(t, "Components", " swayfx")
    if " sway " in t.value("Components") + " ":
        t.fail("both are chosen: " + t.value("Components"))


@case("components: a search without a match, and back")
def _(t):
    t.open("Components")
    t.type("/")
    t.type("zzzz")
    t.see("nothing matches")
    t.key("space", "enter", "down", "space", "esc")
    t.see("Always installed")
    t.no("nothing matches")


@case("Layer 3 left at its passphrase: the kernel choice stays")
def _(t):
    t.open("Build")
    t.key("enter")
    t.pick("generic")
    t.pick("Yes")
    t.wait_for("Build: updates|Enter continue", 60)
    t.see("Build: updates")
    t.menu()
    in_menu_shows(t, "Build", "kernel generic")
    t.open("Security")
    t.tick("Layer 3")
    t.key("enter")
    while "Enter continue" in t.text():
        t.key("enter")
    t.see("passphrase")
    t.key("esc")
    in_menu_shows(t, "Build", "kernel generic")
    in_menu_shows(t, "Security", "(only signed files run) off")


@case("the read-only /usr: on by default, switched off and on again")
def _(t):
    in_menu_shows(t, "Security", "read-only /usr on")
    for now in ("off", "on"):
        t.open("Security")
        t.tick("only smoke changes")
        t.key("enter")
        while "Enter continue" in t.text():
            t.key("enter")
        in_menu_shows(t, "Security", "read-only /usr " + now)


@case("Layer 3 with a mistyped passphrase, then right: the kernel is compiled")
def _(t):
    t.open("Security")
    t.tick("Layer 3")
    t.key("enter")
    while "Enter continue" in t.text():
        t.key("enter")
    t.pick("once per boot")
    t.enter("sign-1")
    t.enter("sign-2")
    t.see("did not match")
    t.key("enter")
    t.enter("sign-1")
    t.enter("sign-1")
    in_menu_shows(t, "Security", "(only signed files run) on")
    t.open("Build")
    t.key("enter")
    t.pick("generic")
    t.see("Layer 3 is on")


# ---------------- small screens and odd keys ----------------

@case("80x24: every section's choices are visible", rows=24, cols=80)
def _(t):
    for section, choice in (("Security", "Layer 1: only installed"), ("Build", "compile everything")):
        t.open(section)
        t.goto(choice)
        if not t.selected():
            t.fail("no choice is visible")
        t.key("esc")


@case("80x24: a name longer than the line can be typed and corrected", rows=24, cols=80)
def _(t):
    t.open("Identity")
    t.clear()
    t.type("h" * 200)
    t.see("Enter accept")
    t.raw("\x7f" * 80)
    t.raw("\x7f" * 80)
    t.raw("\x7f" * 80)
    t.enter("fine")
    t.see("user name")


@case("function keys, arrows and Tab in a field do nothing")
def _(t):
    t.open("Identity")
    t.clear()
    t.type("ab")
    t.key("left", "right", "up", "tab", "f5", "home", "end")
    t.type("c")
    t.see("> abc")
    t.key("enter")
    t.see("user name")


@case("a second cig-install is refused while one runs")
def _(t):
    r = subprocess.run([PROGRAM], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=20)
    if r.returncode != 1 or "another cig-install is running" not in r.stderr:
        t.fail("exit %d: %s" % (r.returncode, r.stderr))
    t.menu()


@case("the terminal goes away: the installer ends instead of spinning", tui=False)
def _(_t):
    pid, fd = pty.fork()
    if pid == 0:
        signal.signal(signal.SIGHUP, signal.SIG_IGN)
        os.execve(PROGRAM, [PROGRAM], dict(os.environ, TERM="linux"))
    time.sleep(2)
    os.read(fd, 65536)
    os.close(fd)
    for _i in range(30):
        time.sleep(0.1)
        if os.waitpid(pid, os.WNOHANG)[0]:
            return
    os.kill(pid, signal.SIGKILL)
    os.waitpid(pid, 0)
    raise Failed("still running 3 s after its terminal was closed")


# a WiFi card that finds no network: any interface called wlan0, in a network of its own
WLAN = ("mount --make-rprivate /; mount -t sysfs sysfs /sys; mount -t tmpfs t /run; mount -t tmpfs t /tmp; "
        "ip link add wlan0 type dummy; exec " + PROGRAM)


@case("WiFi without a scan: names and passwords at their limits, changed and left from the menu", tui=False)
def _(_t):
    t = Installer("/usr/bin/unshare", args=["-n", "-m", "sh", "-c", WLAN])
    try:
        t.pick("Yes")
        t.wait_for("No scan was possible", 20)
        t.pick("Other network")
        t.enter("n" * 33)
        t.see("at most 32 characters")
        t.key("enter")
        t.see("n" * 33)                       # what was typed is still there
        t.enter("n" * 32)
        for bad in ("", "seven-7", "x" * 64):
            t.enter(bad)
            t.see("8 to 63 characters")
            t.key("enter")
        t.enter("eight-88")
        if "n" * 32 not in t.value("WiFi network"):
            t.fail("the menu does not show the network")
        t.open("WiFi network")                # left with Esc at each step: nothing changes
        t.wait_for("No scan was possible", 20)
        t.pick("Other network")
        t.enter("other")
        t.see("Password for other")
        t.key("esc")
        if "n" * 32 not in t.value("WiFi network"):
            t.fail("Esc at the password lost the network")
        t.open("WiFi network")
        t.wait_for("No scan was possible", 20)
        t.pick("Other network")
        t.enter("My net 'x' \"y\"")
        t.enter("p" * 63)
        if "My net 'x' \"y\"" not in t.value("WiFi network"):
            t.fail("the second network is not taken")
    finally:
        t.end()


# no network at all: a network of its own with nothing in it
ALONE = "mount --make-rprivate /; mount -t sysfs sysfs /sys; mount -t tmpfs t /run; mount -t tmpfs t /tmp; %sexec " + PROGRAM


@case("no WiFi card and no cable, packages on the medium: said, and that it installs without", tui=False)
def _(_t):
    t = Installer("/usr/bin/unshare", args=["-n", "-m", "sh", "-c", ALONE % ""])
    try:
        t.wait_for("No WiFi card was found", 30)
        t.see("carries cig's packages")
        t.key("enter")
        if "no card found" not in t.value("Hardware"):
            t.fail("the menu does not say so")
    finally:
        t.end()


@case("no WiFi card and no cable, a medium without packages: said that they come from the network", tui=False)
def _(_t):
    t = Installer("/usr/bin/unshare", args=["-n", "-m", "sh", "-c", ALONE % "mount -t tmpfs t /var/cig/pkgs; "])
    try:
        t.wait_for("no WiFi device found", 30)
        t.see("carries none", "USB tethering")
        t.no("carries cig's packages")
    finally:
        t.end()


# ---------------- Alpine's list over a network that does not answer ----------------

def cmdlines():
    for p in os.listdir("/proc"):
        try:
            yield open("/proc/%s/cmdline" % p, "rb").read() if p.isdigit() else b""
        except OSError:
            pass


SLOW = ("mount --make-rprivate /; mount -t tmpfs t /run; mount -t tmpfs t /tmp; printf '%%s\\n' '#!/bin/sh' "
        "'case \"$*\" in *--index*) sleep %d; ;; esac; exit 1' > /tmp/c; chmod 755 /tmp/c; "
        "mount --bind /tmp/c $(readlink -f /usr/share/cig/cigbuild); exec " + PROGRAM)


@case("Alpine's list is not coming: Esc cancels, nothing goes on running, and it can be opened again", tui=False)
def _(_t):
    nap = 7000 + os.getpid() % 1000   # found again by its number
    t = Installer("/usr/bin/unshare", args=["-m", "sh", "-c", SLOW % nap])
    try:
        t.menu()
        for _i in range(2):
            if not _i:
                t.open("Components")
                t.tick("labwc")
                t.key("tab")
                t.tick("firefox-esr")
                t.key("tab", "tab")       # back up to the first line of the part
            t.pick("SHOW ALL")
            t.see("Fetching", "Esc: cancel")
            t.key("down")                 # another key does nothing
            t.see("Fetching")
            t.key("esc")
            t.wait_for("ALPINE PACKAGES BELOW", 2)
            if any(b"sleep\0%d\0" % nap == c for c in cmdlines()):
                t.fail("the fetch still runs")
        t.goto("[x] firefox-esr")         # nothing ticked is lost
        t.key("enter")
        in_menu_shows(t, "Components", "labwc", "Alpine: firefox-esr")
    finally:
        t.end()


@case("cig's and Alpine's packages on one page: a wide line between, Tab, the search, untick")
def _(t):
    t.open("Components")
    t.no("ALPINE PACKAGES BELOW", "Fetching")   # Alpine's server is not asked by itself
    t.key("tab")
    t.see("=" * 40, "ALPINE PACKAGES BELOW", "SHOW ALL", "Web browsers")
    t.tick("claws-mail")
    t.key("tab")
    t.no("ALPINE PACKAGES BELOW")
    t.type("/gimp")
    t.see("ALPINE PACKAGES BELOW", "edit photos")
    t.key("enter")
    t.tick("gimp")
    t.key("esc")
    t.see("claws-mail")
    t.key("enter")
    in_menu_shows(t, "Components", "Alpine: ", "claws-mail", "gimp")
    t.open("Components")
    t.key("tab")
    t.tick("[x] claws-mail")
    t.key("enter")
    if "claws-mail" in t.value("Components"):
        t.fail("still chosen")


@case("all of Alpine's packages (needs a network): fetched, searched, ticked; none is there twice")
def _(t):
    t.open("Components")
    t.key("tab")
    t.pick("SHOW ALL")
    t.wait_for("ALPINE PACKAGES BELOW", 90)
    t.no("SHOW ALL")
    t.type("/figlet")
    t.key("enter")
    t.see("All of Alpine")
    t.tick("figlet")
    t.key("esc")
    t.type("/Firefox web browser")
    t.no("All of Alpine")   # only among the well-known ones
    t.key("esc")
    t.key("enter")
    in_menu_shows(t, "Components", "figlet")


# ---------------- the clock ----------------

def clock_at(built):
    """the installer on a medium that was built then: the computer's own clock stays"""
    return ["-m", "sh", "-c", "mount --make-rprivate /; mount -t tmpfs t /run; mount -t tmpfs t /tmp; "
            "cp /usr/pkg/INVENTORY /tmp/i; touch -d '%s' /tmp/i; mount --bind /tmp/i /usr/pkg/INVENTORY; "
            "exec %s" % (built, PROGRAM)]


@case("a clock years ahead of the medium: asked, wrong dates refused, Enter keeps it", tui=False)
def _(_t):
    t = Installer("/usr/bin/unshare", args=clock_at("2020-01-01 00:00"))
    try:
        t.see("clock says", "more than three years after")
        for bad in ("", "tomorrow", "2026-02-31 10:00", "2026-13-01 10:00", "2026-12-26 25:00", "1999-01-01 00:00",
                    "2026-12-26", "2026-12-26 10:00 x"):
            t.enter(bad)
            t.see("Not a date and time")
            t.key("enter")
            t.see("clock says")
        t.key("esc")
        t.menu()
    finally:
        t.end()


@case("a clock behind the medium: asked, Esc leaves it", tui=False)
def _(_t):
    t = Installer("/usr/bin/unshare", args=clock_at("2090-01-01 00:00"))
    try:
        t.see("clock was behind")
        t.key("esc")
        t.menu()
    finally:
        t.end()


# ---------------- a disk with other systems (others(), 64 G: Windows' boot files, a Linux, 40 G free) ----------------

def beside(t, way):
    t.open("Disk")
    t.see("Void Linux")
    t.pick(DISK[64])
    t.see("On it: ", "Void Linux", "free 4")
    t.pick(way)


@case("others: alongside is offered first, keeps every partition and gives cig an ESP of its own")
def _(t):
    t.open("Disk")
    t.pick(DISK[64])
    if "alongside" not in t.selected():
        t.fail("alongside is not the suggestion")
    t.key("enter")
    t.pick("Yes")
    t.enter("25")
    swap_of(t, "2")
    t.see("stays as it is", "starts Windows", "Void Linux", "created: /boot (ESP)", "created: /home", "created: swap")
    t.no("DELETED", "FORMATTED")
    use(t)
    in_menu_shows(t, "Disk", DISK[64], "/ 25G new", "/boot 512M new", "swap 2G new")


@case("others: more than the free space is refused by the numbers it names")
def _(t):
    beside(t, "Install alongside")
    t.pick("Yes")
    t.enter("50")
    t.see("whole number of G (GiB) from 20 to 40")


@case("others: a swap file with a size takes no partition")
def _(t):
    beside(t, "Install alongside")
    t.pick("No")
    swap_of(t, "3", "A file")
    t.see("swapfile", "3G", "created: a file on /")
    t.no("created: swap")
    use(t)


@case("others: which system starts by itself is asked, also when cig goes on another disk")
def _(t):
    t.open("Disk")
    t.pick(DISK[40])
    t.pick("Erase the disk")
    t.pick("No")
    swap_of(t, "0")
    t.pick("Use this layout")
    t.see("Which system starts")
    t.pick("The system that starts now")
    t.pick("No")
    in_menu_shows(t, "Disk", DISK[40], "starts by itself: the other system;")


@case("others: erasing their disk names each of them as lost, and asks nothing about starting")
def _(t):
    beside(t, "Erase the disk")
    t.pick("No")
    swap_of(t, "0")
    t.see("DELETED, its data is lost", "Void Linux", "starts Windows")
    t.pick("Use this layout")
    t.no("Which system starts")


@case("others: no room to install alongside on a full disk, and nothing to be next to on an empty one")
def _(t):
    t.open("Disk")
    t.pick(DISK[40])
    t.see("The disk is empty.")
    t.pick("Install alongside")
    t.see("nothing on this disk to install next to")


@case("others: existing partitions get a job each; the shared ESP keeps the others' files")
def _(t):
    beside(t, "Use existing partitions")
    t.see("The system partition (/)", "Void Linux")
    t.goto("Void Linux")
    t.key("enter")
    t.see("The ESP")
    t.pick("starts Windows")
    t.see("/home, the users' files")
    t.pick("On the system partition")
    t.pick("No swap partition")
    t.enter("0")
    t.see("FORMATTED, its data is lost: /", "stays, used as /boot")
    use(t)
    in_menu_shows(t, "Disk", "/ 21G format", "/boot 600M keep")


@case("others: Change it by hand opens the same layout in the editor, and comes back to the review")
def _(t):
    beside(t, "Install alongside")
    t.pick("No")
    swap_of(t, "0")
    t.pick("Change it by hand")
    t.see("create", "keep", "Swap file on /: none")
    t.pick("Swap file on /")
    t.enter("2")
    t.see("Swap file on /: 2G")
    t.pick("Done")
    t.see("Afterwards", "swapfile")
    use(t)


@case("others: the confirmation lists every partition, what stays, and which system starts")
def _(t):
    beside(t, "Install alongside")
    t.pick("No")
    swap_of(t, "0")
    t.pick("Use this layout")
    t.pick("The system that starts now")
    t.see("Show a menu with both systems")
    t.pick("Yes")
    in_menu_shows(t, "Disk", "starts by itself: the other system (boot menu)")
    identity(t)
    t.menu()
    t.pick("Install ")
    t.see("is deleted or formatted: every partition there stays", "starts Windows", "stays as it is", "Void Linux",
          "created: /boot (ESP)", "Starts by itself: the other system, after 5 seconds in a menu", "Type the disk name")
    t.enter("no")
    t.see("Nothing was changed")


@case("a swap file where the system partition has no room for one: said, and asked again")
def _(t):
    t.open("Disk")
    t.pick(DISK[40])
    t.pick("Erase the disk")
    t.pick("Yes")
    t.enter("20")
    t.pick("A file")
    t.see("no room for a swap file")
    t.key("enter")
    t.see("Choose the type of swap")


@case("by hand: a folder for data: only allowed places, no place twice")
def _(t):
    custom(t)
    add(t, "ESP", "512M", "/boot")
    add(t, "linux", "20G", "/ ")
    for wrong in ("/usr", "/etc/x", "/mnt/../etc", "relative", ""):
        t.pick("Add a partition")
        t.pick("linux")
        t.enter("5G")
        t.pick("a folder for data")
        t.enter(wrong)
        t.see("Not possible")
        t.key("enter")
        t.enter("/mnt/a%d" % len(wrong))
        t.see("/mnt/a%d" % len(wrong))
        break_even = [l for l in t.lines() if "/mnt/a" in l]
        t.pick("/mnt/a%d" % len(wrong))
        t.pick("Delete")
        if not break_even:
            t.fail("the folder is not in the list")
    add(t, "linux", "5G")
    t.pick("a folder for data")
    t.enter("/data")
    add(t, "linux", "5G")
    t.pick("a folder for data")
    t.enter("/data")
    t.see("already")


@case("by hand: a swap file too large for the system partition is named")
def _(t):
    custom(t)
    add(t, "ESP", "512M", "/boot")
    add(t, "linux", "21G", "/ ")
    t.pick("Swap file on /")
    t.enter("8")
    t.pick("Done")
    t.see("needs 28G: 20G, and 8G for the swap file")


@case("others: Esc at every question of the new ways changes nothing", rows=24, cols=80)
def _(t):
    for steps in (("Install alongside",), ("Install alongside", "No"), ("Install alongside", "No", "None"),
                  ("Use existing partitions",), ("Use existing partitions", "Void Linux"),
                  ("Use existing partitions", "Void Linux", "starts Windows")):
        before = t.value("Disk")
        t.open("Disk")
        t.pick(DISK[64])
        for x in steps:
            t.pick(x)
        t.key("esc")
        if t.value("Disk") != before:
            t.fail("Disk shows %s, before %s" % (t.value("Disk"), before))


# ---------------- the answers file ----------------

VALID = {"disk": 40, "erase": 40, "user": "ann", "password": "secret-1"}


def answers(expect, change=None, raw=None, extra=(), mode=0o600, code=1):
    """a file with one mistake: refused with the reason, before anything is touched"""
    def run(_t):
        a = dict(VALID, **(change or {}))
        text = "".join("%s = %s\n" % (k, DISK.get(v, v) if k in ("disk", "erase") else v)
                       for k, v in a.items() if v is not None)
        text += "".join(e + "\n" for e in extra)
        if raw is not None:
            text = raw(text)
        with tempfile.NamedTemporaryFile("wb", delete=False) as f:
            f.write(text if isinstance(text, bytes) else text.encode())
        os.chmod(f.name, mode)
        r = subprocess.run([PROGRAM, "--check", f.name], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60)
        os.unlink(f.name)
        out = r.stdout + r.stderr
        if r.returncode != code or expect not in out:
            raise Failed("exit %d, wanted %d and %r:\n%s" % (r.returncode, code, expect, out[-900:]))
    return run


for n, a in {
    "no user": dict(expect="user and password are required", change={"user": None}),
    "no password": dict(expect="user and password are required", change={"password": None}),
    "an empty password": dict(expect="empty or too long password", change={"password": ""}),
    "a password of 300 characters": dict(expect="empty or too long password", change={"password": "p" * 300}),
    "a user name of 300 characters": dict(expect="32", change={"user": "u" * 300}),
    "a system account as user": dict(expect="system account", change={"user": "messagebus"}),
    "a user name in Cyrillic": dict(expect="user name", change={"user": "аня"}),
    "a hostname of 64 characters": dict(expect="63", change={"hostname": "h" * 64}),
    "a hostname ending with a dash": dict(expect="dash", change={"hostname": "pc-"}),
    "an empty hostname": dict(expect="hostname", change={"hostname": ""}),
    "erase names another disk": dict(expect="both required", change={"erase": 64}),
    "no erase": dict(expect="both required", change={"erase": None}),
    "a disk with a path": dict(expect="disk name", change={"disk": "/dev/sda", "erase": "/dev/sda"}),
    "a partition as the disk": dict(expect="no disk", change={"disk": "sda1", "erase": "sda1"}),
    "a disk that is not there": dict(expect="no disk", change={"disk": "sdz", "erase": "sdz"}),
    "the medium itself as the disk": dict(expect="runs this system", change={"disk": "sr0", "erase": "sr0"}),
    "a RAM disk as the disk": dict(expect="not a disk to install on", change={"disk": "ram0", "erase": "ram0"}),
    "a 10 G disk": dict(expect="too small", change={"disk": 10, "erase": 10}),
    "a 20 G disk": dict(expect="too small", change={"disk": 20, "erase": 20}),
    "a blank after the password": dict(expect="blanks before or after", change={"password": "secret-1 "}),
    "blanks before the password": dict(expect="blanks before or after", change={"password": "  secret-1"}),
    "a tab after the root password": dict(expect="blanks before or after", change={"root_password": "secret-2\t"}),
    "a blank after the WiFi password": dict(expect="blanks before or after",
                                           change={"wifi_ssid": "net", "wifi_psk": "eight-88 "}),
    "root_size without /home": dict(expect="root_size is for home = yes only", change={"home": "no", "root_size": "30"}),
    "50 G of system on 40 G": dict(expect="20 to 38", change={"root_size": "50"}),
    "0 G of system": dict(expect="20 to 38", change={"root_size": "0"}),
    "negative system": dict(expect="whole number", change={"root_size": "-1"}),
    "negative system that wraps to 30": dict(expect="whole number", change={"root_size": "-18446744073709551586"}),
    "fractional system": dict(expect="whole number", change={"root_size": "30.5"}),
    "400 G of swap": dict(expect="swap", change={"swap": "400"}),
    "negative swap": dict(expect="whole number", change={"swap": "-1"}),
    "swap in words": dict(expect="whole number", change={"swap": "yes"}),
    "a setting given twice": dict(expect="twice", extra=["hostname = a", "hostname = b"]),
    "an unknown key": dict(expect="unknown key", extra=["hostnam = a"]),
    "a line without =": dict(expect="key = value", extra=["hostname cig"]),
    "an unknown component": dict(expect="component", extra=["components = +nothing"]),
    "a component without + or -": dict(expect="component", extra=["components = labwc"]),
    "two components with the same files": dict(expect="only one of them", extra=["components = +sway +swayfx"]),
    "a time zone that does not exist": dict(expect="/usr/share/zoneinfo", extra=["timezone = Europe/Atlantis"]),
    "a path as the time zone": dict(expect="/usr/share/zoneinfo", extra=["timezone = ../../../etc/passwd"]),
    "a session that is not chosen": dict(expect="session", extra=["session = labwc"]),
    "a service to start that is not chosen": dict(expect="start", extra=["start = tor"]),
    "yes and no in other words": dict(expect="yes or no", extra=["home = true"]),
    "WiFi without its password": dict(expect="go together", extra=["wifi_ssid = net"]),
    "a WiFi password of 7 characters": dict(expect="8 to 63", extra=["wifi_ssid = net", "wifi_psk = 1234567"]),
    "a WiFi name of 33 characters": dict(expect="32", extra=["wifi_ssid = " + "n" * 33, "wifi_psk = 12345678"]),
    "Layer 3 with the generic kernel": dict(expect="layer3", extra=["layer3 = yes", "layer3_key = none", "kernel = generic"]),
    "Layer 3 without a passphrase": dict(expect="layer3_passphrase", extra=["layer3 = yes"]),
    "a layout that does not exist": dict(expect="erase or alongside", extra=["layout = beside"]),
    "alongside with erase": dict(expect="nothing on the disk is erased", extra=["layout = alongside"]),
    "alongside without a disk": dict(expect="disk = <name> is required", change={"disk": None, "erase": None}, extra=["layout = alongside"]),
    "alongside on an empty disk": dict(expect="nothing on this disk to install next to", change={"erase": None}, extra=["layout = alongside"]),
    "alongside with more than is free": dict(expect="20 to 40", change={"disk": 64, "erase": None}, extra=["layout = alongside", "root_size = 50"]),
    "a swap file without a size": dict(expect="needs its size", extra=["swap_file = yes"]),
    "a swap file larger than the system partition": dict(expect="needs 28G", extra=["root_size = 25", "swap = 8", "swap_file = yes"]),
    "a start order that does not exist": dict(expect="cig or other", extra=["boot_default = windows"]),
    "a zero byte in the file": dict(expect="zero byte", raw=lambda t: t.encode() + b"hostname = a\0b\n"),
    "an empty file": dict(expect="both required", raw=lambda t: ""),
    "random bytes": dict(expect="cig-install:", raw=lambda t: bytes(range(1, 256)) * 20),
}.items():
    case("answers: " + n, tui=False)(answers(**a))

for n, a in {
    "the shortest file": {},
    "Windows line ends": dict(raw=lambda t: t.replace("\n", "\r\n")),
    "no newline at the end": dict(raw=lambda t: t.rstrip("\n")),
    "blanks inside a password": dict(change={"password": "two  blanks inside"}),
    "limits: 38 G of system": dict(change={"root_size": "38"}),
    "limits: 18 G of swap, 20 G of system": dict(change={"root_size": "20", "swap": "18"}),
    "a 22 G disk without /home": dict(change={"disk": 22, "erase": 22, "home": "no"}),
    "alongside with a swap file": dict(change={"disk": 64, "erase": None}, extra=[
        "layout = alongside", "root_size = 24", "swap = 4", "swap_file = yes", "boot_default = other"]),
    "a time zone": dict(extra=["timezone = Europe/Kyiv"]),
    "names at their limits": dict(change={"hostname": "h" * 63, "user": "u" * 32}),
    "a password with colons, quotes and a dollar": dict(change={"password": "a:b'c\"$HOME `x`"}),
    "components in two lines": dict(extra=["components = +labwc", "components = +tor", "start = tor", "session = labwc"]),
}.items():
    case("answers accepted: " + n, tui=False)(answers("the answers are valid", code=0, **a))


@case("answers: a file that is not there, and a folder", tui=False)
def _(_t):
    for p in ("/nowhere/x", "/tmp"):
        r = subprocess.run([PROGRAM, "--check", p], capture_output=True, text=True)
        if r.returncode != 1 or "cannot read" not in r.stderr:
            raise Failed("%s: exit %d: %s" % (p, r.returncode, r.stderr))


def tables():
    """the first sectors of every disk: no case may write to one"""
    out, used = {}, open("/proc/mounts").read()
    for d in DISK.values():
        if re.search(r"^/dev/%s\S* " % d, used, re.M):
            continue   # in use here (a work disk with the packages, the logs): it changes by itself
        with open("/dev/" + d, "rb") as f:
            out[d] = f.read(1 << 20)
    return out


def others():
    """the 64 G disk as a computer with other systems has it: Windows' boot files on an ESP, a Linux, free space"""
    d = "/dev/" + DISK[64]
    p = d + ("p" if d[-1].isdigit() else "")
    script = """set -e; umount %(p)s? 2>/dev/null || true
        printf 'label: gpt\nsize=600M,type=U\nsize=21G,type=L,name=void\n' | sfdisk -q --wipe always --wipe-partitions always %(d)s
        sleep 1; mdev -s; mkfs.vfat -F 32 %(p)s1 >/dev/null; mkfs.ext4 -q -F %(p)s2; mkdir -p /tmp/o
        mount -t vfat %(p)s1 /tmp/o; mkdir -p /tmp/o/EFI/Microsoft/Boot /tmp/o/EFI/BOOT
        echo x > /tmp/o/EFI/Microsoft/Boot/bootmgfw.efi; echo x > /tmp/o/EFI/BOOT/BOOTX64.EFI; umount /tmp/o
        mount -t ext4 %(p)s2 /tmp/o; mkdir -p /tmp/o/etc; echo 'PRETTY_NAME="Void Linux"' > /tmp/o/etc/os-release
        ln -sf ../usr/share/zoneinfo/Europe/Paris /tmp/o/etc/localtime; umount /tmp/o
        """ % dict(d=d, p=p)
    subprocess.run(["sh", "-c", script], check=True, stdin=subprocess.DEVNULL)


def main():
    global PROGRAM
    only_in_a_vm()
    args = sys.argv[1:]
    if args[:1] == ["-p"]:
        PROGRAM = args[1]
        args = args[2:]
    disks()
    for g in (10, 20, 22, 40, 64):
        if g not in DISK:
            sys.exit("no disk of %d GiB" % g)
    todo = [c for c in CASES if not args or any(a in c[0] for a in args)]
    others()
    Installer.disk = DISK[40]
    before, bad, t0 = tables(), 0, time.time()
    # most of a case is waiting for the screen: several at a time
    # (fork: they need DISK; Python 3.14 starts them empty otherwise)
    with multiprocessing.get_context("fork").Pool(6, initializer=apart) as pool:
        for name, why in pool.imap_unordered(one, range(len(CASES)) if not args else
                                             [CASES.index(c) for c in todo]):
            if why:
                bad += 1
                print("FAIL %s\n    %s" % (name, why), flush=True)
    if tables() != before:
        bad += 1
        print("FAIL a disk was written to")
        now = tables()
        for d in before:
            at = [i for i in range(len(before[d])) if now.get(d, b"")[i:i + 1] != before[d][i:i + 1]]
            if at:
                print("    %s: %d bytes from %d to %d" % (d, len(at), at[0], at[-1]))
    print("screens: %d cases, %d failed, %d s" % (len(todo), bad, time.time() - t0))
    sys.exit(bool(bad))


def apart(shared=None):
    """a worker's own /run and /tmp: cig-install allows only one at a time. shared: a file in
    /run that stays the same one for all workers"""
    os.unshare(os.CLONE_NEWNS)
    keep = "touch /tmp/shared; mount --bind %s /tmp/shared; " % shared if shared else ""
    put = "; touch %s; mount --bind /tmp/shared %s" % (shared, shared) if shared else ""
    subprocess.run(["sh", "-ec", "mount --make-rprivate /; mount -t tmpfs tmpfs /tmp; " + keep +
                    "mount -t tmpfs tmpfs /run" + put], check=True)


def one(i):
    name, f, how = CASES[i]
    t = None
    try:
        if how.get("tui", True):
            t = Installer(PROGRAM, how.get("rows", 40), how.get("cols", 200))
        f(t)
    except (Failed, subprocess.TimeoutExpired) as e:
        return name, str(e)
    except Exception:
        return name, traceback.format_exc()
    finally:
        if t:
            t.end()
    return name, None


if __name__ == "__main__":
    main()
