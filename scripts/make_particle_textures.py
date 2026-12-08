"""Generate the starter particle sprites (assets/textures/particles/*.png).

Plain Python (zlib PNG writer, no PIL). Sprites are white (or grey) with an alpha shape: the
emitters' colours tint them (docs/VFX.md). Re-running overwrites the files with the same pixels.

    python scripts/make_particle_textures.py [--out DIR]
"""

import argparse
import math
import os
import struct
import zlib


def write_png(path, width, height, pixels):
    """pixels: list of (r, g, b, a) floats 0..1, row-major."""
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            r, g, b, a = pixels[y * width + x]
            raw += bytes(max(0, min(255, int(round(v * 255.0)))) for v in (r, g, b, a))

    def chunk(kind, data):
        c = kind + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def hash2(x, y, seed=0):
    h = (x * 374761393 + y * 668265263 + seed * 2147483647) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0


def value_noise(x, y, seed=0):
    xi, yi = math.floor(x), math.floor(y)
    fx, fy = x - xi, y - yi
    sx, sy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    a = hash2(xi, yi, seed)
    b = hash2(xi + 1, yi, seed)
    c = hash2(xi, yi + 1, seed)
    d = hash2(xi + 1, yi + 1, seed)
    return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy


def fbm(x, y, seed=0, octaves=4):
    v, amp, f, total = 0.0, 0.5, 1.0, 0.0
    for o in range(octaves):
        v += value_noise(x * f, y * f, seed + o * 17) * amp
        total += amp
        amp *= 0.5
        f *= 2.0
    return v / total


def sat(v):
    return max(0.0, min(1.0, v))


def smooth(e0, e1, x):
    t = sat((x - e0) / (e1 - e0))
    return t * t * (3 - 2 * t)


def image(w, h, fn):
    """fn(u, v) with u, v in -1..1 (y up) -> (grey, alpha)."""
    px = []
    for y in range(h):
        for x in range(w):
            u = (x + 0.5) / w * 2.0 - 1.0
            v = 1.0 - (y + 0.5) / h * 2.0
            g, a = fn(u, v)
            px.append((g, g, g, sat(a)))
    return px


def soft(u, v):
    r = math.hypot(u, v)
    a = sat(1.0 - r) ** 2
    return 1.0, a


def glow(u, v):
    r = math.hypot(u, v)
    a = sat(1.0 - r) ** 1.4 * 0.9 + sat(1.0 - r * 3.0) ** 2 * 0.1
    return 1.0, a


def spark(u, v):
    # A streak: bright at the head (top), fading down the tail; thin across.
    across = sat(1.0 - abs(u) * 2.2) ** 2
    along = sat((v + 1.0) / 2.0) ** 1.6
    head = sat(1.0 - math.hypot(u * 2.0, (v - 0.75) * 3.0)) ** 2
    return 1.0, across * along + head * 0.6


def smoke(u, v):
    r = math.hypot(u, v)
    n = fbm(u * 2.2 + 3.0, v * 2.2 + 7.0, 5)
    edge = 0.62 + 0.3 * n
    a = smooth(edge, edge - 0.45, r) * (0.55 + 0.45 * n)
    shade = 0.75 + 0.25 * fbm(u * 3.0, v * 3.0 + 11.0, 9) - 0.15 * v
    return sat(shade), a


def flame_frame(seed):
    def fn(u, v):
        # A teardrop: wide at the bottom, tapering to a flickering tip.
        y = (v + 1.0) / 2.0  # 0 bottom .. 1 top
        wobble = (fbm(u * 1.5 + seed * 3.1, y * 3.0 - seed * 1.7, seed + 3) - 0.5) * 0.5 * y
        width = 0.85 * (1.0 - y) ** 0.7 * (0.35 + 0.65 * math.sin(min(1.0, y * 3.0) * math.pi / 2))
        d = abs(u - wobble) / max(width, 1e-3)
        body = smooth(1.0, 0.55, d) * smooth(1.0, 0.82, y) * smooth(-0.02, 0.12, y)
        core = smooth(0.6, 0.0, d) * smooth(0.65, 0.2, y)
        return sat(0.75 + core * 0.25), body * (0.8 + 0.2 * core)
    return fn


def star(u, v):
    r = math.hypot(u, v)
    ang = math.atan2(v, u)
    spikes = abs(math.cos(ang * 2.0)) ** 16
    a = sat(1.0 - r / (0.25 + 0.75 * spikes)) ** 1.5 + sat(1.0 - r * 3.5) ** 2
    return 1.0, a


def ring(u, v):
    r = math.hypot(u, v)
    a = smooth(0.12, 0.0, abs(r - 0.78)) + 0.25 * smooth(0.3, 0.0, abs(r - 0.78))
    return 1.0, a


def rune(u, v):
    r = math.hypot(u, v)
    ang = math.atan2(v, u)
    outer = smooth(0.06, 0.0, abs(r - 0.88))
    inner = smooth(0.04, 0.0, abs(r - 0.62))
    # Marks between the circles at eight angles, alternating long and short.
    marks = 0.0
    for k in range(8):
        a0 = k * math.pi / 4.0
        da = math.atan2(math.sin(ang - a0), math.cos(ang - a0))
        length = 0.2 if k % 2 == 0 else 0.1
        if abs(r - 0.75) < length * 0.6:
            marks = max(marks, smooth(0.08, 0.0, abs(da) * r))
    # A triangle inside.
    tri = 0.0
    for k in range(3):
        a0 = k * 2.0 * math.pi / 3.0 + math.pi / 2.0
        nx, ny = math.cos(a0), math.sin(a0)
        dist = abs(u * nx + v * ny - (-0.3))
        if u * nx + v * ny > -0.36 and r < 0.6:
            tri = max(tri, smooth(0.04, 0.0, dist))
    return 1.0, max(outer, inner, marks, tri)


def shard(u, v):
    d = abs(u) * 2.0 + abs(v)
    a = smooth(1.0, 0.85, d)
    shade = 0.7 + 0.3 * (1.0 if u > 0 else 0.6)
    return shade, a


def leaf(u, v):
    # An almond with a midrib.
    w = 0.55 * math.cos(v * math.pi / 2.0)
    a = smooth(1.0, 0.85, abs(u) / max(w, 1e-3)) * smooth(1.0, 0.9, abs(v))
    rib = smooth(0.06, 0.0, abs(u))
    return 0.85 - 0.25 * rib, a


def plus(u, v):
    bar = lambda a, b: smooth(0.3, 0.22, abs(a)) * smooth(0.95, 0.85, abs(b))
    a = max(bar(u, v), bar(v, u))
    halo = sat(1.0 - math.hypot(u, v)) ** 3 * 0.35
    return 1.0, max(a, halo)


def snowflake(u, v):
    r = math.hypot(u, v)
    ang = math.atan2(v, u)
    a = 0.0
    for k in range(6):
        a0 = k * math.pi / 3.0
        along = u * math.cos(a0) + v * math.sin(a0)
        across = -u * math.sin(a0) + v * math.cos(a0)
        if 0.0 < along < 0.9:
            a = max(a, smooth(0.07, 0.02, abs(across)))
            for b in (0.45, 0.68):  # little branches
                for s in (-1, 1):
                    bx = along - b
                    by = across - s * bx * 1.2
                    if 0.0 < bx < 0.18:
                        a = max(a, smooth(0.06, 0.015, abs(by)))
    a = max(a, smooth(0.16, 0.08, r))
    return 1.0, a * smooth(0.95, 0.85, r)


def chunk_sprite(u, v):
    # A block crumb: a square with a lighter top-left edge (lit by the alpha pipeline).
    a = smooth(0.92, 0.85, max(abs(u), abs(v)))
    shade = 0.8 + 0.2 * (1.0 if (u < -0.5 or v > 0.5) else 0.0) - 0.15 * (1.0 if (u > 0.5 or v < -0.5) else 0.0)
    return shade, a


def bubble(u, v):
    r = math.hypot(u, v)
    rim = smooth(0.18, 0.0, abs(r - 0.82)) * 0.9
    fill = smooth(0.85, 0.7, r) * 0.15
    hi = smooth(0.22, 0.0, math.hypot(u + 0.35, v - 0.35)) * 0.9
    return 1.0, max(rim, fill, hi)


SPRITES = {
    "soft": (32, 32, soft),
    "glow": (64, 64, glow),
    "spark": (16, 64, spark),
    "smoke": (64, 64, smoke),
    "star": (32, 32, star),
    "ring": (64, 64, ring),
    "rune": (64, 64, rune),
    "shard": (16, 32, shard),
    "leaf": (16, 16, leaf),
    "plus": (32, 32, plus),
    "snowflake": (32, 32, snowflake),
    "chunk": (8, 8, chunk_sprite),
    "bubble": (32, 32, bubble),
}


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.normpath(os.path.join(here, "..", "..", "assets", "textures", "particles")))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    for name, (w, h, fn) in SPRITES.items():
        write_png(os.path.join(args.out, name + ".png"), w, h, image(w, h, fn))
        print(f"  {name}.png  {w} x {h}")
    # The flame flipbook: four 32 x 48 frames side by side.
    fw, fh, frames = 32, 48, 4
    px = [None] * (fw * frames * fh)
    for f in range(frames):
        img = image(fw, fh, flame_frame(f + 1))
        for y in range(fh):
            for x in range(fw):
                px[y * fw * frames + f * fw + x] = img[y * fw + x]
    write_png(os.path.join(args.out, "flame.png"), fw * frames, fh, px)
    print(f"  flame.png  {fw * frames} x {fh} (4 frames)")
    print(f"Wrote {len(SPRITES) + 1} sprites to {args.out}")


if __name__ == "__main__":
    main()
