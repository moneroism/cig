# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
"""tui.py - the real cig-install in a pseudo terminal: keys in, the screen's text out (for
screens.py). Only on the install medium, in a virtual machine with disposable disks: the program
under test is the one that erases disks."""
import fcntl, os, pty, re, select, signal, struct, sys, termios, time


def only_in_a_vm():
    dmi = ""
    for f in ("sys_vendor", "product_name"):
        try:
            dmi += open("/sys/class/dmi/id/" + f).read()
        except OSError:
            pass
    if not os.path.exists("/etc/cig/live") or "QEMU" not in dmi or os.geteuid() != 0:
        sys.exit("only as root on the install medium in a QEMU VM with disposable disks")


class Failed(Exception):
    pass


KEYS = {"enter": "\r", "esc": "\x1b", "up": "\x1b[A", "down": "\x1b[B", "space": " ", "back": "\x7f",
        "pgup": "\x1b[5~", "pgdn": "\x1b[6~", "home": "\x1b[1~", "end": "\x1b[4~", "left": "\x1b[D",
        "right": "\x1b[C", "ctrl-u": "\x15", "ctrl-c": "\x03", "tab": "\t", "f5": "\x1b[[E"}


class Screen:
    """a terminal: as much of TERM=linux as ncurses uses here"""

    def __init__(self, rows, cols):
        self.rows, self.cols, self.y, self.x = rows, cols, 0, 0
        self.lit = False   # the selection's colours
        self.rest = ""
        self.top, self.bot = 0, rows - 1   # the scrolling region
        self.clear()

    def clear(self):
        self.c = [[" "] * self.cols for _ in range(self.rows)]
        self.sel = [False] * self.rows

    def scroll(self, first, n):
        """the lines from first to the region's end: n up (new ones below), or -n down"""
        for _ in range(abs(n)):
            gone, new = (first, self.bot) if n > 0 else (self.bot, first)
            del self.c[gone], self.sel[gone]
            self.c.insert(new, [" "] * self.cols)
            self.sel.insert(new, False)

    def feed(self, data):
        s = self.rest + data.decode("utf-8", "replace")
        self.rest, i = "", 0
        while i < len(s):
            ch = s[i]
            if ch == "\x1b":
                m = re.match(r"\x1b\[([?0-9;]*)([A-Za-z@])|\x1b\[[0-9;]*\]|\x1b\][^\x07]*\x07|\x1b[()].|\x1b[A-Z78=>]", s[i:])
                if not m:
                    cut = s.find("\x1b", i + 1)   # Ctrl-C drops output in the middle of a sequence
                    if cut > 0:
                        i = cut
                        continue
                    self.rest = s[i:]
                    return
                if m.group(2):
                    self.csi(m.group(1), m.group(2))
                elif m.group(0) == "\x1bM":
                    if self.y == self.top:
                        self.scroll(self.top, -1)
                    else:
                        self.y = max(0, self.y - 1)
                i += m.end()
                continue
            if ch == "\r":
                self.x = 0
            elif ch == "\n":
                if self.y == self.bot:
                    self.scroll(self.top, 1)
                else:
                    self.y = min(self.rows - 1, self.y + 1)
            elif ch == "\t":   # ncurses moves with tabs too
                self.x = min(self.cols - 1, (self.x // 8 + 1) * 8)
            elif ch == "\b":
                self.x = max(0, self.x - 1)
            elif ch >= " ":
                if self.x >= self.cols:   # the wrap happens with the next character
                    self.x, self.y = 0, min(self.rows - 1, self.y + 1)
                self.c[self.y][self.x] = ch
                if self.x == 3:
                    self.sel[self.y] = self.lit
                self.x += 1
            i += 1

    def csi(self, p, f):
        n = [int(v) if v.isdigit() else 0 for v in p.lstrip("?").split(";")] if p else []
        a = n[0] if n and n[0] else 1
        row = self.c[self.y]
        if f in "Hf":
            self.y = min(self.rows, a) - 1
            self.x = min(self.cols, n[1] if len(n) > 1 and n[1] else 1) - 1
        elif f == "A": self.y = max(0, self.y - a)
        elif f == "B": self.y = min(self.rows - 1, self.y + a)
        elif f == "C": self.x = min(self.cols - 1, self.x + a)
        elif f == "D": self.x = max(0, self.x - a)
        elif f == "r":
            self.top, self.bot = a - 1, (n[1] if len(n) > 1 and n[1] else self.rows) - 1
            self.y = self.x = 0
        elif f in "LM":
            if self.top <= self.y <= self.bot:
                self.scroll(self.y, min(a, self.bot - self.y + 1) * (-1 if f == "L" else 1))
        elif f == "G": self.x = a - 1
        elif f == "d": self.y = a - 1
        elif f == "Z": self.x = max(0, (self.x - 1) // 8 * 8)
        elif f == "K":
            k = n[0] if n else 0
            for x in range(self.x if k == 0 else 0, self.x + 1 if k == 1 else self.cols):
                row[x] = " "
                if x == 3:
                    self.sel[self.y] = False
        elif f == "J":
            if n and n[0] == 2:
                self.clear()
            else:
                self.csi("", "K")
                for y in range(self.y + 1, self.rows):
                    self.c[y], self.sel[y] = [" "] * self.cols, False
        elif f == "X":
            for x in range(self.x, min(self.cols, self.x + a)):
                row[x] = " "
                if x == 3:
                    self.sel[self.y] = False
        elif f == "@": row[self.x:] = ([" "] * a + row[self.x:])[: self.cols - self.x]
        elif f == "P": row[self.x:] = (row[self.x + a:] + [" "] * a)[: self.cols - self.x]
        elif f == "m":
            for v in n or [0]:
                if v in (0, 27, 49):
                    self.lit = False
                elif v in (7, 47):
                    self.lit = True


class Installer:
    """cig-install on its pseudo terminal; every method leaves the screen settled"""

    disk = None   # the disk a case gets that does not choose one itself

    def __init__(self, program, rows=40, cols=200, args=(), env=None):
        self.s, self.log, self.code = Screen(rows, cols), [], None
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
            e = dict(os.environ, TERM="linux", **(env or {}))
            for v in ("LINES", "COLUMNS"):
                e.pop(v, None)
            os.execve(program, [program, *args], e)
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        self.wait_for("Esc back|Enter continue|Enter accept|cig-install: ", 20)

    def pump(self, quiet=0.03, limit=2.0):
        """read until nothing came for a moment"""
        end, got = time.time() + limit, False
        while time.time() < end:
            # the first answer: a busy computer may need long; a screen without its last lines is half drawn
            r, _, _ = select.select([self.fd], [], [], quiet if got and self.whole() else 1.0)
            if not r:
                return
            try:
                d = os.read(self.fd, 65536)
            except OSError:
                d = b""
            if not d:
                self.reap()
                return
            got = True
            self.s.feed(d)

    def whole(self):
        """the line with the keys, drawn last, is there"""
        return any("".join(r).strip() for r in self.s.c[-2:])

    def reap(self):
        if self.code is None:
            _, st = os.waitpid(self.pid, 0)
            self.code = os.waitstatus_to_exitcode(st)

    def text(self):
        """the screen as one line of words: a text's wrapping does not matter"""
        return re.sub(r"\s+", " ", " ".join("".join(r) for r in self.s.c))

    def lines(self):
        return ["".join(r).rstrip() for r in self.s.c]

    def fail(self, why):
        raise Failed(why + "\n" + "\n".join("      |" + l for l in self.lines() if l)
                     + "\n      last keys: " + " ".join(self.log[-12:]))

    def raw(self, data, name=None):
        if self.code is not None:
            self.fail("the installer has ended (exit %s) before key %r" % (self.code, name or data))
        self.log.append(name or repr(data))
        os.write(self.fd, data.encode() if isinstance(data, str) else data)
        self.pump()
        end = time.time() + 30   # it is looking at the disks: the next screen comes by itself
        while "(nothing is changed)..." in self.text() and self.code is None and time.time() < end:
            self.pump(limit=0.5)

    def key(self, *names):
        for n in names:
            self.raw(KEYS[n], n)

    def wait_for(self, pattern, seconds=10):
        end = time.time() + seconds
        while time.time() < end:
            self.pump(limit=0.5)
            if re.search(pattern, self.text()) or self.code is not None:
                return
        self.fail("did not come within %ss: %s" % (seconds, pattern))

    def see(self, *texts):
        """on a busy computer a screen can stand half drawn for a moment: it gets some time"""
        end = time.time() + 3
        for t in texts:
            while t not in self.text():
                if time.time() > end or self.code is not None:
                    self.fail("not on the screen: " + t)
                self.pump(limit=0.3)

    def no(self, *texts):
        for t in texts:
            if t in self.text():
                self.fail("on the screen: " + t)

    def selected(self):
        for y in range(3, self.s.rows - 2):
            if self.s.sel[y]:
                return "".join(self.s.c[y]).strip() + " "
        return ""

    def goto(self, item, seconds=8):
        """down to an item; a screen that is still being prepared gets some time to come"""
        seen, end = set(), time.time() + seconds
        while item not in self.selected():
            if not self.selected() or self.selected() in seen:
                if time.time() > end or self.code is not None:
                    self.fail("no menu item: " + item)
                self.pump(limit=0.5)
                seen = set()
                if not self.selected() or item in self.selected():
                    continue
            seen.add(self.selected())
            self.key("down")

    def pick(self, item):
        self.goto(item)
        self.key("enter")

    def tick(self, item):
        self.goto(item)
        self.key("space")

    def clear(self):
        if "Enter accept" not in self.text():
            self.fail("no field to type in")
        self.key("ctrl-u")

    def type(self, text):
        for i in range(0, len(text), 40):   # as fast as a paste
            self.raw(text[i:i + 40], repr(text if len(text) < 40 else text[:12] + "...")[1:-1])

    def enter(self, text):
        self.clear()
        self.type(text)
        self.key("enter")

    def menu(self):
        """Esc to the main menu: the required steps done on the way, "Continue anyway" at the others"""
        for _ in range(40):
            if "choose a section, Install" in self.text():
                return
            if "This step is required" in self.text():
                self.required()
            elif "Continue anyway" in self.text():
                self.pick("Continue anyway")
            else:
                self.key("esc")
        self.fail("the main menu does not come")

    def required(self):
        """a required step a case left open, with ordinary answers"""
        t = self.text()
        self.pick("Go back to it")
        if "without a disk" in t:
            self.pick(self.disk)
            self.pick("Erase the disk")
            self.pick("Yes")
            self.enter("20")
            self.pick("None")
            self.pick("Use this layout")
            if "Which system starts" in self.text():   # another disk has one
                self.pick("cig")
                self.pick("Yes")
        elif "a user name" in t:
            for x in ("cig", "ann", "secret-1", "secret-1"):
                self.enter(x)
            self.pick("locked")
        else:
            self.pick("UTC")

    def open(self, section):
        self.menu()
        self.pick(section)

    def value(self, section):
        """what the main menu shows for a section"""
        self.menu()
        for l in self.lines():
            if l.strip().startswith(section):
                return l.strip()[len(section):].strip()
        self.fail("no section " + section)

    def end(self):
        if self.code is None:
            try:
                os.kill(self.pid, signal.SIGKILL)
            except OSError:
                pass
            self.reap()
        os.close(self.fd)
