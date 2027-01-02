# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# run.py <compiler> <sinit.c> - sinit as PID 1 of a PID namespace of its own, with scripts of the test. There
# reboot() ends the namespace: SIGHUP says it was a restart, SIGINT power off. Never as root: it would really
# make / read-only.
import concurrent.futures, os, shutil, signal, subprocess, sys, tempfile, time

if os.geteuid() == 0:
    sys.exit("not as root")
cc, source = sys.argv[1:3]
top = tempfile.mkdtemp()
OFF, AGAIN = -signal.SIGINT, -signal.SIGHUP
FAKE = """#include <sys/types.h>
#include <unistd.h>
static inline pid_t no_fork(void) { static int n; return n++ < FAIL ? -1 : fork(); }
static inline void slow_sync(void) { sleep(SLOW); }
#define fork no_fork
#define sync slow_sync
"""
cases = []


def case(name, **kw):
    def add(f):
        cases.append((name, f, kw))
        return f
    return add


class System:
    """a folder with the scripts, and sinit built for it"""
    def __init__(self, fail=0, slow=0, init='echo "init $# $SINIT" >> log', services='echo services >> log; exec sleep 1000',
                 shutdown='echo "down $1" >> log'):
        self.d = tempfile.mkdtemp(dir=top)
        open(self.d + "/fake.h", "w").write(FAKE)
        subprocess.run([*cc.split(), "-std=c17", "-D_GNU_SOURCE", "-O1", "-g", "-Wall", "-Wextra", "-Werror", '-DBIN="%s/"' % self.d,
                        "-DSHUTDOWN_LIMIT=3", "-DWRITE_LIMIT=2", "-DPAUSE=2", "-DFAIL=%d" % fail, "-DSLOW=%d" % slow,
                        "-include", self.d + "/fake.h", "-o", self.d + "/sinit", source], check=True)
        self.script("rc.init", init)
        self.script("rc.services", services)
        self.script("rc.shutdown", shutdown)

    def script(self, name, text):
        if text is None:
            if os.path.exists(f"{self.d}/{name}"):
                os.unlink(f"{self.d}/{name}")
            return
        with open(f"{self.d}/{name}.new", "w") as f:
            f.write("#!/bin/sh\ncd %s\n%s\n" % (self.d, text))
        os.chmod(f"{self.d}/{name}.new", 0o755)
        os.rename(f"{self.d}/{name}.new", f"{self.d}/{name}")

    def run(self):
        self.p = subprocess.Popen(["unshare", "-Urpf", "--mount-proc", self.d + "/sinit"], stdin=subprocess.DEVNULL,
                                  stdout=subprocess.DEVNULL, stderr=open(self.d + "/err", "w"))
        return self

    def pid(self):
        """sinit's, seen from outside"""
        return int(open(f"/proc/{self.p.pid}/task/{self.p.pid}/children").read().split()[0])

    def send(self, sig):
        os.kill(self.pid(), sig)

    def log(self, name="log"):
        try:
            return open(f"{self.d}/{name}").read().splitlines()
        except FileNotFoundError:
            return []

    def until(self, line, times=1, limit=15, name="log"):
        end = time.time() + limit
        while sum(line in x for x in self.log(name)) < times:
            assert time.time() < end, f"no {times} x {line!r}: {self.log()} {self.log('err')}"
            time.sleep(0.02)

    def ends(self, how, limit=15):
        r = self.p.wait(limit)
        assert r == how, f"ended with {r}, not {how}: {self.log()} {self.log('err')}"


@case("start: rc.init once, then the services, both without blocked signals and in a session of their own")
def _(s):
    for name, end in ("init", ""), ("services", "; exec sleep 1000"):
        s.script("rc." + name, 'echo "%s $# $SINIT $(grep SigBlk /proc/self/status | tr -d "[:space:]") '
                 'sid=$(ps -o sid= -p $$ | tr -d " ") pid=$$" >> log%s' % (name, end))
    s.run().until("services")
    time.sleep(0.5)
    a, b = s.log()
    for l, want in ((a, "init 0 2 "), (b, "services 0 2 ")):
        w = l.split()
        assert l.startswith(want + "SigBlk:0000000000000000 ") and w[-2][4:] == w[-1][4:], l
    s.send(signal.SIGUSR1)
    s.ends(OFF)


for sig, arg, how in ((signal.SIGUSR1, "poweroff", OFF), (signal.SIGUSR2, "poweroff", OFF), (signal.SIGINT, "reboot", AGAIN),
                      (signal.SIGTERM, "reboot", AGAIN)):
    @case(f"{sig.name}: {arg}")
    def _(s, sig=sig, arg=arg, how=how):
        s.run().until("services")
        s.send(sig)
        s.ends(how)
        assert s.log() == ["init 0 2", "services", "down " + arg], s.log()


@case("other signals change nothing")
def _(s):
    s.run().until("services")
    for sig in set(signal.valid_signals()) - {signal.SIGUSR1, signal.SIGUSR2, signal.SIGINT, signal.SIGTERM, signal.SIGKILL, signal.SIGSTOP}:
        s.send(sig)
    time.sleep(1)
    assert s.p.poll() is None and s.log() == ["init 0 2", "services"], s.log()
    s.send(signal.SIGTERM)
    s.ends(AGAIN)


@case("the supervisor is killed: started again, at once after a long time, else after a pause",
      services='echo "services $(cut -d. -f1 /proc/uptime)" >> log; echo $$ > sv; exec sleep 1000')
def _(s):
    s.run().until("services")
    time.sleep(3)
    for n in (2, 3):
        kids = open(f"/proc/{s.pid()}/task/{s.pid()}/children").read().split()
        os.kill(int(kids[0]), signal.SIGKILL)
        s.until("services", n)
    t = [int(l.split()[1]) for l in s.log()[1:]]
    assert t[1] - t[0] in (3, 4) and 2 <= t[2] - t[1] <= 4, t
    s.until("supervisor ended", 2, name="err")
    s.send(signal.SIGUSR1)
    s.ends(OFF)


for name, text in (("fails", "echo init >> log; exit 1"), ("is killed", "echo init >> log; kill -9 $$"), ("leaves processes behind", "echo init >> log; sleep 1000 &")):
    @case("rc.init " + name + ": the services start", init=text)
    def _(s):
        s.run().until("services")
        s.send(signal.SIGINT)
        s.ends(AGAIN)
        assert s.log() == ["init", "services", "down reboot"], s.log()


@case("no rc.init at all: said, and it can be ended")
def _(s):
    s.script("rc.init", None)
    s.run().until("rc.init cannot be started", name="err")
    s.until("services")
    s.send(signal.SIGUSR1)
    s.ends(OFF)


@case("no rc.services (an older cig-base): rc.init runs once and nothing is asked for", services=None,
      init='echo init >> log; echo services >> log; sleep 1000 &')
def _(s):
    s.run().until("services")
    s.script("rc.services", "echo later >> log; exec sleep 1000")   # an update while it runs
    time.sleep(4)
    assert s.log() == ["init", "services"] and not s.log("err"), (s.log(), s.log("err"))
    s.send(signal.SIGUSR1)
    s.ends(OFF)
    assert s.log()[2:] == ["down poweroff"], s.log()


@case("rc.services cannot run: tried again after a pause, not at once", services="echo services >> log; exit 1")
def _(s):
    s.run().until("services")
    time.sleep(5)
    assert 3 <= s.log().count("services") <= 4, s.log()
    s.send(signal.SIGINT)
    s.ends(AGAIN)


@case("asked to end while rc.init runs: no services any more", init="echo init >> log; sleep 1; echo late >> log",
      shutdown='echo "down $1" >> log; sleep 2')
def _(s):
    s.run().until("init")
    s.send(signal.SIGUSR2)
    s.ends(OFF)
    assert s.log() == ["init", "down poweroff", "late"], s.log()


@case("asked several times: the first counts, the script runs once", shutdown='echo "down $1" >> log; sleep 1')
def _(s):
    s.run().until("services")
    s.send(signal.SIGUSR1)
    s.until("down")
    for sig in (signal.SIGINT, signal.SIGUSR1, signal.SIGTERM):
        s.send(sig)
    s.ends(OFF)
    assert s.log()[2:] == ["down poweroff"], s.log()


@case("rc.shutdown hangs: ended after its limit", shutdown='echo "down $1" >> log; trap "" TERM; sleep 1000')
def _(s):
    s.run().until("services")
    t = time.time()
    s.send(signal.SIGINT)
    s.ends(AGAIN)
    assert 2 < time.time() - t < 6, time.time() - t
    s.until("rc.shutdown did not end", name="err")


for name, text in (("is missing", None), ("fails", "exit 3"), ("is killed", "kill -9 $$")):
    @case("rc.shutdown " + name + ": it ends all the same", shutdown=text)
    def _(s):
        s.run().until("services")
        s.send(signal.SIGUSR1)
        s.ends(OFF, 8)


@case("no process for rc.init at first", fail=2)
def _(s):
    s.run().until("services")
    s.until("no process for it", 2, name="err")
    assert s.log() == ["init 0 2", "services"], s.log()
    s.send(signal.SIGUSR1)
    s.ends(OFF)


@case("never a process: it can still be ended", fail=10 ** 6)
def _(s):
    s.run().until("no process for it", 2, name="err")
    s.send(signal.SIGUSR1)
    s.ends(OFF, 20)


@case("a disk that does not answer: not waited for for ever", slow=1000)
def _(s):
    s.run().until("services")
    t = time.time()
    s.send(signal.SIGUSR1)
    s.ends(OFF)
    assert 1 < time.time() - t < 6
    s.until("a disk does not answer", name="err")


@case("processes whose parents ended are collected", init='for i in $(seq 300); do (sleep 0.3 &); done; echo "init" >> log')
def _(s):
    s.run().until("services")
    time.sleep(1.5)
    left = open(f"/proc/{s.pid()}/task/{s.pid()}/children").read().split()
    assert len(left) == 1, f"{len(left)} left"
    s.send(signal.SIGUSR1)
    s.ends(OFF)


@case("sinit's file was replaced (an update, a rollback) or is gone: it ends as ever")
def _(s):
    s.run().until("services")
    s.script("sinit", 'echo "started again" >> log')
    s.send(signal.SIGTERM)
    s.ends(AGAIN)
    assert s.log() == ["init 0 2", "services", "down reboot"], s.log()


@case("not as PID 1: nothing")
def _(s):
    assert subprocess.run([s.d + "/sinit"]).returncode == 1


def one(c):
    name, f, kw = c
    s = None
    try:
        s = System(**kw)
        f(s)
        return name, None
    except Exception as e:
        return name, f"{type(e).__name__}: {e}"
    finally:
        if s and hasattr(s, "p") and s.p.poll() is None:
            try:
                s.send(signal.SIGKILL)
            except (OSError, IndexError):
                pass
            s.p.wait()


with concurrent.futures.ThreadPoolExecutor(8) as pool:
    done = list(pool.map(one, cases))
bad = [(n, e) for n, e in done if e]
for n, e in bad:
    print("FAIL", n, "-", e)
shutil.rmtree(top)
print(f"sinit: {len(done)} cases, {len(bad)} failed")
sys.exit(bool(bad))
