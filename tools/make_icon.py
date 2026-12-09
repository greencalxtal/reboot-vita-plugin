#!/usr/bin/env python3
"""Generates assets/restart-icon.png: a white circular arrow on a transparent background (120x60, like the plane that hosts it)."""
import math, struct, zlib, pathlib

WIDTH, HEIGHT, SS = 120, 60, 8        # final size and supersampling
C, R, W = 18.0, 13.0, 1.9             # 36x36 icon (centre, radius, arc width)
OX, OY = (WIDTH - 36) / 2, (HEIGHT - 36) / 2  # centres the icon on the canvas
GAP_FROM, GAP_TO = -80.0, -20.0       # arc gap in degrees (0 = right, y points down)

def tri(p, a, b, c):
    s = [(q[0]-p[0])*(r[1]-p[1]) - (r[0]-p[0])*(q[1]-p[1]) for q, r in ((a, b), (b, c), (c, a))]
    return all(v >= 0 for v in s) or all(v <= 0 for v in s)

def polar(radius, deg):
    return (C + radius*math.cos(math.radians(deg)), C + radius*math.sin(math.radians(deg)))

# arrow head at the end of the arc (clockwise), pointing into the gap
HEAD = (polar(R - 4.4, GAP_FROM), polar(R + 4.4, GAP_FROM), polar(R, GAP_FROM + 34))

def inside(x, y):
    x, y = x - OX, y - OY
    d = math.hypot(x - C, y - C)
    ang = math.degrees(math.atan2(y - C, x - C))
    ring = abs(d - R) <= W / 2 and not (GAP_FROM < ang < GAP_TO)
    return ring or tri((x, y), *HEAD)

rows = b""
for j in range(HEIGHT):
    row = b"\x00"
    for i in range(WIDTH):
        hits = sum(inside(i + (a + .5)/SS, j + (b + .5)/SS) for a in range(SS) for b in range(SS))
        row += bytes((255, 255, 255, round(255*hits/SS**2)))
    rows += row

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 6, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))
pathlib.Path(__file__).resolve().parent.parent.joinpath("assets/restart-icon.png").write_bytes(png)
