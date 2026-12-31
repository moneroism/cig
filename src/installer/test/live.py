#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
"""live.py - real installs that go wrong, and right ones after them: no network, Ctrl-C, killed,
a full disk, missing and damaged packages, disks in use, kept partitions. Each disk has its own
list of cases; the lists run at the same time. As root on the install medium in a QEMU VM with
empty disks of 22, 40 and 64 GiB, which are ERASED, and a folder of packages at /var/cig/pkgs
(docs/testing-installer.md):
    live.py [text in a case's name]..."""
import multiprocessing, os, re, shutil, signal, struct, subprocess, sys, time, traceback

import screens
from screens import DISK, apart
from tui import Failed, Installer, only_in_a_vm

PROGRAM = "/usr/bin/cig-install"
SHARE = "/usr/share/cig"
PKGS = "/var/cig/pkgs"
TARGET = "/mnt/cig-target"
LOG = "/var/log/cig-install.log"
CASES = {40: [], 22: [], 64: [], 0: []}   # 0: alone, on the 40 G disk


def case(size, name):
    def add(f):
        CASES[size].append((name, f))
        return f
    return add


def sh(cmd, ok=True):
    r = subprocess.run(["sh", "-c", cmd], capture_output=True, text=True, stdin=subprocess.DEVNULL)
    if ok and r.returncode:
        raise Failed("%s: exit %d: %s" % (cmd, r.returncode, r.stdout + r.stderr))
    return r.stdout.strip()


def part(disk, n):
    return "/dev/%s%s%d" % (disk, "p" if disk[-1].isdigit() else "", n)


def recipe(name, key):
    m = re.search(r'^%s="?([^"\s]*)' % key, open("%s/packages/%s/recipe" % (SHARE, name)).read(), re.M)
    return m.group(1) if m else ""


def defaults():
    return [p for p in sorted(os.listdir(SHARE + "/packages")) if recipe(p, "default") == "on"
            and recipe(p, "group") not in ("", "base")]


def write_answers(disk, **more):
    """the smallest system: only the base, nothing compiled"""
    a = dict(disk=disk, erase=disk, home="no", user="ann", password="pa:ss 'w$1", hostname="qa", compile="no",
             kernel="generic", firmware="none", components=" ".join("-" + c for c in defaults()))
    a.update(more)
    a = {k: v for k, v in a.items() if v is not None}
    with open("/tmp/answers", "w") as f:
        os.fchmod(f.fileno(), 0o600)
        f.write("".join("%s = %s\n" % kv for kv in a.items()))
    return ["--answers", "/tmp/answers"]


def only_the_base(t):
    """every component unticked: down the list to its end"""
    t.open("Components")
    last = None
    while t.selected() != last:
        last = t.selected()
        if "[x]" in last:
            t.key("space")
            last = t.selected()
        t.key("down")
    t.key("enter")
    t.menu()


def start(disk, **more):
    sh("rm -f " + LOG)
    out = open("/tmp/out", "w")
    return subprocess.Popen([PROGRAM] + write_answers(disk, **more), stdin=subprocess.DEVNULL, stdout=out,
                            stderr=out, start_new_session=True)


def output():
    return open("/tmp/out").read()


def install(disk, code=0, expect=(), **more):
    p = start(disk, **more)
    p.wait(420)
    for e in expect if isinstance(expect, tuple) else (expect,):
        if e not in output():
            raise Failed("not said: %r\n%s" % (e, output()[-1800:]))
    if p.returncode != code:
        raise Failed("exit %s, wanted %s:\n%s" % (p.returncode, code, output()[-1800:]))
    no_mounts()


def reach(p, step, seconds=420):
    """wait until the log shows a step"""
    end = time.time() + seconds
    while time.time() < end:
        try:
            if re.search(step, open(LOG).read()):
                return
        except OSError:
            pass
        if p and p.poll() is not None:
            break
        time.sleep(0.05)
    raise Failed("the install did not reach %r:\n%s" % (step, output()[-1500:]))


def no_mounts():
    left = [l.split()[1] for l in open("/proc/mounts") if TARGET in l]
    if left:
        raise Failed("still mounted: " + " ".join(left))


def check_system(disk, root=2, esp=1, user="ann", host="qa", password="pa:ss 'w$1"):
    """what is on the disk is a whole system with what was asked for"""
    os.makedirs("/tmp/t", exist_ok=True)
    sh("mount -t ext4 -o ro %s /tmp/t && mount -t vfat -o ro %s /tmp/t/boot" % (part(disk, root), part(disk, esp)))
    try:
        t = "/tmp/t"
        if open(t + "/etc/hostname").read() != host + "\n":
            raise Failed("the hostname is wrong")
        if not re.search("^%s:x:1000:" % user, open(t + "/etc/passwd").read(), re.M):
            raise Failed("the user is missing")
        h = re.search("^%s:([^:]*)" % user, open(t + "/etc/shadow").read(), re.M).group(1)
        want = subprocess.run(["openssl", "passwd", "-6", "-salt", h.split("$")[2], "-stdin"], input=password + "\n",
                              capture_output=True, text=True).stdout.strip()
        if h != want:
            raise Failed("the password's hash is not the password's: %s / %s" % (h, want))
        ids = set(re.findall(r"^UUID=(\S+)", open(t + "/etc/fstab").read(), re.M))
        have = set(re.findall(r'[ "]UUID="([^"]+)"', sh("blkid " + " ".join(
            "/dev/" + p for p in os.listdir("/sys/block/" + disk) if p.startswith(disk)))))
        if not ids or ids - have:
            raise Failed("fstab names filesystems that are not there: %s" % (ids - have))
        if os.path.getsize(t + "/boot/EFI/BOOT/BOOTX64.EFI") < 5 << 20:
            raise Failed("no kernel on the ESP")
        inv = open(t + "/usr/pkg/INVENTORY").read()
        for p in ("musl", "busybox", "linux", "cig-base", "sinit"):
            if not re.search("^%s " % p, inv, re.M):
                raise Failed("%s is not installed" % p)
    finally:
        sh("umount /tmp/t/boot /tmp/t", ok=False)


def check_has(disk, *names):
    os.makedirs("/tmp/t", exist_ok=True)
    sh("mount -t ext4 -o ro %s /tmp/t" % part(disk, 2))
    try:
        inv = open("/tmp/t/usr/pkg/INVENTORY").read()
        for n in names:
            if not re.search("^%s " % re.escape(n), inv, re.M):
                raise Failed("%s is not installed" % n)
    finally:
        sh("umount /tmp/t")


def packages(hide=(), damage=()):
    """a packages folder with some missing or damaged ones (links to the real folder's files)"""
    sh("umount /tmp/pkgs.real /var/cig/pkgs 2>/dev/null; mount --bind /run/pkgs.real " + PKGS, ok=False)
    if not hide and not damage:
        return
    shutil.rmtree("/tmp/pkgs", ignore_errors=True)
    os.makedirs("/tmp/pkgs")
    for f in os.listdir("/run/pkgs.real"):
        name = f.split("_")[0]
        if any(re.match(re.escape(h) + r"[-_@]\d", f) for h in hide):
            continue
        if any(re.match(re.escape(d) + r"[-_@]\d", f) for d in damage) and f.endswith(".tar.gz"):
            shutil.copy("/run/pkgs.real/" + f, "/tmp/pkgs/" + f)
            os.chmod("/tmp/pkgs/" + f, 0o644)
            with open("/tmp/pkgs/" + f, "r+b") as h:
                h.seek(os.path.getsize("/tmp/pkgs/" + f) // 2)
                h.write(b"damaged")
            continue
        os.symlink("/run/pkgs.real/" + f, "/tmp/pkgs/" + f)
    sh("mount --bind /tmp/pkgs " + PKGS)


# ---------------- the 40 G disk: ended in the middle, and again ----------------

@case(40, "Ctrl-C while packages are installed: back to the menu, settings kept, then a whole install")
def _(d):
    t = Installer(PROGRAM, 40, 200)
    try:
        only_the_base(t)
        screens.auto(t, home=True, root="25", swap="1")
        screens.identity(t, "qa", "ann", "pa:ss 'w$1")
        t.open("Hardware")
        t.key("esc")
        t.open("Build")
        t.pick("prebuilt")
        t.pick("generic")
        t.pick("Yes")
        t.wait_for("Build: updates|Kernel", 60)
        t.see("Build: updates")
        t.key("enter")
        before = [t.value(s) for s in ("Disk", "Identity", "Components", "Build")]
        t.pick("Install ")
        t.enter(d)
        reach(None, "==> Installing packages: cig-base")
        t.key("ctrl-c")
        t.wait_for("INSTALLATION STOPPED", 20)
        t.see("Stopped with Ctrl-C", "no working system")
        t.key("enter")
        no_mounts()
        after = [t.value(s) for s in ("Disk", "Identity", "Components", "Build")]
        if before != after:
            t.fail("the settings changed: %r / %r" % (before, after))
        t.pick("Quit")
        t.see("no working system")
        t.pick("No")
        t.pick("Install ")
        t.enter(d)
        t.wait_for("is installed on|FAILED|STOPPED", 420)
        t.see("is installed on /dev/" + d)
        t.key("enter")
        if t.code != 0:
            t.fail("exit %s" % t.code)
    finally:
        t.end()
    no_mounts()
    check_system(d)


@case(40, "killed outright (kill -9, all of it): the next start unmounts and installs")
def _(d):
    p = start(d)
    reach(p, "==> Installing packages: musl")
    os.killpg(p.pid, signal.SIGKILL)
    p.wait()
    if TARGET not in open("/proc/mounts").read():
        raise Failed("the case is void: nothing was mounted")
    install(d, hostname="again")
    check_system(d, host="again")


def children(pid):
    try:
        return [int(c) for c in open("/proc/%d/task/%d/children" % (pid, pid)).read().split()]
    except OSError:
        return []


def below(pid):
    return [q for c in children(pid) for q in [c] + below(c)]


def signal_all(pids, sig):
    for q in pids:
        try:
            os.kill(q, sig)
        except ProcessLookupError:   # it has just ended
            pass


def holds_target(pid):
    try:
        return any(os.readlink("/proc/%d/%s" % (pid, f)).startswith(TARGET)
                   for f in ["cwd"] + ["fd/" + n for n in os.listdir("/proc/%d/fd" % pid)])
    except OSError:
        return False


@case(40, "only the installing process killed, what it started hangs on a slow disk: ended too, unmounted")
def _(d):
    p = start(d)
    reach(p, "==> Installing packages: musl")
    child = children(p.pid)[0]
    end = time.time() + 60
    while time.time() < end:   # the programs that write to the disk now: they stand still from here on
        left = below(child)
        signal_all(left, signal.SIGSTOP)
        if any(holds_target(q) for q in left):
            break
        signal_all(left, signal.SIGCONT)
        time.sleep(0.02)
    else:
        raise Failed("the case is void: nothing the install started had the disk open")
    os.kill(child, signal.SIGKILL)
    p.wait(60)
    if any(os.path.exists("/proc/%d" % q) for q in left):
        raise Failed("still there: %s" % left)
    if p.returncode != 1 or "ended unexpectedly" not in output():
        raise Failed("exit %s: %s" % (p.returncode, output()[-800:]))
    no_mounts()


# ---------------- the 22 G NVMe disk with 4096-byte sectors: the packages ----------------

@case(22, "4096-byte sectors, the shortest valid install")
def _(d):
    install(d, expect=("is installed on /dev/" + d,))
    check_system(d)


def gone(name):
    """a package that exists nowhere: its recipe asks for a release that was never made"""
    text = open("%s/packages/%s/recipe" % (SHARE, name)).read()
    open("/tmp/recipe." + name, "w").write(re.sub(r"(?m)^version=.*", "version=99.9", text))
    sh("mount --bind /tmp/recipe.%s %s/packages/%s/recipe" % (name, SHARE, name))


@case(22, "a base package is gone after the installer looked for it: named, and the disk is unmounted")
def _(d):
    p = start(d)
    reach(p, "==> Installing packages: bash")
    gone("sinit")
    try:
        p.wait(420)
    finally:
        sh("umount %s/packages/sinit/recipe" % SHARE)
    for e in ("INSTALLATION FAILED at: Installing packages: sinit", "NOT bootable"):
        if p.returncode != 1 or e not in output():
            raise Failed("exit %s, not said: %r\n%s" % (p.returncode, e, output()[-1800:]))
    no_mounts()


@case(22, "an optional package is not to be had: skipped with a warning, the system is whole")
def _(d):
    gone("nano")
    try:
        install(d, expect=("Not installed (failed", "nano", "is installed on"),
                components=" ".join("-" + c for c in defaults() if c != "nano") + " +nano")
    finally:
        sh("umount %s/packages/nano/recipe" % SHARE)
    check_system(d)


@case(22, "a base package is damaged: refused by its checksum")
def _(d):
    packages(damage=["e2fsprogs"])
    install(d, code=1, expect=("INSTALLATION FAILED", "e2fsprogs"))


@case(22, "an optional package is damaged: skipped with a warning, the system is whole")
def _(d):
    packages(damage=["nano"])
    install(d, expect=("Not installed (failed", "nano", "is installed on"),
            components=" ".join("-" + c for c in defaults() if c != "nano") + " +nano")
    check_system(d)


@case(22, "the disk fills up while the base is installed")
def _(d):
    p = start(d)
    reach(p, "==> Installing packages: busybox")
    sh("fallocate -l 100G %s/fill 2>/dev/null; dd if=/dev/zero of=%s/fill2 bs=1M 2>/dev/null; true" % (TARGET, TARGET))
    p.wait(240)
    if p.returncode != 1 or "No space left" not in open(LOG).read() or "INSTALLATION FAILED" not in output():
        raise Failed("exit %s: %s" % (p.returncode, output()[-1500:]))
    if "o space left" not in output():
        raise Failed("the reason is not said: " + output()[-1500:])
    no_mounts()


LONGEST = dict(user="u" + "x" * 30 + "9", hostname="h" + "-long" * 12 + "9z", password="a:b'c\"$HOME `id` \\n%s #;*~")


@case(22, "the longest names and a password full of signs (last here: this disk can be booted afterwards)")
def _(d):
    install(d, expect=("is installed on",), **LONGEST)
    check_system(d, user=LONGEST["user"], host=LONGEST["hostname"], password=LONGEST["password"])


# ---------------- the 64 G disk: the network, disks in use, kept partitions ----------------

def table(disk, *parts):
    """a table made with sfdisk, as another system left it"""
    r = subprocess.run(["sfdisk", "-q", "--wipe", "always", "/dev/" + disk], text=True, capture_output=True,
                       input="label: gpt\n" + "".join(p + "\n" for p in parts))
    if r.returncode:
        raise Failed("sfdisk: " + r.stderr)
    sh("sleep 1; mdev -s")


@case(64, "no network and no packages on the medium: nothing is changed, and it can be tried again")
def _(d):
    table(d, "size=1G, type=L, name=mine")
    before = sh("sfdisk -d /dev/" + d)
    os.makedirs("/tmp/none", exist_ok=True)
    sh("mount --bind /tmp/none " + PKGS)
    try:
        os.unshare(os.CLONE_NEWNET)          # no interface at all, for this case only
        install(d, code=1, expect=("INSTALLATION FAILED at: Connecting to the network", "no network",
                                   "Nothing on /dev/%s was changed" % d))
    finally:
        sh("umount " + PKGS)
    if sh("sfdisk -d /dev/" + d) != before:
        raise Failed("the disk's table changed")


@case(64, "a base package that is neither on the medium nor in the pool: said before the disk is changed")
def _(d):
    table(d, "size=1G, type=L, name=mine")
    before = sh("sfdisk -d /dev/" + d)
    sh("rm -rf /tmp/some; mkdir /tmp/some /tmp/real; mount --bind %s /tmp/real; "
       "for f in /tmp/real/*; do case $f in */busybox-[0-9]*) ;; *) ln -s $f /tmp/some/ ;; esac; done; "
       "mount --bind /tmp/some %s" % (PKGS, PKGS))
    try:
        install(d, code=1, expect=("does not have busybox-", "Nothing on /dev/%s was changed" % d))
    finally:
        sh("umount %s; umount /tmp/real; rmdir /tmp/real" % PKGS)
    if sh("sfdisk -d /dev/" + d) != before:
        raise Failed("the disk's table changed")


@case(64, "a mounted partition, then swap in use: refused before anything changes")
def _(d):
    table(d, "size=1G, type=L", "size=1G, type=S")
    before = sh("sfdisk -d /dev/" + d)
    os.makedirs("/tmp/m", exist_ok=True)
    sh("mkfs.ext4 -q -F %s; mount -t ext4 %s /tmp/m" % (part(d, 1), part(d, 1)))
    install(d, code=1, expect=("mounted partitions", "Nothing on /dev/%s was changed" % d))
    sh("umount /tmp/m; mkswap %s; swapon %s" % (part(d, 2), part(d, 2)))
    try:
        install(d, code=1, expect=("swap", "Nothing on /dev/%s was changed" % d))
    finally:
        sh("swapoff " + part(d, 2))
    if sh("sfdisk -d /dev/" + d) != before:
        raise Failed("the disk's table changed")


@case(64, "a disk held where this system's mount list does not show it: refused, nothing changed")
def _(d):
    table(d, "size=1G, type=L")
    before = sh("sfdisk -d /dev/" + d)
    sh("mkdir -p /tmp/m; mkfs.ext4 -q -F " + part(d, 1))
    holder = subprocess.Popen(["unshare", "-m", "sh", "-c", "mount -t ext4 %s /tmp/m && sleep 300" % part(d, 1)])
    try:
        time.sleep(2)
        if holder.poll() is not None:
            raise Failed("the case is void: nothing holds the disk")
        install(d, code=1, expect=("holds it", "Nothing on /dev/%s was changed" % d))
    finally:
        sh("kill $(cat /proc/%d/task/%d/children) 2>/dev/null; true" % (holder.pid, holder.pid))
        holder.kill()
        holder.wait()
    if sh("sfdisk -d /dev/" + d) != before:
        raise Failed("the disk's table changed")


def other_system(d, esp="600M"):
    """an ESP with files, another system's partition, a /home with data; free space between"""
    table(d, "size=%s, type=U, name=ESP" % esp, "size=5G, type=L, name=other", "size=4G, type=L, name=home")
    os.makedirs("/tmp/m", exist_ok=True)
    sh("mkfs.vfat -F 32 %s; mkfs.ext4 -q -F %s; mkfs.ext4 -q -F %s" % tuple(part(d, n) for n in (1, 2, 3)))
    for n, fs in ((1, "vfat"), (2, "ext4"), (3, "ext4")):
        sh("mount -t %s %s /tmp/m && mkdir -p /tmp/m/ann && head -c 3000000 /dev/urandom > /tmp/m/ann/data && "
           "cp /tmp/m/ann/data /tmp/sum%d && umount /tmp/m" % (fs, part(d, n), n))


def data_kept(d, n, fs):
    sh("mount -t %s -o ro %s /tmp/m" % (fs, part(d, n)))
    same = sh("cmp /tmp/m/ann/data /tmp/sum%d && echo same" % n, ok=False)
    sh("umount /tmp/m")
    if same != "same":
        raise Failed("the data on partition %d is not what it was" % n)


def custom(t, d, way="By hand"):
    """Build, and a disk layout begun this way"""
    only_the_base(t)
    screens.identity(t, "qa", "ann", "pa:ss 'w$1")
    t.open("Build")
    t.pick("prebuilt")
    t.pick("generic")
    t.pick("Yes")
    t.wait_for("Build: updates|Kernel", 60)
    t.key("enter")
    t.open("Disk")
    t.pick(d)
    t.pick(way)
    if way == "By hand":        # not the layout chosen on the way here (Installer.required)
        t.wait_for("Add a partition", 20)
        t.pick("Reload from disk")
        t.see("Add a partition")


@case(64, "custom: / tried on another system's partition and moved away: its data stays, as the kept /home")
def _(d):
    other_system(d)
    t = Installer(PROGRAM, 40, 200)
    try:
        custom(t, d)
        for p, m in ((part(d, 1)[5:], "/boot"), (part(d, 2)[5:], "/ "), (part(d, 3)[5:], "/home")):
            t.pick(p)
            t.pick("Mount point")
            t.pick(m)
            t.key("esc")
        t.pick("Add a partition")
        t.pick("linux")
        t.enter("30G")
        t.pick("/ ")            # taken from partition 2, which is only unused again
        t.pick("Done")
        screens.use(t)
        t.wait_for("Identity|choose a section", 20)
        t.menu()
        t.pick("Install ")
        t.no("FORMATTED")
        t.enter(d)
        t.wait_for("is installed on|FAILED|STOPPED", 420)
        t.see("is installed on /dev/" + d)
        t.key("enter")
    finally:
        t.end()
    for n, fs in ((1, "vfat"), (2, "ext4"), (3, "ext4")):
        data_kept(d, n, fs)
    check_system(d, root=4)


@case(64, "custom: a kept ESP without room for the kernel: said before anything changes, then formatted")
def _(d):
    other_system(d, esp="120M")
    sh("mount -t vfat %s /tmp/m && head -c 90000000 /dev/zero > /tmp/m/big && umount /tmp/m" % part(d, 1))
    before = sh("sfdisk -d /dev/" + d)
    t = Installer(PROGRAM, 40, 200)
    try:
        custom(t, d)
        t.pick(part(d, 1)[5:])
        t.pick("Mount point")
        t.pick("/boot")
        t.key("esc")
        t.pick("Add a partition")
        t.pick("linux")
        t.enter("30G")
        t.pick("/ ")
        t.pick("Done")
        screens.use(t)
        t.wait_for("Identity|choose a section", 20)
        t.menu()
        t.pick("Install ")
        t.enter(d)
        t.wait_for("is installed on|FAILED|STOPPED", 420)
        t.see("INSTALLATION FAILED", "MiB free", "Nothing on /dev/%s was changed" % d)
        if sh("sfdisk -d /dev/" + d) != before:
            t.fail("the disk's table changed")
        t.key("enter")
        t.open("Disk")          # the layout is still there: only the ESP is formatted now
        t.pick(d)
        t.pick("By hand")
        t.pick(part(d, 1)[5:])
        t.pick("Format")
        t.key("esc")
        t.pick("Done")
        screens.use(t)
        t.wait_for("Identity|choose a section", 20)
        t.menu()
        t.pick("Install ")
        t.see("FORMATTED, its data is lost: /boot", "THE DATA ON 1 PARTITION")
        t.enter(d)
        t.wait_for("is installed on|FAILED|STOPPED", 420)
        t.see("is installed on /dev/" + d)
        t.key("enter")
    finally:
        t.end()
    data_kept(d, 2, "ext4")
    check_system(d, root=4)


# ---------------- the 64 G disk: next to other systems ----------------

GUID = "8be4df61-93ca-11d2-aa0d-00e098032b8c"
VARS = "/sys/firmware/efi/efivars/"


def neighbours(d):
    """Windows' boot files and their copy in EFI/BOOT, a Linux and a data partition with files; 61 G free"""
    table(d, "size=300M, type=U, name=\"EFI system partition\"", "size=16M, type=E3C9E316-0B5C-4DB8-817D-F92DF00215AE",
          "size=1G, type=L, name=void", "size=1G, type=L, name=files")
    os.makedirs("/tmp/m", exist_ok=True)
    sh("mkfs.vfat -F 32 %s; mkfs.ext4 -q -F %s; mkfs.ext4 -q -F %s" % (part(d, 1), part(d, 3), part(d, 4)))
    sh("mount -t vfat %s /tmp/m && mkdir -p /tmp/m/EFI/Microsoft/Boot /tmp/m/EFI/BOOT && echo windows > "
       "/tmp/m/EFI/Microsoft/Boot/bootmgfw.efi && echo fallback > /tmp/m/EFI/BOOT/BOOTX64.EFI && umount /tmp/m" % part(d, 1))
    sh("mount -t ext4 %s /tmp/m && mkdir -p /tmp/m/etc && echo 'PRETTY_NAME=\"Void Linux\"' > /tmp/m/etc/os-release && "
       "head -c 3000000 /dev/urandom > /tmp/m/data && umount /tmp/m" % part(d, 3))
    sh("mount -t ext4 %s /tmp/m && echo mine > /tmp/m/mine && chown 1234:1234 /tmp/m/mine && umount /tmp/m" % part(d, 4))


def fingerprint(d, parts=(1, 2, 3, 4)):
    """every byte of the partitions, and their lines in the table"""
    sh("sync; echo 3 > /proc/sys/vm/drop_caches")
    lines = [re.sub(r"\s+", " ", l) for l in sh("sfdisk -d /dev/" + d).splitlines() if l.startswith("/dev/")]
    return sh("sha256sum " + " ".join(part(d, n) for n in parts)), lines[:4]


def boot_entries(d):
    """the entries named cig for partitions of this disk: {number: place in BootOrder, -1 = the last}"""
    guids = [bytes.fromhex(g[6:8] + g[4:6] + g[2:4] + g[:2] + g[11:13] + g[9:11] + g[16:18] + g[14:16] + g[19:23] + g[24:])
             for g in re.findall(r"uuid=([0-9A-Fa-f-]{36})", sh("sfdisk -d /dev/" + d))]
    if not os.path.exists(VARS + "BootOrder-" + GUID):
        sh("mount -t efivarfs efivarfs " + VARS)
    order = open(VARS + "BootOrder-" + GUID, "rb").read()[4:]
    order = [order[i] | order[i + 1] << 8 for i in range(0, len(order), 2)]
    out, all_ = {}, set()
    for f in os.listdir(VARS):
        if not re.fullmatch("Boot[0-9A-F]{4}-" + GUID, f):
            continue
        num, data = int(f[4:8], 16), open(VARS + f, "rb").read()
        if data[10:].startswith("cig\0".encode("utf-16le")):
            all_.add(num)
            if any(g in data for g in guids):
                i = order.index(num) if num in order else None
                out[num] = -1 if i == len(order) - 1 else i
    return out, all_


def menu(d, esp):
    """limine.conf on cig's ESP, without its comments; None: no menu there"""
    sh("mount -t vfat -o ro %s /tmp/m" % part(d, esp))
    try:
        if not os.path.exists("/tmp/m/EFI/cig/limine.efi"):
            return None
        return [l.strip() for l in open("/tmp/m/EFI/cig/limine.conf") if l.strip() and l[0] != "#"]
    finally:
        sh("umount /tmp/m")


def menu_first(d):
    """the firmware starts the menu before anything else, by an entry for this disk"""
    order = open(VARS + "BootOrder-" + GUID, "rb").read()[4:6]
    data = open(VARS + "Boot%04X-" % (order[0] | order[1] << 8) + GUID, "rb").read()
    if not data[10:].startswith("cig boot menu\0".encode("utf-16le")):
        raise Failed("the boot menu is not the first in the boot order")


def same(a, b):
    if a != b:
        raise Failed("the other systems' partitions changed:\n%s\n%s" % (a, b))


BESIDE = dict(layout="alongside", erase=None)


@case(64, "alongside: fails, is ended with Ctrl-C after its boot entry, then installs: the others never change by a byte")
def _(d):
    neighbours(d)
    before, table_, (_x, entries) = fingerprint(d), sh("sfdisk -d /dev/" + d), boot_entries(d)
    packages(damage=["sinit"])
    install(d, code=1, expect=("cig is not installed", "were removed again", "Nothing on /dev/%s is deleted" % d), **BESIDE)
    packages()
    same(before, fingerprint(d))
    if sh("sfdisk -d /dev/" + d) != table_:
        raise Failed("the table is not the one from before")
    p = start(d, **BESIDE)
    reach(p, "==> Checking the new system")
    if not boot_entries(d)[0]:
        raise Failed("the case is void: no boot entry yet")
    os.killpg(p.pid, signal.SIGINT)
    p.wait(120)
    if p.returncode != 1 or "were removed again" not in output():
        raise Failed("exit %s: %s" % (p.returncode, output()[-1500:]))
    no_mounts()
    same(before, fingerprint(d))
    if sh("sfdisk -d /dev/" + d) != table_ or boot_entries(d)[0]:
        raise Failed("the table or a boot entry stayed")
    install(d, expect=("is installed on", "in its free space", "Void Linux", "starts Windows"), home="yes", root_size="24",
            swap="3", swap_file="yes", boot_default="other", **BESIDE)
    same(before, fingerprint(d))
    check_system(d, root=6, esp=5)
    if list(boot_entries(d)[0].values()) != [-1]:
        raise Failed("cig is not the last in the boot order: %s" % (boot_entries(d),))
    menu_first(d)
    guid = sh("sfdisk --part-uuid /dev/%s 1" % d).lower()
    lines = menu(d, 5)   # cigs that the other lists install on their disks at the same time are in it too
    at = lines.index("/Windows") if "/Windows" in lines else 0
    if (lines[:1], lines[2:6]) != (["timeout: 5"], ["editor_enabled: no", "/cig", "protocol: efi", "path: boot():/EFI/BOOT/BOOTX64.EFI"]) or \
            lines[at + 1:at + 3] != ["protocol: efi", "path: guid(%s):/EFI/Microsoft/Boot/bootmgfw.efi" % guid]:
        raise Failed("the menu is %s" % lines)
    if lines[1] not in ["default_entry: " + l[1:] for l in lines[6:] if l[0] == "/"]:
        raise Failed("the menu starts none of the others by itself: %s" % lines)
    sh("mount -t ext4 -o ro %s /tmp/t" % part(d, 6))
    try:
        st, fstab = os.stat("/tmp/t/swapfile"), open("/tmp/t/etc/fstab").read()
        if st.st_size != 3 << 30 or st.st_blocks * 512 < 3 << 30 or st.st_mode & 0o777 != 0o600 or st.st_uid:
            raise Failed("the swap file: %s" % (st,))
        if not re.search(r"^/swapfile +none +swap", fstab, re.M):
            raise Failed("the swap file is not in fstab:\n" + fstab)
    finally:
        sh("umount /tmp/t")


@case(64, "a shared ESP and data folders: Windows' files stay, its fallback file is kept, and is back after Ctrl-C")
def _(d):
    neighbours(d)
    before = fingerprint(d, (2, 3))
    for stop in (True, False):
        t = Installer(PROGRAM, 40, 200)
        try:
            custom(t, d)
            for n, m in ((1, "/boot"), (4, "/srv/old")):
                t.pick(part(d, n)[5:])
                t.pick("Mount point")
                t.pick("a folder" if n == 4 else m)
                if n == 4:
                    t.enter(m)
                t.key("esc")
            for size, m in (("30G", "/ "), ("2G", "/data")):
                t.pick("Add a partition")
                t.pick("linux")
                t.enter(size)
                t.pick(m if m == "/ " else "a folder")
                if m != "/ ":
                    t.enter(m)
            t.pick("Done")
            screens.use(t)
            t.menu()
            t.pick("Install ")
            t.see("BOOTX64.before-cig.EFI", "Nothing on /dev/%s is deleted" % d, "Starts by itself: cig")
            t.enter(d)
            if stop:
                reach(None, "==> Checking the new system", 300)
                t.key("ctrl-c")
            t.wait_for("is installed on|FAILED|STOPPED", 420)
            t.see("Stopped with Ctrl-C" if stop else "is installed on /dev/" + d)
            t.key("enter")
        finally:
            t.end()
        same(before, fingerprint(d, (2, 3)))
        sh("mount -t vfat -o ro %s /tmp/m" % part(d, 1))
        try:
            files = {f: open("/tmp/m/EFI/" + f, "rb").read(20) for f in
                     ("Microsoft/Boot/bootmgfw.efi", "BOOT/BOOTX64.EFI", "BOOT/BOOTX64.before-cig.EFI") if
                     os.path.exists("/tmp/m/EFI/" + f)}
            left = os.path.exists("/tmp/m/EFI/cig")
        finally:
            sh("umount /tmp/m")
        want = {"Microsoft/Boot/bootmgfw.efi": b"windows\n"}
        if stop:
            want["BOOT/BOOTX64.EFI"] = b"fallback\n"
        else:
            want["BOOT/BOOTX64.before-cig.EFI"] = b"fallback\n"
            if files.pop("BOOT/BOOTX64.EFI", b"")[:2] != b"MZ":
                raise Failed("cig's kernel is not at EFI/BOOT/BOOTX64.EFI")
        if files != want or (stop and left):
            raise Failed("the ESP has %s, cig's folder: %s" % (files, left))
        if not stop and "path: boot():/EFI/Microsoft/Boot/bootmgfw.efi" not in (menu(d, 1) or []):
            raise Failed("Windows on the shared ESP is not in the menu: %s" % (menu(d, 1),))
    check_system(d, root=5)
    sh("mount -t ext4 -o ro %s /tmp/t" % part(d, 5))
    try:
        fstab = open("/tmp/t/etc/fstab").read()
        for m in ("/srv/old", "/data"):
            if not re.search(r"^UUID=\S+ +%s +ext4 +\S*nodev,nosuid,noexec" % m, fstab, re.M) or not os.path.isdir("/tmp/t" + m):
                raise Failed("%s is not in fstab, or its folder is missing:\n%s" % (m, fstab))
    finally:
        sh("umount /tmp/t")
    own = sh("mkdir -p /tmp/m; for p in %s %s; do mount -t ext4 -o ro $p /tmp/m; stat -c %%u /tmp/m; umount /tmp/m; done" % (
        part(d, 6), part(d, 4)))
    if own.split() != ["1000", "0"]:
        raise Failed("the data folders' owners: " + own)


@case(64, "cut off in the middle, then installed again into the same partitions: /home, an encrypted neighbour and the others stay")
def _(d):
    neighbours(d)
    with open(part(d, 4), "r+b") as f:   # a LUKS header: magic, version 1, a UUID; what follows stays as it was
        f.write(b"LUKS\xba\xbe\0\1" + b"aes".ljust(32, b"\0") + b"xts-plain64".ljust(32, b"\0") + b"sha256".ljust(32, b"\0"))
        f.seek(168)
        f.write(b"0f0e0d0c-1111-4222-8333-444455556666".ljust(40, b"\0"))
    before = fingerprint(d)
    p = start(d, home="yes", root_size="24", **BESIDE)
    reach(p, "==> Installing packages: musl")
    os.killpg(p.pid, signal.SIGKILL)
    p.wait()
    if "encrypted (LUKS)" not in output():
        raise Failed("the encrypted partition was not recognised:\n" + output()[-1500:])
    sh("mount -t ext4 %s /tmp/m && mkdir -p /tmp/m/ann && echo dear > /tmp/m/ann/letter && umount /tmp/m" % part(d, 7))
    t = Installer(PROGRAM, 40, 200)
    try:
        custom(t, d, "Use existing partitions")
        for title, wanted in (("The system partition (/)", 6), ("The ESP", 5), ("/home, the users' files", 7)):
            t.see(title)
            if part(d, wanted)[5:] not in t.selected():
                raise Failed("%s: %s is suggested, not partition %d" % (title, t.selected(), wanted))
            t.key("enter")
        t.see("Keep the files on it?")
        t.pick("Yes")
        t.pick("No swap partition")
        t.enter("0")
        screens.use(t)
        t.menu()
        t.pick("Install ")
        t.see("THE DATA ON 1 PARTITION OF", "encrypted (LUKS)", "Void Linux")
        t.enter(d)
        t.wait_for("is installed on|FAILED|STOPPED", 420)
        t.see("is installed on /dev/" + d)
        t.key("enter")
    finally:
        t.end()
    same(before, fingerprint(d))
    check_system(d, root=6, esp=5)
    if sh("mount -t ext4 -o ro %s /tmp/m; cat /tmp/m/ann/letter; umount /tmp/m" % part(d, 7)) != "dear":
        raise Failed("the file in /home is gone")


@case(64, "a second cig on the disk with the generic kernel is refused: both would be called cig-root")
def _(d):
    table(d, "size=300M, type=U", "size=2G, type=L, name=cig-root")
    before = sh("sfdisk -d /dev/" + d)
    install(d, code=1, expect=("There is another cig on " + part(d, 2),), **BESIDE)
    if sh("sfdisk -d /dev/" + d) != before:
        raise Failed("the disk's table changed")


# ---------------- alone, after the others ----------------

def firmware_starts(d, n, desc, path):
    """a boot entry for a file on that partition, first in the firmware's order"""
    g = sh("sfdisk --part-uuid /dev/%s %d" % (d, n)).replace("-", "")
    guid = b"".join(bytes.fromhex(g[a:b])[::-1] for a, b in ((0, 8), (8, 12), (12, 16))) + bytes.fromhex(g[16:])
    name = (path + "\0").encode("utf-16le")
    nodes = b"\4\1" + struct.pack("<HIQQ", 42, n, 2048, 1 << 20) + guid + b"\2\2" + b"\4\4" + struct.pack("<H", 4 + len(name)) + name
    nodes += b"\x7f\xff\4\0"
    boot_entries(d)   # mounts efivarfs
    num = next(i for i in range(0x80, 0x100) if not os.path.exists(VARS + "Boot%04X-" % i + GUID))
    with open(VARS + "Boot%04X-" % num + GUID, "wb", 0) as f:
        f.write(struct.pack("<IIH", 7, 1, len(nodes)) + (desc + "\0").encode("utf-16le") + nodes)
    order = open(VARS + "BootOrder-" + GUID, "rb").read()[4:]
    with open(VARS + "BootOrder-" + GUID, "wb", 0) as f:
        f.write(struct.pack("<IH", 7, num) + order)


@case(0, "several other systems: the one the firmware starts now goes on starting, not the first in the menu")
def _(d):
    neighbours(d)
    far = DISK[64]
    table(far, "size=300M, type=U", "size=1G, type=L")
    sh("mkfs.vfat -F 32 %s; mount -t vfat %s /tmp/m && mkdir -p /tmp/m/EFI/arch && echo grub > /tmp/m/EFI/arch/grubx64.efi; umount /tmp/m" % (
        part(far, 1), part(far, 1)))
    firmware_starts(d, 1, "Windows Boot Manager", "\\EFI\\Microsoft\\Boot\\bootmgfw.efi")
    firmware_starts(far, 1, "arch", "\\EFI\\arch\\grubx64.efi")
    install(d, boot_default="other", **BESIDE)
    menu_first(d)
    lines = menu(d, 5)
    if "/Windows" not in lines or "/Arch" not in lines or lines[1] != "default_entry: Arch":
        raise Failed("the menu is %s" % lines)
    table(far, "size=300M, type=U")   # no system there any more: the other cases look at this disk alone


# ---------------- the VM's only network cut: run after the others, one at a time ----------------

def eth():
    return next(i for i in sorted(os.listdir("/sys/class/net")) if i.startswith("eth"))


def cut():
    sh("ip link set %s down" % eth())


def back():
    sh("ip link set %s up; udhcpc -n -q -i %s" % (eth(), eth()), ok=False)


@case(0, "a network that gives an address and then answers nothing, an Alpine program chosen: said soon, nothing changed")
def _(d):
    sh("ip link add hole type dummy; ip link set hole up; ip route add 0.0.0.0/1 dev hole; ip route add 128.0.0.0/1 dev hole")
    t = time.time()
    try:
        install(d, code=1, alpine="jq", expect=("does not answer", "cig's packages are on this medium", "Nothing on /dev/%s was changed" % d))
    finally:
        sh("ip link del hole")
        back()
    if time.time() - t > 240:
        raise Failed("it took %d s" % (time.time() - t))


@case(0, "the network goes away for 20 s during Alpine's downloads: taken up again, nothing skipped")
def _(d):
    p = start(d, alpine="htop jq")
    reach(p, "==> Packages from Alpine Linux: htop")
    cut()
    time.sleep(20)
    back()
    p.wait(300)
    if p.returncode or "Not installed from Alpine" in output():
        raise Failed("exit %s: %s" % (p.returncode, output()[-1500:]))
    check_system(d)
    check_has(d, "alpine-htop", "alpine-jq")


@case(0, "the network goes away for good during Alpine's downloads: skipped with a warning, the system is whole")
def _(d):
    p = start(d, alpine="htop jq")
    reach(p, "==> Packages from Alpine Linux: htop")
    cut()
    try:
        p.wait(400)
    finally:
        back()
    if p.returncode or not re.search("Not installed from Alpine.*htop jq", output()):
        raise Failed("exit %s: %s" % (p.returncode, output()[-1500:]))
    no_mounts()
    check_system(d)


# ---------------- the run ----------------

def end_leftovers():
    """a failed case's installer: only those of this worker (its mount namespace)"""
    mine = os.readlink("/proc/self/ns/mnt")
    for p in filter(str.isdigit, os.listdir("/proc")):
        try:
            if os.readlink("/proc/%s/ns/mnt" % p) == mine and open("/proc/%s/comm" % p).read() == "cig-install\n":
                os.kill(int(p), signal.SIGKILL)
        except OSError:
            pass


def build_log(disk):
    """the end of the newest package build log on the disk that was installed to"""
    sh("umount -R %s; mkdir -p /tmp/t; mount -t ext4 -o ro %s /tmp/t" % (TARGET, part(disk, 2)), ok=False)
    end = sh("cd /tmp/t/var/cig/logs && f=$(ls -t | head -1) && echo $f && tail -12 $f", ok=False)
    sh("umount /tmp/t", ok=False)
    return "\n    newest build log: " + end.replace("\n", "\n    ") if end else ""


def disk_cases(job):
    size, names = job
    # one build at a time, as smoke wants it: its lock is shared, the rest of /run is each worker's own
    lock = "/run/smoke-builder.%s" % sh("id -u _cigbuild")
    os.close(os.open(lock, os.O_RDWR | os.O_CREAT, 0o600))
    apart(lock)
    sh("mount -t tmpfs tmpfs /var/log; mkdir -p /run/pkgs.real; mount --bind %s /run/pkgs.real" % PKGS)
    out = []
    for name, f in CASES[size]:
        if names and not any(n in name for n in names):
            continue
        t0, why = time.time(), None
        r = os.fork()   # a case may change its namespaces
        if r == 0:
            try:
                sh("rm -f %s*" % LOG)
                Installer.disk = DISK[size or 40]   # the required disk step, where a case leaves it open
                f(DISK[size or 40])
            except Exception as e:
                why = str(e) if isinstance(e, Failed) else traceback.format_exc()
                try:
                    why += "\n    log: " + "\n    ".join(open(LOG, errors="replace").read()[-700:].splitlines())
                    why += build_log(DISK[size or 40])
                except OSError:
                    pass
            print("%s %s (%d G, %d s)%s" % ("FAIL" if why else "ok  ", name, size or 40, time.time() - t0,
                                            "\n    " + why if why else ""), flush=True)
            os._exit(1 if why else 0)
        out.append(os.waitpid(r, 0)[1] == 0)
        end_leftovers()
        sh("umount %s/* %s 2>/dev/null; umount /tmp/m 2>/dev/null" % (TARGET, TARGET), ok=False)
        packages()
    return out


def main():
    only_in_a_vm()
    screens.disks()
    t0, names = time.time(), sys.argv[1:]
    with multiprocessing.get_context("fork").Pool(3) as pool:   # as in screens.py
        done = [r for l in pool.map(disk_cases, [(s, names) for s in CASES if s], 1) for r in l]
        done += pool.apply(disk_cases, ((0, names),))
    print("live: %d cases, %d failed, %d s" % (len(done), done.count(False), time.time() - t0))
    sys.exit(not all(done))


if __name__ == "__main__":
    main()
