"""Build BlockQuest's unified modular humanoid models, 3D hair, bone-bound wearables, and textures.

Generates:
  * 32x32 RGBA pixel-art textures -> `assets/textures/models/modular/`
  * Bare base humanoid bodies -> `assets/models/humanoid.bqmodel`, `assets/models/humanoid_female.bqmodel`
  * Tintable 3D hairstyles & beards -> `assets/models/hair/*.bqmodel`
  * Parametric bone-bound & socket wearables (male + `_f` female fits) -> `assets/models/wearables/*.bqmodel`
  * Articulated bone-bound gameplay armor parts -> `assets/models/parts/{chest_plate,leg_guards,boot_soles}.bqmodel`

Usage:
  python code/scripts/make_modular_humanoids.py [--editor PATH]
"""

import argparse
from dataclasses import dataclass
import json
import os
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(CODE)
ASSETS = os.path.join(WORKSPACE, "assets")
TEX_DIR = os.path.join(ASSETS, "textures", "models", "modular")
OUT_JSON_DIR = os.path.join(WORKSPACE, "cache", "modular_models")


# ---- PNG & pixel helpers ------------------------------------------------------------------------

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


def hex_rgba(s):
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


def scale_rgb(c, f):
    return (
        int(clamp(round(c[0] * f))),
        int(clamp(round(c[1] * f))),
        int(clamp(round(c[2] * f))),
        c[3],
    )


def h2(x, y, seed=37):
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0


class Canvas:
    def __init__(self, w=32, h=32, fill=(255, 255, 255, 255)):
        self.w = w
        self.h = h
        self.buf = bytearray(w * h * 4)
        for y in range(h):
            for x in range(w):
                self.set(x, y, fill)

    def set(self, x, y, col):
        if 0 <= x < self.w and 0 <= y < self.h:
            i = (y * self.w + x) * 4
            self.buf[i:i + 4] = bytes(col)

    def get(self, x, y):
        i = (y * self.w + x) * 4
        return tuple(self.buf[i:i + 4])

    def rect(self, x0, y0, x1, y1, col):
        for y in range(max(0, y0), min(self.h, y1)):
            for x in range(max(0, x0), min(self.w, x1)):
                self.set(x, y, col)

    def hline(self, x0, x1, y, col):
        self.rect(x0, y, x1, y + 1, col)

    def save(self, path):
        write_png(path, self.w, self.h, self.buf)


# ---- 32x32 modular textures ---------------------------------------------------------------------

def make_skin_smooth():
    c = Canvas(32, 32, hex_rgba("#FCF8F5"))
    for y in range(32):
        for x in range(32):
            bx, by = x // 2, y // 2
            dx = abs(bx - 7.5) / 8.0
            v = 0.99 - 0.065 * dx * dx - 0.025 * (by / 16.0)
            if (bx + by) % 2 == 0:
                v += 0.008
            c.set(x, y, scale_rgb((255, 253, 251, 255), min(1.0, v)))
    return c


def make_skin_torso(female=False):
    """Bare torso luminance map (`slot: skin`) with collarbone & subtle anatomical shading."""
    c = make_skin_smooth()
    c.rect(7, 3, 13, 5, hex_rgba("#FFFFFF"))
    c.rect(19, 3, 25, 5, hex_rgba("#FFFFFF"))
    c.rect(14, 4, 18, 8, hex_rgba("#E6D4CA"))
    if not female:
        c.rect(4, 13, 14, 15, hex_rgba("#E8D6CC"))
        c.rect(18, 13, 28, 15, hex_rgba("#E8D6CC"))
        c.rect(15, 9, 17, 25, hex_rgba("#EADAD0"))
    return c


def make_skin_hand():
    c = make_skin_smooth()
    for x in (8, 16, 24):
        c.rect(x, 20, x + 2, 32, hex_rgba("#DCC8BE"))
    c.hline(0, 32, 30, hex_rgba("#EADAD0"))
    return c


def make_skin_foot():
    c = make_skin_smooth()
    for x in (8, 14, 20, 25):
        c.rect(x, 24, x + 2, 32, hex_rgba("#DCC8BE"))
    c.hline(0, 32, 29, hex_rgba("#E6D4CA"))
    return c


def make_linen_under():
    """Clean neutral cream-linen undergarment wrap/shorts when outfit slots are unequipped."""
    c = Canvas(32, 32, hex_rgba("#EAE3D6"))
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            v = 0.96 - 0.12 * dx * dx + (0.025 if (bx + by) % 2 == 0 else -0.02)
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, scale_rgb(hex_rgba("#F2ECE0"), v))
    c.rect(0, 0, 32, 2, hex_rgba("#CFC6B6"))
    c.rect(0, 30, 32, 32, hex_rgba("#CFC6B6"))
    return c


def make_base_head_front(female=False):
    """Default bare-head face (`slot: skin`) shown in Editor when no CharacterLook override is active."""
    c = Canvas(32, 32, hex_rgba("#FDFBF9"))
    for y in range(32):
        for x in range(32):
            bx, by = x // 2, y // 2
            dx = abs(bx - 7.5) / 8.0
            dy = max(0.0, (by - 10.0) / 6.0)
            v = 1.0 - 0.075 * dx * dx - 0.055 * dy
            c.set(x, y, scale_rgb((255, 254, 252, 255), min(1.0, v)))
    c.rect(3, 20, 7, 22, hex_rgba("#FCE2DC"))
    c.rect(25, 20, 29, 22, hex_rgba("#FCE2DC"))
    c.rect(15, 18, 17, 21, hex_rgba("#FFFFFF"))
    c.rect(12, 24, 20, 26, hex_rgba("#E8C0BE" if female else "#E2BCB4"))
    c.hline(13, 19, 24, hex_rgba("#DCAEB2" if female else "#D4A8A0"))

    sclera = hex_rgba("#F4FBFF")
    lash = hex_rgba("#1A0E0C")
    brow = hex_rgba("#4E2616")
    iris_lo = hex_rgba("#0B5E2E" if female else "#124688")
    iris_mid = hex_rgba("#18A852" if female else "#2478D8")
    iris_hi = hex_rgba("#30F080" if female else "#52B8FF")
    pupil = hex_rgba("#073A1B" if female else "#0B264C")

    y0 = 12 if female else 13
    c.rect(4, y0 - 3, 12, y0 - 1, brow)
    c.rect(20, y0 - 3, 28, y0 - 1, brow)
    for (x0, ix) in ((4, 7), (20, 21)):
        c.rect(x0, y0, x0 + 8, 19, sclera)
        c.rect(ix, y0, ix + 4, 19, iris_mid)
        c.rect(ix, y0, ix + 4, y0 + 3, iris_lo)
        c.rect(ix + 1, 16, ix + 3, 19, iris_hi)
        c.rect(ix + 1, 14, ix + 3, 17, pupil)
        c.rect(ix, y0 + 1, ix + 2, y0 + 3, hex_rgba("#FFFFFF"))
        c.rect(x0, y0 - 1, x0 + 8, y0 + 1, lash)
    if female:
        c.rect(2, 16, 4, 18, lash)
        c.rect(28, 16, 30, 18, lash)
    return c


def make_base_head_side(left=False):
    c = make_skin_smooth()
    for y in range(15, 23):
        for fx in range(7, 13):
            x = fx if left else (31 - fx)
            c.set(x, y, hex_rgba("#E2CCC0") if (9 <= fx <= 10 and 17 <= y <= 20) else hex_rgba("#FFF8F2"))
    return c


def make_hair_luminance(top=False, braid=False):
    """Luminance-shaded 2x2 pixel-art hair (`slot: primary` -> tinted by `look.hairColor`!).
    Bright highlights reach #FFFFFF and shadows dip to #9A928C so multiplying by any hair color
    (ginger, blonde, chestnut, raven, silver, auburn, blue) produces rich multi-tone pixel locks!
    """
    hi = hex_rgba("#FFFFFF")
    bright = hex_rgba("#EBE7E2")
    mid = hex_rgba("#D2CCC6")
    deep = hex_rgba("#B5AEA6")
    shadow = hex_rgba("#948C84")
    c = Canvas(32, 32, mid)

    if top:
        tones = [deep, mid, bright, hi, bright, mid, deep, bright, hi, hi, bright, mid, deep, bright, mid, deep]
        for by in range(16):
            for bx in range(16):
                col = tones[bx]
                if by in (0, 15):
                    col = mix(col, shadow, 0.38)
                elif 3 <= by <= 11 and col in (bright, hi):
                    col = mix(col, hi, 0.5)
                c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
        return c

    if braid:
        for by in range(16):
            for bx in range(16):
                weave = (bx // 3 + by // 2) % 3
                col = (hi if (by % 4 < 2) else bright) if weave == 0 else (mid if weave == 1 else deep)
                if bx in (0, 15) or by % 4 == 3:
                    col = mix(col, shadow, 0.4)
                c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
        return c

    tones = [deep, mid, bright, hi, bright, mid, deep, mid, bright, hi, bright, mid, deep, bright, mid, deep]
    for by in range(16):
        crown = max(0.0, 1.0 - abs(by - 4.0) / 6.5)
        for bx in range(16):
            col = mix(tones[bx], hi, 0.35 * crown)
            if by >= 13:
                col = mix(col, shadow, 0.35 * (by - 12))
            if h2(bx, by, 91) > 0.82:
                col = mix(col, bright, 0.35)
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    return c


def make_ribbon_luminance():
    """Luminance ribbon/bow/stole texture (`slot: accent` -> tinted by `look.accentColor`!)."""
    c = Canvas(32, 32, hex_rgba("#D8DCE2"))
    for by in range(16):
        for bx in range(16):
            d = abs(bx - 7.5) / 8.0
            v = 0.84 + 0.16 * d
            if by in (1, 2):
                v = min(1.0, v + 0.12)
            elif by >= 13:
                v *= 0.76
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, scale_rgb((255, 255, 255, 255), v))
    return c


def fill_plaid_weave(c, side=False, quilted=False):
    for by in range(16):
        for bx in range(16):
            v = 0.93
            if quilted:
                diag = (bx + by) % 4 == 0 or (bx - by) % 4 == 0
                v = 0.85 if diag else 0.97
            else:
                gx, gy = (bx // 2) % 2, (by // 2) % 2
                if gx == 0 and gy == 0:
                    v += 0.06
                elif gx == 1 and gy == 1:
                    v -= 0.07
            if h2(bx, by, 42) > 0.76:
                v -= 0.05
            elif h2(bx, by, 77) > 0.80:
                v += 0.04
            dx = abs(bx - 7.5) / 8.0
            v -= 0.11 * dx * dx
            if side:
                v -= 0.05
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, scale_rgb((255, 255, 255, 255), max(0.55, min(1.0, v))))


def make_tunic_upper(style="laced"):
    """Upper chest texture (`slot: primary`) with alpha-cutout collar revealing real `skin` body!"""
    c = Canvas(32, 32, hex_rgba("#EAEFEA"))
    fill_plaid_weave(c, quilted=(style == "quilted"))
    transparent = (0, 0, 0, 0)
    trim = hex_rgba("#A6B0B6")
    trim_dark = hex_rgba("#8A949C")

    if style == "scoop":
        c.rect(7, 0, 25, 9, trim)
        c.rect(9, 9, 23, 13, trim)
        c.rect(11, 13, 21, 15, trim)
        c.rect(8, 0, 24, 8, trim_dark)
        c.rect(10, 8, 22, 12, trim_dark)
        c.rect(9, 0, 23, 7, transparent)
        c.rect(11, 7, 21, 11, transparent)
        c.rect(13, 11, 19, 13, transparent)
    elif style == "quilted":
        c.rect(10, 0, 22, 10, trim_dark)
        c.rect(12, 0, 20, 8, transparent)
        c.rect(15, 10, 17, 32, hex_rgba("#9AA0A8"))
        for y in (13, 19, 25):
            c.rect(14, y, 18, y + 2, hex_rgba("#F2D678"))  # brass doublet buttons
    else:  # "laced"
        c.rect(9, 0, 23, 6, trim)
        c.rect(11, 6, 21, 11, trim)
        c.rect(13, 11, 19, 17, trim)
        c.rect(10, 0, 22, 5, trim_dark)
        c.rect(12, 5, 20, 10, trim_dark)
        c.rect(14, 10, 18, 16, trim_dark)
        c.rect(11, 0, 21, 5, transparent)
        c.rect(13, 5, 19, 9, transparent)
        c.rect(14, 9, 18, 12, transparent)
        c.rect(13, 12, 19, 13, hex_rgba("#F4EFE6"))
        c.rect(13, 15, 19, 16, hex_rgba("#F4EFE6"))
    return c


def make_tunic_mid(front=True, side=False, quilted=False):
    c = Canvas(32, 32, hex_rgba("#EAEFEA"))
    fill_plaid_weave(c, side=side, quilted=quilted)
    if front and quilted:
        c.rect(15, 0, 17, 32, hex_rgba("#9AA0A8"))
        for y in (5, 13, 21):
            c.rect(14, y, 18, y + 2, hex_rgba("#F2D678"))
    elif front:
        c.rect(3, 5, 29, 8, hex_rgba("#AEB8B4"))
        for bx in (5, 8, 10):
            c.rect(bx * 2, 12, bx * 2 + 2, 27, hex_rgba("#C2CCC8"))
    return c


def make_tunic_skirt(asymmetric=False, front=True, side_kind="even"):
    """Alpha-cutout pixel-stepped tunic hem (`slot: primary`)."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    temp = Canvas(32, 32)
    fill_plaid_weave(temp, side=(side_kind != "even"))
    if asymmetric:
        if side_kind == "right":
            hem = [26, 28, 28, 26, 26, 28, 30, 30, 28, 26, 26, 28, 28, 26, 26, 26]
        elif side_kind == "left":
            hem = [18, 18, 16, 16, 14, 14, 16, 16, 18, 18, 16, 16, 16, 18, 18, 18]
        elif front:
            hem = [26, 30, 30, 26, 22, 16, 12, 10, 10, 10, 12, 12, 14, 14, 16, 18]
        else:
            hem = [18, 16, 16, 14, 14, 14, 14, 16, 16, 18, 20, 22, 24, 26, 28, 26]
    else:
        if side_kind != "even":
            hem = [24, 26, 26, 24, 24, 26, 26, 24, 24, 24, 26, 26, 24, 24, 24, 24]
        elif front:
            hem = [24, 26, 26, 24, 22, 20, 14, 10, 10, 14, 20, 22, 24, 26, 26, 24]
        else:
            hem = [24, 24, 26, 26, 24, 22, 20, 18, 18, 20, 22, 24, 26, 26, 24, 24]

    border = hex_rgba("#A8B4B8")
    for bx in range(16):
        h = hem[bx]
        for y in range(h):
            for dx in range(2):
                x = bx * 2 + dx
                col = temp.get(x, y)
                if y < 2:
                    col = hex_rgba("#AAB4B8")
                elif y >= h - 2:
                    col = mix(col, border, 0.65)
                c.set(x, y, col)
    return c


def make_sleeve():
    c = make_tunic_mid(front=False)
    c.rect(0, 22, 32, 25, hex_rgba("#A4B0B6"))
    c.rect(0, 25, 32, 30, hex_rgba("#FAFDFB"))
    c.rect(0, 30, 32, 32, hex_rgba("#B8C2C8"))
    return c


def make_trouser():
    c = Canvas(32, 32, hex_rgba("#ECE8E4"))
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            v = 0.96 - 0.15 * dx * dx
            r = h2(bx // 2, by // 2, 131)
            if r > 0.72:
                v -= 0.10
            elif r < 0.22:
                v += 0.05
            if by <= 1:
                v -= 0.07
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, scale_rgb((255, 252, 248, 255), max(0.56, min(1.0, v))))
    return c


def make_belt_leather():
    hi, mid, lo, dark = hex_rgba("#7E5438"), hex_rgba("#5E3C26"), hex_rgba("#462B1A"), hex_rgba("#2E1B10")
    c = Canvas(32, 32, mid)
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            col = mix(hi, mid, dx * 0.85)
            if by <= 2:
                col = hi if by > 0 else dark
            elif by >= 13:
                col = dark
            elif (bx // 2 + by // 2) % 2 == 0:
                col = mix(col, lo, 0.25)
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    return c


def make_buckle_brass():
    hi, mid, lo, hole = hex_rgba("#F6DA78"), hex_rgba("#CFA646"), hex_rgba("#9A742A"), hex_rgba("#3B2416")
    c = Canvas(32, 32, mid)
    c.rect(0, 0, 32, 4, hi)
    c.rect(0, 28, 32, 32, lo)
    c.rect(0, 0, 4, 32, hi)
    c.rect(28, 0, 32, 32, lo)
    c.rect(8, 8, 24, 24, hole)
    c.rect(14, 13, 24, 19, hi)
    return c


def make_belt_sash():
    """Luminance-shaded woven sash belt (`slot: primary`, default forest green #2B5934)."""
    c = Canvas(32, 32, hex_rgba("#E0E6E0"))
    for by in range(16):
        for bx in range(16):
            v = 0.94 - 0.14 * (abs(bx - 7.5) / 8.0)
            if (bx // 2 + by // 2) % 2 == 0:
                v += 0.05
            if by <= 2:
                v = min(1.0, v + 0.12)
            elif by >= 13:
                v *= 0.72
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, scale_rgb((255, 255, 255, 255), v))
    return c


def make_bandage_wrap(clean=False):
    c = Canvas(32, 32, hex_rgba("#FCFBF9"))
    if clean:
        c.rect(2, 2, 30, 30, hex_rgba("#FFFFFF"))
        c.rect(11, 4, 21, 28, hex_rgba("#F5F2EE"))
        return c
    for by in range(16):
        for bx in range(16):
            seam = ((by * 2 + bx // 3) % 7 == 0)
            if by in (0, 15):
                col = hex_rgba("#DCE0E6")
            elif seam:
                col = hex_rgba("#E4E7EC")
            else:
                col = hex_rgba("#FFFFFF") if ((bx + by) % 2 == 0) else hex_rgba("#F6F8FA")
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    return c


def make_bracer_leather():
    hi, mid, lo, strap = hex_rgba("#8E5E3E"), hex_rgba("#6E462C"), hex_rgba("#50311D"), hex_rgba("#3A2214")
    c = Canvas(32, 32, mid)
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            col = mix(hi, mid, min(1.0, dx * 0.9 + 0.15))
            if by in (0, 1, 7, 8, 14, 15):
                col = strap if by in (0, 7, 15) else lo
            elif h2(bx // 2, by // 2, 177) > 0.74:
                col = mix(col, lo, 0.3)
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    return c


def make_glove_brown():
    hi, mid, lo, dark = hex_rgba("#946444"), hex_rgba("#764C30"), hex_rgba("#5C3922"), hex_rgba("#432816")
    c = Canvas(32, 32, mid)
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            col = mix(hi, mid, min(1.0, dx * 0.9 + 0.2))
            if by <= 2:
                col = lo if by == 0 else hi
            elif by >= 13:
                col = dark if by == 15 else lo
            elif (bx // 2 + by // 2) % 3 == 0:
                col = mix(col, lo, 0.25)
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    for kx in (6, 14, 22):
        c.rect(kx, 16, kx + 4, 22, hi)
    return c


def make_boot_cuff(palette="grey"):
    if palette == "grey":
        hi, mid, lo, dark = hex_rgba("#8C9098"), hex_rgba("#72767E"), hex_rgba("#585C64"), hex_rgba("#3E4148")
    elif palette == "plate":
        hi, mid, lo, dark = hex_rgba("#C8D0DA"), hex_rgba("#9AA2AE"), hex_rgba("#727A86"), hex_rgba("#4A505A")
    else:
        hi, mid, lo, dark = hex_rgba("#826A58"), hex_rgba("#665244"), hex_rgba("#4E3E33"), hex_rgba("#352922")
    c = Canvas(32, 32, mid)
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            col = mix(hi, mid, dx * 0.85)
            if by <= 2:
                col = hi if by > 0 else lo
            elif by >= 13:
                col = dark
            elif h2(bx // 2, by // 2, 205) > 0.72:
                col = mix(col, lo, 0.4)
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    c.rect(14, 0, 18, 10, dark)
    return c


def make_boot(palette="grey", front=False):
    if palette == "grey":
        hi, mid, lo, dark, sole = (hex_rgba("#868A92"), hex_rgba("#6A6E76"), hex_rgba("#50545C"), hex_rgba("#3A3D44"), hex_rgba("#27292E"))
    elif palette == "plate":
        hi, mid, lo, dark, sole = (hex_rgba("#C2CAD4"), hex_rgba("#949CA8"), hex_rgba("#6E7580"), hex_rgba("#4C525C"), hex_rgba("#2A2E34"))
    else:
        hi, mid, lo, dark, sole = (hex_rgba("#766458"), hex_rgba("#5C4E44"), hex_rgba("#463B34"), hex_rgba("#332B26"), hex_rgba("#221D1A"))
    c = Canvas(32, 32, mid)
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            if by >= 13:
                col = sole
            elif by >= 10:
                col = dark
            else:
                col = mix(hi, mid, min(1.0, dx * 0.8 + by / 22.0))
                if h2(bx // 2, by // 2, 311) > 0.72:
                    col = mix(col, lo, 0.45)
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    if front:
        c.rect(12, 2, 20, 15, mix(hi, hex_rgba("#FFFFFF"), 0.22))
        if palette == "brown":
            c.rect(4, 12, 28, 16, dark)
            c.rect(13, 11, 19, 17, hex_rgba("#CFA646"))
            c.rect(15, 13, 17, 15, dark)
        c.rect(4, 19, 28, 23, lo)
        c.rect(4, 23, 28, 26, dark)
    return c


def generate_textures():
    textures = {
        "skin_smooth": make_skin_smooth(),
        "skin_torso_m": make_skin_torso(female=False),
        "skin_torso_f": make_skin_torso(female=True),
        "skin_hand": make_skin_hand(),
        "skin_foot": make_skin_foot(),
        "linen_under": make_linen_under(),
        "base_head_front_m": make_base_head_front(female=False),
        "base_head_front_f": make_base_head_front(female=True),
        "base_head_side_l": make_base_head_side(left=True),
        "base_head_side_r": make_base_head_side(left=False),
        "hair_strands": make_hair_luminance(top=False, braid=False),
        "hair_crown": make_hair_luminance(top=True, braid=False),
        "hair_braid": make_hair_luminance(top=False, braid=True),
        "ribbon_accent": make_ribbon_luminance(),
        "tunic_upper_laced": make_tunic_upper("laced"),
        "tunic_upper_scoop": make_tunic_upper("scoop"),
        "tunic_upper_quilted": make_tunic_upper("quilted"),
        "tunic_front": make_tunic_mid(front=True, side=False, quilted=False),
        "tunic_front_quilted": make_tunic_mid(front=True, side=False, quilted=True),
        "tunic_back": make_tunic_mid(front=False, side=False, quilted=False),
        "tunic_back_quilted": make_tunic_mid(front=False, side=False, quilted=True),
        "tunic_side": make_tunic_mid(front=False, side=True, quilted=False),
        "tunic_skirt_split_front": make_tunic_skirt(asymmetric=False, front=True, side_kind="even"),
        "tunic_skirt_split_back": make_tunic_skirt(asymmetric=False, front=False, side_kind="even"),
        "tunic_skirt_split_side": make_tunic_skirt(asymmetric=False, front=False, side_kind="side"),
        "tunic_skirt_asym_front": make_tunic_skirt(asymmetric=True, front=True, side_kind="even"),
        "tunic_skirt_asym_back": make_tunic_skirt(asymmetric=True, front=False, side_kind="even"),
        "tunic_skirt_asym_r": make_tunic_skirt(asymmetric=True, front=False, side_kind="right"),
        "tunic_skirt_asym_l": make_tunic_skirt(asymmetric=True, front=False, side_kind="left"),
        "sleeve": make_sleeve(),
        "trouser": make_trouser(),
        "belt_leather": make_belt_leather(),
        "buckle_brass": make_buckle_brass(),
        "belt_sash": make_belt_sash(),
        "bandage_wrap": make_bandage_wrap(clean=False),
        "cheek_plaster": make_bandage_wrap(clean=True),
        "bracer_leather": make_bracer_leather(),
        "glove_brown": make_glove_brown(),
        "boot_cuff_grey": make_boot_cuff("grey"),
        "boot_front_grey": make_boot("grey", front=True),
        "boot_side_grey": make_boot("grey", front=False),
        "boot_cuff_brown": make_boot_cuff("brown"),
        "boot_front_brown": make_boot("brown", front=True),
        "boot_side_brown": make_boot("brown", front=False),
        "boot_cuff_plate": make_boot_cuff("plate"),
        "boot_front_plate": make_boot("plate", front=True),
        "boot_side_plate": make_boot("plate", front=False),
    }
    for name, canvas in textures.items():
        canvas.save(os.path.join(TEX_DIR, name + ".png"))
    return len(textures)


# ---- Model Builder & Parametric Body Specs ------------------------------------------------------

class Builder:
    def __init__(self, slots=None):
        self.nodes = []
        self.sockets = []
        self.sets = {}
        self.slots = dict(slots or {
            "skin": "#EAC09E",
            "primary": "#4E78AD",
            "accent": "#685040",
            "material": "#A0A4AA",
        })

    def node(self, name, parent=None, pos=(0, 0, 0), prim="none", size=None, offset=None, slot=None,
             color=None, euler=None, rotation=None, scale=None, segments=None, tex=None):
        n = {"name": name, "position": [round(v, 5) for v in pos], "primitive": prim}
        if parent:
            n["parent"] = parent
        if rotation is not None:
            n["rotation"] = list(rotation)
        elif euler is not None:
            n["euler"] = [round(v, 4) for v in euler]
        if scale is not None:
            n["scale"] = list(scale) if isinstance(scale, (list, tuple)) else [scale] * 3
        if prim != "none":
            n["size"] = [round(v, 5) for v in (size or (1, 1, 1))]
            n["offset"] = [round(v, 5) for v in (offset or (0, 0, 0))]
            n["slot"] = slot or ("fixed" if color else "primary")
            if color:
                n["color"] = color
            if segments:
                n["segments"] = segments
            if tex is not None:
                self.set_tex(n, tex)
        self.nodes.append(n)
        return name

    def anchor(self, name, parent="root", pos=(0, 0, 0)):
        """Bone-anchor node (`Primitive::None`): snaps directly to the wearer's bone via `evaluateBound`!"""
        return self.node(name, parent=parent, pos=pos, prim="none")

    @staticmethod
    def set_tex(node, tex):
        faces = [tex] * 6 if isinstance(tex, str) else list(tex)
        assert len(faces) == 6
        node["face_textures"] = [
            None if t is None else {"texture": t, "rotation": 0, "uv": [0, 0, 1, 1]}
            for t in faces
        ]

    def socket(self, name, node, pos, euler=None, rotation=None):
        s = {"name": name, "node": node, "position": [round(v, 5) for v in pos]}
        if rotation is not None:
            s["rotation"] = list(rotation)
        elif euler is not None:
            s["euler"] = list(euler)
        self.sockets.append(s)

    def descendants(self, root):
        out, frontier = [root], [root]
        while frontier:
            kids = [n["name"] for n in self.nodes if n.get("parent") in frontier]
            out += kids
            frontier = kids
        return out

    def json(self):
        return {
            "slot_colors": self.slots,
            "nodes": self.nodes,
            "sockets": self.sockets,
            "sets": self.sets,
        }


@dataclass(frozen=True)
class BodySpec:
    female: bool
    skin_default: str
    hips_size: tuple
    torso_size: tuple
    chest_upper_size: tuple
    head_y: float
    head_size: tuple
    neck_size: tuple
    shoulder_x: float
    arm_y: float
    upper_arm_w: float
    lower_arm_w: float
    hand_w: float
    leg_x: float
    upper_leg_size: tuple
    lower_leg_size: tuple
    foot_size: tuple


MALE_SPEC = BodySpec(
    female=False,
    skin_default="#EAC09E",
    hips_size=(0.436, 0.156, 0.254),
    torso_size=(0.402, 0.426, 0.234),
    chest_upper_size=(0.474, 0.208, 0.252),
    head_y=0.47,
    head_size=(0.356, 0.36, 0.356),  # 0.88 + 0.09 + 0.47 + 0.36 = 1.800 m exact!
    neck_size=(0.164, 0.088, 0.152),
    shoulder_x=0.312,
    arm_y=0.41,
    upper_arm_w=0.128,
    lower_arm_w=0.118,
    hand_w=0.112,
    leg_x=0.122,
    upper_leg_size=(0.196, 0.38, 0.232),
    lower_leg_size=(0.170, 0.36, 0.184),
    foot_size=(0.172, 0.12, 0.246),
)

FEMALE_SPEC = BodySpec(
    female=True,
    skin_default="#F5D0B5",
    hips_size=(0.448, 0.156, 0.256),
    torso_size=(0.340, 0.426, 0.210),
    chest_upper_size=(0.404, 0.200, 0.226),
    head_y=0.47,
    head_size=(0.350, 0.35, 0.350),  # 0.88 + 0.09 + 0.47 + 0.35 = 1.790 m!
    neck_size=(0.140, 0.088, 0.136),
    shoulder_x=0.268,
    arm_y=0.40,
    upper_arm_w=0.108,
    lower_arm_w=0.100,
    hand_w=0.098,
    leg_x=0.122,
    upper_leg_size=(0.204, 0.38, 0.244),
    lower_leg_size=(0.162, 0.36, 0.176),
    foot_size=(0.164, 0.12, 0.238),
)


# ---- 1. Bare Base Humanoid Bodies (`humanoid`, `humanoid_female`) -------------------------------

def build_base_body(sp: BodySpec):
    b = Builder({
        "skin": sp.skin_default,
        "primary": "#88C08E" if sp.female else "#4E78AD",
        "accent": "#6E432A" if sp.female else "#685040",
        "material": "#A0A4AA",
    })

    b.node("root")
    # Modest linen base shorts on hips so an unequipped character looks clean in the customizer
    b.node("hips", "root", (0, 0.88, 0), "box", sp.hips_size, (0, 0.01, 0),
           color="#FFFFFF", tex="modular/linen_under")

    torso_front_tex = "modular/skin_torso_f" if sp.female else "modular/skin_torso_m"
    b.node("torso", "hips", (0, 0.09, 0), "box", sp.torso_size, (0, 0.213, 0),
           slot="skin",
           tex=("modular/skin_smooth", "modular/skin_smooth", "modular/skin_smooth",
                None, "modular/skin_smooth", torso_front_tex))

    b.node("chest_base", "torso", (0, 0.315, 0), "box", sp.chest_upper_size, (0, 0, 0),
           slot="skin",
           tex=("modular/skin_smooth", "modular/skin_smooth", "modular/skin_smooth",
                None, "modular/skin_smooth", torso_front_tex))
    b.node("neck_skin", "torso", (0, 0.445, 0), "box", sp.neck_size, (0, 0, 0),
           slot="skin", tex="modular/skin_smooth")

    if sp.female:
        # Modest neutral linen chest-bandeau on bare female base body (fully covered by any tunic/armor)
        b.node("base_bandeau", "torso", (0, 0.242, -0.024), "box", (0.362, 0.112, 0.208), (0, 0, 0),
               color="#FFFFFF", euler=(-6, 0, 0), tex="modular/linen_under")
    else:
        b.node("base_pecs", "torso", (0, 0.245, -0.008), "box", (0.432, 0.112, 0.244), (0, 0, 0),
               slot="skin", euler=(-2, 0, 0), tex=torso_front_tex)

    head_front = "modular/base_head_front_f" if sp.female else "modular/base_head_front_m"
    b.node("head", "torso", (0, sp.head_y, 0), "box", sp.head_size, (0, sp.head_size[1] * 0.5, 0),
           slot="skin",
           tex=("modular/base_head_side_r", "modular/base_head_side_l", "modular/skin_smooth",
                None, "modular/skin_smooth", head_front))

    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_arm_{side}", "torso", (sgn * sp.shoulder_x, sp.arm_y, 0), "box",
               (sp.upper_arm_w, 0.33, sp.upper_arm_w), (0, -0.165, 0),
               slot="skin", tex="modular/skin_smooth")
        b.node(f"lower_arm_{side}", f"upper_arm_{side}", (0, -0.33, 0), "box",
               (sp.lower_arm_w, 0.27, sp.lower_arm_w), (0, -0.135, 0),
               slot="skin", tex="modular/skin_smooth")
        b.node(f"hand_{side}", f"lower_arm_{side}", (0, -0.27, 0), "box",
               (sp.hand_w, 0.116, sp.hand_w), (0, -0.058, 0),
               slot="skin", tex="modular/skin_hand")

    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_leg_{side}", "hips", (sgn * sp.leg_x, 0, 0), "box",
               sp.upper_leg_size, (0, -0.19, 0), slot="skin", tex="modular/skin_smooth")
        b.node(f"base_short_{side}", f"upper_leg_{side}", (0, -0.075, 0), "box",
               (sp.upper_leg_size[0] + 0.006, 0.16, sp.upper_leg_size[2] + 0.006), (0, 0, 0),
               color="#FFFFFF", tex="modular/linen_under")
        if sp.female:
            b.node(f"thigh_curve_{side}", f"upper_leg_{side}", (sgn * 0.092, -0.135, 0), "box",
                   (0.038, 0.24, 0.214), (0, 0, 0), slot="skin", euler=(0, 0, -sgn * 7),
                   tex="modular/skin_smooth")
        b.node(f"lower_leg_{side}", f"upper_leg_{side}", (0, -0.38, 0), "box",
               sp.lower_leg_size, (0, -0.18, 0), slot="skin", tex="modular/skin_smooth")
        b.node(f"foot_{side}", f"lower_leg_{side}", (0, -0.36, 0), "box",
               sp.foot_size, (0, -0.06, -0.028), slot="skin",
               tex=("modular/skin_smooth", "modular/skin_smooth", "modular/skin_foot",
                    "modular/skin_smooth", "modular/skin_smooth", "modular/skin_foot"))

    # Standard 9 sockets (exact unit-test coordinates on `humanoid`!)
    head_sock_y = 0.18 if not sp.female else 0.175  # 0.88 + 0.09 + 0.47 + 0.18 = 1.620 m!
    hand_r_x = 0.38 - sp.shoulder_x if not sp.female else 0.0
    b.socket("head", "head", (0, head_sock_y, 0))
    b.socket("neck", "torso", (0, 0.40, -0.05))
    b.socket("chest", "torso", (0, 0.08, 0))
    b.socket("back", "torso", (0, 0.03, 0.24 if not sp.female else 0.21))
    b.socket("legs", "hips", (0, -0.46, 0))
    b.socket("feet", "root", (0, 0.08, 0))
    b.socket("hand_r", "hand_r", (hand_r_x, -0.06, -0.14), rotation=(-0.7071068, 0.0, 0.0, 0.7071068))
    b.socket("hand_l", "hand_l", (-hand_r_x if not sp.female else -0.02, -0.06, -0.14))
    b.socket("finger", "hand_r", (0.058, -0.12, -0.14))

    upper = b.descendants("torso")
    b.sets["upper_body"] = upper
    b.sets["lower_body"] = [n for n in b.descendants("hips") if n not in upper] + ["root"]
    fp = []
    for side in ("l", "r"):
        fp += b.descendants(f"upper_arm_{side}")
    b.sets["first_person"] = fp
    return b


# ---- 2. Tintable 3D Hairstyles & 3D Beards (`hair/*.bqmodel`) -----------------------------------

HAIR_TEX = (
    "modular/hair_strands",
    "modular/hair_strands",
    "modular/hair_crown",
    "modular/hair_strands",
    "modular/hair_strands",
    "modular/hair_strands",
)


def hair_builder(preview_hair="#7C4E2A", preview_accent="#244634"):
    b = Builder({"skin": "#EAC09E", "primary": preview_hair, "accent": preview_accent, "material": "#A0A4AA"})
    b.node("root")
    b.anchor("head", "root", (0, 1.44, 0))
    return b


def add_hair_crown_base(b):
    b.node("hair_crown", "head", (0, 0.332, 0.008), "box", (0.378, 0.076, 0.380), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_crown_step", "head", (0, 0.368, 0.010), "box", (0.318, 0.036, 0.322), (0, 0, 0), "primary", tex=HAIR_TEX)


def build_hair_tousled():
    b = hair_builder("#7C4E2A")
    add_hair_crown_base(b)
    b.node("hair_tuft_front", "head", (-0.025, 0.362, -0.156), "box", (0.068, 0.044, 0.072), (0, 0, 0), "primary", euler=(16, 12, -14), tex=HAIR_TEX)
    b.node("hair_bang_top", "head", (0, 0.320, -0.170), "box", (0.372, 0.064, 0.048), (0, 0, 0), "primary", euler=(4, 0, 0), tex=HAIR_TEX)
    b.node("hair_bang_r", "head", (0.128, 0.266, -0.178), "box", (0.122, 0.088, 0.036), (0, 0, 0), "primary", euler=(4, -4, -8), tex=HAIR_TEX)
    b.node("hair_bang_mid_r", "head", (0.038, 0.278, -0.184), "box", (0.106, 0.076, 0.034), (0, 0, 0), "primary", euler=(5, 0, 12), tex=HAIR_TEX)
    b.node("hair_bang_mid_l", "head", (-0.052, 0.292, -0.182), "box", (0.092, 0.058, 0.032), (0, 0, 0), "primary", euler=(5, 0, -14), tex=HAIR_TEX)
    b.node("hair_bang_l", "head", (-0.142, 0.270, -0.177), "box", (0.096, 0.084, 0.036), (0, 0, 0), "primary", euler=(4, 4, 9), tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"hair_temple_{side}", "head", (sgn * 0.176, 0.208, -0.135), "box", (0.044, 0.115, 0.076), (0, 0, 0), "primary", euler=(0, 0, -sgn * 3), tex=HAIR_TEX)
        b.node(f"hair_side_upper_{side}", "head", (sgn * 0.181, 0.258, 0.012), "box", (0.044, 0.145, 0.308), (0, 0, 0), "primary", tex=HAIR_TEX)
        b.node(f"hair_side_back_{side}", "head", (sgn * 0.180, 0.148, 0.075), "box", (0.046, 0.135, 0.195), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_back", "head", (0, 0.205, 0.182), "box", (0.372, 0.245, 0.046), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_back_nape", "head", (0, 0.065, 0.174), "box", (0.305, 0.078, 0.048), (0, 0, 0), "primary", euler=(7, 0, 0), tex=HAIR_TEX)
    return b


def build_hair_side_braid():
    """The signature layered hairstyle + red barrettes + dark-ribbon bow + chest braid!"""
    b = hair_builder("#E27E22", "#1C3828")
    b.anchor("torso", "root", (0, 0.97, 0))
    add_hair_crown_base(b)
    b.node("hair_tuft_a", "head", (0.022, 0.408, -0.008), "box", (0.024, 0.078, 0.030), (0, 0, 0), "primary", euler=(-8, 12, -24), tex=HAIR_TEX)
    b.node("hair_tuft_b", "head", (-0.012, 0.398, -0.004), "box", (0.022, 0.056, 0.026), (0, 0, 0), "primary", euler=(-4, 10, 18), tex=HAIR_TEX)
    b.node("hair_bang_top", "head", (0, 0.320, -0.168), "box", (0.368, 0.068, 0.048), (0, 0, 0), "primary", euler=(4, 0, 0), tex=HAIR_TEX)
    b.node("hair_bang_r", "head", (0.124, 0.254, -0.177), "box", (0.128, 0.102, 0.036), (0, 0, 0), "primary", euler=(4, -4, -6), tex=HAIR_TEX)
    b.node("hair_bang_mid_r", "head", (0.034, 0.270, -0.183), "box", (0.112, 0.084, 0.034), (0, 0, 0), "primary", euler=(4, 0, 10), tex=HAIR_TEX)
    b.node("hair_bang_mid_l", "head", (-0.056, 0.294, -0.181), "box", (0.088, 0.058, 0.032), (0, 0, 0), "primary", euler=(4, 0, -12), tex=HAIR_TEX)
    b.node("hair_bang_l", "head", (-0.146, 0.260, -0.175), "box", (0.086, 0.098, 0.036), (0, 0, 0), "primary", euler=(4, 4, 8), tex=HAIR_TEX)
    b.node("hair_temple_r", "head", (0.174, 0.180, -0.142), "box", (0.046, 0.142, 0.072), (0, 0, 0), "primary", euler=(0, 0, -4), tex=HAIR_TEX)
    b.node("hair_temple_l", "head", (-0.174, 0.186, -0.142), "box", (0.046, 0.132, 0.072), (0, 0, 0), "primary", euler=(0, 0, 4), tex=HAIR_TEX)
    b.node("hair_clip_r", "head", (0.084, 0.314, -0.198), "box", (0.082, 0.020, 0.018), (0, 0, 0), color="#CF3226")
    b.node("hair_clip_l", "head", (-0.084, 0.314, -0.198), "box", (0.082, 0.020, 0.018), (0, 0, 0), color="#CF3226")

    b.node("hair_side_upper_r", "head", (0.180, 0.250, 0.012), "box", (0.046, 0.155, 0.305), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_side_back_r", "head", (0.180, 0.128, 0.068), "box", (0.048, 0.155, 0.205), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_curl_r", "head", (0.166, 0.030, 0.045), "box", (0.065, 0.095, 0.165), (0, 0, 0), "primary", euler=(6, 0, 12), tex=HAIR_TEX)
    b.node("hair_curl_tip_r", "head", (0.150, -0.022, -0.005), "box", (0.055, 0.052, 0.105), (0, 0, 0), "primary", euler=(0, 8, 18), tex=HAIR_TEX)

    b.node("hair_side_upper_l", "head", (-0.180, 0.250, 0.012), "box", (0.046, 0.155, 0.305), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_side_back_l", "head", (-0.180, 0.128, 0.068), "box", (0.048, 0.155, 0.205), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_gather_l", "head", (-0.160, 0.030, -0.035), "box", (0.068, 0.105, 0.155), (0, 0, 0), "primary", euler=(-12, 0, -10), tex="modular/hair_braid")

    b.node("hair_back", "head", (0, 0.190, 0.181), "box", (0.370, 0.275, 0.046), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("hair_back_low", "head", (0, 0.034, 0.173), "box", (0.312, 0.095, 0.050), (0, 0, 0), "primary", euler=(8, 0, 0), tex=HAIR_TEX)

    # Torso-bound ribbon bow & chest braid!
    b.node("hair_bow_knot_l", "torso", (-0.154, 0.415, -0.138), "box", (0.048, 0.046, 0.042), (0, 0, 0), "accent", euler=(0, 12, -8), tex="modular/ribbon_accent")
    b.node("hair_bow_wing_a", "hair_bow_knot_l", (-0.038, 0.005, 0), "box", (0.056, 0.068, 0.032), (0, 0, 0), "accent", euler=(0, 0, 14), tex="modular/ribbon_accent")
    b.node("hair_bow_wing_b", "hair_bow_knot_l", (0.038, -0.004, 0), "box", (0.056, 0.068, 0.032), (0, 0, 0), "accent", euler=(0, 0, -14), tex="modular/ribbon_accent")

    b.node("braid_1_l", "torso", (-0.150, 0.352, -0.144), "box", (0.088, 0.086, 0.072), (0, 0, 0), "primary", euler=(-6, 8, 6), tex="modular/hair_braid")
    b.node("braid_2_l", "torso", (-0.142, 0.282, -0.156), "box", (0.082, 0.082, 0.068), (0, 0, 0), "primary", euler=(-4, -6, -8), tex="modular/hair_braid")
    b.node("braid_3_l", "torso", (-0.150, 0.216, -0.152), "box", (0.072, 0.076, 0.064), (0, 0, 0), "primary", euler=(4, 6, 8), tex="modular/hair_braid")
    b.node("braid_tip_l", "torso", (-0.136, 0.158, -0.142), "box", (0.054, 0.064, 0.054), (0, 0, 0), "primary", euler=(8, 0, -14), tex=HAIR_TEX)
    return b


def build_hair_bangs():
    b = hair_builder("#6B4326")
    add_hair_crown_base(b)
    b.node("bang_bar", "head", (0, 0.305, -0.174), "box", (0.370, 0.088, 0.044), (0, 0, 0), "primary", euler=(3, 0, 0), tex=HAIR_TEX)
    for i, x in enumerate((-0.12, -0.035, 0.045, 0.125)):
        h = 0.075 if i in (1, 2) else 0.095
        b.node(f"bang_{i}", "head", (x, 0.268, -0.180), "box", (0.082, h, 0.032), (0, 0, 0), "primary", tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"side_{side}", "head", (sgn * 0.181, 0.225, 0.015), "box", (0.044, 0.21, 0.31), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("back", "head", (0, 0.195, 0.182), "box", (0.372, 0.265, 0.046), (0, 0, 0), "primary", tex=HAIR_TEX)
    return b


def build_hair_spiky():
    b = hair_builder("#2B2932")
    add_hair_crown_base(b)
    spikes = [
        (0.0, 0.405, -0.08, (0.075, 0.11, 0.09), (22, 0, 0)),
        (-0.09, 0.395, -0.05, (0.07, 0.10, 0.085), (16, 10, 22)),
        (0.09, 0.395, -0.05, (0.07, 0.10, 0.085), (16, -10, -22)),
        (0.0, 0.400, 0.06, (0.08, 0.105, 0.09), (-18, 0, 0)),
        (-0.10, 0.382, 0.07, (0.068, 0.09, 0.08), (-14, -8, 24)),
        (0.10, 0.382, 0.07, (0.068, 0.09, 0.08), (-14, 8, -24)),
    ]
    for i, (x, y, z, sz, eu) in enumerate(spikes):
        b.node(f"spike_{i}", "head", (x, y, z), "box", sz, (0, 0, 0), "primary", euler=eu, tex=HAIR_TEX)
    b.node("bang_spiky", "head", (0.02, 0.295, -0.178), "box", (0.34, 0.072, 0.042), (0, 0, 0), "primary", euler=(10, 0, -4), tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"side_{side}", "head", (sgn * 0.180, 0.245, 0.02), "box", (0.044, 0.165, 0.29), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("back", "head", (0, 0.21, 0.182), "box", (0.368, 0.23, 0.046), (0, 0, 0), "primary", tex=HAIR_TEX)
    return b


def build_hair_side_sweep():
    b = hair_builder("#D9B258")
    add_hair_crown_base(b)
    b.node("sweep_main", "head", (-0.045, 0.292, -0.178), "box", (0.28, 0.092, 0.044), (0, 0, 0), "primary", euler=(4, 4, -10), tex=HAIR_TEX)
    b.node("sweep_tip_l", "head", (-0.148, 0.228, -0.172), "box", (0.095, 0.135, 0.042), (0, 0, 0), "primary", euler=(2, 6, 8), tex=HAIR_TEX)
    b.node("sweep_r", "head", (0.135, 0.295, -0.174), "box", (0.095, 0.072, 0.038), (0, 0, 0), "primary", euler=(4, -4, -8), tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"side_{side}", "head", (sgn * 0.181, 0.215, 0.015), "box", (0.046, 0.22, 0.31), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("back", "head", (0, 0.190, 0.182), "box", (0.372, 0.275, 0.046), (0, 0, 0), "primary", tex=HAIR_TEX)
    return b


def build_hair_bob():
    b = hair_builder("#A44628")
    add_hair_crown_base(b)
    b.node("bang_l", "head", (-0.095, 0.288, -0.178), "box", (0.175, 0.084, 0.042), (0, 0, 0), "primary", euler=(4, 2, -5), tex=HAIR_TEX)
    b.node("bang_r", "head", (0.095, 0.288, -0.178), "box", (0.175, 0.084, 0.042), (0, 0, 0), "primary", euler=(4, -2, 5), tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"bob_cheek_{side}", "head", (sgn * 0.176, 0.155, -0.135), "box", (0.050, 0.22, 0.095), (0, 0, 0), "primary", euler=(0, 0, sgn * 3), tex=HAIR_TEX)
        b.node(f"bob_side_{side}", "head", (sgn * 0.182, 0.168, 0.025), "box", (0.050, 0.295, 0.295), (0, 0, 0), "primary", tex=HAIR_TEX)
        b.node(f"bob_curl_{side}", "head", (sgn * 0.165, 0.015, -0.02), "box", (0.058, 0.052, 0.26), (0, 0, 0), "primary", euler=(0, 0, sgn * 14), tex=HAIR_TEX)
    b.node("bob_back", "head", (0, 0.165, 0.184), "box", (0.376, 0.305, 0.050), (0, 0, 0), "primary", tex=HAIR_TEX)
    return b


def build_hair_scholar():
    b = hair_builder("#C9CED6")
    add_hair_crown_base(b)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"part_{side}", "head", (sgn * 0.105, 0.292, -0.176), "box", (0.155, 0.076, 0.040), (0, 0, 0), "primary", euler=(3, -sgn * 4, sgn * 9), tex=HAIR_TEX)
        b.node(f"side_upper_{side}", "head", (sgn * 0.180, 0.265, 0.015), "box", (0.044, 0.135, 0.305), (0, 0, 0), "primary", tex=HAIR_TEX)
        b.node(f"side_back_{side}", "head", (sgn * 0.180, 0.135, 0.085), "box", (0.046, 0.165, 0.175), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("back", "head", (0, 0.175, 0.182), "box", (0.370, 0.295, 0.048), (0, 0, 0), "primary", tex=HAIR_TEX)
    return b


def build_hair_mohawk():
    b = hair_builder("#A44628")
    for i, (y, z, h, d, ax) in enumerate((
        (0.395, -0.12, 0.115, 0.10, 14),
        (0.415, -0.02, 0.130, 0.11, 2),
        (0.405, 0.08, 0.120, 0.11, -12),
        (0.355, 0.16, 0.110, 0.09, -28),
        (0.255, 0.195, 0.115, 0.075, -45),
    )):
        b.node(f"crest_{i}", "head", (0, y, z), "box", (0.078, h, d), (0, 0, 0), "primary", euler=(ax, 0, 0), tex=HAIR_TEX)
    return b


def build_hair_ponytail():
    b = hair_builder("#6B4326", "#B84236")
    add_hair_crown_base(b)
    b.node("bang_r", "head", (0.115, 0.278, -0.177), "box", (0.14, 0.088, 0.038), (0, 0, 0), "primary", euler=(4, -3, -8), tex=HAIR_TEX)
    b.node("bang_l", "head", (-0.115, 0.278, -0.177), "box", (0.14, 0.088, 0.038), (0, 0, 0), "primary", euler=(4, 3, 8), tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"side_{side}", "head", (sgn * 0.180, 0.245, 0.015), "box", (0.044, 0.165, 0.305), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("back", "head", (0, 0.205, 0.180), "box", (0.368, 0.245, 0.044), (0, 0, 0), "primary", tex=HAIR_TEX)
    b.node("tie", "head", (0, 0.175, 0.206), "box", (0.078, 0.058, 0.042), (0, 0, 0), "accent", tex="modular/ribbon_accent")
    b.node("tail_1", "head", (0, 0.115, 0.238), "box", (0.105, 0.145, 0.078), (0, 0, 0), "primary", euler=(18, 0, 0), tex="modular/hair_braid")
    b.node("tail_2", "head", (0, 0.005, 0.262), "box", (0.085, 0.135, 0.068), (0, 0, 0), "primary", euler=(8, 0, 0), tex=HAIR_TEX)
    return b


def build_beard(kind="full"):
    b = hair_builder("#6B4326")
    if kind in ("full", "elder"):
        length = 0.175 if kind == "elder" else 0.105
        y_chin = -0.015 if kind == "elder" else 0.022
        b.node("mustache", "head", (0, 0.082, -0.182), "box", (0.195, 0.036, 0.026), (0, 0, 0), "primary", tex=HAIR_TEX)
        b.node("chin_beard", "head", (0, y_chin, -0.165), "box", (0.255, length, 0.068), (0, 0, 0), "primary", tex=HAIR_TEX)
        for side, sgn in (("l", -1), ("r", 1)):
            b.node(f"jaw_beard_{side}", "head", (sgn * 0.164, 0.065, -0.085), "box", (0.044, 0.125, 0.185), (0, 0, 0), "primary", tex=HAIR_TEX)
        if kind == "elder":
            b.node("elder_tip", "head", (0, -0.115, -0.162), "box", (0.165, 0.085, 0.054), (0, 0, 0), "primary", tex=HAIR_TEX)
    else:  # goatee
        b.node("mustache", "head", (0, 0.082, -0.182), "box", (0.165, 0.032, 0.024), (0, 0, 0), "primary", tex=HAIR_TEX)
        b.node("goatee", "head", (0, 0.015, -0.176), "box", (0.115, 0.085, 0.038), (0, 0, 0), "primary", tex=HAIR_TEX)
    return b


# ---- 3. Parametric Bone-Bound Wearables (`wearables/*.bqmodel`) ---------------------------------

def wearable_builder(sp: BodySpec, primary="#4E78AD", accent="#685040", bones=()):
    b = Builder({"skin": sp.skin_default, "primary": primary, "accent": accent, "material": "#A0A4AA"})
    b.node("root")
    pos_map = {
        "hips": ("root", (0, 0.88, 0)),
        "torso": ("hips" if "hips" in bones else "root", (0, 0.09, 0) if "hips" in bones else (0, 0.97, 0)),
        "head": ("torso" if "torso" in bones else "root", (0, sp.head_y, 0) if "torso" in bones else (0, 0.88 + 0.09 + sp.head_y, 0)),
    }
    for side, sgn in (("l", -1), ("r", 1)):
        pos_map[f"upper_arm_{side}"] = (
            "torso" if "torso" in bones else "root",
            (sgn * sp.shoulder_x, sp.arm_y, 0) if "torso" in bones else (sgn * sp.shoulder_x, 0.97 + sp.arm_y, 0),
        )
        pos_map[f"lower_arm_{side}"] = (
            f"upper_arm_{side}" if f"upper_arm_{side}" in bones else "root",
            (0, -0.33, 0) if f"upper_arm_{side}" in bones else (sgn * sp.shoulder_x, 0.97 + sp.arm_y - 0.33, 0),
        )
        pos_map[f"hand_{side}"] = (
            f"lower_arm_{side}" if f"lower_arm_{side}" in bones else "root",
            (0, -0.27, 0) if f"lower_arm_{side}" in bones else (sgn * sp.shoulder_x, 0.97 + sp.arm_y - 0.60, 0),
        )
        pos_map[f"upper_leg_{side}"] = (
            "hips" if "hips" in bones else "root",
            (sgn * sp.leg_x, 0, 0) if "hips" in bones else (sgn * sp.leg_x, 0.88, 0),
        )
        pos_map[f"lower_leg_{side}"] = (
            f"upper_leg_{side}" if f"upper_leg_{side}" in bones else "root",
            (0, -0.38, 0) if f"upper_leg_{side}" in bones else (sgn * sp.leg_x, 0.50, 0),
        )
        pos_map[f"foot_{side}"] = (
            f"lower_leg_{side}" if f"lower_leg_{side}" in bones else "root",
            (0, -0.36, 0) if f"lower_leg_{side}" in bones else (sgn * sp.leg_x, 0.14, 0),
        )
    for bone in bones:
        parent, pos = pos_map[bone]
        b.anchor(bone, parent, pos)
    return b


def build_tunic(sp: BodySpec, style="laced"):
    """style in ('laced', 'scoop', 'quilted', 'ranger', 'overalls')."""
    preview = "#88C08E" if style == "scoop" else ("#3C78B4" if style == "quilted" else ("#6B8E23" if style == "ranger" else ("#C8B070" if style == "overalls" else "#4E78AD")))
    b = wearable_builder(sp, primary=preview, accent="#4E6688" if style == "overalls" else "#6E432A",
                         bones=("hips", "torso", "upper_arm_l", "upper_arm_r"))
    tw, th, td = sp.torso_size[0] + 0.014, sp.torso_size[1] + 0.004, sp.torso_size[2] + 0.014
    cw, ch, cd = sp.chest_upper_size[0] + 0.014, sp.chest_upper_size[1] + 0.006, sp.chest_upper_size[2] + 0.014
    hw, _, hd = sp.hips_size[0] + 0.022, sp.hips_size[1], sp.hips_size[2] + 0.022

    upper_tex = "modular/tunic_upper_scoop" if style == "scoop" else ("modular/tunic_upper_quilted" if style == "quilted" else "modular/tunic_upper_laced")
    mid_front = "modular/tunic_front_quilted" if style == "quilted" else "modular/tunic_front"
    mid_back = "modular/tunic_back_quilted" if style == "quilted" else "modular/tunic_back"

    b.node("tunic_waist", "torso", (0, 0.215, 0), "box", (tw, th, td), (0, 0, 0), "primary",
           tex=("modular/tunic_side", "modular/tunic_side", "modular/tunic_side", None, mid_back, mid_front))
    b.node("tunic_chest", "torso", (0, 0.318, 0), "box", (cw, ch, cd), (0, 0, 0), "primary",
           tex=("modular/tunic_side", "modular/tunic_side", "modular/tunic_side", None, mid_back, upper_tex))

    if sp.female:
        b.node("tunic_bust", "torso", (0, 0.242, -0.028), "box", (0.376, 0.118, 0.218), (0, 0, 0), "primary", euler=(-7, 0, 0),
               tex=("modular/tunic_side", "modular/tunic_side", "modular/tunic_side", "modular/tunic_side", mid_back, mid_front))
        b.node("tunic_bust_slope", "torso", (0, 0.312, -0.078), "wedge", (0.366, 0.058, 0.112), (0, 0, 0), "primary", euler=(0, 180, 0), tex="modular/tunic_side")
        b.node("tunic_hip_flare", "hips", (0, 0.072, 0), "box", (0.432, 0.052, 0.258), (0, 0, 0), "primary", tex="modular/tunic_side")
    else:
        b.node("tunic_pecs", "torso", (0, 0.238, -0.010), "box", (0.448, 0.115, 0.260), (0, 0, 0), "primary", euler=(-3, 0, 0),
               tex=("modular/tunic_side", "modular/tunic_side", "modular/tunic_side", "modular/tunic_side", mid_back, mid_front))

    if style == "overalls":
        # Denim/canvas bib overalls over work shirt!
        b.node("bib_front", "torso", (0, 0.155, -0.004), "box", (tw + 0.010, 0.26, td + 0.014), (0, 0, 0), "accent", tex="modular/trouser")
        for sgn in (-1, 1):
            b.node(f"strap_{'l' if sgn < 0 else 'r'}", "torso", (sgn * (cw * 0.28), 0.33, 0), "box", (0.062, 0.21, cd + 0.012), (0, 0, 0), "accent", tex="modular/trouser")
        b.node("bib_hips", "hips", (0, 0.02, 0), "box", (hw, 0.17, hd), (0, 0, 0), "accent", tex="modular/trouser")
    else:
        asym = (style == "scoop")
        sk_tex = (
            "modular/tunic_skirt_asym_r" if asym else "modular/tunic_skirt_split_side",
            "modular/tunic_skirt_asym_l" if asym else "modular/tunic_skirt_split_side",
            "modular/tunic_side", None,
            "modular/tunic_skirt_asym_back" if asym else "modular/tunic_skirt_split_back",
            "modular/tunic_skirt_asym_front" if asym else "modular/tunic_skirt_split_front",
        )
        sk_y = -0.030 if asym else 0.012
        b.node("tunic_skirt", "hips", (0, sk_y, 0), "box", (hw, 0.20, hd), (0, 0, 0), "primary", tex=sk_tex)

    if style == "ranger":
        # Leather shoulder mantle & diagonal chest baldric!
        for side, sgn in (("l", -1), ("r", 1)):
            b.node(f"leather_sh_{side}", f"upper_arm_{side}", (0, 0.018, 0), "box",
                   (sp.upper_arm_w + 0.036, 0.085, sp.upper_arm_w + 0.036), (0, -0.03, 0), color="#FFFFFF", tex="modular/belt_leather")

    sw = sp.upper_arm_w + 0.024
    for side in ("l", "r"):
        if style == "quilted":
            # Cream linen puff sleeves under quilted merchant vest
            b.node(f"sleeve_{side}", f"upper_arm_{side}", (0, 0.015, 0), "box", (sw, 0.31, sw), (0, -0.155, 0), color="#FFFFFF", tex="modular/linen_under")
        else:
            b.node(f"sleeve_{side}", f"upper_arm_{side}", (0, 0.015, 0), "box", (sw, 0.176, sw), (0, -0.088, 0), "primary", tex="modular/sleeve")
            b.node(f"sleeve_cuff_{side}", f"upper_arm_{side}", (0, -0.144, 0), "box", (sw + 0.008, 0.042, sw + 0.008), (0, -0.02, 0), "primary", tex="modular/sleeve")
    return b


def build_robe(sp: BodySpec):
    """Articulated long mage/priest/keeper robe (`torso`, `hips`, `upper_arm`, `lower_arm`, `upper_leg`)."""
    b = wearable_builder(sp, primary="#7FB2E5", accent="#E8D080",
                         bones=("hips", "torso", "upper_arm_l", "upper_arm_r", "lower_arm_l", "lower_arm_r", "upper_leg_l", "upper_leg_r"))
    tw, th, td = sp.torso_size[0] + 0.018, sp.torso_size[1] + 0.006, sp.torso_size[2] + 0.018
    cw, ch, cd = sp.chest_upper_size[0] + 0.018, sp.chest_upper_size[1] + 0.008, sp.chest_upper_size[2] + 0.018
    b.node("robe_torso", "torso", (0, 0.215, 0), "box", (tw, th, td), (0, 0, 0), "primary", tex="modular/tunic_front")
    b.node("robe_chest", "torso", (0, 0.318, 0), "box", (cw, ch, cd), (0, 0, 0), "primary",
           tex=("modular/tunic_side", "modular/tunic_side", "modular/tunic_side", None, "modular/tunic_back", "modular/tunic_upper_scoop"))
    if sp.female:
        b.node("robe_bust", "torso", (0, 0.242, -0.026), "box", (0.376, 0.116, 0.218), (0, 0, 0), "primary", euler=(-7, 0, 0), tex="modular/tunic_front")
    b.node("robe_mantle", "torso", (0, 0.375, 0), "box", (cw + 0.036, 0.095, cd + 0.024), (0, 0, 0), "primary", tex="modular/tunic_side")
    b.node("robe_hips", "hips", (0, 0.01, 0), "box", (sp.hips_size[0] + 0.030, 0.18, sp.hips_size[2] + 0.030), (0, 0, 0), "primary", tex="modular/tunic_side")

    for side, sgn in (("l", -1), ("r", 1)):
        sw = sp.upper_arm_w + 0.026
        fw = sp.lower_arm_w + 0.038
        b.node(f"robe_uarm_{side}", f"upper_arm_{side}", (0, 0.015, 0), "box", (sw, 0.335, sw), (0, -0.165, 0), "primary", tex="modular/tunic_side")
        b.node(f"robe_larm_{side}", f"lower_arm_{side}", (0, 0, 0), "box", (fw, 0.23, fw), (0, -0.115, 0), "primary", tex="modular/sleeve")
        b.node(f"robe_cuff_{side}", f"lower_arm_{side}", (0, -0.21, 0), "box", (fw + 0.012, 0.048, fw + 0.012), (0, -0.02, 0), "accent", tex="modular/ribbon_accent")

        lw, _, ld = sp.upper_leg_size[0] + 0.036, sp.upper_leg_size[1], sp.upper_leg_size[2] + 0.042
        b.node(f"robe_panel_{side}", f"upper_leg_{side}", (-sgn * 0.008, -0.26, 0), "box", (lw, 0.54, ld), (0, 0, 0), "primary", tex="modular/tunic_side")
        b.node(f"robe_hem_{side}", f"upper_leg_{side}", (-sgn * 0.008, -0.51, 0), "box", (lw + 0.012, 0.062, ld + 0.012), (0, 0, 0), "accent", tex="modular/ribbon_accent")
    return b


def build_armor_guard(sp: BodySpec):
    """Town Guard / Bounty Hunter articulated steel breastplate + chainmail sleeves + pauldrons."""
    b = wearable_builder(sp, primary="#9AA2AE", accent="#C8A24A",
                         bones=("hips", "torso", "upper_arm_l", "upper_arm_r"))
    tw, th, td = sp.torso_size[0] + 0.024, sp.torso_size[1] + 0.008, sp.torso_size[2] + 0.024
    cw, ch, cd = sp.chest_upper_size[0] + 0.026, sp.chest_upper_size[1] + 0.012, sp.chest_upper_size[2] + 0.026
    chest_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                 "gear/armor_chest_back", "gear/armor_chest_front")
    b.node("guard_waist", "torso", (0, 0.21, 0), "box", (tw, th, td), (0, 0, 0), color="#FFFFFF", tex=chest_tex)
    b.node("guard_chest", "torso", (0, 0.318, 0), "box", (cw, ch, cd), (0, 0, 0), color="#FFFFFF", tex=chest_tex)
    if sp.female:
        b.node("guard_bust", "torso", (0, 0.252, -0.024), "box", (0.382, 0.122, 0.224), (0, 0, 0), color="#FFFFFF", euler=(-6, 0, 0), tex=chest_tex)
    b.node("guard_fauld", "hips", (0, 0.02, 0), "box", (sp.hips_size[0] + 0.026, 0.15, sp.hips_size[2] + 0.026), (0, 0, 0), color="#FFFFFF", tex="player/chainmail")
    for side, sgn in (("l", -1), ("r", 1)):
        sw = sp.upper_arm_w + 0.022
        b.node(f"mail_sleeve_{side}", f"upper_arm_{side}", (0, 0.01, 0), "box", (sw, 0.32, sw), (0, -0.16, 0), color="#FFFFFF", tex="player/chainmail")
        b.node(f"pauldron_{side}", f"upper_arm_{side}", (sgn * 0.012, 0.02, 0), "box", (sw + 0.045, 0.125, sw + 0.052), (0, -0.03, 0), color="#FFFFFF", euler=(0, 0, -sgn * 8), tex="gear/armor_plate")
    return b


def build_hands(sp: BodySpec, kind="wraps_and_gloves"):
    """kind in ('wraps_and_gloves', 'bracer_and_gloves', 'fingerless_gloves', 'work_gloves', 'gauntlets_plate')."""
    bones = ("hand_l", "hand_r") if kind == "fingerless_gloves" else ("lower_arm_l", "lower_arm_r", "hand_l", "hand_r")
    b = wearable_builder(sp, bones=bones)
    fw = sp.lower_arm_w + 0.014
    gw = sp.hand_w + 0.014

    if kind == "wraps_and_gloves":
        b.node("wrap_r_upper", "lower_arm_r", (0, -0.078, 0), "box", (fw + 0.004, 0.058, fw + 0.004), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -6), tex="modular/bandage_wrap")
        b.node("wrap_r_lower", "lower_arm_r", (0, -0.156, 0), "box", (fw + 0.002, 0.068, fw + 0.002), (0, 0, 0), color="#FFFFFF", euler=(0, 0, 5), tex="modular/bandage_wrap")
        b.node("wrap_l_wrist", "lower_arm_l", (0, -0.226, 0), "box", (fw, 0.054, fw), (0, 0, 0), color="#FFFFFF", tex="modular/bandage_wrap")
    elif kind == "bracer_and_gloves":
        b.node("bracer_l", "lower_arm_l", (0, -0.135, 0), "box", (fw + 0.006, 0.125, fw + 0.006), (0, 0, 0), color="#FFFFFF", tex="modular/bracer_leather")
        b.node("wrap_l_wrist", "lower_arm_l", (0, -0.224, 0), "box", (fw, 0.048, fw), (0, 0, 0), color="#FFFFFF", tex="modular/bandage_wrap")
        b.node("wrap_r_upper", "lower_arm_r", (0, -0.115, 0), "box", (fw + 0.002, 0.058, fw + 0.002), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -5), tex="modular/bandage_wrap")
        b.node("wrap_r_lower", "lower_arm_r", (0, -0.192, 0), "box", (fw, 0.066, fw), (0, 0, 0), color="#FFFFFF", euler=(0, 0, 4), tex="modular/bandage_wrap")
    elif kind == "work_gloves":
        for side in ("l", "r"):
            b.node(f"cuff_{side}", f"lower_arm_{side}", (0, -0.205, 0), "box", (fw + 0.012, 0.115, fw + 0.012), (0, 0, 0), color="#FFFFFF", tex="modular/bracer_leather")
    elif kind == "gauntlets_plate":
        for side in ("l", "r"):
            b.node(f"vambrace_{side}", f"lower_arm_{side}", (0, -0.155, 0), "box", (fw + 0.012, 0.195, fw + 0.012), (0, 0, 0), color="#FFFFFF", tex="gear/armor_plate")

    for side in ("l", "r"):
        if kind == "gauntlets_plate":
            b.node(f"gauntlet_{side}", f"hand_{side}", (0, 0.002, 0), "box", (gw + 0.006, 0.118, gw + 0.006), (0, -0.059, 0), color="#FFFFFF", tex="gear/armor_plate")
        elif kind == "work_gloves":
            b.node(f"glove_{side}", f"hand_{side}", (0, 0.002, 0), "box", (gw + 0.004, 0.118, gw + 0.004), (0, -0.059, 0), color="#FFFFFF", tex="modular/glove_brown")
        else:
            b.node(f"glove_{side}", f"hand_{side}", (0, 0.002, 0), "box", (gw, 0.076, gw), (0, -0.038, 0), color="#FFFFFF", tex="modular/glove_brown")
    return b


def build_waist(sp: BodySpec, kind="leather_pouch"):
    """kind in ('leather_pouch', 'sash', 'apron_leather', 'apron_cloth', 'stole', 'tabard_guard')."""
    need_hips = kind in ("apron_leather", "apron_cloth", "tabard_guard")
    bones = ("hips", "torso") if need_hips else ("torso",)
    b = wearable_builder(sp, primary="#2B5934" if kind == "sash" else "#C8A24A", accent="#D4AF37", bones=bones)
    bw, bd = (sp.hips_size[0] + 0.034 if not sp.female else sp.torso_size[0] + 0.042), (sp.hips_size[2] + 0.032 if not sp.female else sp.torso_size[2] + 0.042)

    if kind == "leather_pouch":
        b.node("waist_belt", "torso", (0, 0.054, 0), "box", (bw, 0.062, bd), (0, 0, 0), color="#FFFFFF", tex="modular/belt_leather")
        b.node("belt_buckle", "torso", (0, 0.054, -bd * 0.5 - 0.002), "box", (0.082, 0.070, 0.022), (0, 0, 0), color="#FFFFFF", tex="modular/buckle_brass")
        b.node("belt_pouch_r", "torso", (bw * 0.44, 0.028, -bd * 0.40), "box", (0.078, 0.094, 0.058), (0, 0, 0), color="#FFFFFF", euler=(0, -14, -4), tex="modular/belt_leather")
    elif kind == "sash":
        b.node("waist_sash", "torso", (0, 0.060, 0), "box", (bw, 0.056, bd), (0, 0, 0), "primary", tex="modular/belt_sash")
        b.node("waist_sash_dip", "torso", (0, 0.046, -bd * 0.5 + 0.004), "box", (0.145, 0.044, 0.018), (0, 0, 0), "primary", tex="modular/belt_sash")
    elif kind in ("apron_leather", "apron_cloth"):
        col = "#5C4028" if kind == "apron_leather" else "#EAE0C8"
        b.node("apron_belt", "torso", (0, 0.060, 0), "box", (bw, 0.048, bd), (0, 0, 0), color="#FFFFFF", tex="modular/belt_leather")
        fz = -(sp.chest_upper_size[2] * 0.5 + 0.026)
        b.node("apron_bib", "torso", (0, 0.20, fz), "box", (sp.torso_size[0] * 0.82, 0.30, 0.024), (0, 0, 0), color=col, tex="npcs/apron")
        b.node("apron_skirt", "hips", (0, -0.11, -(sp.hips_size[2] * 0.5 + 0.022)), "box", (sp.hips_size[0] * 0.88, 0.34, 0.026), (0, 0, 0), color=col, tex="npcs/apron")
    elif kind == "stole":
        fz = -(sp.chest_upper_size[2] * 0.5 + 0.024)
        for side, sgn in (("l", -1), ("r", 1)):
            b.node(f"stole_{side}", "torso", (sgn * 0.095, 0.19, fz), "box", (0.068, 0.44, 0.022), (0, 0, 0), "accent", tex="modular/ribbon_accent")
    elif kind == "tabard_guard":
        b.node("guard_belt", "torso", (0, 0.058, 0), "box", (bw + 0.012, 0.056, bd + 0.012), (0, 0, 0), color="#FFFFFF", tex="modular/belt_leather")
        b.node("guard_buckle", "torso", (0, 0.058, -(bd * 0.5 + 0.008)), "box", (0.082, 0.068, 0.022), (0, 0, 0), color="#FFFFFF", tex="modular/buckle_brass")
        fz = -(sp.chest_upper_size[2] * 0.5 + 0.033)
        b.node("tabard_chest", "torso", (0, 0.21, fz), "box", (0.31, 0.34, 0.022), (0, 0, 0), color="#FFFFFF", tex="npcs/guard_tabard")
        b.node("tabard_tail", "hips", (0, -0.10, -(sp.hips_size[2] * 0.5 + 0.026)), "box", (0.29, 0.30, 0.022), (0, 0, 0), color="#FFFFFF", tex="npcs/guard_tabard")
    return b


def build_legs(sp: BodySpec, chainmail=False):
    b = wearable_builder(sp, primary="#6E432A" if sp.female else "#685040",
                         bones=("hips", "upper_leg_l", "upper_leg_r", "lower_leg_l", "lower_leg_r"))
    tex = "player/chainmail" if chainmail else "modular/trouser"
    slot = None if chainmail else "primary"
    col = "#FFFFFF" if chainmail else None

    b.node("trouser_hips", "hips", (0, 0.01, 0), "box",
           (sp.hips_size[0] + 0.010, sp.hips_size[1] + 0.006, sp.hips_size[2] + 0.010), (0, 0, 0),
           slot=slot, color=col, tex=tex)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"trouser_uleg_{side}", f"upper_leg_{side}", (0, -0.19, 0), "box",
               (sp.upper_leg_size[0] + 0.010, sp.upper_leg_size[1] + 0.004, sp.upper_leg_size[2] + 0.010),
               (0, 0, 0), slot=slot, color=col, tex=tex)
        if sp.female:
            b.node(f"trouser_curve_{side}", f"upper_leg_{side}", (sgn * 0.096, -0.135, 0), "box",
                   (0.044, 0.25, 0.224), (0, 0, 0), slot=slot, color=col, euler=(0, 0, -sgn * 7), tex=tex)
        b.node(f"trouser_lleg_{side}", f"lower_leg_{side}", (0, -0.18, 0), "box",
               (sp.lower_leg_size[0] + 0.010, sp.lower_leg_size[1] + 0.004, sp.lower_leg_size[2] + 0.010),
               (0, 0, 0), slot=slot, color=col, tex=tex)
    return b


def build_boots(palette="grey", short=False):
    """Articulated bone-bound boots (`lower_leg_l/r` + `foot_l/r`) fitting both humanoids cleanly!"""
    b = wearable_builder(MALE_SPEC, bones=("lower_leg_l", "lower_leg_r", "foot_l", "foot_r"))
    cuff_tex = f"modular/boot_cuff_{palette if palette != 'simple' else 'brown'}"
    p_key = "brown" if palette == "simple" else palette
    boot_tex = (
        f"modular/boot_side_{p_key}", f"modular/boot_side_{p_key}", f"modular/boot_side_{p_key}",
        f"modular/boot_side_{p_key}", f"modular/boot_side_{p_key}", f"modular/boot_front_{p_key}",
    )
    for side in ("l", "r"):
        if short:
            b.node(f"boot_cuff_{side}", f"lower_leg_{side}", (0, -0.25, -0.004), "box", (0.200, 0.11, 0.214), (0, -0.055, 0), color="#FFFFFF", tex=cuff_tex)
        else:
            b.node(f"boot_cuff_{side}", f"lower_leg_{side}", (0, -0.064, -0.004), "box", (0.212, 0.082, 0.226), (0, -0.041, 0), color="#FFFFFF", tex=cuff_tex)
            b.node(f"boot_shaft_{side}", f"lower_leg_{side}", (0, -0.144, -0.004), "box", (0.198, 0.220, 0.212), (0, -0.110, 0), color="#FFFFFF", tex=boot_tex)
        b.node(f"boot_foot_{side}", f"foot_{side}", (0, 0, 0), "box", (0.202, 0.148, 0.278), (0, -0.066, -0.034), color="#FFFFFF", tex=boot_tex)
    return b


# ---- 4. Headgear, Accessories, Backpacks & Held NPC Props --------------------------------------

def build_cheek_plaster():
    b = wearable_builder(FEMALE_SPEC, bones=("head",))
    b.node("cheek_bandage_l", "head", (-0.116, 0.045, -0.178), "box", (0.078, 0.032, 0.014), (0, 0, 0),
           color="#FFFFFF", euler=(0, 8, -3), tex="modular/cheek_plaster")
    return b


def build_bandit_mask():
    b = wearable_builder(MALE_SPEC, bones=("head",))
    b.node("mask_front", "head", (0, 0.068, -0.184), "box", (0.366, 0.132, 0.026), (0, 0, 0), color="#3A2D2A", tex="creatures/bandit_mask")
    b.node("mask_wrap", "head", (0, 0.068, 0.0), "box", (0.368, 0.118, 0.368), (0, 0, 0), color="#3A2D2A", tex="creatures/bandit_mask")
    return b


def build_hood():
    b = wearable_builder(MALE_SPEC, primary="#7A5238", bones=("torso", "head"))
    b.node("hood_top", "head", (0, 0.335, 0.02), "box", (0.415, 0.085, 0.405), (0, 0, 0), "primary", tex="modular/tunic_side")
    b.node("hood_back", "head", (0, 0.18, 0.19), "box", (0.415, 0.35, 0.065), (0, 0, 0), "primary", tex="modular/tunic_side")
    b.node("hood_peak", "head", (0, 0.35, 0.19), "wedge", (0.28, 0.12, 0.18), (0, 0, 0), "primary", euler=(0, 180, 0), tex="modular/tunic_side")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"hood_side_{side}", "head", (sgn * 0.192, 0.18, 0.02), "box", (0.052, 0.35, 0.39), (0, 0, 0), "primary", tex="modular/tunic_side")
    b.node("hood_cowl", "torso", (0, 0.41, 0.01), "box", (0.44, 0.095, 0.31), (0, 0, 0), "primary", tex="modular/tunic_side")
    return b


def build_helm_guard():
    b = wearable_builder(MALE_SPEC, bones=("head",))
    helm_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                "gear/armor_plate", "gear/armor_helm_front")
    b.node("helm_dome", "head", (0, 0.28, 0), "box", (0.405, 0.21, 0.405), (0, 0, 0), color="#C4CCD6", tex=helm_tex)
    b.node("helm_crest", "head", (0, 0.415, 0.01), "box", (0.064, 0.086, 0.35), (0, 0, 0), color="#B83834", tex="creatures/bandit_hood")
    b.node("helm_neck", "head", (0, 0.12, 0.19), "box", (0.40, 0.16, 0.05), (0, 0, 0), color="#B4BCC6", tex="gear/armor_plate")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"helm_cheek_{side}", "head", (sgn * 0.188, 0.12, -0.05), "box", (0.042, 0.16, 0.20), (0, 0, 0), color="#B4BCC6", tex="gear/armor_plate")
    return b


def build_hat(straw=False):
    b = wearable_builder(MALE_SPEC, primary="#E2C872" if straw else "#5E4630", accent="#8E3A2E", bones=("head",))
    col = "#E4CA74" if straw else None
    slot = None if straw else "primary"
    b.node("hat_brim", "head", (0, 0.335, 0), "cylinder", (0.58, 0.032, 0.58), (0, 0, 0), slot=slot, color=col, segments=14, tex="npcs/hat_weave")
    b.node("hat_band", "head", (0, 0.365, 0), "cylinder", (0.376, 0.042, 0.376), (0, 0, 0), "accent", segments=14, tex="modular/ribbon_accent")
    b.node("hat_crown", "head", (0, 0.425, 0), "cylinder", (0.365, 0.13, 0.365), (0, 0, 0), slot=slot, color=col, segments=14, tex="npcs/hat_weave")
    return b


def build_scarf():
    b = wearable_builder(MALE_SPEC, primary="#D8C298", bones=("torso",))
    b.node("scarf_ring", "torso", (0, 0.425, 0), "box", (0.36, 0.082, 0.29), (0, 0, 0), "primary", tex="modular/belt_sash")
    b.node("scarf_tail", "torso", (0.075, 0.31, -0.142), "box", (0.088, 0.18, 0.028), (0, 0, 0), "primary", euler=(0, 0, -6), tex="modular/belt_sash")
    return b


def build_pack_trader():
    b = wearable_builder(MALE_SPEC, bones=("torso",))
    b.node("pack_main", "torso", (0, 0.23, 0.21), "box", (0.39, 0.40, 0.16), (0, 0, 0), color="#8A663E", tex="npcs/pack")
    b.node("pack_roll", "torso", (0, 0.46, 0.20), "cylinder", (0.13, 0.42, 0.13), (0, 0, 0), color="#C8B48A", euler=(0, 0, 90), segments=10, tex="modular/linen_under")
    return b


def build_quiver():
    b = wearable_builder(MALE_SPEC, bones=("torso",))
    b.node("quiver_tube", "torso", (0.09, 0.23, 0.19), "cylinder", (0.12, 0.44, 0.12), (0, 0, 0), color="#6E4A2C", euler=(0, 0, -20), segments=8, tex="gear/leather_grip")
    b.node("quiver_arrows", "quiver_tube", (0, 0.24, 0), "box", (0.08, 0.11, 0.08), (0, 0, 0), color="#E0D8C0", tex="gear/wood_grain")
    return b


def build_prop_sword():
    """Socket prop on `hand_r` (+Y along grip, just like modular `parts/blade`+`guard`+`hilt`)."""
    b = Builder({"material": "#B4BCC8", "accent": "#CFA646"})
    b.node("root")
    b.node("grip", "root", (0, 0, 0), "cylinder", (0.05, 0.22, 0.05), (0, 0, 0), color="#6E462C", segments=8, tex="gear/leather_grip")
    b.node("pommel", "root", (0, -0.12, 0), "sphere", (0.07, 0.07, 0.07), (0, 0, 0), color="#CFA646", segments=8, tex="gear/metal_guard")
    b.node("guard", "root", (0, 0.12, 0), "box", (0.06, 0.05, 0.26), (0, 0, 0), color="#CFA646", tex="gear/metal_guard")
    b.node("blade", "root", (0, 0.14, 0), "box", (0.032, 0.60, 0.11), (0, 0.30, 0), color="#C8D0DC", tex="gear/metal_blade")
    b.node("tip", "root", (0, 0.74, 0), "box", (0.032, 0.078, 0.078), (0, 0, 0), color="#C8D0DC", euler=(45, 0, 0), tex="gear/metal_blade")
    return b


def build_prop_hoe():
    b = Builder()
    b.node("root")
    b.node("shaft", "root", (0, 0.32, 0), "cylinder", (0.05, 1.05, 0.05), (0, 0, 0), color="#8A6638", segments=8, tex="gear/wood_grain")
    b.node("blade", "root", (0, 0.82, -0.09), "box", (0.14, 0.04, 0.18), (0, 0, 0), color="#A4AAB4", tex="gear/metal_blade")
    return b


def build_prop_hammer():
    b = Builder()
    b.node("root")
    b.node("haft", "root", (0, 0.18, 0), "cylinder", (0.052, 0.56, 0.052), (0, 0, 0), color="#7A5632", segments=8, tex="gear/wood_grain")
    b.node("head", "root", (0, 0.44, 0), "box", (0.11, 0.11, 0.22), (0, 0, 0), color="#8A929E", tex="gear/armor_plate")
    return b


def build_prop_staff():
    b = Builder({"accent": "#78C8F0"})
    b.node("root")
    b.node("shaft", "root", (0, 0.30, 0), "cylinder", (0.058, 1.48, 0.058), (0, 0, 0), color="#7A5632", segments=8, tex="gear/wood_grain")
    b.node("cradle", "root", (0, 1.04, 0), "cylinder", (0.12, 0.04, 0.12), (0, 0, 0), color="#CFA646", segments=10, tex="gear/metal_guard")
    b.node("gem", "root", (0, 1.13, 0), "sphere", (0.15, 0.15, 0.15), (0, 0, 0), "accent", segments=10, tex="gear/gem_facet")
    return b


def build_prop_shield():
    b = Builder()
    b.node("root")
    b.node("face", "root", (-0.04, 0.10, 0), "box", (0.05, 0.56, 0.46), (0, 0, 0), color="#9E342E", tex="gear/shield_face")
    b.node("boss", "root", (-0.07, 0.10, 0), "sphere", (0.06, 0.13, 0.13), (0, 0, 0), color="#CFA646", segments=10, tex="gear/metal_guard")
    b.node("rim_t", "root", (-0.07, 0.395, 0), "box", (0.025, 0.032, 0.50), (0, 0, 0), color="#B4BCC8", tex="gear/armor_plate")
    b.node("rim_b", "root", (-0.07, -0.195, 0), "box", (0.025, 0.032, 0.50), (0, 0, 0), color="#B4BCC8", tex="gear/armor_plate")
    b.node("rim_f", "root", (-0.07, 0.10, -0.24), "box", (0.025, 0.56, 0.032), (0, 0, 0), color="#B4BCC8", tex="gear/armor_plate")
    b.node("rim_k", "root", (-0.07, 0.10, 0.24), "box", (0.025, 0.56, 0.032), (0, 0, 0), color="#B4BCC8", tex="gear/armor_plate")
    return b


def build_prop_bow():
    b = Builder()
    b.node("root")
    b.node("grip", "root", (-0.035, 0.10, 0), "box", (0.05, 0.16, 0.08), (0, 0, 0), color="#6E462C", tex="gear/leather_grip")
    b.node("limb_top", "root", (-0.035, 0.18, 0), "box", (0.04, 0.44, 0.06), (0, 0.22, 0), color="#8E663A", euler=(9, 0, 0), tex="gear/wood_grain")
    b.node("limb_bot", "root", (-0.035, 0.02, 0), "box", (0.04, 0.44, 0.06), (0, -0.22, 0), color="#8E663A", euler=(-9, 0, 0), tex="gear/wood_grain")
    b.node("string", "root", (-0.035, 0.10, 0.07), "box", (0.015, 0.90, 0.015), (0, 0, 0), color="#E8E0C8")
    return b


# ---- 5. Articulated Bone-Bound Gameplay Armor Parts (`parts/*.bqmodel`) -------------------------

def build_part_chest_plate(sp: BodySpec = MALE_SPEC):
    """Articulated crafted chestplate (`slot: material`) bound to `hips`, `torso`, and `upper_arm_l/r`!"""
    b = wearable_builder(sp, bones=("hips", "torso", "upper_arm_l", "upper_arm_r"))
    b.slots = {"skin": "#EAC09E", "primary": "#5A606A", "accent": "#C8A050", "material": "#A0A4AA"}
    tw, th, td = sp.torso_size[0] + 0.025, sp.torso_size[1] + 0.010, sp.torso_size[2] + 0.025
    cw, ch, cd = sp.chest_upper_size[0] + 0.025, sp.chest_upper_size[1] + 0.010, sp.chest_upper_size[2] + 0.028
    chest_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                 "gear/armor_chest_back", "gear/armor_chest_front")
    b.node("plate_waist", "torso", (0, 0.215, 0), "box", (tw, th, td), (0, 0, 0), "material", tex=chest_tex)
    b.node("plate_chest", "torso", (0, 0.318, 0), "box", (cw, ch, cd), (0, 0, 0), "material", tex=chest_tex)
    if sp.female:
        b.node("plate_bust", "torso", (0, 0.252, -0.024), "box", (0.384, 0.124, 0.226), (0, 0, 0), "material", euler=(-6, 0, 0), tex=chest_tex)
    b.node("plate_trim", "torso", (0, 0.425, 0), "box", (cw + 0.010, 0.036, cd + 0.008), (0, 0, 0), "accent", tex="gear/metal_guard")
    b.node("fauld", "hips", (0, 0.03, 0), "box", (sp.hips_size[0] + 0.028, 0.14, sp.hips_size[2] + 0.028), (0, 0, 0), "material", tex="gear/armor_plate")
    for side, sgn in (("l", -1), ("r", 1)):
        sw = sp.upper_arm_w + 0.020
        b.node(f"mail_uarm_{side}", f"upper_arm_{side}", (0, 0.01, 0), "box", (sw, 0.28, sw), (0, -0.14, 0), color="#8A909A", tex="player/chainmail")
        b.node(f"pauldron_{side}", f"upper_arm_{side}", (sgn * 0.014, 0.02, 0), "box", (sw + 0.047, 0.12, sw + 0.067), (0, -0.03, 0), "material", euler=(0, 0, -sgn * 8), tex="gear/armor_plate")
    return b


def build_part_leg_guards(sp: BodySpec = MALE_SPEC):
    """Articulated crafted greaves/tassets (`slot: material`) bound to `hips` + `upper_leg_l/r`!"""
    b = wearable_builder(sp, bones=("hips", "upper_leg_l", "upper_leg_r"))
    b.slots = {"skin": "#EAC09E", "primary": "#5A606A", "accent": "#C8A050", "material": "#A0A4AA"}
    b.node("belt", "hips", (0, 0.065, 0), "box", (sp.hips_size[0] + 0.032, 0.058, sp.hips_size[2] + 0.032), (0, 0, 0), "accent", tex="gear/leather_grip")
    uw, _, ud = sp.upper_leg_size
    for side in ("l", "r"):
        b.node(f"cuisse_{side}", f"upper_leg_{side}", (0, -0.185, 0), "box", (uw + 0.026, 0.35, ud + 0.026), (0, 0, 0), "material", tex="gear/armor_plate")
    return b


def build_part_boot_soles(sp: BodySpec = MALE_SPEC):
    """Articulated crafted armored boots (`slot: material`) bound to `lower_leg_l/r` + `foot_l/r`!"""
    b = wearable_builder(sp, bones=("lower_leg_l", "lower_leg_r", "foot_l", "foot_r"))
    b.slots = {"skin": "#EAC09E", "primary": "#5A606A", "accent": "#C8A050", "material": "#A0A4AA"}
    lw, _, ld = sp.lower_leg_size
    fw, fh, fd = sp.foot_size
    for side in ("l", "r"):
        b.node(f"cuff_{side}", f"lower_leg_{side}", (0, -0.075, -0.004), "box", (lw + 0.044, 0.068, ld + 0.044), (0, -0.034, 0), "accent", tex="gear/metal_guard")
        b.node(f"greave_{side}", f"lower_leg_{side}", (0, -0.145, -0.004), "box", (lw + 0.032, 0.22, ld + 0.032), (0, -0.11, 0), "material", tex="gear/armor_plate")
        b.node(f"sabaton_{side}", f"foot_{side}", (0, 0, 0), "box", (fw + 0.032, fh + 0.032, fd + 0.035), (0, -0.068, -0.036), "material", tex="gear/armor_plate")
    return b


# ---- Registry & Build Driver --------------------------------------------------------------------

def all_modular_models():
    m = {
        # Base bodies
        "humanoid": build_base_body(MALE_SPEC),
        "humanoid_female": build_base_body(FEMALE_SPEC),

        # 3D Hairstyles & Beards
        "hair/tousled": build_hair_tousled(),
        "hair/side_braid": build_hair_side_braid(),
        "hair/bangs": build_hair_bangs(),
        "hair/spiky": build_hair_spiky(),
        "hair/side_sweep": build_hair_side_sweep(),
        "hair/bob": build_hair_bob(),
        "hair/scholar": build_hair_scholar(),
        "hair/mohawk": build_hair_mohawk(),
        "hair/ponytail": build_hair_ponytail(),
        "hair/beard_full": build_beard("full"),
        "hair/beard_elder": build_beard("elder"),
        "hair/beard_goatee": build_beard("goatee"),

        # Universal Headgear, Accessories, Boots, Back & Held Props
        "wearables/cheek_plaster": build_cheek_plaster(),
        "wearables/bandit_mask": build_bandit_mask(),
        "wearables/hood_cloth": build_hood(),
        "wearables/helm_guard": build_helm_guard(),
        "wearables/hat_trader": build_hat(straw=False),
        "wearables/hat_straw": build_hat(straw=True),
        "wearables/scarf_neck": build_scarf(),
        "wearables/boots_cuffed_grey": build_boots("grey", short=False),
        "wearables/boots_buckled_brown": build_boots("brown", short=False),
        "wearables/boots_simple": build_boots("simple", short=True),
        "wearables/boots_plate": build_boots("plate", short=False),
        "wearables/pack_trader": build_pack_trader(),
        "wearables/quiver_arrows": build_quiver(),
        "wearables/prop_sword": build_prop_sword(),
        "wearables/prop_hoe": build_prop_hoe(),
        "wearables/prop_hammer": build_prop_hammer(),
        "wearables/prop_staff": build_prop_staff(),
        "wearables/prop_shield": build_prop_shield(),
        "wearables/prop_bow": build_prop_bow(),

        # Articulated Gameplay Armor Parts (Male + Female `_f`)
        "parts/chest_plate": build_part_chest_plate(MALE_SPEC),
        "parts/chest_plate_f": build_part_chest_plate(FEMALE_SPEC),
        "parts/leg_guards": build_part_leg_guards(MALE_SPEC),
        "parts/leg_guards_f": build_part_leg_guards(FEMALE_SPEC),
        "parts/boot_soles": build_part_boot_soles(MALE_SPEC),
        "parts/boot_soles_f": build_part_boot_soles(FEMALE_SPEC),
    }

    # Parametric Male + Female (`_f`) fitted torso, arm/hand, waist, and leg wearables!
    for sfx, sp in (("", MALE_SPEC), ("_f", FEMALE_SPEC)):
        m[f"wearables/tunic_laced{sfx}"] = build_tunic(sp, "laced")
        m[f"wearables/tunic_scoop{sfx}"] = build_tunic(sp, "scoop")
        m[f"wearables/vest_quilted{sfx}"] = build_tunic(sp, "quilted")
        m[f"wearables/tunic_ranger{sfx}"] = build_tunic(sp, "ranger")
        m[f"wearables/overalls_farmer{sfx}"] = build_tunic(sp, "overalls")
        m[f"wearables/robe_keeper{sfx}"] = build_robe(sp)
        m[f"wearables/armor_guard{sfx}"] = build_armor_guard(sp)

        m[f"wearables/wraps_and_gloves{sfx}"] = build_hands(sp, "wraps_and_gloves")
        m[f"wearables/bracer_and_gloves{sfx}"] = build_hands(sp, "bracer_and_gloves")
        m[f"wearables/fingerless_gloves{sfx}"] = build_hands(sp, "fingerless_gloves")
        m[f"wearables/work_gloves{sfx}"] = build_hands(sp, "work_gloves")
        m[f"wearables/gauntlets_plate{sfx}"] = build_hands(sp, "gauntlets_plate")

        m[f"wearables/belt_leather_pouch{sfx}"] = build_waist(sp, "leather_pouch")
        m[f"wearables/belt_sash{sfx}"] = build_waist(sp, "sash")
        m[f"wearables/apron_leather{sfx}"] = build_waist(sp, "apron_leather")
        m[f"wearables/apron_cloth{sfx}"] = build_waist(sp, "apron_cloth")
        m[f"wearables/stole_liturgical{sfx}"] = build_waist(sp, "stole")
        m[f"wearables/tabard_guard{sfx}"] = build_waist(sp, "tabard_guard")

        m[f"wearables/trousers_adventurer{sfx}"] = build_legs(sp, chainmail=False)
        m[f"wearables/legs_chainmail{sfx}"] = build_legs(sp, chainmail=True)

    return m


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(WORKSPACE, "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    args = ap.parse_args()

    tex_count = generate_textures()
    print(f"Wrote {tex_count} 32x32 textures to {TEX_DIR}")

    models = all_modular_models()
    failures = 0
    for mid, b in models.items():
        js_path = os.path.join(OUT_JSON_DIR, mid + ".json")
        out_path = os.path.join(ASSETS, "models", mid + ".bqmodel")
        os.makedirs(os.path.dirname(js_path), exist_ok=True)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        with open(js_path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(b.json(), f, indent=2)
        r = subprocess.run([args.editor, "--import", js_path, "--out", out_path], capture_output=True, text=True)
        if r.returncode != 0:
            sys.stderr.write(f"FAILED {mid}: {r.stderr}\n")
            failures += 1
    print(f"Built {len(models) - failures}/{len(models)} modular models")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
