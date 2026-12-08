"""Generate painterly 32x32 RGBA PNG item icons matching BlockQuest's concept art style.

Writes all 35 stackable items from assets/data/items/items.json plus part_lining ->
  assets/textures/items/<id>.png

Pure Python standard library (zero external dependencies), deterministic output.
Run from workspace root:
  python code/scripts/make_item_textures.py [--preview-dir PATH]
"""

import argparse
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(CODE)
ITEMS_DIR = os.path.join(WORKSPACE, "assets", "textures", "items")

INK = (28, 22, 20, 255)


def write_png(path, w, h, rgba):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    raw = bytearray()
    stride = w * 4
    for y in range(h):
        raw.append(0)
        raw.extend(rgba[y * stride:(y + 1) * stride])

    def chunk(tag, data):
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b""))


def hex_rgb(s):
    s = s.lstrip("#")
    if len(s) == 6:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), 255)
    return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), int(s[6:8], 16))


def clamp(v, lo=0, hi=255):
    return lo if v < lo else (hi if v > hi else v)


def mix(c1, c2, t):
    return (
        int(clamp(round(c1[0] + (c2[0] - c1[0]) * t))),
        int(clamp(round(c1[1] + (c2[1] - c1[1]) * t))),
        int(clamp(round(c1[2] + (c2[2] - c1[2]) * t))),
        int(clamp(round(c1[3] + (c2[3] - c1[3]) * t))),
    )


def shade(c, factor):
    r, g, b, a = c
    if factor < 1.0:
        d = 1.0 - factor
        return (clamp(int(round(r * (1.0 - d * 1.06)))), clamp(int(round(g * (1.0 - d * 0.98)))),
                clamp(int(round(b * (1.0 - d * 0.86)))), a)
    d = factor - 1.0
    return (clamp(int(round(r + (255 - r) * d * 0.94))), clamp(int(round(g + (255 - g) * d * 0.90))),
            clamp(int(round(b + (255 - b) * d * 0.76))), a)


def h2(x, y, seed=0):
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0


class Canvas:
    def __init__(self, w=32, h=32, fill=(0, 0, 0, 0)):
        self.w = w
        self.h = h
        self.px = [fill] * (w * h)

    def get(self, x, y):
        if 0 <= x < self.w and 0 <= y < self.h:
            return self.px[y * self.w + x]
        return (0, 0, 0, 0)

    def set(self, x, y, col):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y * self.w + x] = col

    def blend(self, x, y, col, t):
        if 0 <= x < self.w and 0 <= y < self.h:
            cur = self.get(x, y)
            if cur[3] > 0:
                self.set(x, y, mix(cur, col, t))

    def rect(self, x0, y0, x1, y1, col):
        for y in range(y0, y1):
            for x in range(x0, x1):
                self.set(x, y, col)

    def hline(self, x0, x1, y, col):
        for x in range(x0, x1):
            self.set(x, y, col)

    def vline(self, x, y0, y1, col):
        for y in range(y0, y1):
            self.set(x, y, col)

    def ellipse(self, cx, cy, rx, ry, col_fn):
        for y in range(max(0, int(cy - ry - 1)), min(self.h, int(cy + ry + 2))):
            for x in range(max(0, int(cx - rx - 1)), min(self.w, int(cx + rx + 2))):
                nx = (x - cx) / max(0.01, rx)
                ny = (y - cy) / max(0.01, ry)
                d = nx * nx + ny * ny
                if d <= 1.0:
                    col = col_fn(x, y, nx, ny, d) if callable(col_fn) else col_fn
                    if col is not None:
                        self.set(x, y, col)

    def poly(self, pts, col_fn):
        ys = [p[1] for p in pts]
        xs = [p[0] for p in pts]
        y0, y1 = max(0, int(math.floor(min(ys)))), min(self.h - 1, int(math.ceil(max(ys))))
        x0, x1 = max(0, int(math.floor(min(xs)))), min(self.w - 1, int(math.ceil(max(xs))))
        n = len(pts)
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                inside = False
                px, py = x + 0.5, y + 0.5
                j = n - 1
                for i in range(n):
                    xi, yi = pts[i]
                    xj, yj = pts[j]
                    if ((yi > py) != (yj > py)) and (px < (xj - xi) * (py - yi) / (yj - yi + 1e-9) + xi):
                        inside = not inside
                    j = i
                if inside:
                    col = col_fn(x, y) if callable(col_fn) else col_fn
                    if col is not None:
                        self.set(x, y, col)

    def outline(self, col=INK):
        """Add a crisp 1px dark painterly outline around opaque silhouette pixels."""
        src = list(self.px)
        for y in range(self.h):
            for x in range(self.w):
                if src[y * self.w + x][3] > 0:
                    continue
                for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                    nx, ny = x + dx, y + dy
                    if 0 <= nx < self.w and 0 <= ny < self.h and src[ny * self.w + nx][3] >= 128:
                        self.px[y * self.w + x] = col
                        break
        return self

    def to_bytes(self):
        out = bytearray(self.w * self.h * 4)
        for i, (r, g, b, a) in enumerate(self.px):
            o = i * 4
            out[o], out[o + 1], out[o + 2], out[o + 3] = r, g, b, a
        return bytes(out)

    def save(self, path):
        write_png(path, self.w, self.h, self.to_bytes())


# ---- Isometric cube helper (for crafting station props) -----------------------------------------

def draw_iso_cube(c, top_fn, left_fn, right_fn, cy=16.5, rx=11.0, ry=5.6, h=11.5):
    """Draw a crisp 32x32 isometric voxel block icon."""
    top_pts = [(16, cy - h * 0.5 - ry), (16 + rx, cy - h * 0.5), (16, cy - h * 0.5 + ry), (16 - rx, cy - h * 0.5)]
    left_pts = [(16 - rx, cy - h * 0.5), (16, cy - h * 0.5 + ry), (16, cy + h * 0.5 + ry), (16 - rx, cy + h * 0.5)]
    right_pts = [(16, cy - h * 0.5 + ry), (16 + rx, cy - h * 0.5), (16 + rx, cy + h * 0.5), (16, cy + h * 0.5 + ry)]

    def eval_top(x, y):
        # Map screen (x, y) to top-face UV (u, v) in 0..1
        dx = (x - 16.0) / rx
        dy = (y - (cy - h * 0.5)) / ry
        u = clamp((dx + dy) * 0.5 + 0.5, 0.0, 0.999)
        v = clamp((dy - dx) * 0.5 + 0.5, 0.0, 0.999)
        return top_fn(u, v)

    def eval_left(x, y):
        u = clamp((x - (16.0 - rx)) / rx, 0.0, 0.999)
        y_top = (cy - h * 0.5) + u * ry
        v = clamp((y - y_top) / h, 0.0, 0.999)
        return left_fn(u, v)

    def eval_right(x, y):
        u = clamp((x - 16.0) / rx, 0.0, 0.999)
        y_top = (cy - h * 0.5 + ry) - u * ry
        v = clamp((y - y_top) / h, 0.0, 0.999)
        return right_fn(u, v)

    c.poly(left_pts, eval_left)
    c.poly(right_pts, eval_right)
    c.poly(top_pts, eval_top)


# ---- Ores & Minerals ----------------------------------------------------------------------------

def make_ore_chunk(ore_pal, seed=10, stone_pal=("#B6BAC2", "#888D98", "#5E6470")):
    """Chunky faceted fantasy rock studded with bright ore nuggets."""
    s_hi, s_mid, s_lo = [hex_rgb(k) for k in stone_pal]
    o_hi, o_mid, o_lo = [hex_rgb(k) for k in ore_pal]
    c = Canvas()
    rock = [(7, 11), (13, 6), (22, 7), (26, 13), (25, 22), (18, 26), (9, 25), (5, 19)]

    def rock_col(x, y):
        lit = (16 - x) * 0.03 + (14 - y) * 0.045 + (h2(x, y, seed) - 0.5) * 0.14
        if lit > 0.25:
            return mix(s_mid, s_hi, min(1.0, lit))
        if lit < -0.18:
            return mix(s_mid, s_lo, min(1.0, -lit))
        return s_mid

    c.poly(rock, rock_col)
    # Stone facet bevel lines
    for i in range(6):
        c.blend(10 + i, 12 + i // 2, s_lo, 0.5)
        c.blend(10 + i, 11 + i // 2, s_hi, 0.5)
    # Chunky ore nuggets embedded in rock
    nuggets = [(11, 12, 3.0, 2.5), (20, 11, 2.8, 2.4), (16, 19, 3.4, 2.6), (9, 20, 2.2, 2.0), (22, 18, 2.3, 2.0)]
    for (nx, ny, rx, ry) in nuggets:
        def n_col(x, y, ux, uy, d):
            if ux < -0.1 and uy < -0.1:
                return o_hi
            if ux > 0.3 or uy > 0.35:
                return o_lo
            return o_mid
        c.ellipse(nx, ny, rx, ry, n_col)
        c.set(int(nx - 1), int(ny - 1), mix(o_hi, (255, 255, 255, 255), 0.35))
    return c.outline()


def make_coal():
    """Faceted dark charcoal lump with glossy slate specular bevels."""
    return make_ore_chunk(["#6A6E7A", "#3D404A", "#1C1D24"], seed=14, stone_pal=("#545762", "#34363F", "#1B1C22"))


def make_clay():
    """Sculpted smooth terracotta-tan clay balls clustered together."""
    hi, mid, lo = hex_rgb("#D2BDA8"), hex_rgb("#AE9680"), hex_rgb("#7A6452")
    c = Canvas()
    blobs = [(11, 19, 6.2, 5.4), (20, 19, 6.0, 5.2), (16, 12, 6.5, 5.8)]
    for (cx, cy, rx, ry) in blobs:
        def bcol(x, y, ux, uy, d):
            lit = -(ux * 0.55 + uy * 0.65)
            if lit > 0.35:
                return mix(mid, hi, min(1.0, lit))
            if lit < -0.2:
                return mix(mid, lo, min(1.0, -lit))
            return mid
        c.ellipse(cx, cy, rx, ry, bcol)
        c.ellipse(cx - 2, cy - 2, 1.8, 1.2, mix(hi, (255, 255, 255, 255), 0.35))
    return c.outline()


# ---- Ingots -------------------------------------------------------------------------------------

def make_ingot(pal, runic=False):
    """Beveled angled metallic ingot bar with gleaming top face & crisp side facets."""
    spec, hi, mid, lo, dark = [hex_rgb(k) for k in pal]
    c = Canvas()
    # Isometric slanted metal bar (top, front-left, front-right)
    top = [(11, 9), (24, 12), (20, 19), (7, 16)]
    front = [(7, 16), (20, 19), (22, 24), (5, 20)]
    side = [(24, 12), (27, 18), (22, 24), (20, 19)]

    def t_col(x, y):
        t = clamp((x - 7) / 17.0, 0.0, 1.0)
        col = mix(hi, mid, t * 0.55)
        if abs((x - y) - 2) <= 2:
            col = mix(col, spec, 0.72)
        return col

    c.poly(front, lambda x, y: mix(mid, lo, clamp((y - 16) / 8.0, 0.0, 1.0)))
    c.poly(side, lambda x, y: mix(lo, dark, clamp((y - 12) / 12.0, 0.0, 1.0)))
    c.poly(top, t_col)
    # Crisp bright upper rim bevel
    for i in range(13):
        c.set(11 + i, 9 + int(i * 3 / 13), spec)
        c.set(7 + i, 16 + int(i * 3 / 13), hi)
    if runic:
        # Faint glowing purple rune etched into Gravesteel ingot
        for (rx, ry) in [(13, 13), (14, 13), (15, 14), (16, 14), (17, 15), (15, 12), (15, 15)]:
            c.set(rx, ry, hex_rgb("#C99CFF"))
    return c.outline()


# ---- Logs, Planks, Hide, Leather, Linen, Nature -------------------------------------------------

def make_log_item(bark_pal, ring_pal):
    """Angled timber log showing bark ridges along body and concentric wood rings on end."""
    b_hi, b_mid, b_lo = [hex_rgb(k) for k in bark_pal]
    r_hi, r_mid, r_lo = [hex_rgb(k) for k in ring_pal]
    c = Canvas()
    # Cylinder body running from top-right (22,10) to bottom-left (10,20)
    body = [(16, 6), (26, 12), (16, 25), (6, 19)]

    def bark_col(x, y):
        u = (x + y) * 0.45
        ridge = math.sin(u) * 0.5 + 0.5
        base = mix(b_lo, b_hi, ridge)
        if y > 18:
            base = mix(base, b_lo, 0.35)
        return base

    c.poly(body, bark_col)
    # Cut log end ellipse at bottom-left
    def end_col(x, y, ux, uy, d):
        r = math.sqrt(d)
        if r > 0.78:
            return b_lo
        return r_hi if int(r * 5) % 2 == 0 else r_lo

    c.ellipse(11, 21, 5.4, 4.4, end_col)
    return c.outline()


def make_planks_item(pal):
    """Neatly stacked beveled timber planks."""
    hi, mid, lo, end = [hex_rgb(k) for k in pal]
    c = Canvas()
    # Lower plank + upper offset plank
    for (ox, oy) in [(0, 5), (2, -2)]:
        top = [(6 + ox, 13 + oy), (21 + ox, 9 + oy), (26 + ox, 13 + oy), (11 + ox, 17 + oy)]
        front = [(6 + ox, 13 + oy), (11 + ox, 17 + oy), (11 + ox, 21 + oy), (6 + ox, 17 + oy)]
        side = [(11 + ox, 17 + oy), (26 + ox, 13 + oy), (26 + ox, 17 + oy), (11 + ox, 21 + oy)]
        c.poly(front, end)
        c.poly(side, lambda x, y: mix(mid, lo, 0.45 + 0.2 * ((x + y) % 2)))
        c.poly(top, lambda x, y: mix(hi, mid, 0.35 if (x + y * 2) % 4 == 0 else 0.1))
    return c.outline()


def make_pelt(pal, wolf=False):
    """Stretched fantasy animal hide / thick wolf pelt."""
    hi, mid, lo, trim = [hex_rgb(k) for k in pal]
    c = Canvas()
    pts = [
        (7, 6), (12, 8), (16, 6), (20, 8), (25, 6),
        (24, 13), (26, 20), (24, 26), (19, 23), (16, 26),
        (13, 23), (8, 26), (6, 20), (8, 13),
    ]

    def pcol(x, y):
        dx = abs(x - 16.0) / 10.0
        v = 1.0 - 0.35 * dx - 0.12 * (y / 32.0)
        if wolf:
            # Soft pale belly/ruff stripes + fur tufts
            if dx > 0.65:
                return mix(mid, trim, 0.65)
            tuft = 0.08 if ((x // 2 + y // 3) % 2 == 0) else -0.06
            return mix(lo, hi, clamp(v + tuft, 0.1, 1.0))
        return mix(lo, hi, clamp(v + (h2(x, y, 31) - 0.5) * 0.14, 0.1, 1.0))

    c.poly(pts, pcol)
    # Central spine fur streak
    for y in range(9, 23):
        c.blend(15, y, lo, 0.45)
        c.blend(16, y, lo, 0.55)
    return c.outline()


def make_leather_roll(pal, cord="#E2BC5E"):
    """Curled cured leather roll tied with a neat cord."""
    hi, mid, lo = [hex_rgb(k) for k in pal]
    c_hi, c_lo = hex_rgb(cord), shade(hex_rgb(cord), 0.72)
    c = Canvas()
    # Rolled body diagonal
    body = [(10, 7), (24, 11), (20, 24), (6, 20)]
    c.poly(body, lambda x, y: mix(hi, lo, clamp(((x - 8) * 0.3 + (y - 7) * 0.8) / 18.0, 0.0, 1.0)))
    # Spiral curled end on top-left
    def spiral(x, y, ux, uy, d):
        r = math.sqrt(d)
        if r > 0.75:
            return lo
        return hi if int(r * 5) % 2 == 0 else lo
    c.ellipse(10, 19, 4.6, 4.0, spiral)
    # Cord strap wrapped cleanly across the rolled leather body (clipped to roll silhouette)
    for i in range(14):
        x, y = 10 + i, 12 + int(i * 0.28)
        for dy in range(3):
            if c.get(x, y + dy)[3] > 0:
                c.set(x, y + dy, c_hi if (i + dy) % 2 == 0 else c_lo)
    return c.outline()


def make_linen():
    """Folded bolt of creamy woven linen cloth tied with golden ribbon."""
    hi, mid, lo = hex_rgb("#FAF6EB"), hex_rgb("#E6DFCC"), hex_rgb("#BDB49E")
    rib_hi, rib_lo = hex_rgb("#F2CA58"), hex_rgb("#B58926")
    c = Canvas()
    top = [(6, 11), (20, 7), (27, 12), (13, 16)]
    front = [(6, 11), (13, 16), (13, 24), (6, 19)]
    side = [(13, 16), (27, 12), (27, 20), (13, 24)]
    c.poly(front, lambda x, y: mix(mid, lo, 0.35 if (x + y) % 2 == 0 else 0.15))
    c.poly(side, lambda x, y: mix(lo, mid, 0.45 if (x + y) % 2 == 0 else 0.15))
    c.poly(top, lambda x, y: hi if (x + y) % 2 == 0 else mid)
    # Folded fabric layer crease lines on front
    for dy in (3, 6):
        for i in range(7):
            c.set(6 + i, 11 + dy + int(i * 5 / 7), lo)
    # Golden ribbon band
    for i in range(14):
        x = 12 + i
        y = 9 + int(i * 0.28)
        c.set(x, y, rib_hi)
        c.set(x, y + 1, rib_lo)
    for y in range(14, 23):
        c.rect(19, y, 21, y + 1, rib_hi if y % 2 == 0 else rib_lo)
    return c.outline()


def make_flax():
    """Tied golden-green flax bundle topped with sky-blue flax blossoms."""
    s_hi, s_mid, s_lo = hex_rgb("#D2DF88"), hex_rgb("#9EB856"), hex_rgb("#688232")
    bl_hi, bl_lo = hex_rgb("#A8D8FF"), hex_rgb("#5A8EE0")
    c = Canvas()
    # Fanning stalks
    for dx in (-4, -2, 0, 2, 4):
        for y in range(8, 26):
            spread = (17 - y) / 10.0
            x = int(round(16 + dx * (0.35 + abs(spread) * 0.65)))
            col = s_hi if dx < 0 else (s_lo if dx > 1 else s_mid)
            c.set(x, y, col)
            c.set(x + 1, y, mix(col, s_lo, 0.3))
    # Pale blue flax blossoms at top tips
    for (bx, by) in [(10, 7), (14, 6), (18, 6), (22, 8), (16, 9)]:
        c.rect(bx - 1, by - 1, bx + 2, by + 2, bl_lo)
        c.set(bx, by, bl_hi)
        c.set(bx, by - 1, bl_hi)
    # Warm brown twine tie around waist
    c.rect(12, 17, 21, 20, hex_rgb("#B88446"))
    c.hline(12, 21, 19, hex_rgb("#7A5224"))
    return c.outline()


def make_wildflower():
    """Radiant golden-yellow wildflower bloom with lush emerald stem & leaves."""
    g_hi, g_mid, g_lo = hex_rgb("#78BA3E"), hex_rgb("#4C8A28"), hex_rgb("#2E5C18")
    p_hi, p_mid, p_lo = hex_rgb("#FFF078"), hex_rgb("#E8C438"), hex_rgb("#B8881C")
    c = Canvas()
    # Curved stem & twin leaves
    for y in range(15, 27):
        x = 16 + int(math.sin((y - 15) * 0.3) * 1.5)
        c.set(x, y, g_mid)
        c.set(x + 1, y, g_lo)
    c.ellipse(11, 21, 4.2, 2.2, lambda x, y, ux, uy, d: g_hi if uy < 0 else g_mid)
    c.ellipse(21, 20, 4.0, 2.2, lambda x, y, ux, uy, d: g_hi if uy < 0 else g_lo)
    # Flower petals around warm orange center
    for ang in range(0, 360, 45):
        rad = math.radians(ang)
        px = 16 + math.cos(rad) * 5.2
        py = 11.5 + math.sin(rad) * 4.8
        c.ellipse(px, py, 2.8, 2.6, lambda x, y, ux, uy, d: p_hi if uy < 0 else (p_mid if ux < 0.3 else p_lo))
    c.ellipse(16, 11.5, 3.0, 3.0, lambda x, y, ux, uy, d: hex_rgb("#FFAE38") if uy < 0 else hex_rgb("#C45E18"))
    return c.outline()


# ---- Gems & Relics ------------------------------------------------------------------------------

def make_gem(pal, shape="oval"):
    """Cut faceted fantasy gemstone (Ruby, Sapphire) with brilliant specular glints."""
    spec, hi, mid, lo, deep = [hex_rgb(k) for k in pal]
    c = Canvas()
    if shape == "ruby":
        pts = [(16, 5), (25, 11), (25, 21), (16, 27), (7, 21), (7, 11)]
    else:
        pts = [(16, 5), (24, 13), (24, 20), (16, 27), (8, 20), (8, 13)]

    def gcol(x, y):
        dx, dy = (x - 16.0) / 9.0, (y - 16.0) / 11.0
        if abs(dx) < 0.42 and abs(dy) < 0.42:
            return hi if (dx + dy < 0.1) else mid
        if dy < -0.2 and dx < 0.2:
            return hi
        if dx < 0 and dy >= -0.2:
            return mid
        if dx >= 0 and dy < 0.2:
            return lo
        return deep

    c.poly(pts, gcol)
    # Inner table bevel & bright white star sparkle
    c.hline(12, 20, 11, spec)
    c.vline(12, 11, 20, hi)
    c.rect(11, 10, 14, 13, spec)
    c.set(10, 11, spec)
    c.set(12, 9, spec)
    return c.outline()


def make_amethyst_shard():
    """Radiant clustered violet amethyst crystal shards."""
    core, hi, mid, lo, deep = hex_rgb("#F8E2FF"), hex_rgb("#D294FF"), hex_rgb("#9B5DE5"), hex_rgb("#6830B0"), hex_rgb("#3C166E")
    c = Canvas()
    shards = [
        [(6, 15), (9, 10), (13, 16), (12, 25), (7, 24)],
        [(19, 13), (23, 9), (26, 15), (24, 24), (19, 25)],
        [(12, 12), (16, 5), (20, 12), (19, 26), (13, 26)],
    ]
    for s in shards:
        cx = sum(p[0] for p in s) / len(s)
        c.poly(s, lambda x, y, cx=cx: hi if x < cx - 1 else (mid if x < cx + 1 else lo))
    # Bright specular facet ridges
    for y in range(6, 20):
        c.set(15, y, core if y < 12 else hi)
    c.set(9, 12, core)
    c.set(22, 11, core)
    return c.outline()


def make_bone_dust():
    """Small glass/parchment pouch overflowing with glowing ivory bone dust & tiny bone bits."""
    hi, mid, lo = hex_rgb("#F6F2E4"), hex_rgb("#D8D0B8"), hex_rgb("#A2967C")
    bag_hi, bag_lo = hex_rgb("#9E7854"), hex_rgb("#684B32")
    c = Canvas()
    # Mound of pale bone dust inside open leather bowl/pouch
    c.ellipse(16, 19, 9.2, 7.2, lambda x, y, ux, uy, d: bag_hi if ux < 0.2 else bag_lo)
    c.ellipse(16, 14, 7.6, 5.2, lambda x, y, ux, uy, d: hi if uy < -0.1 else (mid if ux < 0.3 else lo))
    # Tiny sparkling bone dust motes rising above
    for (x, y) in [(11, 8), (15, 6), (20, 8), (18, 10), (13, 11)]:
        c.set(x, y, hi)
    # Cord rim around pouch
    c.hline(8, 24, 17, hex_rgb("#4A321E"))
    c.hline(9, 23, 18, hex_rgb("#D8B464"))
    return c.outline()


def make_warden_core():
    """Legendary radiant purple-lavender Warden's Core orb cradled in dark gravesteel filigree."""
    c = Canvas()
    core, hi, mid, lo = hex_rgb("#FFFFFF"), hex_rgb("#E2C6FF"), hex_rgb("#9A6CFF"), hex_rgb("#5428A8")
    metal_hi, metal_lo = hex_rgb("#96A0B2"), hex_rgb("#484E5C")
    # Outer dark gravesteel prongs
    for pts in [
        [(16, 4), (19, 9), (16, 11), (13, 9)],
        [(16, 28), (19, 23), (16, 21), (13, 23)],
        [(4, 16), (9, 13), (11, 16), (9, 19)],
        [(28, 16), (23, 13), (21, 16), (23, 19)],
    ]:
        c.poly(pts, lambda x, y: metal_hi if (x + y < 32) else metal_lo)
    # Radiant spectral orb
    def orb(x, y, ux, uy, d):
        r = math.sqrt(d)
        if r < 0.34:
            return core
        if r < 0.62:
            return hi
        if r < 0.86:
            return mid
        return lo
    c.ellipse(16, 16, 8.2, 8.2, orb)
    # Specular glow star
    c.hline(12, 20, 15, core)
    c.vline(15, 11, 19, core)
    return c.outline()


# ---- Enchanting Runes (6 unique glowing glyphs!) ------------------------------------------------

def make_rune(glow_hex, symbol="swift"):
    """Carved dark slate runestone pulsing with a distinct luminous arcane glyph."""
    glow = hex_rgb(glow_hex)
    core = mix(glow, (255, 255, 255, 255), 0.65)
    halo = mix(glow, hex_rgb("#2C2A38"), 0.55)
    s_hi, s_mid, s_lo = hex_rgb("#747888"), hex_rgb("#4E5260"), hex_rgb("#323542")
    c = Canvas()
    stone = [(11, 5), (21, 5), (25, 10), (24, 24), (19, 27), (13, 27), (8, 24), (7, 10)]

    def scol(x, y):
        if y <= 7 or x <= 9:
            return s_hi
        if y >= 24 or x >= 22:
            return s_lo
        return shade(s_mid, 0.94 + 0.12 * h2(x, y, 77))

    c.poly(stone, scol)
    # Distinct symbol pixel lists
    glyphs = {
        "swift": [(16, 9), (15, 10), (17, 10), (14, 11), (18, 11), (13, 12), (19, 12),
                  (16, 14), (15, 15), (17, 15), (14, 16), (18, 16), (13, 17), (19, 17),
                  (16, 19), (15, 20), (17, 20), (14, 21), (18, 21)],
        "glowing": [(16, 9), (16, 10), (16, 11), (16, 21), (16, 22), (16, 23),
                    (10, 16), (11, 16), (12, 16), (20, 16), (21, 16), (22, 16),
                    (12, 12), (13, 13), (19, 13), (20, 12), (12, 20), (13, 19), (19, 19), (20, 20),
                    (15, 15), (16, 15), (17, 15), (15, 16), (16, 16), (17, 16), (15, 17), (16, 17), (17, 17)],
        "prospector": [(16, 9), (15, 10), (17, 10), (14, 11), (18, 11), (13, 12), (19, 12),
                       (14, 13), (18, 13), (15, 14), (17, 14), (16, 15),
                       (16, 16), (16, 17), (16, 18), (16, 19), (16, 20), (16, 21), (16, 22),
                       (12, 11), (20, 11)],
        "steady": [(12, 10), (13, 10), (14, 10), (15, 10), (16, 10), (17, 10), (18, 10), (19, 10), (20, 10),
                   (12, 11), (20, 11), (12, 12), (20, 12), (12, 13), (20, 13), (12, 14), (20, 14),
                   (12, 15), (20, 15), (13, 16), (19, 16), (13, 17), (19, 17), (14, 18), (18, 18),
                   (14, 19), (18, 19), (15, 20), (17, 20), (16, 21), (16, 13), (16, 14), (16, 15), (16, 16)],
        "lifedrinker": [(16, 9), (15, 10), (16, 10), (17, 10), (14, 11), (18, 11), (13, 12), (19, 12),
                        (12, 14), (20, 14), (12, 15), (20, 15), (12, 16), (20, 16), (12, 17), (20, 17),
                        (13, 18), (19, 18), (13, 19), (19, 19), (14, 20), (18, 20), (15, 21), (16, 21), (17, 21),
                        (15, 14), (16, 15), (17, 16), (16, 17)],
        "woodsman": [(16, 9), (15, 10), (17, 10), (14, 11), (18, 11), (13, 12), (19, 12),
                     (13, 13), (16, 13), (19, 13), (13, 14), (16, 14), (19, 14),
                     (14, 15), (16, 15), (18, 15), (15, 16), (16, 16), (17, 16),
                     (16, 17), (16, 18), (16, 19), (16, 20), (16, 21), (16, 22)],
    }
    pts = glyphs[symbol]
    # Soft glow halo around rune strokes
    for (x, y) in pts:
        for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            c.blend(x + dx, y + dy, halo, 0.7)
    for (x, y) in pts:
        c.set(x, y, glow)
    for idx, (x, y) in enumerate(pts):
        if idx % 3 == 0:
            c.set(x, y, core)
    return c.outline()


# ---- Placeable Utility Props --------------------------------------------------------------------

def make_workbench_icon():
    c = Canvas()
    hi, mid, lo, trim = hex_rgb("#DBAF70"), hex_rgb("#B27E44"), hex_rgb("#7C5328"), hex_rgb("#54361A")

    def top(u, v):
        if u < 0.12 or u > 0.88 or v < 0.12 or v > 0.88:
            return trim
        if abs((u * 3) % 1.0) < 0.12 or abs((v * 3) % 1.0) < 0.12:
            return lo
        return hi

    def side(u, v, dark=False):
        base = lo if dark else mid
        if v < 0.22:
            return hi if not dark else mid
        if u < 0.14 or u > 0.86:
            return trim
        if 0.35 < u < 0.65 and 0.35 < v < 0.72:
            return hex_rgb("#C4CCD6") if not dark else hex_rgb("#8C94A0")
        return base

    draw_iso_cube(c, top, lambda u, v: side(u, v, False), lambda u, v: side(u, v, True))
    return c.outline()


def make_forge_icon():
    c = Canvas()
    s_hi, s_mid, s_lo = hex_rgb("#969AA4"), hex_rgb("#686C78"), hex_rgb("#424650")

    def top(u, v):
        if 0.25 < u < 0.75 and 0.25 < v < 0.75:
            d = math.hypot(u - 0.5, v - 0.5)
            return hex_rgb("#FFE46B") if d < 0.14 else hex_rgb("#F27820")
        return s_hi if (int(u * 4) + int(v * 4)) % 2 == 0 else s_mid

    def front(u, v):
        if 0.20 < u < 0.80 and 0.28 < v < 0.88:
            if v > 0.65:
                return hex_rgb("#FFE46B")
            if v > 0.45:
                return hex_rgb("#FF8A28")
            return hex_rgb("#342224")
        return s_mid if int(v * 4) % 2 == 0 else s_lo

    def side(u, v):
        return s_lo if (int(u * 3) + int(v * 4)) % 2 == 0 else shade(s_lo, 0.82)

    draw_iso_cube(c, top, front, side)
    return c.outline()


def make_runeforge_icon():
    c = Canvas()
    s_hi, s_mid, s_lo = hex_rgb("#74728C"), hex_rgb("#48465E"), hex_rgb("#2A283A")
    glow, core, cyan = hex_rgb("#A66BFF"), hex_rgb("#EED6FF"), hex_rgb("#7AE8FF")

    def top(u, v):
        d = math.hypot(u - 0.5, v - 0.5)
        if d < 0.16:
            return core
        if 0.26 < d < 0.38:
            return glow
        if u < 0.10 or u > 0.90 or v < 0.10 or v > 0.90:
            return s_hi
        return s_mid

    def side(u, v, dark=False):
        d = abs(u - 0.5) + abs(v - 0.5)
        if d < 0.12:
            return cyan if not dark else core
        if 0.22 < d < 0.34:
            return glow
        if u < 0.12 or u > 0.88 or v < 0.12 or v > 0.88:
            return s_mid if not dark else s_lo
        return s_lo

    draw_iso_cube(c, top, lambda u, v: side(u, v, False), lambda u, v: side(u, v, True))
    return c.outline()


def make_campfire_icon():
    """Crossed wooden logs, stone fire-ring & vibrant blazing flames."""
    c = Canvas()
    # Stone fire-ring base
    for (sx, sy) in [(8, 22), (12, 24), (16, 25), (20, 24), (24, 22)]:
        c.ellipse(sx, sy, 2.4, 1.8, lambda x, y, ux, uy, d: hex_rgb("#9EA2AC") if uy < 0 else hex_rgb("#5A5E68"))
    # Crossed timber logs
    c.poly([(7, 20), (23, 16), (25, 19), (9, 23)], hex_rgb("#8C5D32"))
    c.poly([(9, 16), (25, 20), (23, 23), (7, 19)], hex_rgb("#6B4220"))
    # Layered flickering flames
    c.poly([(10, 19), (12, 11), (16, 6), (20, 11), (22, 19), (16, 22)], hex_rgb("#E8521A"))
    c.poly([(12, 19), (14, 12), (16, 9), (19, 13), (20, 19), (16, 21)], hex_rgb("#FF9C2A"))
    c.poly([(14, 19), (16, 13), (18, 19), (16, 20)], hex_rgb("#FFF082"))
    # Rising sparks
    c.set(13, 6, hex_rgb("#FFE270"))
    c.set(20, 8, hex_rgb("#FF9C2A"))
    return c.outline()


def make_lantern_icon():
    """Wrought-iron fantasy lantern glowing warmly with golden candlelight."""
    iron_hi, iron_mid, iron_lo = hex_rgb("#888E9C"), hex_rgb("#545864"), hex_rgb("#30333C")
    c = Canvas()
    # Top hanging ring & cap
    c.ellipse(16, 6.5, 3.2, 2.6, lambda x, y, ux, uy, d: iron_hi if d > 0.35 else None)
    c.poly([(11, 10), (21, 10), (23, 13), (9, 13)], lambda x, y: iron_hi if y <= 11 else iron_mid)
    # Warm glowing glass chamber
    for y in range(13, 24):
        for x in range(10, 22):
            d = math.hypot((x - 15.5) / 5.5, (y - 18.5) / 5.5)
            if d < 0.38:
                col = hex_rgb("#FFFDE0")
            elif d < 0.72:
                col = hex_rgb("#FFE278")
            else:
                col = hex_rgb("#F29E38")
            c.set(x, y, col)
    # Iron corner struts & sturdy base
    for x in (10, 15, 21):
        c.vline(x, 13, 24, iron_lo if x != 15 else iron_mid)
    c.rect(9, 23, 23, 27, iron_mid)
    c.hline(9, 23, 23, iron_hi)
    c.hline(9, 23, 26, iron_lo)
    return c.outline()


def make_lining_icon():
    """Quilted armor lining cloth (high-value neutral white -> tints cleanly with material!)."""
    c = Canvas()
    pts = [(9, 7), (13, 7), (16, 10), (19, 7), (23, 7), (26, 12), (24, 25), (8, 25), (6, 12)]

    def lcol(x, y):
        d1 = (x + y) % 6
        d2 = (x - y) % 6
        if d1 == 0 or d2 == 0:
            return hex_rgb("#B2B2BC")
        if d1 == 1 or d2 == 1:
            return hex_rgb("#FFFFFF")
        return hex_rgb("#E4E4EC")

    c.poly(pts, lcol)
    return c.outline()


def generate_item_textures():
    return {
        # Ores & Minerals
        "copper_ore": make_ore_chunk(["#FFB266", "#D47A36", "#8E4A1A"], seed=10),
        "iron_ore": make_ore_chunk(["#F4F7FA", "#C4CAD4", "#848A96"], seed=11),
        "coal": make_coal(),
        "clay": make_clay(),

        # Logs & Raw Nature
        "oak_log": make_log_item(["#946840", "#6E4A2A", "#482F1A"], ["#DFB67E", "#BE9058", "#8C6336"]),
        "pine_log": make_log_item(["#765640", "#563D2C", "#38261A"], ["#E4C292", "#C49C6A", "#8E6C42"]),
        "hide": make_pelt(["#BD9672", "#966F4E", "#6E4E34", "#D8B692"], wolf=False),
        "flax": make_flax(),
        "wildflower": make_wildflower(),

        # Gems & Shards
        "ruby": make_gem(["#FFD6DC", "#F55260", "#D2333F", "#961B28", "#5E0E18"], shape="ruby"),
        "sapphire": make_gem(["#D6F0FF", "#589BFF", "#2F5FD0", "#1E3E98", "#122460"], shape="oval"),
        "amethyst_shard": make_amethyst_shard(),

        # Ingots & Refined Metals
        "copper_ingot": make_ingot(["#FFE0B0", "#E89854", "#C87533", "#94501E", "#603010"]),
        "iron_ingot": make_ingot(["#FFFFFF", "#CFD4DC", "#A9ADB3", "#7A7E86", "#50545C"]),
        "steel_ingot": make_ingot(["#FFFFFF", "#EDF2F8", "#CFD8E4", "#98A4B4", "#646E7C"]),
        "grave_iron_ingot": make_ingot(["#B8C4D8", "#8694AA", "#637086", "#424B5E", "#282E3C"], runic=True),

        # Dungeon Relics & Monster Drops
        "bone_dust": make_bone_dust(),
        "warden_core": make_warden_core(),
        "wolf_pelt": make_pelt(["#A6AAB4", "#7B7F86", "#50545C", "#D4D6DC"], wolf=True),
        "wolf_leather": make_leather_roll(["#807C76", "#5E5A55", "#3C3936"], cord="#C8A868"),

        # Refined Wood, Leather & Cloth
        "planks": make_planks_item(["#D8A86A", "#B27E44", "#865A2C", "#684420"]),
        "pine_planks": make_planks_item(["#E8C68E", "#C9A46B", "#9E7A48", "#7A5B32"]),
        "leather": make_leather_roll(["#A66E44", "#7A4E2D", "#52321A"], cord="#E8C668"),
        "linen": make_linen(),

        # Enchanting Runes
        "rune_swift": make_rune("#7FE0C8", "swift"),
        "rune_glowing": make_rune("#9FD3FF", "glowing"),
        "rune_prospector": make_rune("#E8C050", "prospector"),
        "rune_steady": make_rune("#D8DCE6", "steady"),
        "rune_lifedrinker": make_rune("#E03A64", "lifedrinker"),
        "rune_woodsman": make_rune("#68C852", "woodsman"),

        # Placeable Utility Props
        "workbench": make_workbench_icon(),
        "forge": make_forge_icon(),
        "runeforge": make_runeforge_icon(),
        "campfire_kit": make_campfire_icon(),
        "lantern_kit": make_lantern_icon(),

        # Non-3D Gear Part (tinted by material color at runtime)
        "part_lining": make_lining_icon(),
    }


def save_contact_sheet(path, items, scale=4, cols=6, pad=8, bg="#1E2028"):
    tile_w = items[0][1].w * scale
    tile_h = items[0][1].h * scale
    rows = (len(items) + cols - 1) // cols
    W = cols * (tile_w + pad) + pad
    H = rows * (tile_h + pad) + pad
    sheet = Canvas(W, H, hex_rgb(bg))
    for idx, (name, cv) in enumerate(items):
        r, c = divmod(idx, cols)
        ox = pad + c * (tile_w + pad)
        oy = pad + r * (tile_h + pad)
        # Subtle RPG slot tile background behind each icon
        sheet.rect(ox, oy, ox + tile_w, oy + tile_h, hex_rgb("#2B2624"))
        sheet.hline(ox, ox + tile_w, oy, hex_rgb("#483F38"))
        sheet.hline(ox, ox + tile_w, oy + tile_h - 1, hex_rgb("#181412"))
        sheet.vline(ox, oy, oy + tile_h, hex_rgb("#483F38"))
        sheet.vline(ox + tile_w - 1, oy, oy + tile_h, hex_rgb("#181412"))
        for py in range(tile_h):
            for px in range(tile_w):
                col = cv.get(px // scale, py // scale)
                if col[3] > 0:
                    cur = sheet.get(ox + px, oy + py)
                    sheet.set(ox + px, oy + py, mix(cur, (col[0], col[1], col[2], 255), col[3] / 255.0))
    sheet.save(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--preview-dir", default="", help="Optional directory to save enlarged contact sheet.")
    args = ap.parse_args()

    items = generate_item_textures()
    for iid, cv in sorted(items.items()):
        cv.save(os.path.join(ITEMS_DIR, iid + ".png"))
    print(f"Wrote {len(items)} item textures (32x32) to {ITEMS_DIR}")

    if args.preview_dir:
        os.makedirs(args.preview_dir, exist_ok=True)
        save_contact_sheet(os.path.join(args.preview_dir, "sheet_items.png"), sorted(items.items()), scale=4, cols=6)
        print(f"Wrote contact sheet to {os.path.join(args.preview_dir, 'sheet_items.png')}")


if __name__ == "__main__":
    main()
