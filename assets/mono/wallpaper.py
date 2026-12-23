#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# wallpaper.py <out.png> [width height] - cig-mono's wallpaper: a cigarette and its smoke, white
# on black, drawn from sine curves (no image source, no libraries). Always the same picture.
import math, struct, sys, zlib

out = sys.argv[1]
W, H = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (2560, 1440)
buf = [0.0] * (W * H)
u = H / 1440


def dot(x, y, a):
    """a point of light, spread over the four pixels around it"""
    i, j = int(x), int(y)
    if x >= 0 and y >= 0 and i < W - 1 and j < H - 1:
        fx, fy, p = x - i, y - j, j * W + i
        buf[p] += a * (1 - fx) * (1 - fy)
        buf[p + 1] += a * fx * (1 - fy)
        buf[p + W] += a * (1 - fx) * fy
        buf[p + W + 1] += a * fx * fy


def rect(x0, y0, x1, y1, v):
    for y in range(round(y0), min(H, round(y1))):
        for x in range(round(x0), min(W, round(x1))):
            buf[y * W + x] = v


# the cigarette, lying at the lower right; its lit end is where the smoke starts
cx, cy, th = 0.64 * W, 0.80 * H, 13 * u
rect(cx, cy, cx + 14 * u, cy + th, 0.45)                   # ash
rect(cx + 17 * u, cy, cx + 250 * u, cy + th, 0.92)         # paper
rect(cx + 254 * u, cy, cx + 336 * u, cy + th, 0.55)        # filter

# the smoke: a ribbon of thin strands, straight at first, then folding
STRANDS, STEPS = 64, int(2600 * u)
for k in range(STRANDS):
    s = k / (STRANDS - 1) - 0.5
    for n in range(STEPS):
        t = n / STEPS
        y = cy - 6 * u - t * (cy + 40 * u)
        w = max(0.0, t - 0.10) ** 1.35
        x = (cx + 7 * u + s * 5 * u
             + w * 250 * u * math.sin(5.2 * t + 0.6)
             + w * 230 * u * s * math.sin(9.0 * t + 1.1)
             + w * 120 * u * math.sin(11.0 * t + 3.4 * s)
             - w * 330 * u)
        fade = min(1.0, t * 30) * (1 - t) ** 0.9
        dot(x, y, (0.12 + 0.24 * min(1.0, t * 4)) * fade * (1 - 0.8 * abs(s)))

rows = bytearray()
for y in range(H):
    rows.append(0)
    rows += bytes(min(255, int(255 * min(1.0, v) ** 0.9 + 0.5)) for v in buf[y * W:(y + 1) * W])


def chunk(kind, data):
    c = kind + data
    return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c))


with open(out, "wb") as f:
    f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))
