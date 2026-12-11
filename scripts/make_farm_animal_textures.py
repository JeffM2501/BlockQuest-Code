"""Generate painterly 32x32 base & modular runtime-layer textures for cows, sheep, and horses.

Writes:
  * Base fallback textures -> assets/textures/models/creatures/{cow,sheep,horse}_*.png
  * Modular runtime variation layers -> assets/textures/models/layers/{cow,sheep,horse}/*.png
  * Optional visual preview contact sheet of composited cow, sheep & horse breed variations (--preview PATH).

Pure Python standard library (zero external dependencies), deterministic output.
Run from workspace root:
  python code/scripts/make_farm_animal_textures.py [--preview PATH]
"""

import argparse
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(CODE)
CREATURES_DIR = os.path.join(WORKSPACE, "assets", "textures", "models", "creatures")
LAYERS_DIR = os.path.join(WORKSPACE, "assets", "textures", "models", "layers")


def clamp(v, lo=0, hi=255):
    return lo if v < lo else (hi if v > hi else v)


def gray(v, a=255):
    g = clamp(int(round(v)))
    return (g, g, g, clamp(int(round(a))))


def hex_rgb(s):
    s = s.lstrip("#")
    if len(s) == 6:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), 255)
    return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), int(s[6:8], 16))


def mix(c1, c2, t):
    inv = 1.0 - t
    return (
        clamp(int(c1[0] * inv + c2[0] * t + 0.5)),
        clamp(int(c1[1] * inv + c2[1] * t + 0.5)),
        clamp(int(c1[2] * inv + c2[2] * t + 0.5)),
        clamp(int(c1[3] * inv + c2[3] * t + 0.5)),
    )


def h2(x, y, seed=0):
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0


def smooth_noise(x, y, period, seed=0):
    fx, fy = x / period, y / period
    ix, iy = int(math.floor(fx)), int(math.floor(fy))
    tx, ty = fx - ix, fy - iy
    tx = tx * tx * (3.0 - 2.0 * tx)
    ty = ty * ty * (3.0 - 2.0 * ty)
    c00 = h2(ix, iy, seed)
    c10 = h2(ix + 1, iy, seed)
    c01 = h2(ix, iy + 1, seed)
    c11 = h2(ix + 1, iy + 1, seed)
    return (c00 + (c10 - c00) * tx) * (1.0 - ty) + (c01 + (c11 - c01) * tx) * ty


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


class Canvas:
    def __init__(self, w=32, h=32, fill=(0, 0, 0, 0)):
        self.w = w
        self.h = h
        self.px = [fill] * (w * h)

    def set(self, x, y, col):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y * self.w + x] = col

    def get(self, x, y):
        if 0 <= x < self.w and 0 <= y < self.h:
            return self.px[y * self.w + x]
        return (0, 0, 0, 0)

    def over(self, x, y, col, alpha=1.0):
        if not (0 <= x < self.w and 0 <= y < self.h) or alpha <= 0.0:
            return
        sa = (col[3] / 255.0) * min(1.0, alpha)
        if sa <= 0.0:
            return
        dr, dg, db, da_b = self.px[y * self.w + x]
        da = da_b / 255.0
        oa = sa + da * (1.0 - sa)
        if oa <= 1e-6:
            return
        inv = 1.0 / oa
        self.px[y * self.w + x] = (
            clamp(int((col[0] * sa + dr * da * (1.0 - sa)) * inv + 0.5)),
            clamp(int((col[1] * sa + dg * da * (1.0 - sa)) * inv + 0.5)),
            clamp(int((col[2] * sa + db * da * (1.0 - sa)) * inv + 0.5)),
            clamp(int(oa * 255.0 + 0.5)),
        )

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

    def ellipse(self, cx, cy, rx, ry, col, soft=0.35):
        for y in range(max(0, int(cy - ry - 2)), min(self.h, int(cy + ry + 3))):
            for x in range(max(0, int(cx - rx - 2)), min(self.w, int(cx + rx + 3))):
                d = math.hypot((x + 0.5 - cx) / max(0.5, rx), (y + 0.5 - cy) / max(0.5, ry))
                if d < 1.0:
                    a = 1.0 if d < 1.0 - soft else (1.0 - d) / max(1e-4, soft)
                    self.over(x, y, col, a)

    def to_bytes(self):
        out = bytearray(self.w * self.h * 4)
        for i, (r, g, b, a) in enumerate(self.px):
            o = i * 4
            out[o:o + 4] = bytes((r, g, b, a))
        return bytes(out)

    def save_path(self, path):
        write_png(path, self.w, self.h, self.to_bytes())


# =================================================================================================
# 1. COW TEXTURES & MODULAR LAYERS
# =================================================================================================

def make_cow_hide_base(face="body"):
    """Neutral painterly short-hair cowhide shading map (bright grayscale -> tinted by skinColor)."""
    c = Canvas(32, 32, (240, 238, 234, 255))
    for y in range(32):
        for x in range(32):
            # Directional short coat brushstrokes + soft belly/edge shading
            fur = smooth_noise(x * 0.7, y * 1.4, 3.5, 11) * 0.55 + smooth_noise(x, y, 6.0, 13) * 0.45
            shade = 0.96 - 0.14 * (y / 31.0) if face in ("body", "side", "front") else 0.98
            if face == "top":
                shade = 1.0 - 0.12 * abs(x - 15.5) / 16.0
            v = clamp(int(round(252 * (shade + (fur - 0.5) * 0.14))))
            c.set(x, y, (v, clamp(int(v * 0.99)), clamp(int(v * 0.975)), 255))
    if face == "front":
        # Subtle forehead whorl & cheek contours
        c.ellipse(16, 10, 6, 4, (255, 254, 250, 75), soft=0.7)
        c.ellipse(7, 22, 4, 4, (205, 198, 192, 65), soft=0.7)
        c.ellipse(25, 22, 4, 4, (205, 198, 192, 65), soft=0.7)
    return c


def make_cow_snout(variant="pink"):
    """Warm painterly cow muzzle with curved dark nostrils & gentle lower lip."""
    if variant == "dark":
        hi, mid, lo, nos = hex_rgb("#7A6A64"), hex_rgb("#5A4C48"), hex_rgb("#3E3432"), hex_rgb("#221C1B")
    elif variant == "cream":
        hi, mid, lo, nos = hex_rgb("#F4DFD4"), hex_rgb("#DFC0B2"), hex_rgb("#BA9688"), hex_rgb("#5A3E36")
    else:
        hi, mid, lo, nos = hex_rgb("#F2BFB8"), hex_rgb("#DE9B93"), hex_rgb("#B87670"), hex_rgb("#4A2B2A")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 14.0) / 18.0
            n = smooth_noise(x, y, 5.0, 21)
            t = 0.55 - 0.25 * dx * dx - 0.30 * max(0.0, dy) + (n - 0.5) * 0.14
            col = mix(lo, hi, max(0.0, min(1.0, t)))
            c.set(x, y, col)
    # Soft curved nostrils
    c.ellipse(9.5, 14.0, 3.4, 4.2, nos, soft=0.30)
    c.ellipse(22.5, 14.0, 3.4, 4.2, nos, soft=0.30)
    c.ellipse(8.8, 12.6, 1.2, 1.4, hi, soft=0.5)
    c.ellipse(21.8, 12.6, 1.2, 1.4, hi, soft=0.5)
    # Gentle lip crease along bottom
    c.hline(8, 24, 24, mix(lo, nos, 0.55))
    c.hline(10, 22, 25, hi)
    return c


def make_cow_spots(pattern, face="body"):
    """Organic painterly cowhide spot/belt markings (bright grayscale -> tinted by accentColor!)."""
    c = Canvas()
    if pattern == "holstein":
        blobs = {
            "body_r": [(7, 10, 8.5, 7.5), (22, 19, 9.5, 8.5), (14, 26, 6.0, 5.0)],
            "body_l": [(24, 9, 8.5, 7.5), (10, 20, 9.0, 8.0), (20, 27, 6.5, 5.0)],
            "body_top": [(10, 9, 8.0, 8.5), (23, 21, 8.5, 8.0)],
            "head_front": [(8, 7, 7.5, 8.5), (25, 12, 6.0, 7.0)],
            "head_side": [(10, 12, 7.5, 8.5), (24, 22, 6.0, 6.0)],
        }.get(face, [])
        for (bx, by, rx, ry) in blobs:
            for y in range(32):
                for x in range(32):
                    w = (smooth_noise(x, y, 4.5, 37) - 0.5) * 0.42
                    d = math.hypot((x + 0.5 - bx) / rx, (y + 0.5 - by) / ry) + w
                    if d < 1.0:
                        a = 255 if d < 0.80 else clamp(int(255 * (1.0 - d) / 0.20))
                        g = clamp(220 + int((smooth_noise(x, y, 4.0, 41) - 0.5) * 36) - int(y * 0.9))
                        c.over(x, y, gray(g, a))
    elif pattern == "spots_small":
        blobs = {
            "body_r": [(6, 8, 5.0, 4.5), (18, 12, 5.5, 4.8), (27, 21, 5.2, 5.0), (11, 23, 4.8, 4.2)],
            "body_l": [(25, 8, 5.0, 4.5), (14, 13, 5.5, 4.8), (6, 21, 5.2, 5.0), (21, 24, 4.8, 4.2)],
            "body_top": [(9, 11, 5.5, 5.0), (22, 10, 4.8, 4.8), (16, 23, 6.0, 5.0)],
            "head_front": [(23, 8, 5.5, 6.5)],
            "head_side": [(18, 10, 5.5, 5.5)],
        }.get(face, [])
        for (bx, by, rx, ry) in blobs:
            for y in range(32):
                for x in range(32):
                    w = (smooth_noise(x, y, 4.0, 51) - 0.5) * 0.35
                    d = math.hypot((x + 0.5 - bx) / rx, (y + 0.5 - by) / ry) + w
                    if d < 1.0:
                        a = 255 if d < 0.80 else clamp(int(255 * (1.0 - d) / 0.20))
                        c.over(x, y, gray(218 - y * 0.8, a))
    elif pattern == "belted":
        # Classic Belted Galloway broad band around midsection + white blaze on forehead!
        if face in ("body_r", "body_l", "body_top"):
            for y in range(32):
                for x in range(32):
                    w = (smooth_noise(x, y, 4.0, 61) - 0.5) * 3.0
                    in_band = (9.5 + w <= x <= 22.5 + w) if face != "body_top" else (9.5 + w <= y <= 22.5 + w)
                    if in_band:
                        c.set(x, y, gray(232 - y * 0.7, 250))
        elif face == "head_front":
            c.ellipse(16, 11, 5.5, 7.5, gray(235, 240), soft=0.30)
    elif pattern == "hereford":
        # White face & belly markings over rich red/brown body
        if face == "head_front":
            c.ellipse(16, 16, 10.5, 13.0, gray(240, 245), soft=0.25)
        elif face in ("body_r", "body_l"):
            for y in range(21, 32):
                for x in range(32):
                    w = (smooth_noise(x, y, 4.5, 71) - 0.5) * 3.5
                    if y + w > 22.0:
                        c.set(x, y, gray(230 - (y - 21) * 2.0, 240))
    return c


def make_cow_eyes(style="gentle"):
    sclera, iris = Canvas(), Canvas()
    for side, x0 in enumerate((4, 23)):
        sclera.rect(x0, 12, x0 + 5, 18, (248, 246, 240, 255))
        sclera.hline(x0, x0 + 5, 12, (36, 28, 26, 255))
        ix = x0 + (1 if side == 0 else 0)
        sclera.rect(ix, 13, ix + 4, 18, (32, 24, 22, 255))
        iris.rect(ix + 1, 13, ix + 3, 17, gray(235, 255))
        sclera.set(ix + 1, 13, (255, 255, 255, 255))
        if style == "sleepy":
            sclera.hline(x0, x0 + 5, 13, (64, 52, 46, 210))
    return sclera, iris


def make_cow_bell_collar():
    """Leather farm collar with gleaming brass cowbell on neck_front / neck_side."""
    front = Canvas()
    side = Canvas()
    strap, rim = hex_rgb("#7A3E24"), hex_rgb("#4E2616")
    gold, gold_hi, gold_lo = hex_rgb("#E2B642"), hex_rgb("#FFF09A"), hex_rgb("#9E741C")
    for cv in (front, side):
        cv.rect(0, 16, 32, 22, strap)
        cv.hline(0, 32, 16, rim)
        cv.hline(0, 32, 21, rim)
    # Brass bell hanging at center of neck_front
    front.rect(12, 21, 20, 29, gold)
    front.rect(13, 22, 16, 28, gold_hi)
    front.hline(12, 20, 28, gold_lo)
    front.rect(15, 29, 17, 31, hex_rgb("#5A4216"))
    return front, side


def make_horn_or_hoof(kind="horn"):
    if kind == "horn":
        hi, mid, lo = hex_rgb("#F4ECD4"), hex_rgb("#D8CAA8"), hex_rgb("#9B8C6C")
    else:
        hi, mid, lo = hex_rgb("#5A4E44"), hex_rgb("#3C332C"), hex_rgb("#221C18")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            ring = math.sin(y * 0.85) * 0.5 + 0.5
            n = smooth_noise(x, y, 4.0, 91 if kind == "horn" else 92)
            t = 0.25 + 0.45 * ring + 0.30 * n - 0.25 * (x / 31.0)
            c.set(x, y, mix(lo, hi, max(0.0, min(1.0, t))))
    return c


# =================================================================================================
# 2. SHEEP TEXTURES & MODULAR LAYERS
# =================================================================================================

def make_sheep_wool_base(seed=110):
    """Fluffy curly painted wool shading map (bright grayscale -> tinted cleanly by ANY wool color!)."""
    c = Canvas(32, 32, (232, 228, 220, 255))
    # Layered soft curly fleece puffs
    for y in range(32):
        for x in range(32):
            n = smooth_noise(x, y, 5.0, seed)
            g = clamp(int(208 + n * 34 - y * 0.45))
            c.set(x, y, (g, g, clamp(int(g * 0.985)), 255))
    for i in range(42):
        cx = h2(i, 1, seed + 5) * 32.0
        cy = h2(i, 2, seed + 5) * 32.0
        r = 2.6 + h2(i, 3, seed + 5) * 2.4
        c.ellipse(cx + 0.9, cy + 1.0, r, r * 0.88, gray(172, 135), soft=0.55)
        c.ellipse(cx, cy, r, r * 0.85, gray(242, 175), soft=0.50)
        c.ellipse(cx - 0.7, cy - 0.7, r * 0.55, r * 0.48, gray(255, 165), soft=0.60)
    return c


def make_sheep_face_base():
    """Neutral woolly sheep face base (tinted by hairColor for charcoal Suffolk vs pale Merino faces!)."""
    c = Canvas(32, 32, (226, 222, 216, 255))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 16.0) / 16.0
            n = smooth_noise(x, y, 4.5, 121)
            v = 0.96 - 0.16 * dx * dx - 0.10 * max(0.0, dy) + (n - 0.5) * 0.10
            g = clamp(int(round(248 * v)))
            c.set(x, y, (g, clamp(int(g * 0.985)), clamp(int(g * 0.97)), 255))
    return c


def make_sheep_mouth_and_nose():
    """Sweet painted sheep Y-shaped pink-grey muzzle on head_front."""
    c = Canvas()
    pink, lo, dark = hex_rgb("#D8A6A2"), hex_rgb("#9E7470"), hex_rgb("#3C2E2C")
    c.ellipse(16, 21, 7.5, 5.2, pink, soft=0.35)
    c.ellipse(13, 19.5, 1.8, 1.5, dark, soft=0.30)
    c.ellipse(19, 19.5, 1.8, 1.5, dark, soft=0.30)
    c.vline(15, 21, 25, dark)
    c.vline(16, 21, 25, dark)
    c.hline(12, 20, 25, lo)
    return c


def make_sheep_side_eye():
    """Soft expressive sheep eye on head_side_l/r (replaces the old 1cm eye box!)."""
    sclera, iris = Canvas(), Canvas()
    # Positioned toward front half of head side
    sclera.rect(10, 10, 17, 16, (246, 240, 220, 255))
    sclera.hline(10, 17, 10, (34, 28, 24, 255))
    iris.rect(11, 11, 16, 15, gray(230, 255))
    sclera.rect(12, 12, 15, 14, (28, 22, 20, 255))  # horizontal sheep pupil
    sclera.set(12, 11, (255, 255, 255, 255))
    return sclera, iris


def make_sheep_meadow_flowers():
    """Tiny wildflowers & clover tucked into the sheep's curly fleece!"""
    c = Canvas()
    for (fx, fy, col) in [(8, 9, "#FFF282"), (22, 14, "#FFFFFF"), (13, 23, "#D2B8FF"), (25, 24, "#FFF282")]:
        c.ellipse(fx, fy, 2.2, 2.2, hex_rgb("#5A9234"), soft=0.4)
        c.ellipse(fx, fy - 0.5, 1.6, 1.6, hex_rgb(col), soft=0.25)
    return c


# =================================================================================================
# 3. HORSE TEXTURES & MODULAR LAYERS
# =================================================================================================

def make_horse_coat_base(face="body"):
    """Sleek brushed painterly equine coat shading map (bright grayscale -> tinted by skinColor!)."""
    c = Canvas(32, 32, (238, 236, 232, 255))
    for y in range(32):
        for x in range(32):
            # Fine silky horizontal coat grain + soft muscle contour sheen
            grain = smooth_noise(x * 0.55, y * 1.6, 3.0, 201) * 0.5 + smooth_noise(x, y, 7.0, 203) * 0.5
            sheen = 0.08 * math.sin((y / 31.0) * math.pi) if face in ("body", "side") else 0.0
            v = 0.94 + sheen - 0.14 * (y / 31.0) + (grain - 0.5) * 0.12
            g = clamp(int(round(252 * v)))
            c.set(x, y, (g, clamp(int(g * 0.99)), clamp(int(g * 0.975)), 255))
    return c


def make_horse_mane():
    """Flowing strand-painted horse mane & tail hair (grayscale -> tinted or dark chestnut)."""
    c = Canvas(32, 32, (195, 192, 188, 255))
    for x in range(32):
        for y in range(32):
            strand = math.sin(x * 1.15 + smooth_noise(x, y, 5.0, 211) * 2.2) * 0.5 + 0.5
            v = clamp(int(145 + strand * 98 - y * 0.8))
            c.set(x, y, (v, clamp(int(v * 0.98)), clamp(int(v * 0.95)), 255))
    return c


def make_horse_snout():
    """Velvety painterly horse muzzle with sculpted nostrils."""
    c = Canvas(32, 32, (196, 190, 184, 255))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 16.0) / 16.0
            v = 0.88 - 0.22 * dx * dx - 0.16 * max(0.0, dy) + (smooth_noise(x, y, 5.0, 215) - 0.5) * 0.10
            g = clamp(int(round(240 * v)))
            c.set(x, y, (g, clamp(int(g * 0.97)), clamp(int(g * 0.95)), 255))
    c.ellipse(9, 13, 3.0, 4.0, (42, 34, 32, 255), soft=0.30)
    c.ellipse(23, 13, 3.0, 4.0, (42, 34, 32, 255), soft=0.30)
    c.hline(9, 23, 25, (58, 46, 42, 230))
    return c


def make_horse_marking(pattern, face="body"):
    """Horse coat markings: dapples, pinto patches, appaloosa spots, or white face blaze/star/stripe."""
    c = Canvas()
    if pattern == "dappled" and face in ("body_r", "body_l", "body_top"):
        for i in range(22):
            cx = 3 + h2(i, 1, 231) * 26
            cy = 3 + h2(i, 2, 231) * 26
            r = 2.0 + h2(i, 3, 231) * 2.2
            c.ellipse(cx, cy, r, r * 0.85, gray(245, 135), soft=0.60)
    elif pattern == "pinto":
        blobs = {
            "body_r": [(9, 14, 9.0, 9.5), (25, 22, 8.0, 8.5)],
            "body_l": [(23, 14, 9.0, 9.5), (8, 22, 8.0, 8.5)],
            "body_top": [(16, 14, 11.0, 9.0)],
            "neck_side": [(14, 18, 8.5, 9.0)],
        }.get(face, [])
        for (bx, by, rx, ry) in blobs:
            for y in range(32):
                for x in range(32):
                    w = (smooth_noise(x, y, 4.0, 241) - 0.5) * 0.35
                    d = math.hypot((x + 0.5 - bx) / rx, (y + 0.5 - by) / ry) + w
                    if d < 1.0:
                        a = 255 if d < 0.82 else clamp(int(255 * (1.0 - d) / 0.18))
                        c.over(x, y, gray(242 - y * 0.6, a))
    elif pattern == "appaloosa" and face in ("body_r", "body_l", "body_top"):
        # Pale spotted blanket over hindquarters!
        for y in range(32):
            for x in range(18, 32):
                w = (smooth_noise(x, y, 4.0, 251) - 0.5) * 3.5
                if x + w > 20.0:
                    c.set(x, y, gray(238 - y * 0.6, 210))
        for i in range(12):
            sx = 20 + h2(i, 1, 253) * 11
            sy = 3 + h2(i, 2, 253) * 26
            c.ellipse(sx, sy, 1.8, 1.5, (58, 44, 36, 220), soft=0.35)
    elif pattern == "blaze":
        if face == "head_top":
            c.ellipse(16, 16, 4.8, 13.5, gray(248, 245), soft=0.28)
        elif face == "head_front":
            c.ellipse(16, 14, 5.2, 11.0, gray(248, 245), soft=0.28)
    elif pattern == "star":
        if face == "head_top":
            c.ellipse(16, 10, 4.5, 4.5, gray(248, 245), soft=0.30)
        elif face == "head_front":
            c.ellipse(16, 9, 4.2, 4.2, gray(248, 245), soft=0.30)
    elif pattern == "stripe":
        if face == "head_top":
            c.ellipse(16, 17, 2.4, 13.0, gray(248, 245), soft=0.30)
        elif face == "head_front":
            c.ellipse(16, 15, 2.6, 10.5, gray(248, 245), soft=0.30)
    return c


def make_horse_side_eye():
    """Noble warm horse eye on head_side_l/r."""
    sclera, iris = Canvas(), Canvas()
    sclera.rect(11, 9, 17, 15, (242, 236, 224, 255))
    sclera.hline(11, 17, 9, (32, 24, 20, 255))
    iris.rect(12, 10, 16, 14, gray(225, 255))
    sclera.rect(13, 11, 15, 13, (26, 20, 18, 255))
    sclera.set(12, 10, (255, 255, 255, 255))
    return sclera, iris


def make_horse_bridle(face="head_side"):
    """Hand-stitched leather halter/bridle with brass rings."""
    c = Canvas()
    leather, hi, brass = hex_rgb("#5A341C"), hex_rgb("#8C5632"), hex_rgb("#E2B642")
    if face == "head_side":
        c.rect(4, 18, 30, 21, leather)
        c.hline(4, 30, 18, hi)
        c.rect(20, 4, 23, 26, leather)
        c.rect(6, 10, 9, 26, leather)
        c.ellipse(21.5, 19.5, 2.4, 2.4, brass, soft=0.25)
        c.ellipse(7.5, 19.5, 2.2, 2.2, brass, soft=0.25)
    elif face == "head_top":
        c.rect(0, 6, 32, 9, leather)
        c.rect(0, 20, 32, 23, leather)
        c.hline(0, 32, 6, hi)
        c.hline(0, 32, 20, hi)
    return c


# =================================================================================================
# COMPOSITE PREVIEW HELPER (for visual review!)
# =================================================================================================

def composite_preview(ops, layer_map):
    out = Canvas(32, 32, (0, 0, 0, 0))
    for tex_id, tint_hex in ops:
        src = layer_map[tex_id]
        tr, tg, tb, _ = hex_rgb(tint_hex) if tint_hex else (255, 255, 255, 255)
        for y in range(32):
            for x in range(32):
                sr, sg, sb, sa = src.get(x, y)
                if sa == 0:
                    continue
                col = (sr * tr // 255, sg * tg // 255, sb * tb // 255, sa)
                out.over(x, y, col, 1.0)
    return out


def generate_all(preview_path=""):
    layers = {}

    def save_layer(rel, cv):
        layers[rel] = cv
        cv.save_path(os.path.join(LAYERS_DIR, rel.replace("/", os.sep) + ".png"))

    def save_creature(name, cv):
        cv.save_path(os.path.join(CREATURES_DIR, name + ".png"))

    # ---- Cow ----
    cow_body = make_cow_hide_base("body")
    cow_top = make_cow_hide_base("top")
    cow_front = make_cow_hide_base("front")
    cow_side = make_cow_hide_base("side")
    save_layer("cow/hide_body", cow_body)
    save_layer("cow/hide_top", cow_top)
    save_layer("cow/hide_front", cow_front)
    save_layer("cow/hide_side", cow_side)
    for pat in ("holstein", "spots_small", "belted", "hereford"):
        for f in ("body_r", "body_l", "body_top", "head_front", "head_side"):
            save_layer(f"cow/mark_{pat}_{f}", make_cow_spots(pat, f))
    for st in ("gentle", "sleepy"):
        sc, ir = make_cow_eyes(st)
        save_layer(f"cow/eyes_{st}_sclera", sc)
        save_layer(f"cow/eyes_{st}_iris", ir)
    for sn in ("pink", "cream", "dark"):
        save_layer(f"cow/snout_{sn}", make_cow_snout(sn))
    bell_f, bell_s = make_cow_bell_collar()
    save_layer("cow/bell_front", bell_f)
    save_layer("cow/bell_side", bell_s)

    # Static fallback textures on cow.bqmodel
    save_creature("cow_hide", cow_body)
    save_creature("cow_snout", make_cow_snout("pink"))
    save_creature("cow_head_front", composite_preview([
        ("cow/hide_front", "#F2EEE6"),
        ("cow/mark_holstein_head_front", "#2E2C2E"),
        ("cow/eyes_gentle_sclera", None),
        ("cow/eyes_gentle_iris", "#4A3628"),
    ], layers))
    save_creature("cow_horn", make_horn_or_hoof("horn"))
    save_creature("cow_hoof", make_horn_or_hoof("hoof"))

    # ---- Sheep ----
    wool = make_sheep_wool_base(110)
    wool_b = make_sheep_wool_base(115)
    sheep_face = make_sheep_face_base()
    sheep_nose = make_sheep_mouth_and_nose()
    s_sc, s_ir = make_sheep_side_eye()
    s_fl = make_sheep_meadow_flowers()
    save_layer("sheep/wool", wool)
    save_layer("sheep/wool_top", wool_b)
    save_layer("sheep/face_base", sheep_face)
    save_layer("sheep/nose", sheep_nose)
    save_layer("sheep/eye_sclera", s_sc)
    save_layer("sheep/eye_iris", s_ir)
    save_layer("sheep/flowers", s_fl)

    save_creature("sheep_wool", wool)
    save_creature("sheep_head_front", composite_preview([
        ("sheep/face_base", "#4A423C"),
        ("sheep/nose", None),
    ], layers))
    save_creature("sheep_head_side", composite_preview([
        ("sheep/face_base", "#4A423C"),
        ("sheep/eye_sclera", None),
        ("sheep/eye_iris", "#C8A858"),
    ], layers))

    # ---- Horse ----
    h_body = make_horse_coat_base("body")
    h_top = make_horse_coat_base("top")
    h_front = make_horse_coat_base("front")
    h_side = make_horse_coat_base("side")
    h_mane = make_horse_mane()
    h_snout = make_horse_snout()
    save_layer("horse/coat_body", h_body)
    save_layer("horse/coat_top", h_top)
    save_layer("horse/coat_front", h_front)
    save_layer("horse/coat_side", h_side)
    save_layer("horse/snout", h_snout)
    for pat in ("dappled", "pinto", "appaloosa"):
        for f in ("body_r", "body_l", "body_top", "neck_side"):
            save_layer(f"horse/mark_{pat}_{f}", make_horse_marking(pat, f))
    for fpat in ("blaze", "star", "stripe"):
        save_layer(f"horse/face_{fpat}_top", make_horse_marking(fpat, "head_top"))
        save_layer(f"horse/face_{fpat}_front", make_horse_marking(fpat, "head_front"))
    he_sc, he_ir = make_horse_side_eye()
    save_layer("horse/eye_sclera", he_sc)
    save_layer("horse/eye_iris", he_ir)
    save_layer("horse/bridle_side", make_horse_bridle("head_side"))
    save_layer("horse/bridle_top", make_horse_bridle("head_top"))

    save_creature("horse_coat", h_body)
    save_creature("horse_mane", h_mane)
    save_creature("horse_snout", h_snout)
    save_creature("horse_head_side", composite_preview([
        ("horse/coat_side", "#8A5632"),
        ("horse/eye_sclera", None),
        ("horse/eye_iris", "#4A3222"),
    ], layers))
    save_creature("horse_head_top", composite_preview([
        ("horse/coat_top", "#8A5632"),
        ("horse/face_blaze_top", "#F4EFE4"),
    ], layers))
    save_creature("horse_hoof", make_horn_or_hoof("hoof"))

    print(f"Wrote {len(layers)} farm animal layer PNGs to {LAYERS_DIR} and 14 base textures to {CREATURES_DIR}")

    if preview_path:
        # Render a crisp 4x contact sheet showing 18 composited cow, sheep & horse breed faces/coats!
        samples = [
            # Row 1: Cows (Holstein, Brown Swiss, Red Hereford, Guernsey, Belted Galloway, Cowbell Neck)
            composite_preview([("cow/hide_body", "#F2EEE6"), ("cow/mark_holstein_body_r", "#2C2B30")], layers),
            composite_preview([("cow/hide_front", "#F2EEE6"), ("cow/mark_holstein_head_front", "#2C2B30"), ("cow/eyes_gentle_sclera", None), ("cow/eyes_gentle_iris", "#4A3628")], layers),
            composite_preview([("cow/hide_body", "#9A5438"), ("cow/mark_hereford_body_r", "#F4EFE6")], layers),
            composite_preview([("cow/hide_front", "#9A5438"), ("cow/mark_hereford_head_front", "#F4EFE6"), ("cow/eyes_gentle_sclera", None), ("cow/eyes_gentle_iris", "#5E442C")], layers),
            composite_preview([("cow/hide_body", "#343238"), ("cow/mark_belted_body_r", "#F2EEE6")], layers),
            composite_preview([("cow/hide_body", "#DFC6A4"), ("cow/mark_spots_small_body_r", "#9C5B32")], layers),
            # Row 2: Sheep (Cream Suffolk, Snow Merino, Heather Grey, Charcoal Black, Cinnamon Brown, Meadow Flowers)
            composite_preview([("sheep/wool", "#EFE8D8")], layers),
            composite_preview([("sheep/face_base", "#3E3632"), ("sheep/nose", None)], layers),
            composite_preview([("sheep/wool", "#A8A4A0")], layers),
            composite_preview([("sheep/wool", "#3E3B40")], layers),
            composite_preview([("sheep/wool", "#A87E5A")], layers),
            composite_preview([("sheep/wool", "#F4EFE2"), ("sheep/flowers", None)], layers),
            # Row 3: Horses (Bay + Bridle, Dappled Grey, Chestnut Pinto, Palomino + Blaze, Appaloosa, Black + Star)
            composite_preview([("horse/coat_side", "#8A5632"), ("horse/eye_sclera", None), ("horse/eye_iris", "#4A3222"), ("horse/bridle_side", None)], layers),
            composite_preview([("horse/coat_body", "#A6ACB4"), ("horse/mark_dappled_body_r", "#EAEFF4")], layers),
            composite_preview([("horse/coat_body", "#9A4E2C"), ("horse/mark_pinto_body_r", "#F4EFE6")], layers),
            composite_preview([("horse/coat_top", "#D8B064"), ("horse/face_blaze_top", "#FAF6EC")], layers),
            composite_preview([("horse/coat_body", "#6E4630"), ("horse/mark_appaloosa_body_r", "#F2ECE2")], layers),
            composite_preview([("horse/coat_top", "#2C2B32"), ("horse/face_star_top", "#F6F2EA"), ("horse/bridle_top", None)], layers),
        ]
        scale, cols, pad = 4, 6, 8
        tw, th = 32 * scale, 32 * scale
        rows = (len(samples) + cols - 1) // cols
        W, H = cols * (tw + pad) + pad, rows * (th + pad) + pad
        sheet = Canvas(W, H, hex_rgb("#1B1E26"))
        for idx, cv in enumerate(samples):
            r, c_i = divmod(idx, cols)
            ox, oy = pad + c_i * (tw + pad), pad + r * (th + pad)
            for py in range(th):
                for px in range(tw):
                    sheet.set(ox + px, oy + py, cv.get(px // scale, py // scale))
        sheet.save_path(preview_path)
        print(f"Wrote farm animal breed preview sheet to {preview_path}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--preview", default="", help="Optional contact sheet output path.")
    args = ap.parse_args()
    generate_all(args.preview)


if __name__ == "__main__":
    main()
