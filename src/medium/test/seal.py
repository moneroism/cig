# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# seal.py <medium-seal> - small made-up ISOs: the tree is worked out a second time here, and what
# cannot be sealed is refused without a change.
import hashlib, os, struct, subprocess, sys, tempfile

seal = sys.argv[1]
ESP = bytes.fromhex("28732ac11ff8d211ba4b00a0c93ec93b")
TREE = bytes.fromhex("ed57732cd2ebd946aec123d437ec2bf5")
note = subprocess.run([seal, "note", "CIG_TEST"], capture_output=True, check=True).stdout
d = tempfile.mkdtemp()
bad = ran = 0


def iso(n, tree=None, esp=None, parts=None, label=b"\1CD001"):
    """n blocks of 2048 bytes, an ESP with the note, room for the tree"""
    fs = bytearray(hashlib.shake_128(b"%d" % n).digest(n * 2048))
    p = bytearray(2048)
    p[:len(label)] = label
    p[80:84] = struct.pack("<I", n)
    p[128:130] = struct.pack("<H", 2048)
    fs[16 * 2048:17 * 2048] = p
    fs += bytes(-len(fs) % 4096)
    e = bytes(5000) + (note if esp is None else esp)
    e += bytes(-len(e) % 4096)
    size = (n // 100 + 8) * 4096 if tree is None else tree
    at = len(fs)
    table = parts(at, len(e), size) if parts else [(ESP, at, len(e)), (TREE, at + len(e), size)]
    h = bytearray(512)
    h[:8] = b"EFI PART"
    h[72:88] = struct.pack("<QII", 2, 8, 128)
    fs[512:1024] = h
    for i, (t, a, s) in enumerate(table):
        fs[1024 + i * 128:1024 + (i + 1) * 128] = t + bytes(16) + struct.pack("<QQ", a // 512, (a + s) // 512 - 1) + bytes(80)
    return bytes(fs) + e + bytes(size), at, len(e)


def root_of(data, n):
    lv = [b"".join(hashlib.sha256(data[i * 2048:(i + 1) * 2048]).digest() for i in range(n))]
    while True:
        lv[-1] += bytes(-len(lv[-1]) % 4096)
        if len(lv[-1]) == 4096:
            break
        lv.append(b"".join(hashlib.sha256(lv[-1][i:i + 4096]).digest() for i in range(0, len(lv[-1]), 4096)))
    return hashlib.sha256(lv[-1]).hexdigest(), b"".join(reversed(lv))


def run(data):
    f = os.path.join(d, "iso")
    open(f, "wb").write(data)
    r = subprocess.run([seal, "seal", f], capture_output=True, text=True)
    return r, open(f, "rb").read()


def case(name, ok, why=""):
    global bad, ran
    ran += 1
    bad += not ok
    if not ok:
        print("FAIL", name, why)


for n in (17, 127, 128, 129, 4000, 128 * 128, 128 * 128 + 1):
    data, at, e = iso(n)
    r, now = run(data)
    root, tree = root_of(data, n)
    text = "cig-medium 1 %s %012d %012d\n" % (root, n, (at + e) // 4096)
    case(f"{n} blocks: root hash", r.returncode == 0 and r.stdout == text, r.stdout + r.stderr)
    case(f"{n} blocks: the tree on the disk", now[at + e:at + e + len(tree)] == tree)
    case(f"{n} blocks: the note on the ESP", now[at:at + e].count(text.encode()) == 1 and b"0" * 64 not in now[at:at + e])
    case(f"{n} blocks: nothing else changed", now[:at] == data[:at] and len(now) == len(data) and not any(now[at + e + len(tree):]))
    case(f"{n} blocks: a second time is refused", run(now)[0].returncode == 1)

# a partition that begins between two hash blocks: the tree begins at the next one, and stays inside it
n = 4000
data, at, e = iso(n, parts=lambda a, e, t: [(ESP, a, e), (TREE, a + e + 2048, t - 4096)])
r, now = run(data)
root, tree = root_of(data, n)
case("the tree's partition at an odd block of 2048",
     r.returncode == 0 and r.stdout == "cig-medium 1 %s %012d %012d\n" % (root, n, (at + e) // 4096 + 1), r.stdout + r.stderr)
case("and the tree behind it", now[at + e + 4096:at + e + 4096 + len(tree)] == tree and not any(now[at + e:at + e + 4096]))
data, _, _ = iso(n, parts=lambda a, e, t: [(ESP, a, e), (TREE, a + e + 2048, len(tree) + 2048 - 512)])
r, now = run(data)
case("no room behind the gap", r.returncode == 1 and "its partition only" in r.stderr and now == data, r.stderr)
data, _, _ = iso(n, parts=lambda a, e, t: [(ESP, a, e), (TREE, a + e + 2048, 512)])
r, now = run(data)
case("smaller than the gap", r.returncode == 1 and "its partition only 0" in r.stderr and now == data, r.stderr)

for name, kw, want in (
    ("no ISO", {"label": b"\1CD002"}, "no ISO 9660"),
    ("no room for the tree", {"tree": 4096, "n": 4000}, "its partition only"),
    ("no note", {"esp": b"x"}, "no empty note"),
    ("two notes", {"esp": note + note}, "twice"),
    ("no partition for the tree", {"parts": lambda a, e, t: [(ESP, a, e)]}, "no partition for the hash tree"),
    ("two of them", {"parts": lambda a, e, t: [(ESP, a, e), (TREE, a + e, 4096), (TREE, a + e + 4096, 4096)]}, "two partitions"),
    ("the tree inside the filesystem", {"parts": lambda a, e, t: [(ESP, a, e), (TREE, 40960, t)]}, "do not fit together"),
    ("a partition past the end", {"parts": lambda a, e, t: [(ESP, a, 1 << 30), (TREE, a + e, t)]}, "the file ends there"),
):
    data, _, _ = iso(kw.pop("n", 129), **kw)
    r, now = run(data)
    case(name, r.returncode == 1 and want in r.stderr and now == data, r.stderr)
os.unlink(os.path.join(d, "iso"))
os.rmdir(d)
print(f"medium-seal: {ran} checks, {bad} failed")
sys.exit(bad > 0)
