#!/usr/bin/env python
"""Draws the program icon (no third-party libraries): a play button cracked in two and mended
with a gold seam, on a strip of film. Usage: python tools/make_icon.py src/app/icon.ico"""
import math, struct, sys, zlib

# Corners of the play button, and the crack running through it from top to bottom
TRIANGLE = ((0.315, 0.205), (0.315, 0.795), (0.81, 0.5))
CRACK = ((0.60, 0.20), (0.475, 0.395), (0.585, 0.475), (0.445, 0.625), (0.53, 0.685), (0.43, 0.84))

SKY = (0.20, 0.27, 0.98)
VIOLET = (0.50, 0.13, 0.86)
INK = (0.07, 0.05, 0.28)
GOLD_LIGHT = (1.0, 0.86, 0.36)
GOLD_DARK = (1.0, 0.56, 0.10)


def lerp(a, b, t):
    return a + (b - a) * t


def mix(a, b, t):
    return tuple(lerp(a[i], b[i], t) for i in range(3))


def smooth(edge0, edge1, x):
    t = min(1.0, max(0.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3 - 2 * t)


def rounded_rect_sd(x, y, cx, cy, hw, hh, r):
    qx = abs(x - cx) - hw + r
    qy = abs(y - cy) - hh + r
    return min(max(qx, qy), 0.0) + math.hypot(max(qx, 0.0), max(qy, 0.0)) - r


def segment_distance(x, y, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = max(0.0, min(1.0, ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy)))
    return math.hypot(x - a[0] - dx * t, y - a[1] - dy * t)


def triangle_sd(x, y):
    d = min(segment_distance(x, y, TRIANGLE[i], TRIANGLE[(i + 1) % 3]) for i in range(3))
    inside = True
    for i in range(3):
        a, b = TRIANGLE[i], TRIANGLE[(i + 1) % 3]
        if (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]) > 0:
            inside = False
    return -d if inside else d


def crack_distance(x, y):
    return min(segment_distance(x, y, CRACK[i], CRACK[i + 1]) for i in range(len(CRACK) - 1))


def over(dst, color, alpha):
    a = alpha + dst[3] * (1 - alpha)
    if a <= 0:
        return (0.0, 0.0, 0.0, 0.0)
    return tuple((color[i] * alpha + dst[i] * dst[3] * (1 - alpha)) / a for i in range(3)) + (a,)


def pixel(u, v, aa, n):
    px = (0.0, 0.0, 0.0, 0.0)
    fill = lambda d: 1 - smooth(-aa, aa, d)

    # Background with a soft light from the top left corner
    d = rounded_rect_sd(u, v, 0.5, 0.5, 0.47, 0.47, 0.215)
    if d > aa:
        return px
    bg = mix(SKY, VIOLET, smooth(0.15, 0.9, (u + v) * 0.5))
    bg = mix(bg, (0.62, 0.72, 1.0), 0.42 * (1 - smooth(0.0, 0.62, math.hypot(u - 0.2, v - 0.1))))
    px = over(px, bg, fill(d))
    px = over(px, (1.0, 1.0, 1.0), fill(abs(d + 0.006) - 0.006) * 0.16)

    # Holes of the film strip along the edges: too fine for the smallest sizes
    if n >= 48:
        for hx in (0.135, 0.865):
            i = round((v - 0.5) / 0.135)
            if abs(i) <= 2:
                hd = rounded_rect_sd(u, v, hx, 0.5 + i * 0.135, 0.03, 0.033, 0.012)
                px = over(px, INK, fill(hd) * 0.5)

    # A soft shadow gives the button some depth
    tri = triangle_sd(u, v) - 0.035
    if n >= 32:
        shadow = triangle_sd(u - 0.008, v - 0.022) - 0.035
        px = over(px, INK, (1 - smooth(-0.03, 0.035, shadow)) * 0.45)

    # The play button
    white = mix((1.0, 1.0, 1.0), (0.83, 0.85, 1.0), smooth(0.2, 0.8, v))
    px = over(px, white, fill(tri))

    # The crack: dark edges make the gold stand out against the white
    seam = 0.05 if n <= 24 else 0.039 if n <= 32 else 0.024
    edge = seam + (0.0 if n <= 24 else 0.012 if n <= 32 else 0.017)
    d = crack_distance(u, v)
    inside = fill(tri - 0.004)
    px = over(px, INK, fill(d - edge) * inside)
    gold = mix(GOLD_LIGHT, GOLD_DARK, smooth(0.2, 0.84, v))
    px = over(px, gold, fill(d - seam) * inside)

    # A spark at the top of the crack: the repair is done
    if n >= 32:
        sx, sy = u - 0.77, v - 0.235
        size = 0.125
        star = (abs(sx) ** 0.62 + abs(sy) ** 0.62) ** (1 / 0.62) - size
        px = over(px, INK, fill(star - 0.03) * 0.35)
        px = over(px, GOLD_LIGHT, fill(star))
    return px


def render(n):
    rows = []
    aa = 0.9 / n
    ss = 3
    for y in range(n):
        row = bytearray([0])
        for x in range(n):
            acc = [0.0, 0.0, 0.0, 0.0]
            for j in range(ss):
                for i in range(ss):
                    p = pixel((x + (i + 0.5) / ss) / n, (y + (j + 0.5) / ss) / n, aa, n)
                    acc[0] += p[0] * p[3]
                    acc[1] += p[1] * p[3]
                    acc[2] += p[2] * p[3]
                    acc[3] += p[3]
            a = acc[3] / (ss * ss)
            if acc[3] > 0:
                r, g, b = acc[0] / acc[3], acc[1] / acc[3], acc[2] / acc[3]
            else:
                r = g = b = 0
            row += bytes((int(r * 255 + 0.5), int(g * 255 + 0.5), int(b * 255 + 0.5), int(a * 255 + 0.5)))
        rows.append(bytes(row))
    raw = b"".join(rows)

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


sizes = [16, 24, 32, 48, 64, 128, 256]
images = [render(s) for s in sizes]
offset = 6 + 16 * len(sizes)
out = struct.pack("<HHH", 0, 1, len(sizes))
for s, im in zip(sizes, images):
    out += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(im), offset)
    offset += len(im)
with open(sys.argv[1], "wb") as f:
    f.write(out + b"".join(images))
with open(sys.argv[1].rsplit(".", 1)[0] + ".png", "wb") as f:
    f.write(images[-1])
print("Icon ready:", sys.argv[1])
