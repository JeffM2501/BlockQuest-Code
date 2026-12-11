"""Generate modular 32x32 painterly appearance layer PNGs and assets/data/appearance/layers.json.

Produces individual transparent RGBA8 PNG layers under assets/textures/models/layers/
(skin, complexion, marking, eyes, brows, mouth, facial_hair, hair, accessories) for
humanoids, brutes, and skeletons, plus the matching data-driven catalog JSON.

Run from workspace root:
  python code/scripts/make_appearance_layers.py [--preview PATH]
"""

import argparse
import json
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(CODE)
LAYERS_DIR = os.path.join(WORKSPACE, "assets", "textures", "models", "layers")
CATALOG_PATH = os.path.join(WORKSPACE, "assets", "data", "appearance", "layers.json")


def hex_rgb(s):
    s = s.lstrip("#")
    if len(s) == 6:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), 255)
    return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), int(s[6:8], 16))


def clamp(v, lo=0, hi=255):
    return lo if v < lo else (hi if v > hi else v)


def mix(c1, c2, t):
    inv = 1.0 - t
    return (
        clamp(int(c1[0] * inv + c2[0] * t + 0.5)),
        clamp(int(c1[1] * inv + c2[1] * t + 0.5)),
        clamp(int(c1[2] * inv + c2[2] * t + 0.5)),
        clamp(int(c1[3] * inv + c2[3] * t + 0.5)),
    )


def gray(v, a=255):
    g = clamp(int(v))
    return (g, g, g, clamp(int(a)))


def h2(x, y, seed=0):
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0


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

    def save(self, rel_id):
        path = os.path.join(LAYERS_DIR, rel_id.replace("/", os.sep) + ".png")
        out = bytearray(self.w * self.h * 4)
        for i, (r, g, b, a) in enumerate(self.px):
            o = i * 4
            out[o:o + 4] = bytes((r, g, b, a))
        write_png(path, self.w, self.h, bytes(out))


# ---- 1. Neutral 3D-shaded Skin / Bone Base Maps (grayscale-warm, tinted by skinColor) -----------

def make_skin_face(style="human", face="front"):
    c = Canvas(32, 32, (245, 242, 238, 255))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 16.0) / 16.0
            if face == "top":
                v = 1.0 - 0.10 * (dx * dx + dy * dy)
            elif face == "front":
                v = 1.0 - 0.14 * dx * dx - 0.10 * max(0.0, dy)
            else:
                v = 0.96 - 0.08 * dx - 0.08 * max(0.0, dy)
            if style == "brute":
                v -= 0.08 * (1.0 if (face == "front" and 10 <= y <= 13) else 0.0)
                v += (h2(x, y, 17) - 0.5) * 0.06
            elif style == "skeleton":
                v += (h2(x, y, 29) - 0.5) * 0.07
                if face == "front" and y > 24 and (x < 7 or x > 24):
                    v -= 0.16
            g = clamp(int(round(252 * v)))
            c.set(x, y, (g, clamp(int(g * 0.985)), clamp(int(g * 0.97)), 255))
    if face == "front":
        if style == "human":
            # Subtle nose bridge highlight & soft underside
            c.rect(15, 16, 17, 20, (255, 255, 255, 255))
            c.hline(15, 17, 20, (218, 208, 200, 255))
        elif style == "brute":
            # Heavy brow ridge & wide flat nose
            c.hline(5, 27, 10, (255, 252, 245, 255))
            c.hline(5, 27, 11, (205, 198, 190, 255))
            c.rect(13, 17, 19, 21, (248, 244, 238, 255))
            c.hline(13, 19, 21, (195, 188, 180, 255))
        elif style == "skeleton":
            # Nasal cavity & shadowed cheekbones
            c.rect(14, 18, 18, 22, (72, 68, 66, 255))
            c.set(15, 17, (110, 104, 100, 255))
            c.set(16, 17, (110, 104, 100, 255))
            c.hline(5, 11, 21, (255, 252, 246, 255))
            c.hline(21, 27, 21, (255, 252, 246, 255))
    return c


# ---- 2. Complexions & Markings ------------------------------------------------------------------

def make_complexion(kind):
    c = Canvas()
    if kind == "freckles":
        for px, py in [(6, 20), (8, 21), (10, 20), (7, 22), (9, 22), (21, 20), (23, 21), (25, 20), (22, 22), (24, 22), (14, 19), (17, 19)]:
            c.set(px, py, (142, 86, 56, 150))
    elif kind == "rosy":
        for cx, cy in [(8, 21), (23, 21)]:
            for dy in range(-2, 3):
                for dx in range(-2, 3):
                    d = math.hypot(dx, dy)
                    if d <= 2.4:
                        c.set(cx + dx, cy + dy, (238, 118, 112, int(115 * (1.0 - d / 2.6))))
    elif kind == "weathered":
        for x in range(9, 23):
            c.set(x, 8, (110, 82, 64, 95))
        for y in (19, 20):
            c.set(12, y, (110, 82, 64, 95))
            c.set(19, y, (110, 82, 64, 95))
    elif kind == "dirt":
        for y in range(16, 30):
            for x in range(4, 28):
                if h2(x, y, 44) > 0.82:
                    c.set(x, y, (88, 62, 42, 110))
    elif kind == "crypt_moss":
        for y in range(2, 24):
            for x in range(2, 28):
                if (x < 12 or y < 10) and h2(x, y, 63) > 0.72:
                    c.set(x, y, (86, 134, 54, 185))
    return c


def make_marking(kind):
    c = Canvas()
    if kind == "scar_cheek":
        for i in range(7):
            c.set(20 + i, 19 + i // 2, (166, 98, 92, 220))
            c.set(20 + i, 20 + i // 2, (242, 210, 204, 150))
    elif kind == "scar_eye":
        for i in range(13):
            x = 8 + i // 3
            y = 10 + i
            c.set(x, y, (158, 88, 82, 230))
            c.set(x + 1, y, (242, 214, 206, 140))
    elif kind == "warpaint_stripes":
        # Bright grayscale so accentColor tints it vibrantly!
        for y in (20, 22):
            for x in range(5, 11):
                c.set(x, y, gray(235, 220))
            for x in range(21, 27):
                c.set(x, y, gray(235, 220))
    elif kind == "warpaint_ash":
        for x in range(8, 24):
            c.set(x, 7, gray(230, 210))
            c.set(x, 8, gray(205, 190))
        for y in range(19, 24):
            c.set(7, y, gray(225, 210))
            c.set(24, y, gray(225, 210))
    elif kind == "arcane_rune":
        for (x, y) in [(15, 6), (16, 6), (14, 7), (17, 7), (15, 8), (16, 8), (15, 9), (16, 9), (14, 10), (17, 10)]:
            c.set(x, y, gray(245, 235))
    elif kind == "skull_crack":
        for (x, y) in [(19, 4), (19, 5), (20, 6), (20, 7), (21, 8), (21, 9), (22, 10), (20, 10), (22, 11)]:
            c.set(x, y, (42, 36, 34, 230))
    return c


# ---- 3. Two-Pass Eyes (Sclera + Tintable Iris) --------------------------------------------------

def make_eyes(style):
    sclera = Canvas()
    iris = Canvas()

    def draw_pair(h_top, h_bot, lash=True, narrow_l=False, glowing=False):
        for side, x0 in enumerate((6, 21)):
            top = h_top + (1 if (narrow_l and side == 0) else 0)
            if glowing:
                sclera.rect(x0, top, x0 + 5, h_bot, (26, 22, 24, 255))
                iris.rect(x0 + 1, top + 1, x0 + 4, h_bot - 1, gray(245, 255))
                sclera.set(x0 + 2, top + 1, (255, 255, 255, 190))
                continue
            sclera.rect(x0, top, x0 + 5, h_bot, (250, 250, 252, 255))
            if lash:
                sclera.hline(x0, x0 + 5, top, (30, 22, 20, 255))
            ix = x0 + (1 if side == 0 else 0)
            # Dark pupil ring on sclera, bright tintable iris color inside, crisp white catchlight on sclera
            sclera.rect(ix, top + 1, ix + 4, h_bot, (36, 28, 26, 255))
            iris.rect(ix + 1, top + 1, ix + 3, h_bot - 1, gray(245, 255))
            iris.hline(ix + 1, ix + 3, h_bot - 1, gray(175, 255))
            sclera.set(ix + 1, top + 1, (255, 255, 255, 255))
            if h_bot - top >= 5:
                sclera.set(ix + 2, h_bot - 2, (220, 230, 245, 190))

    if style == "determined":
        draw_pair(13, 19)
    elif style == "cheerful":
        draw_pair(13, 19)
        sclera.set(5, 13, (30, 22, 20, 230))
        sclera.set(26, 13, (30, 22, 20, 230))
    elif style == "stern":
        draw_pair(14, 18)
    elif style == "wide":
        draw_pair(12, 19)
    elif style == "squint":
        draw_pair(13, 18, narrow_l=True)
    elif style == "brute":
        draw_pair(13, 17, glowing=True)
    elif style == "skull":
        draw_pair(12, 18, glowing=True)
    return sclera, iris


# ---- 4. Eyebrows (grayscale tintable by hairColor) ----------------------------------------------

def make_brows(style):
    c = Canvas()
    for side, x0 in enumerate((5, 20)):
        if style == "classic":
            c.rect(x0, 10, x0 + 7, 12, gray(195, 245))
            c.hline(x0 + 1, x0 + 6, 10, gray(235, 245))
        elif style == "thick":
            c.rect(x0, 9, x0 + 7, 12, gray(185, 255))
            c.hline(x0 + 1, x0 + 6, 9, gray(230, 255))
        elif style == "arched":
            c.hline(x0 + 1, x0 + 6, 10, gray(215, 245))
            c.set(x0, 11, gray(185, 230))
            c.set(x0 + 6, 11, gray(185, 230))
        elif style == "furrowed":
            for i in range(6):
                y = 10 + (i // 3 if side == 0 else (5 - i) // 3)
                c.set(x0 + 1 + i, y, gray(185, 250))
                c.set(x0 + 1 + i, y - 1, gray(225, 230))
        elif style == "thin":
            c.hline(x0 + 1, x0 + 6, 10, gray(205, 235))
    return c


# ---- 5. Mouths ----------------------------------------------------------------------------------

def make_mouth(style):
    c = Canvas()
    lip, hi, dark, tooth = (150, 96, 84, 240), (235, 198, 186, 140), (54, 34, 30, 255), (246, 242, 228, 255)
    if style == "neutral":
        c.hline(13, 19, 24, lip)
        c.hline(14, 18, 25, hi)
    elif style == "smile":
        c.hline(13, 19, 25, lip)
        c.set(12, 24, lip)
        c.set(19, 24, lip)
        c.hline(14, 18, 24, (248, 242, 235, 200))
    elif style == "smirk":
        c.hline(13, 19, 24, lip)
        c.set(19, 23, lip)
        c.set(20, 23, lip)
        c.hline(14, 18, 25, hi)
    elif style == "grim":
        c.hline(12, 20, 24, (118, 72, 64, 245))
        c.set(12, 25, (118, 72, 64, 220))
        c.set(19, 25, (118, 72, 64, 220))
    elif style == "scowl":
        c.rect(12, 23, 20, 26, dark)
        c.hline(13, 19, 24, tooth)
    elif style == "tusks":
        c.rect(11, 24, 21, 27, dark)
        for tx in (12, 13, 18, 19):
            c.vline(tx, 22, 26, tooth)
    elif style == "skull_teeth":
        c.rect(10, 24, 22, 29, (46, 40, 38, 255))
        for tx in range(11, 21, 2):
            c.vline(tx, 24, 29, (226, 220, 206, 255))
    return c


# ---- 6. Facial Hair (grayscale tintable by hairColor) -------------------------------------------

def make_facial_hair(style, face="front"):
    c = Canvas()
    if style == "stubble" and face == "front":
        for y in range(22, 31):
            for x in range(5, 27):
                if h2(x, y, 55) > 0.52:
                    c.set(x, y, gray(175, 135))
    elif style == "mustache" and face == "front":
        c.rect(11, 21, 21, 23, gray(215, 250))
        c.set(10, 22, gray(195, 240))
        c.set(21, 22, gray(195, 240))
        c.hline(12, 20, 21, gray(245, 250))
    elif style == "goatee" and face == "front":
        c.rect(12, 22, 20, 24, gray(210, 245))
        c.rect(12, 26, 20, 31, gray(200, 250))
        c.rect(14, 27, 18, 30, gray(235, 250))
    elif style in ("full_beard", "elder_beard"):
        top_y = 22 if style == "full_beard" else 20
        if face == "front":
            for y in range(top_y, 32):
                for x in range(4, 28):
                    if y < 25 and 12 <= x < 20:
                        continue  # leave mouth clear
                    strand = (x // 2) % 3
                    g = 235 if strand == 0 else (205 if strand == 1 else 175)
                    if y == 31:
                        g -= 30
                    c.set(x, y, gray(g, 255))
            c.hline(11, 21, 22, gray(235, 255))
        elif face == "side":
            for y in range(20, 32):
                for x in range(0, 12):
                    c.set(x, y, gray(205 if (x + y) % 2 == 0 else 180, 245))
    return c


# ---- 7. Multi-Face Hair (grayscale tintable by hairColor) ---------------------------------------

def make_hair(style, face="front"):
    c = Canvas()
    if style == "bald":
        return c

    def paint_strand_col(x, y0, y1, seed=0):
        for y in range(y0, y1):
            strand = (x // 2 + seed) % 3
            if y == y1 - 1 and y1 < 32:
                g = 135
            elif y <= y0 + 2:
                g = 248 if strand != 2 else 218
            elif strand == 0:
                g = 232
            elif strand == 2:
                g = 178
            else:
                g = 205
            c.set(x, y, gray(g, 255))

    if face == "top":
        for y in range(32):
            for x in range(32):
                if style == "mohawk" and not (11 <= x <= 20):
                    continue
                v = 205 + int(28 * math.sin((x + y * 0.4) * 0.6)) + int((h2(x, y, 71) - 0.5) * 18)
                c.set(x, y, gray(v, 255))
        return c

    if face == "back":
        bot = 26 if style in ("bangs", "scholar") else (28 if style in ("side_sweep", "bob") else (22 if style == "spiky" else 18))
        for x in range(32):
            if style == "mohawk" and not (11 <= x <= 20):
                continue
            y1 = bot + int((h2(x, 1, 72) - 0.5) * 4)
            paint_strand_col(x, 0, min(32, y1))
        return c

    if face == "side":
        for x in range(32):
            if style == "mohawk":
                continue
            if style == "shaved":
                y1 = 10 if x < 18 else 14
            elif style == "bob":
                y1 = 26 if x < 24 else 28
            elif style == "side_sweep":
                y1 = 14 + (x // 3)
            else:
                y1 = 12 + (x // 3)
            paint_strand_col(x, 0, min(30, y1))
        return c

    # Front bangs / fringe profiles
    profiles = {
        "bangs":      [14, 13, 11, 9, 8, 9, 10, 9, 8, 7, 8, 9, 10, 10, 9, 8, 8, 9, 10, 9, 8, 7, 8, 9, 9, 8, 9, 10, 11, 12, 13, 14],
        "spiky":      [12, 10, 8, 11, 7, 6, 10, 8, 6, 9, 7, 11, 8, 6, 9, 11, 8, 6, 10, 7, 9, 6, 8, 11, 7, 9, 6, 8, 10, 9, 11, 12],
        "side_sweep": [16, 15, 14, 12, 11, 10, 10, 9, 9, 9, 8, 8, 8, 7, 7, 6, 6, 6, 7, 7, 8, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18],
        "bob":        [24, 24, 23, 21, 12, 9, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 9, 12, 21, 23, 24, 24],
        "scholar":    [13, 12, 10, 9, 8, 8, 7, 7, 7, 6, 6, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 9, 9, 10, 11, 12, 13, 13],
        "shaved":     [7, 7, 6, 6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 6, 6, 6, 7, 7],
        "mohawk":     [0]*11 + [9, 8, 7, 6, 6, 6, 6, 7, 8, 9] + [0]*11,
    }
    prof = profiles.get(style, profiles["bangs"])
    for x in range(32):
        by = prof[x]
        if by > 0:
            paint_strand_col(x, 0, by)
            if by < 31:
                c.set(x, by, (40, 28, 22, 75))  # soft forehead shadow under bangs
    return c


# ---- 8. Accessories (Glasses, Monocle, Eyepatch, Bandana Mask, Headband, Circlet) ---------------

def make_accessory(kind, face="front"):
    c = Canvas()
    if kind in ("glasses_round", "glasses_square"):
        if face == "front":
            # Tintable frames (bright grayscale) + subtle translucent sky-tinted lenses
            lens = (210, 235, 255, 72)
            for x0 in (4, 19):
                for y in range(12, 20):
                    for x in range(x0, x0 + 9):
                        is_border = (x in (x0, x0 + 8) or y in (12, 19))
                        is_corner = (x in (x0, x0 + 8) and y in (12, 19))
                        if kind == "glasses_round" and is_corner:
                            continue
                        if is_border:
                            c.set(x, y, gray(230 if y == 12 else 195, 255))
                        else:
                            c.set(x, y, lens)
                c.set(x0 + 2, 14, (255, 255, 255, 135))
            # Bridge & outer temples
            c.hline(13, 19, 15, gray(215, 255))
            c.hline(0, 4, 14, gray(205, 255))
            c.hline(28, 32, 14, gray(205, 255))
        elif face == "side":
            c.hline(0, 20, 14, gray(205, 255))
            c.vline(20, 14, 17, gray(185, 255))
    elif kind == "monocle" and face == "front":
        gold, hi, lens = (214, 174, 72, 255), (250, 228, 138, 255), (210, 238, 255, 80)
        for y in range(12, 20):
            for x in range(19, 28):
                is_border = (x in (19, 27) or y in (12, 19))
                is_corner = (x in (19, 27) and y in (12, 19))
                if is_corner:
                    continue
                c.set(x, y, (hi if y == 12 else gold) if is_border else lens)
        for y in range(20, 30, 2):
            c.set(27, y, gold)
    elif kind == "eyepatch_l":
        leather, rim = (46, 36, 32, 255), (82, 66, 56, 255)
        if face == "front":
            c.rect(5, 12, 12, 19, leather)
            c.hline(6, 11, 12, rim)
            c.hline(6, 11, 18, rim)
            # Diagonal strap across forehead
            for i in range(14):
                c.set(11 + i, max(0, 12 - i // 2), leather)
            c.hline(0, 5, 14, leather)
        elif face == "side":
            c.hline(0, 32, 14, leather)
    elif kind == "bandana_mask":
        # Tintable lower-face outlaw bandana
        for y in range(21, 32):
            for x in range(32):
                if face == "front" and y == 21 and (x < 3 or x > 28):
                    continue
                fold = 225 if (y in (22, 26)) else (185 if y in (24, 29) else 205)
                c.set(x, y, gray(fold, 255))
    elif kind == "headband":
        for y in range(6, 10):
            for x in range(32):
                g = 240 if y == 6 else (180 if y == 9 else 215)
                c.set(x, y, gray(g, 255))
    elif kind == "circlet":
        gold, hi, gem = (214, 174, 72, 255), (252, 232, 145, 255), (96, 196, 255, 255)
        for x in range(32):
            c.set(x, 7, hi)
            c.set(x, 8, gold)
        if face == "front":
            c.rect(14, 6, 18, 10, gold)
            c.rect(15, 7, 17, 9, gem)
    return c


def generate_all(preview_path=""):
    # Write all modular PNGs
    for style in ("human", "brute", "skeleton"):
        for face in ("front", "side", "top", "back"):
            make_skin_face(style, face).save(f"skin/{style}_{face}")

    for k in ("freckles", "rosy", "weathered", "dirt", "crypt_moss"):
        make_complexion(k).save(f"complexion/{k}")

    for k in ("scar_cheek", "scar_eye", "warpaint_stripes", "warpaint_ash", "arcane_rune", "skull_crack"):
        make_marking(k).save(f"marking/{k}")

    for st in ("determined", "cheerful", "stern", "wide", "squint", "brute", "skull"):
        sc, ir = make_eyes(st)
        sc.save(f"eyes/{st}_sclera")
        ir.save(f"eyes/{st}_iris")

    for st in ("classic", "thick", "arched", "furrowed", "thin"):
        make_brows(st).save(f"brows/{st}")

    for st in ("neutral", "smile", "smirk", "grim", "scowl", "tusks", "skull_teeth"):
        make_mouth(st).save(f"mouth/{st}")

    for st in ("stubble", "mustache", "goatee"):
        make_facial_hair(st, "front").save(f"facial_hair/{st}_front")
    for st in ("full_beard", "elder_beard"):
        make_facial_hair(st, "front").save(f"facial_hair/{st}_front")
        make_facial_hair(st, "side").save(f"facial_hair/{st}_side")

    for st in ("bangs", "spiky", "side_sweep", "bob", "scholar", "shaved", "mohawk"):
        for face in ("front", "side", "top", "back"):
            make_hair(st, face).save(f"hair/{st}_{face}")

    for k in ("glasses_round", "glasses_square"):
        make_accessory(k, "front").save(f"accessories/{k}_front")
        make_accessory(k, "side").save(f"accessories/{k}_side")
    make_accessory("monocle", "front").save("accessories/monocle_front")
    make_accessory("eyepatch_l", "front").save("accessories/eyepatch_l_front")
    make_accessory("eyepatch_l", "side").save("accessories/eyepatch_l_side")
    make_accessory("bandana_mask", "front").save("accessories/bandana_mask_front")
    make_accessory("bandana_mask", "side").save("accessories/bandana_mask_side")
    make_accessory("headband", "front").save("accessories/headband_front")
    make_accessory("headband", "side").save("accessories/headband_side")
    make_accessory("circlet", "front").save("accessories/circlet_front")
    make_accessory("circlet", "side").save("accessories/circlet_side")

    def hair_entry(hid, name):
        if hid == "bald":
            return {"id": "bald", "name": "Bald", "faces": {}}
        return {
            "id": hid, "name": name, "tint": "hair",
            "faces": {
                "head_front": f"layers/hair/{hid}_front",
                "head_top": f"layers/hair/{hid}_top",
                "head_side_l": f"layers/hair/{hid}_side",
                "head_side_r": f"layers/hair/{hid}_side",
                "head_back": f"layers/hair/{hid}_back",
            },
        }

    def eye_entry(eid, name, blend="alpha"):
        return {
            "id": eid, "name": name, "tint": "eye", "blend": blend,
            "faces": {"head_front": {"base": f"layers/eyes/{eid}_sclera", "tintable": f"layers/eyes/{eid}_iris"}},
        }

    def cow_mark_entry(mid, name):
        return {
            "id": mid, "name": name, "tint": "accent",
            "faces": {
                "body_side_r": f"layers/cow/mark_{mid}_body_r",
                "body_side_l": f"layers/cow/mark_{mid}_body_l",
                "body_top":    f"layers/cow/mark_{mid}_body_top",
                "head_front":  f"layers/cow/mark_{mid}_head_front",
                "head_side_r": f"layers/cow/mark_{mid}_head_side",
                "head_side_l": f"layers/cow/mark_{mid}_head_side",
            },
        }

    def horse_mark_entry(mid, name):
        return {
            "id": mid, "name": name, "tint": "accent",
            "faces": {
                "body_side_r": f"layers/horse/mark_{mid}_body_r",
                "body_side_l": f"layers/horse/mark_{mid}_body_l",
                "body_top":    f"layers/horse/mark_{mid}_body_top",
                "neck_side_r": f"layers/horse/mark_{mid}_neck_side",
                "neck_side_l": f"layers/horse/mark_{mid}_neck_side",
            },
        }

    def horse_face_entry(fid, name):
        return {
            "id": fid, "name": name, "tint": "accent",
            "faces": {
                "head_top":   f"layers/horse/face_{fid}_top",
                "head_front": f"layers/horse/face_{fid}_front",
            },
        }

    catalog = {
        "target_faces": {
            "head_front":     {"node": "head", "face": 5},
            "head_back":      {"node": "head", "face": 4},
            "head_top":       {"node": "head", "face": 2},
            "head_side_r":    {"node": "head", "face": 0},
            "head_side_l":    {"node": "head", "face": 1},
            "body_side_r":    {"node": "body", "face": 0},
            "body_side_l":    {"node": "body", "face": 1},
            "body_top":       {"node": "body", "face": 2},
            "body_back":      {"node": "body", "face": 4},
            "body_front":     {"node": "body", "face": 5},
            "neck_side_r":    {"node": "neck", "face": 0},
            "neck_side_l":    {"node": "neck", "face": 1},
            "neck_top":       {"node": "neck", "face": 2},
            "neck_front":     {"node": "neck", "face": 5},
            "snout_front":    {"node": "snout", "face": 5},
            "fleece_a_r":     {"node": "fleece_a", "face": 0},
            "fleece_a_l":     {"node": "fleece_a", "face": 1},
            "fleece_a_top":   {"node": "fleece_a", "face": 2},
            "fleece_a_back":  {"node": "fleece_a", "face": 4},
            "fleece_a_front": {"node": "fleece_a", "face": 5},
            "fleece_b_r":     {"node": "fleece_b", "face": 0},
            "fleece_b_l":     {"node": "fleece_b", "face": 1},
            "fleece_b_top":   {"node": "fleece_b", "face": 2},
            "fleece_b_back":  {"node": "fleece_b", "face": 4},
            "fleece_b_front": {"node": "fleece_b", "face": 5},
            "poll_top":       {"node": "poll", "face": 2},
            "poll_front":     {"node": "poll", "face": 5},
        },
        "species": {
            "humanoid": {
                "skin_palette": ["#F4CCA8", "#E0B48C", "#C89268", "#9E6A45", "#6E462C"],
                "hair_palette": ["#6B4326", "#D9B258", "#A44628", "#2B2932", "#C9CED6", "#506488"],
                "eye_palette":  ["#4E392C", "#3E78B8", "#488C4A", "#7A6A42", "#8E58C8"],
                "accent_palette": ["#383A44", "#B84236", "#3E6AA8", "#488246", "#D4AE48", "#8A4EC8"],
                "base_skin": [
                    {
                        "id": "human_smooth", "name": "Smooth", "tint": "skin",
                        "faces": {
                            "head_front": "layers/skin/human_front",
                            "head_top": "layers/skin/human_top",
                            "head_side_l": "layers/skin/human_side",
                            "head_side_r": "layers/skin/human_side",
                            "head_back": "layers/skin/human_back",
                        },
                    }
                ],
                "complexion": [
                    {"id": "freckles", "name": "Freckles", "tint": "none", "faces": {"head_front": "layers/complexion/freckles"}},
                    {"id": "rosy", "name": "Rosy Cheeks", "tint": "none", "faces": {"head_front": "layers/complexion/rosy"}},
                    {"id": "weathered", "name": "Weathered", "tint": "none", "faces": {"head_front": "layers/complexion/weathered"}},
                    {"id": "dirt", "name": "Trail Grime", "tint": "none", "faces": {"head_front": "layers/complexion/dirt"}},
                ],
                "marking": [
                    {"id": "scar_cheek", "name": "Cheek Scar", "tint": "none", "faces": {"head_front": "layers/marking/scar_cheek"}},
                    {"id": "scar_eye", "name": "Eye Scar", "tint": "none", "faces": {"head_front": "layers/marking/scar_eye"}},
                    {"id": "warpaint_stripes", "name": "War Stripes", "tint": "accent", "faces": {"head_front": "layers/marking/warpaint_stripes"}},
                    {"id": "arcane_rune", "name": "Arcane Rune", "tint": "accent", "blend": "additive", "faces": {"head_front": "layers/marking/arcane_rune"}},
                ],
                "eyes": [
                    eye_entry("determined", "Determined"),
                    eye_entry("cheerful", "Cheerful"),
                    eye_entry("stern", "Stern"),
                    eye_entry("wide", "Wide"),
                    eye_entry("squint", "Rogue Squint"),
                ],
                "brows": [
                    {"id": "classic", "name": "Classic", "tint": "hair", "faces": {"head_front": "layers/brows/classic"}},
                    {"id": "thick", "name": "Thick", "tint": "hair", "faces": {"head_front": "layers/brows/thick"}},
                    {"id": "arched", "name": "Arched", "tint": "hair", "faces": {"head_front": "layers/brows/arched"}},
                    {"id": "furrowed", "name": "Furrowed", "tint": "hair", "faces": {"head_front": "layers/brows/furrowed"}},
                    {"id": "thin", "name": "Thin", "tint": "hair", "faces": {"head_front": "layers/brows/thin"}},
                ],
                "mouth": [
                    {"id": "neutral", "name": "Neutral", "tint": "none", "faces": {"head_front": "layers/mouth/neutral"}},
                    {"id": "smile", "name": "Smile", "tint": "none", "faces": {"head_front": "layers/mouth/smile"}},
                    {"id": "smirk", "name": "Smirk", "tint": "none", "faces": {"head_front": "layers/mouth/smirk"}},
                    {"id": "grim", "name": "Grim", "tint": "none", "faces": {"head_front": "layers/mouth/grim"}},
                    {"id": "scowl", "name": "Scowl", "tint": "none", "faces": {"head_front": "layers/mouth/scowl"}},
                ],
                "facial_hair": [
                    {"id": "stubble", "name": "Stubble", "tint": "hair", "faces": {"head_front": "layers/facial_hair/stubble_front"}},
                    {"id": "mustache", "name": "Mustache", "tint": "hair", "faces": {"head_front": "layers/facial_hair/mustache_front"}},
                    {"id": "goatee", "name": "Goatee", "tint": "hair", "faces": {"head_front": "layers/facial_hair/goatee_front"}},
                    {"id": "full_beard", "name": "Full Beard", "tint": "hair", "faces": {"head_front": "layers/facial_hair/full_beard_front", "head_side_l": "layers/facial_hair/full_beard_side", "head_side_r": "layers/facial_hair/full_beard_side"}},
                    {"id": "elder_beard", "name": "Elder Beard", "tint": "hair", "faces": {"head_front": "layers/facial_hair/elder_beard_front", "head_side_l": "layers/facial_hair/elder_beard_side", "head_side_r": "layers/facial_hair/elder_beard_side"}},
                ],
                "hair": [
                    hair_entry("bangs", "Layered Bangs"),
                    hair_entry("spiky", "Spiky"),
                    hair_entry("side_sweep", "Side Sweep"),
                    hair_entry("bob", "Framed Bob"),
                    hair_entry("scholar", "Scholar Part"),
                    hair_entry("mohawk", "Mohawk"),
                    hair_entry("shaved", "Buzz Cut"),
                    hair_entry("bald", "Bald"),
                ],
                "accessory": [
                    {"id": "glasses_round", "name": "Round Glasses", "tint": "accent", "faces": {"head_front": "layers/accessories/glasses_round_front", "head_side_l": "layers/accessories/glasses_round_side", "head_side_r": "layers/accessories/glasses_round_side"}},
                    {"id": "glasses_square", "name": "Square Glasses", "tint": "accent", "faces": {"head_front": "layers/accessories/glasses_square_front", "head_side_l": "layers/accessories/glasses_square_side", "head_side_r": "layers/accessories/glasses_square_side"}},
                    {"id": "monocle", "name": "Gold Monocle", "tint": "none", "faces": {"head_front": "layers/accessories/monocle_front"}},
                    {"id": "eyepatch_l", "name": "Eyepatch", "tint": "none", "faces": {"head_front": "layers/accessories/eyepatch_l_front", "head_side_l": "layers/accessories/eyepatch_l_side", "head_side_r": "layers/accessories/eyepatch_l_side"}},
                    {"id": "bandana_mask", "name": "Outlaw Mask", "tint": "accent", "faces": {"head_front": "layers/accessories/bandana_mask_front", "head_side_l": "layers/accessories/bandana_mask_side", "head_side_r": "layers/accessories/bandana_mask_side"}},
                    {"id": "headband", "name": "Headband", "tint": "accent", "faces": {"head_front": "layers/accessories/headband_front", "head_side_l": "layers/accessories/headband_side", "head_side_r": "layers/accessories/headband_side", "head_back": "layers/accessories/headband_side"}},
                    {"id": "circlet", "name": "Circlet", "tint": "none", "faces": {"head_front": "layers/accessories/circlet_front", "head_side_l": "layers/accessories/circlet_side", "head_side_r": "layers/accessories/circlet_side"}},
                ],
            },
            "brute": {
                "skin_palette": ["#7A9A50", "#62823E", "#8A9C5A", "#5A7044"],
                "hair_palette": ["#2B2624", "#4A3628", "#5E5852"],
                "eye_palette":  ["#E84832", "#F2A838", "#E6DE62"],
                "accent_palette": ["#E8E2D6", "#C84232", "#383430"],
                "base_skin": [
                    {
                        "id": "brute_rough", "name": "Brute", "tint": "skin",
                        "faces": {
                            "head_front": "layers/skin/brute_front",
                            "head_top": "layers/skin/brute_top",
                            "head_side_l": "layers/skin/brute_side",
                            "head_side_r": "layers/skin/brute_side",
                            "head_back": "layers/skin/brute_back",
                        },
                    }
                ],
                "complexion": [
                    {"id": "dirt", "name": "Grime", "tint": "none", "faces": {"head_front": "layers/complexion/dirt"}},
                ],
                "marking": [
                    {"id": "warpaint_ash", "name": "Ash Warpaint", "tint": "accent", "faces": {"head_front": "layers/marking/warpaint_ash"}},
                    {"id": "warpaint_stripes", "name": "War Stripes", "tint": "accent", "faces": {"head_front": "layers/marking/warpaint_stripes"}},
                    {"id": "scar_eye", "name": "Battle Scar", "tint": "none", "faces": {"head_front": "layers/marking/scar_eye"}},
                ],
                "eyes": [eye_entry("brute", "Fierce")],
                "brows": [{"id": "furrowed", "name": "Furrowed", "tint": "hair", "faces": {"head_front": "layers/brows/furrowed"}}],
                "mouth": [
                    {"id": "tusks", "name": "Tusks", "tint": "none", "faces": {"head_front": "layers/mouth/tusks"}},
                    {"id": "scowl", "name": "Snarl", "tint": "none", "faces": {"head_front": "layers/mouth/scowl"}},
                ],
                "facial_hair": [
                    {"id": "stubble", "name": "Stubble", "tint": "hair", "faces": {"head_front": "layers/facial_hair/stubble_front"}},
                ],
                "hair": [hair_entry("bald", "Bald"), hair_entry("mohawk", "Mohawk"), hair_entry("shaved", "Shaved")],
                "accessory": [
                    {"id": "headband", "name": "War Band", "tint": "accent", "faces": {"head_front": "layers/accessories/headband_front", "head_side_l": "layers/accessories/headband_side", "head_side_r": "layers/accessories/headband_side", "head_back": "layers/accessories/headband_side"}},
                    {"id": "eyepatch_l", "name": "Eyepatch", "tint": "none", "faces": {"head_front": "layers/accessories/eyepatch_l_front", "head_side_l": "layers/accessories/eyepatch_l_side", "head_side_r": "layers/accessories/eyepatch_l_side"}},
                ],
            },
            "skeleton": {
                "skin_palette": ["#DED6BE", "#C8BE9E", "#C4D2B4", "#B8B0DE"],
                "hair_palette": ["#585460"],
                "eye_palette":  ["#2A2428", "#9B64F5", "#6CF0D8", "#F0A840"],
                "accent_palette": ["#9B64F5", "#6CF0D8", "#7E3A32"],
                "base_skin": [
                    {
                        "id": "skull_bone", "name": "Bone", "tint": "skin",
                        "faces": {
                            "head_front": "layers/skin/skeleton_front",
                            "head_top": "layers/skin/skeleton_top",
                            "head_side_l": "layers/skin/skeleton_side",
                            "head_side_r": "layers/skin/skeleton_side",
                            "head_back": "layers/skin/skeleton_back",
                        },
                    }
                ],
                "complexion": [
                    {"id": "crypt_moss", "name": "Crypt Moss", "tint": "none", "faces": {"head_front": "layers/complexion/crypt_moss"}},
                ],
                "marking": [
                    {"id": "skull_crack", "name": "Cranial Crack", "tint": "none", "faces": {"head_front": "layers/marking/skull_crack"}},
                    {"id": "arcane_rune", "name": "Arcane Brand", "tint": "accent", "blend": "additive", "faces": {"head_front": "layers/marking/arcane_rune"}},
                ],
                "eyes": [eye_entry("skull", "Hollow Sockets")],
                "brows": [],
                "mouth": [{"id": "skull_teeth", "name": "Grin", "tint": "none", "faces": {"head_front": "layers/mouth/skull_teeth"}}],
                "facial_hair": [],
                "hair": [],
                "accessory": [
                    {"id": "headband", "name": "Tattered Band", "tint": "accent", "faces": {"head_front": "layers/accessories/headband_front", "head_side_l": "layers/accessories/headband_side", "head_side_r": "layers/accessories/headband_side", "head_back": "layers/accessories/headband_side"}},
                ],
            },
            "cow": {
                "skin_palette": ["#F2ECE0", "#D6B284", "#8E5A38", "#A44E32", "#343238"],
                "hair_palette": ["#322E2C"],
                "eye_palette": ["#3E281C", "#5C3C24", "#282220"],
                "accent_palette": ["#2A282E", "#8E4E2E", "#F2ECE0", "#583824"],
                "base_skin": [
                    {
                        "id": "cow_hide", "name": "Hide", "tint": "skin",
                        "faces": {
                            "body_side_r": "layers/cow/hide_body",
                            "body_side_l": "layers/cow/hide_body",
                            "body_back":   "layers/cow/hide_body",
                            "body_front":  "layers/cow/hide_body",
                            "body_top":    "layers/cow/hide_top",
                            "neck_top":    "layers/cow/hide_top",
                            "head_top":    "layers/cow/hide_top",
                            "neck_side_r": "layers/cow/hide_side",
                            "neck_side_l": "layers/cow/hide_side",
                            "head_side_r": "layers/cow/hide_side",
                            "head_side_l": "layers/cow/hide_side",
                            "neck_front":  "layers/cow/hide_front",
                            "head_front":  "layers/cow/hide_front",
                            "head_back":   "layers/cow/hide_front",
                        },
                    }
                ],
                "complexion": [],
                "marking": [
                    cow_mark_entry("holstein", "Holstein Patches"),
                    cow_mark_entry("spots_small", "Speckled Spots"),
                    cow_mark_entry("belted", "Belted Galloway"),
                    cow_mark_entry("hereford", "Hereford Blaze"),
                ],
                "eyes": [
                    {
                        "id": "gentle", "name": "Gentle", "tint": "eye", "blend": "alpha",
                        "faces": {"head_front": {"base": "layers/cow/eyes_gentle_sclera", "tintable": "layers/cow/eyes_gentle_iris"}},
                    },
                    {
                        "id": "sleepy", "name": "Sleepy", "tint": "eye", "blend": "alpha",
                        "faces": {"head_front": {"base": "layers/cow/eyes_sleepy_sclera", "tintable": "layers/cow/eyes_sleepy_iris"}},
                    },
                ],
                "brows": [],
                "mouth": [
                    {"id": "snout_pink", "name": "Rosy Snout", "tint": "none", "faces": {"snout_front": "layers/cow/snout_pink"}},
                    {"id": "snout_cream", "name": "Cream Snout", "tint": "none", "faces": {"snout_front": "layers/cow/snout_cream"}},
                    {"id": "snout_dark", "name": "Dark Snout", "tint": "none", "faces": {"snout_front": "layers/cow/snout_dark"}},
                ],
                "facial_hair": [],
                "hair": [],
                "accessory": [
                    {
                        "id": "cowbell", "name": "Brass Cowbell", "tint": "none",
                        "faces": {
                            "neck_front":  "layers/cow/bell_front",
                            "neck_side_r": "layers/cow/bell_side",
                            "neck_side_l": "layers/cow/bell_side",
                        },
                    }
                ],
            },
            "sheep": {
                "skin_palette": ["#EFE8D8", "#F7F4EC", "#DFD2B8", "#EFE8D8", "#A4A2A0", "#A87E5A", "#3E3B40"],
                "hair_palette": ["#3E3632", "#E6DDD0", "#7A5C46"],
                "eye_palette": ["#3E2E22", "#6A5034", "#2A2420"],
                "accent_palette": ["#E6C44A", "#D86A6A", "#6898D8"],
                "base_skin": [
                    {
                        "id": "sheep_fleece", "name": "Wool Fleece", "tint": "skin",
                        "faces": {
                            "body_side_r":    "layers/sheep/wool",
                            "body_side_l":    "layers/sheep/wool",
                            "body_back":      "layers/sheep/wool",
                            "body_front":     "layers/sheep/wool",
                            "body_top":       "layers/sheep/wool_top",
                            "neck_side_r":    "layers/sheep/wool",
                            "neck_side_l":    "layers/sheep/wool",
                            "neck_front":     "layers/sheep/wool",
                            "neck_top":       "layers/sheep/wool_top",
                            "fleece_a_r":     "layers/sheep/wool",
                            "fleece_a_l":     "layers/sheep/wool",
                            "fleece_a_back":  "layers/sheep/wool",
                            "fleece_a_front": "layers/sheep/wool",
                            "fleece_a_top":   "layers/sheep/wool_top",
                            "fleece_b_r":     "layers/sheep/wool",
                            "fleece_b_l":     "layers/sheep/wool",
                            "fleece_b_back":  "layers/sheep/wool",
                            "fleece_b_front": "layers/sheep/wool",
                            "fleece_b_top":   "layers/sheep/wool_top",
                            "poll_front":     "layers/sheep/wool",
                            "poll_top":       "layers/sheep/wool_top",
                            "head_front":     {"tintable": "layers/sheep/face_base", "tint": "hair"},
                            "head_side_r":    {"tintable": "layers/sheep/face_base", "tint": "hair"},
                            "head_side_l":    {"tintable": "layers/sheep/face_base", "tint": "hair"},
                            "head_top":       {"tintable": "layers/sheep/face_base", "tint": "hair"},
                            "head_back":      {"tintable": "layers/sheep/face_base", "tint": "hair"},
                        },
                    }
                ],
                "complexion": [],
                "marking": [],
                "eyes": [
                    {
                        "id": "sheep_eye", "name": "Gentle Eyes", "tint": "eye", "blend": "alpha",
                        "faces": {
                            "head_side_r": {"base": "layers/sheep/eye_sclera", "tintable": "layers/sheep/eye_iris"},
                            "head_side_l": {"base": "layers/sheep/eye_sclera", "tintable": "layers/sheep/eye_iris"},
                        },
                    }
                ],
                "brows": [],
                "mouth": [
                    {"id": "sheep_nose", "name": "Pink Nose", "tint": "none", "faces": {"head_front": "layers/sheep/nose"}},
                ],
                "facial_hair": [],
                "hair": [],
                "accessory": [
                    {
                        "id": "meadow_flowers", "name": "Meadow Flowers", "tint": "none",
                        "faces": {
                            "body_top":     "layers/sheep/flowers",
                            "fleece_a_top": "layers/sheep/flowers",
                            "fleece_b_top": "layers/sheep/flowers",
                        },
                    },
                    {
                        "id": "cowbell", "name": "Flock Bell", "tint": "none",
                        "faces": {
                            "neck_front":  "layers/cow/bell_front",
                            "neck_side_r": "layers/cow/bell_side",
                            "neck_side_l": "layers/cow/bell_side",
                        },
                    },
                ],
            },
            "horse": {
                "skin_palette": ["#8A5632", "#A4522E", "#D8B064", "#C89B58", "#A4AAB4", "#583824", "#2E2D34"],
                "hair_palette": ["#2A2220", "#583A26", "#E8DEC8"],
                "eye_palette": ["#3E281C", "#7A5026", "#6CA8D8"],
                "accent_palette": ["#F4EFE6", "#E8E0D2", "#FFFFFF"],
                "base_skin": [
                    {
                        "id": "horse_coat", "name": "Glossy Coat", "tint": "skin",
                        "faces": {
                            "body_side_r": "layers/horse/coat_body",
                            "body_side_l": "layers/horse/coat_body",
                            "body_back":   "layers/horse/coat_body",
                            "body_front":  "layers/horse/coat_body",
                            "body_top":    "layers/horse/coat_top",
                            "neck_top":    "layers/horse/coat_top",
                            "head_top":    "layers/horse/coat_top",
                            "neck_side_r": "layers/horse/coat_side",
                            "neck_side_l": "layers/horse/coat_side",
                            "head_side_r": "layers/horse/coat_side",
                            "head_side_l": "layers/horse/coat_side",
                            "neck_front":  "layers/horse/coat_front",
                            "head_front":  "layers/horse/coat_front",
                            "head_back":   "layers/horse/coat_front",
                            "snout_front": {"base": "layers/horse/snout", "tint": "none"},
                        },
                    }
                ],
                "complexion": [
                    horse_face_entry("blaze", "White Blaze"),
                    horse_face_entry("star", "Forehead Star"),
                    horse_face_entry("stripe", "Thin Stripe"),
                ],
                "marking": [
                    horse_mark_entry("dappled", "Dappled Grey"),
                    horse_mark_entry("pinto", "Pinto Patches"),
                    horse_mark_entry("appaloosa", "Appaloosa Spots"),
                ],
                "eyes": [
                    {
                        "id": "horse_eye", "name": "Equine Eyes", "tint": "eye", "blend": "alpha",
                        "faces": {
                            "head_side_r": {"base": "layers/horse/eye_sclera", "tintable": "layers/horse/eye_iris"},
                            "head_side_l": {"base": "layers/horse/eye_sclera", "tintable": "layers/horse/eye_iris"},
                        },
                    }
                ],
                "brows": [],
                "mouth": [],
                "facial_hair": [],
                "hair": [],
                "accessory": [
                    {
                        "id": "bridle", "name": "Leather Bridle", "tint": "none",
                        "faces": {
                            "head_side_r": "layers/horse/bridle_side",
                            "head_side_l": "layers/horse/bridle_side",
                            "head_top":    "layers/horse/bridle_top",
                        },
                    }
                ],
            },
        },
    }

    os.makedirs(os.path.dirname(CATALOG_PATH), exist_ok=True)
    with open(CATALOG_PATH, "w", encoding="utf-8") as f:
        json.dump(catalog, f, indent=2)
        f.write("\n")
    print(f"Wrote modular 32x32 layers to {LAYERS_DIR} and catalog to {CATALOG_PATH}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--preview", default="", help="Optional preview contact sheet path.")
    args = ap.parse_args()
    generate_all(args.preview)


if __name__ == "__main__":
    main()
