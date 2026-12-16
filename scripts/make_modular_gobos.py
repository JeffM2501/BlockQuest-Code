"""Build BlockQuest's modular male & female gobo (goblin) base models, hair, basic equipment, and textures.

Gobos are compact ~1.0 unit tall goblin-like creatures with expressive proportions,
large pointed horizontal ears, green skin tones, and modular basic equipment inspired
by the concept art.

Generates:
  * Base male gobo body (~1.02 m tall) -> `assets/models/gobo.bqmodel`
  * Base female gobo body (~1.00 m tall) -> `assets/models/gobo_female.bqmodel`
  * 3D goblin hairstyles -> `assets/models/hair/gobo_{wavy,tousled,spiky}.bqmodel`
  * Male & female-fitted basic equipment wearables -> `assets/models/wearables/gobo_*.bqmodel`
  * Socket-attached basic gobo weapons -> `assets/models/wearables/prop_gobo_*.bqmodel`
  * 32x32 RGBA pixel-art textures -> `assets/textures/models/modular/gobo_*.png`
  * 2D face layer textures -> `assets/textures/layers/*/gobo_*.png`

Usage:
  python code/scripts/make_modular_gobos.py [--editor PATH]
"""

import argparse
from dataclasses import dataclass
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from make_modular_humanoids import (
    ASSETS,
    Builder,
    Canvas,
    HAIR_TEX,
    OUT_JSON_DIR,
    TEX_DIR,
    clamp,
    h2,
    hex_rgba,
    mix,
    scale_rgb,
)

LAYERS_DIR = os.path.join(ASSETS, "textures", "models", "layers")


@dataclass(frozen=True)
class GoboBodySpec:
    female: bool
    root_scale: float
    skin_default: str
    hips_y: float
    hips_size: tuple
    torso_y: float
    torso_size: tuple
    chest_upper_size: tuple
    head_y: float
    head_size: tuple
    neck_size: tuple
    shoulder_x: float
    arm_y: float
    upper_arm_len: float
    lower_arm_len: float
    upper_arm_w: float
    lower_arm_w: float
    hand_w: float
    leg_x: float
    upper_leg_size: tuple
    lower_leg_size: tuple
    foot_size: tuple


# Scrappy male gobo (~1.02 m tall): compact sturdy frame, slightly broader chest, big expressive head & ears.
GOBO_MALE_SPEC = GoboBodySpec(
    female=False,
    root_scale=0.595,
    skin_default="#72AC56",
    hips_y=0.80,
    hips_size=(0.410, 0.145, 0.240),
    torso_y=0.08,
    torso_size=(0.380, 0.360, 0.228),
    chest_upper_size=(0.435, 0.185, 0.246),
    head_y=0.40,
    head_size=(0.450, 0.430, 0.430),  # (0.80 + 0.08 + 0.40 + 0.43) * 0.595 = 1.017 m
    neck_size=(0.155, 0.075, 0.145),
    shoulder_x=0.280,
    arm_y=0.335,
    upper_arm_len=0.28,
    lower_arm_len=0.24,
    upper_arm_w=0.122,
    lower_arm_w=0.110,
    hand_w=0.106,
    leg_x=0.116,
    upper_leg_size=(0.194, 0.340, 0.224),
    lower_leg_size=(0.164, 0.340, 0.180),
    foot_size=(0.172, 0.120, 0.252),
)

# Nimble-curvy female gobo (~1.00 m tall): defined waist, fuller chest/hips & sturdy thighs matching concept art.
GOBO_FEMALE_SPEC = GoboBodySpec(
    female=True,
    root_scale=0.585,
    skin_default="#7FB862",
    hips_y=0.80,
    hips_size=(0.456, 0.150, 0.256),
    torso_y=0.08,
    torso_size=(0.330, 0.360, 0.210),
    chest_upper_size=(0.392, 0.180, 0.226),
    head_y=0.40,
    head_size=(0.440, 0.420, 0.420),  # (0.80 + 0.08 + 0.40 + 0.42) * 0.585 = 0.995 m
    neck_size=(0.132, 0.075, 0.128),
    shoulder_x=0.244,
    arm_y=0.330,
    upper_arm_len=0.28,
    lower_arm_len=0.24,
    upper_arm_w=0.104,
    lower_arm_w=0.094,
    hand_w=0.094,
    leg_x=0.120,
    upper_leg_size=(0.214, 0.340, 0.244),
    lower_leg_size=(0.162, 0.340, 0.178),
    foot_size=(0.168, 0.120, 0.244),
)


# ---- 32x32 modular textures (`assets/textures/models/modular/gobo_*.png`) ------------------------

def make_gobo_skin_smooth():
    """Soft luminance-shaded goblin skin (tintable via slot='skin')."""
    c = Canvas(32, 32, hex_rgba("#FAFBF4"))
    for y in range(32):
        for x in range(32):
            bx, by = x // 2, y // 2
            dx = abs(bx - 7.5) / 8.0
            v = 0.99 - 0.075 * dx * dx - 0.03 * (by / 16.0)
            v += (h2(bx, by, 61) - 0.5) * 0.025
            g = clamp(int(round(252 * v)))
            c.set(x, y, (clamp(int(g * 0.98)), g, clamp(int(g * 0.95)), 255))
    return c


def make_gobo_skin_ear():
    """Goblin ear skin with warm subtle inner-ear shading (tintable via slot='skin')."""
    c = make_gobo_skin_smooth()
    for y in range(10, 24):
        for x in range(4, 28):
            c.set(x, y, scale_rgb(c.get(x, y), 0.87))
    c.rect(4, 4, 28, 8, hex_rgba("#FFFFFF"))
    return c


def make_gobo_skin_torso(female=False):
    """Goblin torso skin shading with subtle collarbone & contour."""
    c = make_gobo_skin_smooth()
    c.rect(6, 3, 13, 5, hex_rgba("#FFFFFF"))
    c.rect(19, 3, 26, 5, hex_rgba("#FFFFFF"))
    c.rect(14, 4, 18, 8, hex_rgba("#DDE4D4"))
    if not female:
        c.rect(5, 13, 14, 15, hex_rgba("#DCE2D2"))
        c.rect(18, 13, 27, 15, hex_rgba("#DCE2D2"))
        c.rect(15, 9, 17, 24, hex_rgba("#E4EAD8"))
    return c


def make_gobo_skin_hand():
    c = make_gobo_skin_smooth()
    c.rect(3, 12, 29, 15, hex_rgba("#FFFFFF"))
    for x in (8, 15, 22):
        c.rect(x, 16, x + 2, 32, hex_rgba("#CFD6C4"))
    return c


def make_gobo_skin_foot():
    c = make_gobo_skin_smooth()
    for x in (7, 13, 19, 24):
        c.rect(x, 23, x + 2, 32, hex_rgba("#C8D0BE"))
    c.rect(0, 28, 32, 32, hex_rgba("#BCC4B2"))
    return c


def make_gobo_head_front(female=False):
    """Fallback face texture shown in Model Editor when no 2D layer override is active."""
    c = make_gobo_skin_smooth()
    # Cute freckles across cheeks & nose bridge
    for fx, fy in ((7, 20), (9, 21), (11, 20), (20, 20), (22, 21), (24, 20)):
        c.set(fx, fy, hex_rgba("#C6D0B4"))
    # Little upturned nose highlight
    c.rect(15, 17, 17, 20, hex_rgba("#FFFFFF"))
    c.hline(15, 17, 20, hex_rgba("#CDD6BE"))
    # Big expressive golden/amber goblin eyes
    brow = hex_rgba("#34241A")
    lash = hex_rgba("#1A1210")
    sclera = hex_rgba("#FFFCE0")
    iris_hi = hex_rgba("#FFD24C")
    iris_lo = hex_rgba("#D8821C")
    pupil = hex_rgba("#1E120C")
    y0 = 11 if female else 12
    c.rect(4, y0 - 3, 12, y0 - 1, brow)
    c.rect(20, y0 - 3, 28, y0 - 1, brow)
    for (x0, ix) in ((4, 6), (20, 21)):
        c.rect(x0, y0, x0 + 8, 19, sclera)
        c.rect(ix, y0 + 1, ix + 5, 19, iris_hi)
        c.rect(ix, y0 + 1, ix + 5, y0 + 3, iris_lo)
        c.rect(ix + 2, y0 + 2, ix + 4, 18, pupil)
        c.rect(ix + 1, y0 + 2, ix + 3, y0 + 4, hex_rgba("#FFFFFF"))
        c.rect(x0, y0 - 1, x0 + 8, y0 + 1, lash)
    if female:
        c.rect(2, y0, 4, y0 + 2, lash)
        c.rect(28, y0, 30, y0 + 2, lash)
    # Mischievous fangy grin
    c.rect(10, 23, 22, 27, hex_rgba("#38181A"))
    c.hline(10, 22, 23, hex_rgba("#1C1210"))
    c.hline(11, 21, 24, hex_rgba("#F8F6EE"))
    for tx in (11, 14, 17, 20):
        c.set(tx, 25, hex_rgba("#F8F6EE"))
    return c


def make_gobo_head_side():
    c = make_gobo_skin_smooth()
    c.rect(0, 25, 32, 32, hex_rgba("#DCE2D2"))
    return c


def make_gobo_base_under():
    """Simple dark earth-brown cloth undergarment for bare gobo models."""
    c = Canvas(32, 32, hex_rgba("#3C3028"))
    for y in range(32):
        for x in range(32):
            v = 0.96 - 0.09 * (abs(x - 15.5) / 16.0)
            if (x // 2 + y // 2) % 2 == 0:
                v += 0.03
            c.set(x, y, scale_rgb(hex_rgba("#44362C"), v))
    c.rect(0, 0, 32, 3, hex_rgba("#584638"))
    return c


def make_gobo_blouse_cloth():
    """Soft cream/linen peasant blouse & puffed sleeves (tintable via primary)."""
    c = Canvas(32, 32, hex_rgba("#F4EFE6"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            v = 0.99 - 0.09 * dx * dx - 0.04 * (y / 32.0)
            if x in (7, 8, 15, 16, 23, 24):
                v -= 0.045
            c.set(x, y, scale_rgb((250, 246, 238, 255), v))
    # Subtle lacing at neckline
    for y in range(2, 12, 3):
        c.hline(13, 19, y, hex_rgba("#B6A692"))
    c.rect(15, 0, 17, 13, hex_rgba("#CEC2B0"))
    return c


def make_gobo_leather_dark():
    """Warm dark brown leather for tavern bodice, straps, pouches & boots."""
    hi = hex_rgba("#6A4732")
    mid = hex_rgba("#4C3224")
    lo = hex_rgba("#2E1D14")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            col = mix(hi, mid, dx * 0.7)
            if h2(x // 2, y // 2, 73) > 0.78:
                col = mix(col, lo, 0.35)
            c.set(x, y, col)
    c.rect(0, 0, 32, 2, hi)
    c.rect(0, 29, 32, 32, lo)
    # Stitching along sides
    for y in range(4, 28, 4):
        c.rect(3, y, 5, y + 2, hex_rgba("#8C6848"))
        c.rect(27, y, 29, y + 2, hex_rgba("#8C6848"))
    return c


def make_gobo_cloak_cloth():
    """Tattered dark charcoal-brown woven cloak cloth (tintable via primary)."""
    c = Canvas(32, 32, hex_rgba("#E0DDD8"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            v = 0.94 - 0.12 * dx * dx - 0.10 * (y / 32.0)
            if (x // 4) % 2 == 0:
                v += 0.04
            if y > 26 and ((x // 3) % 2 == 0):
                v -= 0.24
            g = clamp(int(round(244 * v)))
            c.set(x, y, (g, clamp(int(g * 0.98)), clamp(int(g * 0.95)), 255))
    return c


def make_gobo_gold():
    """Bright warm goblin gold for ear piercings, pendant, hair clip & buckles."""
    hi = hex_rgba("#FFE278")
    mid = hex_rgba("#DCA032")
    lo = hex_rgba("#8C5818")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            col = mix(hi, mid, dx)
            if y < 4 or y > 27:
                col = lo
            elif 8 <= y <= 14:
                col = mix(col, hi, 0.55)
            c.set(x, y, col)
    return c


def make_gobo_belt_pouch():
    """Dark leather belt with stitched seam and brass rivets."""
    c = make_gobo_leather_dark()
    c.rect(0, 12, 32, 14, hex_rgba("#281810"))
    for x in (5, 15, 25):
        c.rect(x, 14, x + 3, 18, hex_rgba("#DCA032"))
    return c


def make_gobo_boot():
    """Cuffed & buckled dark brown goblin boots."""
    c = make_gobo_leather_dark()
    c.rect(0, 0, 32, 6, hex_rgba("#5C3D2A"))
    c.rect(0, 6, 32, 8, hex_rgba("#2A1A12"))
    c.rect(0, 14, 32, 18, hex_rgba("#3A2418"))
    c.rect(12, 13, 20, 19, hex_rgba("#DCA032"))
    c.rect(0, 27, 32, 32, hex_rgba("#1E120C"))
    return c


def make_gobo_wraps():
    """Worn cloth & leather wrist wraps."""
    c = Canvas(32, 32, hex_rgba("#765842"))
    for y in range(32):
        band = (y // 5) % 2
        base = hex_rgba("#88684E") if band == 0 else hex_rgba("#644834")
        for x in range(32):
            v = 0.98 - 0.14 * (abs(x - 15.5) / 16.0)
            c.set(x, y, scale_rgb(base, v))
        if y % 5 == 0:
            c.hline(0, 32, y, hex_rgba("#3C281C"))
    return c


def make_gobo_wood():
    """Gnarled dark wood for goblin staff, club, and buckler."""
    hi = hex_rgba("#7A5438")
    mid = hex_rgba("#543824")
    lo = hex_rgba("#301E12")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            grain = h2(x // 2, y // 6, 109)
            col = mix(hi, lo, grain * 0.85)
            c.set(x, y, col)
    return c


def make_gobo_iron():
    """Crude hammered dark iron for goblin daggers, crescent staff tip, and studs."""
    hi = hex_rgba("#9AA2AC")
    mid = hex_rgba("#58606A")
    lo = hex_rgba("#2E343C")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            r = h2(x // 2, y // 2, 131)
            col = mix(hi, mid, abs(x - 15.5) / 16.0)
            if r > 0.7:
                col = mix(col, lo, 0.45)
            c.set(x, y, col)
    return c


def make_gobo_flame():
    """Glowing fire orb texture for the gobo ember staff."""
    c = Canvas(32, 32, hex_rgba("#FF9A1E"))
    for y in range(32):
        for x in range(32):
            dx = (x - 15.5) / 16.0
            dy = (y - 17.5) / 16.0
            d = (dx * dx + dy * dy) ** 0.5
            if d < 0.38:
                col = hex_rgba("#FFFCE0")
            elif d < 0.68:
                col = hex_rgba("#FFD238")
            elif d < 0.92:
                col = hex_rgba("#FF7A18")
            else:
                col = hex_rgba("#D83C12")
            c.set(x, y, col)
    return c


# ---- 2D Face Layer Textures (`assets/textures/layers/*/gobo_*.png`) ------------------------------

def make_layer_gobo_skin(face="front"):
    c = Canvas(32, 32, (255, 255, 255, 255))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 15.5) / 16.0
            if face == "top":
                v = 0.98 - 0.05 * dx
            elif face == "back":
                v = 0.93 - 0.07 * dx - 0.05 * max(0.0, dy)
            elif face == "side":
                v = 0.95 - 0.07 * dx - 0.05 * max(0.0, dy)
            else:
                v = 0.98 - 0.06 * dx - 0.04 * max(0.0, dy)
            v += (h2(x, y, 29) - 0.5) * 0.025
            g = clamp(int(round(252 * v)))
            c.set(x, y, (clamp(int(g * 0.98)), g, clamp(int(g * 0.95)), 255))
    if face == "front":
        # Cute small nose bridge highlight
        c.rect(15, 17, 17, 20, (255, 255, 255, 255))
        c.hline(15, 17, 20, (216, 224, 202, 255))
    return c


def make_layer_gobo_freckles():
    """Playful freckles across nose and cheeks (matching art pieces 1 & 2)."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    dot = (56, 86, 42, 165)
    for fx, fy in (
        (6, 20), (8, 21), (10, 20), (12, 19),
        (19, 19), (21, 20), (23, 21), (25, 20),
    ):
        c.set(fx, fy, dot)
    return c


def make_layer_gobo_eyes_bright():
    """Big expressive goblin eyes with winged lashes & subtle under-eye marks (art #1 & #3)."""
    sclera = Canvas(32, 32, (0, 0, 0, 0))
    iris = Canvas(32, 32, (0, 0, 0, 0))
    lash = (26, 18, 18, 255)
    for side, x0 in enumerate((4, 20)):
        sclera.rect(x0, 12, x0 + 8, 19, (252, 250, 232, 255))
        sclera.rect(x0, 11, x0 + 8, 13, lash)
        wing_x = x0 - 1 if side == 0 else x0 + 8
        sclera.set(wing_x, 11, lash)
        sclera.set(wing_x, 12, lash)
        ix = x0 + (2 if side == 0 else 1)
        sclera.rect(ix, 13, ix + 5, 19, (34, 24, 20, 255))
        iris.rect(ix + 1, 13, ix + 4, 18, (248, 248, 248, 255))
        iris.hline(ix + 1, ix + 4, 18, (195, 195, 195, 255))
        # Dark slit/pupil center + bright specular highlight
        sclera.rect(ix + 2, 14, ix + 3, 18, (24, 16, 14, 255))
        sclera.set(ix + 1, 14, (255, 255, 255, 255))
        # Subtle under-eye marking
        mx = x0 + 3
        sclera.set(mx, 20, (36, 30, 24, 175))
        sclera.set(mx, 21, (36, 30, 24, 110))
    return sclera, iris


def make_layer_gobo_eyes_drowsy():
    """Half-lidded relaxed goblin eyes (matching art #2)."""
    sclera = Canvas(32, 32, (0, 0, 0, 0))
    iris = Canvas(32, 32, (0, 0, 0, 0))
    lash = (38, 26, 22, 255)
    for side, x0 in enumerate((5, 20)):
        sclera.rect(x0, 14, x0 + 7, 19, (248, 245, 236, 255))
        sclera.rect(x0, 13, x0 + 7, 15, lash)
        wing_x = x0 - 1 if side == 0 else x0 + 7
        sclera.set(wing_x, 14, lash)
        ix = x0 + (2 if side == 0 else 1)
        sclera.rect(ix, 15, ix + 4, 19, (46, 32, 24, 255))
        iris.rect(ix + 1, 15, ix + 3, 18, (242, 242, 242, 255))
        sclera.set(ix + 1, 15, (255, 255, 255, 255))
    return sclera, iris


def make_layer_gobo_brows():
    """Thick expressive goblin brows (tintable by hair color)."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    for side, x0 in enumerate((4, 20)):
        for i in range(8):
            dy = 1 if (side == 0 and i >= 6) or (side == 1 and i <= 1) else 0
            y = 9 + dy
            c.set(x0 + i, y, (205, 205, 205, 255))
            c.set(x0 + i, y - 1, (238, 238, 238, 220))
    return c


def make_layer_gobo_mouth_fangs():
    """Wide mischievous sharp-toothed goblin grin (matching art #1 & #3)."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    outline = (32, 18, 18, 250)
    inner = (72, 24, 28, 245)
    teeth = (250, 248, 240, 255)
    c.rect(10, 23, 22, 27, inner)
    c.hline(10, 22, 22, outline)
    c.hline(11, 21, 27, outline)
    c.hline(11, 21, 23, teeth)
    for tx in (11, 14, 17, 20):
        c.set(tx, 24, teeth)
    c.set(12, 26, teeth)
    c.set(19, 26, teeth)
    return c


def make_layer_gobo_mouth_smile():
    """Cute relaxed goblin smile (matching art #2)."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    line = (46, 58, 34, 235)
    c.hline(13, 19, 24, line)
    c.set(12, 23, line)
    c.set(19, 23, line)
    return c


def generate_textures():
    modular = {
        "gobo_skin_smooth": make_gobo_skin_smooth(),
        "gobo_skin_ear": make_gobo_skin_ear(),
        "gobo_skin_torso_m": make_gobo_skin_torso(False),
        "gobo_skin_torso_f": make_gobo_skin_torso(True),
        "gobo_skin_hand": make_gobo_skin_hand(),
        "gobo_skin_foot": make_gobo_skin_foot(),
        "gobo_head_front_m": make_gobo_head_front(False),
        "gobo_head_front_f": make_gobo_head_front(True),
        "gobo_head_side": make_gobo_head_side(),
        "gobo_base_under": make_gobo_base_under(),
        "gobo_blouse_cloth": make_gobo_blouse_cloth(),
        "gobo_leather_dark": make_gobo_leather_dark(),
        "gobo_cloak_cloth": make_gobo_cloak_cloth(),
        "gobo_gold": make_gobo_gold(),
        "gobo_belt_pouch": make_gobo_belt_pouch(),
        "gobo_boot": make_gobo_boot(),
        "gobo_wraps": make_gobo_wraps(),
        "gobo_wood": make_gobo_wood(),
        "gobo_iron": make_gobo_iron(),
        "gobo_flame": make_gobo_flame(),
    }
    for tid, canvas in modular.items():
        canvas.save(os.path.join(TEX_DIR, f"{tid}.png"))

    bright_s, bright_i = make_layer_gobo_eyes_bright()
    drowsy_s, drowsy_i = make_layer_gobo_eyes_drowsy()
    layer_files = {
        os.path.join("skin", "gobo_front.png"): make_layer_gobo_skin("front"),
        os.path.join("skin", "gobo_top.png"): make_layer_gobo_skin("top"),
        os.path.join("skin", "gobo_side.png"): make_layer_gobo_skin("side"),
        os.path.join("skin", "gobo_back.png"): make_layer_gobo_skin("back"),
        os.path.join("complexion", "gobo_freckles.png"): make_layer_gobo_freckles(),
        os.path.join("eyes", "gobo_bright_sclera.png"): bright_s,
        os.path.join("eyes", "gobo_bright_iris.png"): bright_i,
        os.path.join("eyes", "gobo_drowsy_sclera.png"): drowsy_s,
        os.path.join("eyes", "gobo_drowsy_iris.png"): drowsy_i,
        os.path.join("brows", "gobo_expressive.png"): make_layer_gobo_brows(),
        os.path.join("mouth", "gobo_fangs.png"): make_layer_gobo_mouth_fangs(),
        os.path.join("mouth", "gobo_smile.png"): make_layer_gobo_mouth_smile(),
    }
    for rel, canvas in layer_files.items():
        canvas.save(os.path.join(LAYERS_DIR, rel))

    return len(modular), len(layer_files)


# ---- Helper builders for gobo bone-bound hair & wearables ---------------------------------------

def gobo_hair_builder(preview_hair="#563826", preview_accent="#DCA032"):
    b = Builder({"skin": "#7FB862", "primary": preview_hair, "accent": preview_accent, "material": "#A0A4AA"})
    b.node("root")
    b.anchor("head", "root", (0, GOBO_FEMALE_SPEC.hips_y + GOBO_FEMALE_SPEC.torso_y + GOBO_FEMALE_SPEC.head_y, 0))
    return b


def gobo_wearable_builder(sp: GoboBodySpec, primary="#EAE2D2", accent="#DCA032", bones=()):
    b = Builder({"skin": sp.skin_default, "primary": primary, "accent": accent, "material": "#A0A4AA"})
    b.node("root")
    hy = sp.hips_y
    ty = hy + sp.torso_y
    pos_map = {
        "hips": ("root", (0, hy, 0)),
        "torso": ("hips" if "hips" in bones else "root", (0, sp.torso_y, 0) if "hips" in bones else (0, ty, 0)),
        "head": ("torso" if "torso" in bones else "root", (0, sp.head_y, 0) if "torso" in bones else (0, ty + sp.head_y, 0)),
    }
    for side, sgn in (("l", -1), ("r", 1)):
        pos_map[f"upper_arm_{side}"] = (
            "torso" if "torso" in bones else "root",
            (sgn * sp.shoulder_x, sp.arm_y, 0) if "torso" in bones else (sgn * sp.shoulder_x, ty + sp.arm_y, 0),
        )
        pos_map[f"lower_arm_{side}"] = (
            f"upper_arm_{side}" if f"upper_arm_{side}" in bones else "root",
            (0, -sp.upper_arm_len, 0) if f"upper_arm_{side}" in bones else (sgn * sp.shoulder_x, ty + sp.arm_y - sp.upper_arm_len, 0),
        )
        pos_map[f"hand_{side}"] = (
            f"lower_arm_{side}" if f"lower_arm_{side}" in bones else "root",
            (0, -sp.lower_arm_len, 0) if f"lower_arm_{side}" in bones else (sgn * sp.shoulder_x, ty + sp.arm_y - sp.upper_arm_len - sp.lower_arm_len, 0),
        )
        pos_map[f"upper_leg_{side}"] = (
            "hips" if "hips" in bones else "root",
            (sgn * sp.leg_x, 0, 0) if "hips" in bones else (sgn * sp.leg_x, hy, 0),
        )
        pos_map[f"lower_leg_{side}"] = (
            f"upper_leg_{side}" if f"upper_leg_{side}" in bones else "root",
            (0, -sp.upper_leg_size[1], 0) if f"upper_leg_{side}" in bones else (sgn * sp.leg_x, hy - sp.upper_leg_size[1], 0),
        )
        pos_map[f"foot_{side}"] = (
            f"lower_leg_{side}" if f"lower_leg_{side}" in bones else "root",
            (0, -sp.lower_leg_size[1], 0) if f"lower_leg_{side}" in bones else (sgn * sp.leg_x, hy - sp.upper_leg_size[1] - sp.lower_leg_size[1], 0),
        )
    for bone in bones:
        parent, pos = pos_map[bone]
        b.anchor(bone, parent, pos)
    return b


# ---- 1. Base Male & Female Gobo Bodies (`gobo.bqmodel`, `gobo_female.bqmodel`) ------------------

def build_gobo_base(sp: GoboBodySpec):
    """~1.0 unit tall gobo body with big expressive head, long pointed ears, 16 bones, 9 sockets & sets."""
    b = Builder({
        "skin": sp.skin_default,
        "primary": "#EFE8DA" if sp.female else "#6C4C36",
        "accent": "#DCA032",
        "material": "#8E96A0",
    })

    b.node("root", scale=sp.root_scale)
    b.node("hips", "root", (0, sp.hips_y, 0), "box", sp.hips_size, (0, 0.01, 0),
           color="#FFFFFF", tex="modular/gobo_base_under")

    torso_tex = "modular/gobo_skin_torso_f" if sp.female else "modular/gobo_skin_torso_m"
    b.node("torso", "hips", (0, sp.torso_y, 0), "box", sp.torso_size, (0, sp.torso_size[1] * 0.5, 0),
           slot="skin",
           tex=("modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_smooth",
                None, "modular/gobo_skin_smooth", torso_tex))
    b.node("chest_base", "torso", (0, 0.265, 0), "box", sp.chest_upper_size, (0, 0, 0),
           slot="skin",
           tex=("modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_smooth",
                None, "modular/gobo_skin_smooth", torso_tex))
    b.node("neck_skin", "torso", (0, 0.378, 0), "box", sp.neck_size, (0, 0, 0),
           slot="skin", tex="modular/gobo_skin_smooth")

    if sp.female:
        # Modest dark cloth bandeau on bare female gobo (covered by tunics/bodices)
        b.node("base_bandeau", "torso", (0, 0.208, -0.030), "box", (0.376, 0.122, 0.218), (0, 0, 0),
               color="#FFFFFF", euler=(-8, 0, 0), tex="modular/gobo_base_under")
    else:
        b.node("base_pecs", "torso", (0, 0.215, -0.010), "box", (0.405, 0.112, 0.236), (0, 0, 0),
               slot="skin", euler=(-2, 0, 0), tex=torso_tex)

    # Big expressive head + iconic long horizontal-perky pointed goblin ears
    head_front = "modular/gobo_head_front_f" if sp.female else "modular/gobo_head_front_m"
    b.node("head", "torso", (0, sp.head_y, 0), "box", sp.head_size, (0, sp.head_size[1] * 0.5, 0),
           slot="skin",
           tex=("modular/gobo_head_side", "modular/gobo_head_side", "modular/gobo_skin_smooth",
                None, "modular/gobo_skin_smooth", head_front))
    ear_x0 = sp.head_size[0] * 0.5
    ear_y0 = sp.head_size[1] * 0.48
    for side, sgn in (("l", -1), ("r", 1)):
        # 3-segment tapered long goblin ear extending wide horizontally and slightly upward
        b.node(f"ear_{side}", "head", (sgn * (ear_x0 + 0.045), ear_y0, 0.012), "box",
               (0.135, 0.092, 0.052), (0, 0, 0),
               slot="skin", euler=(0, -sgn * 10, sgn * 10),
               tex=("modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_smooth",
                    "modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_ear"))
        b.node(f"ear_mid_{side}", "head", (sgn * (ear_x0 + 0.145), ear_y0 + 0.022, 0.028), "box",
               (0.125, 0.066, 0.038), (0, 0, 0),
               slot="skin", euler=(0, -sgn * 12, sgn * 14),
               tex=("modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_smooth",
                    "modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_ear"))
        b.node(f"ear_tip_{side}", "head", (sgn * (ear_x0 + 0.228), ear_y0 + 0.044, 0.044), "box",
               (0.092, 0.036, 0.024), (0, 0, 0),
               slot="skin", euler=(0, -sgn * 14, sgn * 18), tex="modular/gobo_skin_smooth")

    # Arms
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_arm_{side}", "torso", (sgn * sp.shoulder_x, sp.arm_y, 0), "box",
               (sp.upper_arm_w, sp.upper_arm_len, sp.upper_arm_w), (0, -sp.upper_arm_len * 0.5, 0),
               slot="skin", tex="modular/gobo_skin_smooth")
        b.node(f"lower_arm_{side}", f"upper_arm_{side}", (0, -sp.upper_arm_len, 0), "box",
               (sp.lower_arm_w, sp.lower_arm_len, sp.lower_arm_w), (0, -sp.lower_arm_len * 0.5, 0),
               slot="skin", tex="modular/gobo_skin_smooth")
        b.node(f"hand_{side}", f"lower_arm_{side}", (0, -sp.lower_arm_len, 0), "box",
               (sp.hand_w, 0.108, sp.hand_w), (0, -0.054, 0),
               slot="skin", tex="modular/gobo_skin_hand")

    # Legs & feet (feet rest cleanly at y = 0.000)
    for side, sgn in (("l", -1), ("r", 1)):
        ul_h = sp.upper_leg_size[1]
        ll_h = sp.lower_leg_size[1]
        b.node(f"upper_leg_{side}", "hips", (sgn * sp.leg_x, 0, 0), "box",
               sp.upper_leg_size, (0, -ul_h * 0.5, 0), slot="skin", tex="modular/gobo_skin_smooth")
        b.node(f"base_short_{side}", f"upper_leg_{side}", (0, -0.068, 0), "box",
               (sp.upper_leg_size[0] + 0.006, 0.145, sp.upper_leg_size[2] + 0.006), (0, 0, 0),
               color="#FFFFFF", tex="modular/gobo_base_under")
        if sp.female:
            b.node(f"thigh_curve_{side}", f"upper_leg_{side}", (sgn * 0.098, -0.128, 0), "box",
                   (0.044, 0.220, 0.220), (0, 0, 0), slot="skin", euler=(0, 0, -sgn * 8),
                   tex="modular/gobo_skin_smooth")
        b.node(f"lower_leg_{side}", f"upper_leg_{side}", (0, -ul_h, 0), "box",
               sp.lower_leg_size, (0, -ll_h * 0.5, 0), slot="skin", tex="modular/gobo_skin_smooth")
        b.node(f"foot_{side}", f"lower_leg_{side}", (0, -ll_h, 0), "box",
               sp.foot_size, (0, -sp.foot_size[1] * 0.5, -0.028), slot="skin",
               tex=("modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_foot",
                    "modular/gobo_skin_smooth", "modular/gobo_skin_smooth", "modular/gobo_skin_foot"))

    # All 9 standard sockets
    b.socket("head", "head", (0, sp.head_size[1] * 0.5, 0))
    b.socket("neck", "torso", (0, 0.345, -0.05))
    b.socket("chest", "torso", (0, 0.16, 0))
    b.socket("back", "torso", (0, 0.14, 0.19))
    b.socket("legs", "hips", (0, -0.38, 0))
    b.socket("feet", "root", (0, 0.06, 0))
    b.socket("hand_r", "hand_r", (0.0, -0.054, -0.115), rotation=(-0.7071068, 0.0, 0.0, 0.7071068))
    b.socket("hand_l", "hand_l", (-0.02, -0.054, -0.115))
    b.socket("finger", "hand_r", (0.048, -0.10, -0.115))

    upper = b.descendants("torso")
    b.sets["upper_body"] = upper
    b.sets["lower_body"] = [n for n in b.descendants("hips") if n not in upper] + ["root"]
    fp = []
    for side in ("l", "r"):
        fp += b.descendants(f"upper_arm_{side}")
    b.sets["first_person"] = fp
    return b


# ---- 2. 3D Goblin Hairstyles (`hair/gobo_*.bqmodel`) --------------------------------------------

def build_hair_gobo_wavy():
    """Long messy wavy goblin hair with ahoge cowlick & face-framing locks (art #2)."""
    b = gobo_hair_builder(preview_hair="#463E38")
    b.node("crown_top", "head", (0, 0.435, 0.015), "box", (0.485, 0.110, 0.470), (0, 0, 0),
           "primary", tex=HAIR_TEX)
    b.node("crown_ahoge", "head", (-0.03, 0.515, -0.02), "box", (0.065, 0.085, 0.050), (0, 0, 0),
           "primary", euler=(12, 0, 24), tex=HAIR_TEX)
    b.node("bang_l", "head", (-0.13, 0.365, -0.220), "box", (0.210, 0.130, 0.080), (0, 0, 0),
           "primary", euler=(-8, 0, 14), tex=HAIR_TEX)
    b.node("bang_r", "head", (0.12, 0.365, -0.220), "box", (0.200, 0.125, 0.080), (0, 0, 0),
           "primary", euler=(-8, 0, -14), tex=HAIR_TEX)
    # Face-framing front locks that tuck in front of the big ears
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"front_lock_{side}", "head", (sgn * 0.215, 0.195, -0.145), "box", (0.082, 0.290, 0.105), (0, 0, 0),
               "primary", euler=(-4, 0, -sgn * 8), tex=HAIR_TEX)
        b.node(f"side_cascade_{side}", "head", (sgn * 0.255, 0.02, 0.125), "box", (0.120, 0.360, 0.210), (0, 0, 0),
               "primary", euler=(10, 0, -sgn * 14), tex=HAIR_TEX)
    b.node("back_upper", "head", (0, 0.215, 0.235), "box", (0.495, 0.380, 0.105), (0, 0, 0),
           "primary", euler=(8, 0, 0), tex=HAIR_TEX)
    b.node("back_lower", "head", (0, -0.055, 0.275), "box", (0.550, 0.340, 0.120), (0, 0, 0),
           "primary", euler=(14, 0, 0), tex=HAIR_TEX)
    return b


def build_hair_gobo_tousled():
    """Messy shoulder-length goblin bob with parted bangs, side locks & gold clip (art #1 & #3)."""
    b = gobo_hair_builder(preview_hair="#6E442A", preview_accent="#DCA032")
    b.node("crown_top", "head", (0, 0.432, 0.012), "box", (0.480, 0.105, 0.462), (0, 0, 0),
           "primary", tex=HAIR_TEX)
    b.node("crown_tuft", "head", (-0.06, 0.498, -0.03), "box", (0.200, 0.068, 0.220), (0, 0, 0),
           "primary", euler=(0, 0, 12), tex=HAIR_TEX)
    b.node("bang_mid", "head", (0.0, 0.372, -0.224), "box", (0.140, 0.115, 0.072), (0, 0, 0),
           "primary", euler=(-10, 0, -6), tex=HAIR_TEX)
    b.node("bang_l", "head", (-0.145, 0.365, -0.218), "box", (0.170, 0.125, 0.078), (0, 0, 0),
           "primary", euler=(-8, 0, 16), tex=HAIR_TEX)
    b.node("bang_r", "head", (0.145, 0.365, -0.218), "box", (0.170, 0.125, 0.078), (0, 0, 0),
           "primary", euler=(-8, 0, -16), tex=HAIR_TEX)
    # Little gold triangle hair clip on right temple (like art #1!)
    b.node("hair_clip", "head", (0.165, 0.395, -0.236), "box", (0.072, 0.044, 0.026), (0, 0, 0),
           "accent", euler=(0, 0, -18), tex="modular/gobo_gold")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"cheek_lock_{side}", "head", (sgn * 0.212, 0.185, -0.145), "box", (0.078, 0.280, 0.098), (0, 0, 0),
               "primary", euler=(-5, 0, -sgn * 6), tex=HAIR_TEX)
        b.node(f"neck_fluff_{side}", "head", (sgn * 0.215, 0.075, 0.135), "box", (0.105, 0.220, 0.180), (0, 0, 0),
               "primary", euler=(8, 0, -sgn * 12), tex=HAIR_TEX)
    b.node("back_bob", "head", (0, 0.210, 0.232), "box", (0.485, 0.350, 0.100), (0, 0, 0),
           "primary", euler=(8, 0, 0), tex=HAIR_TEX)
    return b


def build_hair_gobo_spiky():
    """Wild unkempt spiky goblin crest & shaggy nape (great for scrappy scouts/raiders)."""
    b = gobo_hair_builder(preview_hair="#3E2B22")
    b.node("crown_base", "head", (0, 0.428, 0.015), "box", (0.468, 0.090, 0.450), (0, 0, 0),
           "primary", tex=HAIR_TEX)
    b.node("spike_front", "head", (0.02, 0.495, -0.140), "box", (0.130, 0.115, 0.130), (0, 0, 0),
           "primary", euler=(-24, 0, -10), tex=HAIR_TEX)
    b.node("spike_mid", "head", (-0.04, 0.520, 0.010), "box", (0.150, 0.130, 0.150), (0, 0, 0),
           "primary", euler=(8, 0, 14), tex=HAIR_TEX)
    b.node("spike_back", "head", (0.03, 0.475, 0.170), "box", (0.160, 0.120, 0.145), (0, 0, 0),
           "primary", euler=(28, 0, -8), tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"spike_side_{side}", "head", (sgn * 0.195, 0.440, -0.02), "box", (0.115, 0.095, 0.160), (0, 0, 0),
               "primary", euler=(0, 0, -sgn * 26), tex=HAIR_TEX)
    b.node("back_shag", "head", (0, 0.240, 0.228), "box", (0.455, 0.280, 0.088), (0, 0, 0),
           "primary", euler=(8, 0, 0), tex=HAIR_TEX)
    return b


# ---- 3. Basic Equipment Wearables (male & `_f` female fits) -------------------------------------

def build_gobo_ear_studs(sp: GoboBodySpec):
    """Gold ear studs/piercings along lower goblin ear rim + gold drop pendant choker (art #1)."""
    b = gobo_wearable_builder(sp, accent="#DCA032", bones=("torso", "head"))
    ear_x0 = sp.head_size[0] * 0.5
    ear_y0 = sp.head_size[1] * 0.48
    for side, sgn in (("l", -1), ("r", 1)):
        for i, (dx, dy) in enumerate(((0.06, -0.042), (0.115, -0.024), (0.165, -0.004))):
            b.node(f"ear_ring_{side}_{i}", "head",
                   (sgn * (ear_x0 + dx), ear_y0 + dy, 0.018 + i * 0.008),
                   "box", (0.024, 0.028, 0.034), (0, 0, 0),
                   "accent", tex="modular/gobo_gold")
    # Choker + teardrop gold pendant at neck
    nw, _, nd = sp.neck_size
    b.node("choker_band", "torso", (0, 0.365, 0), "box", (nw + 0.026, 0.028, nd + 0.026), (0, 0, 0),
           color="#FFFFFF", tex="modular/gobo_leather_dark")
    b.node("choker_gem", "torso", (0, 0.336, -(nd * 0.5 + 0.022)), "box", (0.042, 0.056, 0.024), (0, 0, 0),
           "accent", tex="modular/gobo_gold")
    return b


def build_gobo_tunic(sp: GoboBodySpec):
    """Peasant/adventurer laced cloth tunic with puffy sleeves (art #2)."""
    b = gobo_wearable_builder(sp, primary="#EFE6D8", accent="#5A3D2B",
                              bones=("torso", "upper_arm_l", "upper_arm_r", "lower_arm_l", "lower_arm_r"))
    tw, th, td = sp.torso_size
    cw, ch, cd = sp.chest_upper_size
    b.node("tunic_body", "torso", (0, th * 0.48, 0), "box", (tw + 0.022, th + 0.010, td + 0.022), (0, 0, 0),
           "primary", tex="modular/gobo_blouse_cloth")
    b.node("tunic_upper", "torso", (0, 0.258, 0), "box", (cw + 0.020, ch + 0.012, cd + 0.022), (0, 0, 0),
           "primary", tex="modular/gobo_blouse_cloth")
    if sp.female:
        b.node("tunic_bust", "torso", (0, 0.208, -0.032), "box", (0.398, 0.130, 0.232), (0, 0, 0),
               "primary", euler=(-8, 0, 0), tex="modular/gobo_blouse_cloth")
    # Puffy peasant sleeves
    sw = sp.upper_arm_w + (0.068 if sp.female else 0.040)
    lw = sp.lower_arm_w + (0.056 if sp.female else 0.032)
    for side in ("l", "r"):
        b.node(f"sleeve_hi_{side}", f"upper_arm_{side}", (0, -sp.upper_arm_len * 0.48, 0), "box",
               (sw, sp.upper_arm_len + 0.01, sw), (0, 0, 0), "primary", tex="modular/gobo_blouse_cloth")
        b.node(f"sleeve_lo_{side}", f"lower_arm_{side}", (0, -sp.lower_arm_len * 0.42, 0), "box",
               (lw, sp.lower_arm_len * 0.85, lw), (0, 0, 0), "primary", tex="modular/gobo_blouse_cloth")
    return b


def build_gobo_tavern_apron(sp: GoboBodySpec):
    """White puffy-sleeved blouse + dark brown leather tavern bodice/apron (art #1)."""
    b = gobo_wearable_builder(sp, primary="#F6F2EA", accent="#4C3224",
                              bones=("torso", "upper_arm_l", "upper_arm_r"))
    tw, th, td = sp.torso_size
    cw, ch, cd = sp.chest_upper_size
    # White puffy blouse upper + short puffed sleeves
    b.node("blouse_upper", "torso", (0, 0.275, 0), "box", (cw + 0.018, ch * 0.90, cd + 0.018), (0, 0, 0),
           "primary", tex="modular/gobo_blouse_cloth")
    sw = sp.upper_arm_w + 0.072
    for side in ("l", "r"):
        b.node(f"puff_sleeve_{side}", f"upper_arm_{side}", (0, -0.095, 0), "box",
               (sw, 0.175, sw), (0, 0, 0), "primary", tex="modular/gobo_blouse_cloth")
    # Dark leather bodice/vest over lower torso + shoulder straps
    b.node("bodice_mid", "torso", (0, 0.125, 0), "box", (tw + 0.032, 0.245, td + 0.032), (0, 0, 0),
           color="#FFFFFF", tex="modular/gobo_leather_dark")
    if sp.female:
        b.node("bodice_bust", "torso", (0, 0.205, -0.036), "box", (0.402, 0.128, 0.236), (0, 0, 0),
               color="#FFFFFF", euler=(-8, 0, 0), tex="modular/gobo_leather_dark")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"apron_strap_{side}", "torso", (sgn * 0.125, 0.295, 0), "box",
               (0.052, 0.165, cd + 0.034), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_leather_dark")
    return b


def build_gobo_mage_tunic(sp: GoboBodySpec):
    """Dark brown strapped adventurer/mage tunic with front tabard & leather sleeves (art #3)."""
    b = gobo_wearable_builder(sp, primary="#6E5442", accent="#422A1E",
                              bones=("hips", "torso", "upper_arm_l", "upper_arm_r", "lower_arm_l", "lower_arm_r"))
    tw, th, td = sp.torso_size
    cw, ch, cd = sp.chest_upper_size
    hw, _, hd = sp.hips_size
    b.node("mage_torso", "torso", (0, th * 0.48, 0), "box", (tw + 0.026, th + 0.010, td + 0.026), (0, 0, 0),
           "primary", tex="modular/gobo_cloak_cloth")
    b.node("mage_chest", "torso", (0, 0.255, 0), "box", (cw + 0.022, ch, cd + 0.024), (0, 0, 0),
           "primary", tex="modular/gobo_cloak_cloth")
    if sp.female:
        b.node("mage_bust", "torso", (0, 0.206, -0.034), "box", (0.398, 0.126, 0.234), (0, 0, 0),
               "primary", euler=(-8, 0, 0), tex="modular/gobo_cloak_cloth")
    # Diagonal leather harness strap across chest
    b.node("chest_harness", "torso", (0, 0.20, 0), "box", (0.068, 0.30, cd + 0.044), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, 28), tex="modular/gobo_leather_dark")
    # Hanging front & back cloth tabard panels
    lz = hd * 0.5 + 0.014
    b.node("tabard_front", "hips", (0, -0.125, -lz), "box", (0.240, 0.320, 0.028), (0, 0, 0),
           "primary", euler=(-3, 0, 0), tex="modular/gobo_cloak_cloth")
    b.node("tabard_back", "hips", (0, -0.125, lz), "box", (0.260, 0.320, 0.028), (0, 0, 0),
           "primary", euler=(4, 0, 0), tex="modular/gobo_cloak_cloth")
    # Flared dark sleeves
    for side in ("l", "r"):
        b.node(f"mage_sleeve_hi_{side}", f"upper_arm_{side}", (0, -sp.upper_arm_len * 0.5, 0), "box",
               (sp.upper_arm_w + 0.030, sp.upper_arm_len, sp.upper_arm_w + 0.030), (0, 0, 0),
               "primary", tex="modular/gobo_cloak_cloth")
        b.node(f"mage_sleeve_lo_{side}", f"lower_arm_{side}", (0, -sp.lower_arm_len * 0.45, 0), "box",
               (sp.lower_arm_w + 0.042, sp.lower_arm_len * 0.85, sp.lower_arm_w + 0.042), (0, 0, 0),
               "primary", tex="modular/gobo_cloak_cloth")
    return b


def build_gobo_hood_cloak(sp: GoboBodySpec):
    """Deep dark hooded cloak with ear cutouts & ragged trailing cape (art #3)."""
    b = gobo_wearable_builder(sp, primary="#3A2C26", accent="#DCA032", bones=("torso", "head"))
    hw, hh, hd = sp.head_size
    # Pointed hood shell over top & back of head, leaving room for ears on the sides
    b.node("hood_top", "head", (0, hh + 0.025, 0.015), "box", (hw + 0.095, 0.088, hd + 0.115), (0, 0, 0),
           "primary", euler=(-6, 0, 0), tex="modular/gobo_cloak_cloth")
    b.node("hood_peak", "head", (0, hh + 0.070, 0.075), "box", (0.280, 0.075, 0.260), (0, 0, 0),
           "primary", euler=(-16, 0, 0), tex="modular/gobo_cloak_cloth")
    b.node("hood_back", "head", (0, hh * 0.52, hd * 0.5 + 0.045), "box", (hw + 0.090, hh + 0.06, 0.095), (0, 0, 0),
           "primary", euler=(8, 0, 0), tex="modular/gobo_cloak_cloth")
    for side, sgn in (("l", -1), ("r", 1)):
        # Upper hood cheek flaps above the ears
        b.node(f"hood_side_{side}", "head", (sgn * (hw * 0.5 + 0.036), hh * 0.78, 0.01), "box",
               (0.055, 0.165, hd + 0.08), (0, 0, 0), "primary", tex="modular/gobo_cloak_cloth")
    # Shoulder mantle + clasp + long tattered cape down the back
    cw, _, cd = sp.chest_upper_size
    b.node("cloak_mantle", "torso", (0, 0.345, 0.020), "box", (cw + 0.130, 0.115, cd + 0.095), (0, 0, 0),
           "primary", tex="modular/gobo_cloak_cloth")
    b.node("cloak_clasp", "torso", (0, 0.340, -(cd * 0.5 + 0.042)), "box", (0.075, 0.055, 0.030), (0, 0, 0),
           "accent", tex="modular/gobo_gold")
    b.node("cape_upper", "torso", (0, 0.140, cd * 0.5 + 0.065), "box", (cw + 0.140, 0.420, 0.065), (0, 0, 0),
           "primary", euler=(10, 0, 0), tex="modular/gobo_cloak_cloth")
    b.node("cape_lower", "torso", (0, -0.250, cd * 0.5 + 0.135), "box", (cw + 0.240, 0.460, 0.060), (0, 0, 0),
           "primary", euler=(15, 0, 0), tex="modular/gobo_cloak_cloth")
    return b


def build_gobo_wraps(sp: GoboBodySpec):
    """Leather/cloth wrist wraps & forearm bracers leaving hands free."""
    b = gobo_wearable_builder(sp, bones=("lower_arm_l", "lower_arm_r"))
    bw = sp.lower_arm_w + 0.020
    for side in ("l", "r"):
        b.node(f"wrap_{side}", f"lower_arm_{side}", (0, -sp.lower_arm_len * 0.55, 0), "box",
               (bw, sp.lower_arm_len * 0.72, bw), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_wraps")
    return b


def build_gobo_pouch_belt(sp: GoboBodySpec):
    """Wide cinched dark leather belt with brass buckle, hip pouch & rolled scroll (art #1, #2, #3)."""
    b = gobo_wearable_builder(sp, accent="#DCA032", bones=("hips",))
    hw, _, hd = sp.hips_size
    b.node("belt_band", "hips", (0, 0.068, 0), "box", (hw + 0.034, 0.088, hd + 0.032), (0, 0, 0),
           color="#FFFFFF", tex="modular/gobo_belt_pouch")
    b.node("belt_buckle", "hips", (0, 0.068, -(hd * 0.5 + 0.024)), "box", (0.095, 0.082, 0.032), (0, 0, 0),
           "accent", tex="modular/gobo_gold")
    # Leather pouch on right hip
    b.node("hip_pouch_r", "hips", (hw * 0.5 + 0.044, -0.005, -0.015), "box", (0.075, 0.135, 0.125), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, -10), tex="modular/gobo_leather_dark")
    b.node("hip_pouch_clasp", "hips", (hw * 0.5 + 0.082, 0.010, -0.015), "box", (0.018, 0.036, 0.036), (0, 0, 0),
           "accent", tex="modular/gobo_gold")
    # Rolled scroll/satchel on left hip (like art #3!)
    b.node("hip_scroll_l", "hips", (-(hw * 0.5 + 0.046), 0.015, 0.010), "cylinder",
           (0.068, 0.145, 0.068), (0, 0, 0), color="#EFE4CC", euler=(82, 0, 12), segments=10,
           tex="modular/gobo_blouse_cloth")
    return b


def build_gobo_skirt(sp: GoboBodySpec):
    """Flared peasant cloth skirt (female, art #2) / rugged tattered kilt shorts (male)."""
    b = gobo_wearable_builder(sp, primary="#EFE6D8" if sp.female else "#584434",
                              bones=("hips", "upper_leg_l", "upper_leg_r"))
    hw, _, hd = sp.hips_size
    uw, _, ud = sp.upper_leg_size
    b.node("skirt_hips", "hips", (0, -0.015, 0), "box", (hw + 0.032, 0.145, hd + 0.030), (0, 0, 0),
           "primary", tex="modular/gobo_blouse_cloth" if sp.female else "modular/gobo_cloak_cloth")
    for side, sgn in (("l", -1), ("r", 1)):
        flare = 0.048 if sp.female else 0.024
        b.node(f"skirt_leg_{side}", f"upper_leg_{side}", (sgn * 0.016, -0.118, 0), "box",
               (uw + flare, 0.235, ud + flare), (0, 0, 0), "primary", euler=(0, 0, -sgn * (8 if sp.female else 4)),
               tex="modular/gobo_blouse_cloth" if sp.female else "modular/gobo_cloak_cloth")
    return b


def build_gobo_trousers(sp: GoboBodySpec):
    """Basic patched goblin breeches/trousers."""
    b = gobo_wearable_builder(sp, primary="#52463A",
                              bones=("hips", "upper_leg_l", "upper_leg_r", "lower_leg_l", "lower_leg_r"))
    hw, _, hd = sp.hips_size
    uw, ul_h, ud = sp.upper_leg_size
    lw, ll_h, ld = sp.lower_leg_size
    b.node("trouser_hips", "hips", (0, -0.01, 0), "box", (hw + 0.016, 0.145, hd + 0.016), (0, 0, 0),
           "primary", tex="modular/gobo_cloak_cloth")
    for side in ("l", "r"):
        b.node(f"trouser_hi_{side}", f"upper_leg_{side}", (0, -ul_h * 0.5, 0), "box",
               (uw + 0.018, ul_h + 0.008, ud + 0.018), (0, 0, 0), "primary", tex="modular/gobo_cloak_cloth")
        b.node(f"trouser_lo_{side}", f"lower_leg_{side}", (0, -ll_h * 0.35, 0), "box",
               (lw + 0.018, ll_h * 0.72, ld + 0.018), (0, 0, 0), "primary", tex="modular/gobo_cloak_cloth")
    return b


def build_gobo_boots(sp: GoboBodySpec):
    """Rugged cuffed & buckled dark leather goblin boots (art #3)."""
    b = gobo_wearable_builder(sp, accent="#DCA032",
                              bones=("lower_leg_l", "lower_leg_r", "foot_l", "foot_r"))
    lw, ll_h, ld = sp.lower_leg_size
    fw, fh, fd = sp.foot_size
    for side in ("l", "r"):
        b.node(f"boot_shaft_{side}", f"lower_leg_{side}", (0, -ll_h * 0.62, 0), "box",
               (lw + 0.024, ll_h * 0.72, ld + 0.024), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_boot")
        b.node(f"boot_cuff_{side}", f"lower_leg_{side}", (0, -ll_h * 0.28, 0), "box",
               (lw + 0.044, 0.068, ld + 0.044), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_leather_dark")
        b.node(f"boot_foot_{side}", f"foot_{side}", (0, -fh * 0.5, -0.032), "box",
               (fw + 0.024, fh + 0.012, fd + 0.024), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_boot")
    return b


# ---- 4. Basic Socket-Attached Gobo Weapons (`wearables/prop_gobo_*.bqmodel`) ---------------------

def build_prop_gobo_staff():
    """Crescent-tipped gnarled fire staff with glowing ember flame (art #3!)."""
    b = Builder({"skin": "#7FB862", "primary": "#543824", "accent": "#FF9A1E", "material": "#58606A"})
    b.node("root")
    b.node("shaft", "root", (0, 0.35, 0), "cylinder", (0.062, 1.55, 0.062), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/gobo_wood")
    b.node("ferrule", "root", (0, 1.12, 0), "cylinder", (0.088, 0.08, 0.088), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/gobo_iron")
    # Crescent iron arc cradling the ember flame
    b.node("crescent_bot", "root", (0.04, 1.20, 0), "box", (0.24, 0.055, 0.048), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, 16), tex="modular/gobo_iron")
    b.node("crescent_side", "root", (0.16, 1.38, 0), "box", (0.055, 0.32, 0.048), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, 8), tex="modular/gobo_iron")
    b.node("crescent_top", "root", (0.05, 1.56, 0), "box", (0.26, 0.055, 0.048), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, -24), tex="modular/gobo_iron")
    b.node("crescent_l_horn", "root", (-0.11, 1.28, 0), "box", (0.048, 0.16, 0.042), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, 22), tex="modular/gobo_iron")
    b.node("spike_1", "root", (0.21, 1.35, 0), "box", (0.075, 0.032, 0.032), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, 10), tex="modular/gobo_iron")
    b.node("spike_2", "root", (0.18, 1.49, 0), "box", (0.075, 0.032, 0.032), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, 32), tex="modular/gobo_iron")
    # Glowing flame orb in the center of the crescent
    b.node("flame_core", "root", (0.0, 1.36, 0), "sphere", (0.15, 0.19, 0.15), (0, 0, 0),
           color="#FFFFFF", segments=10, tex="modular/gobo_flame")
    b.node("flame_tip", "root", (0.0, 1.47, 0), "box", (0.08, 0.11, 0.08), (0, 0, 0),
           color="#FFFFFF", euler=(0, 25, 0), tex="modular/gobo_flame")
    return b


def build_prop_gobo_dagger():
    """Crude notched iron goblin shiv / dagger."""
    b = Builder({"skin": "#72AC56", "primary": "#543824", "accent": "#DCA032", "material": "#7A828C"})
    b.node("root")
    b.node("grip", "root", (0, 0.0, 0), "box", (0.055, 0.22, 0.055), (0, 0, 0),
           color="#FFFFFF", tex="modular/gobo_wraps")
    b.node("guard", "root", (0, 0.12, 0), "box", (0.17, 0.04, 0.068), (0, 0, 0),
           color="#FFFFFF", tex="modular/gobo_iron")
    b.node("blade_base", "root", (0, 0.31, 0), "box", (0.095, 0.34, 0.032), (0, 0, 0),
           color="#FFFFFF", tex="modular/gobo_iron")
    b.node("blade_tip", "root", (0, 0.52, 0), "box", (0.056, 0.13, 0.026), (0, 0, 0),
           color="#FFFFFF", tex="modular/gobo_iron")
    return b


def build_prop_gobo_club():
    """Spiked wooden goblin cudgel/club."""
    b = Builder({"skin": "#72AC56", "primary": "#543824", "accent": "#7A828C", "material": "#7A828C"})
    b.node("root")
    b.node("handle", "root", (0, 0.10, 0), "cylinder", (0.065, 0.42, 0.065), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/gobo_wood")
    b.node("head", "root", (0, 0.52, 0), "cylinder", (0.145, 0.44, 0.145), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/gobo_wood")
    b.node("band", "root", (0, 0.56, 0), "cylinder", (0.156, 0.07, 0.156), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/gobo_iron")
    for i, ang in enumerate((0, 90, 180, 270)):
        b.node(f"stud_{i}", "root", (0, 0.56, 0), "box", (0.20, 0.04, 0.04), (0, 0, 0),
               color="#FFFFFF", euler=(0, ang, 0), tex="modular/gobo_iron")
    return b


def build_prop_gobo_buckler():
    """Small battered wood-and-iron goblin buckler for hand_l."""
    b = Builder({"skin": "#72AC56", "primary": "#543824", "accent": "#7A828C", "material": "#7A828C"})
    b.node("root")
    b.node("shield_board", "root", (-0.06, 0.02, 0), "cylinder", (0.44, 0.055, 0.44), (0, 0, 0),
           color="#FFFFFF", euler=(0, 0, 90), segments=10, tex="modular/gobo_wood")
    b.node("shield_boss", "root", (-0.10, 0.02, 0), "sphere", (0.15, 0.15, 0.15), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/gobo_iron")
    return b


def all_gobo_models():
    models = {
        "gobo": build_gobo_base(GOBO_MALE_SPEC),
        "gobo_female": build_gobo_base(GOBO_FEMALE_SPEC),
        "hair/gobo_wavy": build_hair_gobo_wavy(),
        "hair/gobo_tousled": build_hair_gobo_tousled(),
        "hair/gobo_spiky": build_hair_gobo_spiky(),
        "wearables/prop_gobo_staff": build_prop_gobo_staff(),
        "wearables/prop_gobo_dagger": build_prop_gobo_dagger(),
        "wearables/prop_gobo_club": build_prop_gobo_club(),
        "wearables/prop_gobo_buckler": build_prop_gobo_buckler(),
    }
    for sfx, sp in (("", GOBO_MALE_SPEC), ("_f", GOBO_FEMALE_SPEC)):
        models[f"wearables/gobo_ear_studs{sfx}"] = build_gobo_ear_studs(sp)
        models[f"wearables/gobo_tunic{sfx}"] = build_gobo_tunic(sp)
        models[f"wearables/gobo_tavern_apron{sfx}"] = build_gobo_tavern_apron(sp)
        models[f"wearables/gobo_mage_tunic{sfx}"] = build_gobo_mage_tunic(sp)
        models[f"wearables/gobo_hood_cloak{sfx}"] = build_gobo_hood_cloak(sp)
        models[f"wearables/gobo_wraps{sfx}"] = build_gobo_wraps(sp)
        models[f"wearables/gobo_pouch_belt{sfx}"] = build_gobo_pouch_belt(sp)
        models[f"wearables/gobo_skirt{sfx}"] = build_gobo_skirt(sp)
        models[f"wearables/gobo_trousers{sfx}"] = build_gobo_trousers(sp)
        models[f"wearables/gobo_boots{sfx}"] = build_gobo_boots(sp)
    return models


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(ASSETS, "..", "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    args = ap.parse_args()

    mod_count, layer_count = generate_textures()
    print(f"Wrote {mod_count} modular textures to {TEX_DIR} and {layer_count} face layers to {LAYERS_DIR}")

    models = all_gobo_models()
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
    print(f"Built {len(models) - failures}/{len(models)} modular gobo models")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
