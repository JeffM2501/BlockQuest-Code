"""Build BlockQuest's modular skeleton base model, skeleton equipment, and iron weapons.

Generates:
  * 32x32 RGBA pixel-art textures -> `assets/textures/models/modular/`
  * Base skeleton body -> `assets/models/skeleton.bqmodel`
  * Skeleton armor, bracers, skull belt, boots, crown, and weapons -> `assets/models/wearables/*.bqmodel`

Usage:
  python code/scripts/make_modular_skeletons.py [--editor PATH]
"""

import argparse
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
    MALE_SPEC,
    OUT_JSON_DIR,
    TEX_DIR,
    clamp,
    h2,
    hex_rgba,
    mix,
    scale_rgb,
    wearable_builder,
)


# ---- 32x32 skeleton & equipment textures ---------------------------------------------------------

def make_bone_surface():
    """Warm luminance-based bone grain with subtle cracks (tintable via slot='skin')."""
    c = Canvas(32, 32, hex_rgba("#FAF6EE"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = abs(y - 15.5) / 16.0
            v = 0.98 - 0.10 * dx * dx - 0.05 * dy
            v += (h2(x // 2, y // 2, 71) - 0.5) * 0.07
            if (x == 10 and 6 <= y <= 13) or (x == 22 and 18 <= y <= 24):
                v -= 0.14
            g = clamp(int(round(252 * v)))
            c.set(x, y, (g, clamp(int(g * 0.985)), clamp(int(g * 0.955)), 255))
    return c


def make_bone_joint():
    """Faceted bone joint cap with bevel highlight and articular crevice."""
    c = make_bone_surface()
    c.rect(0, 0, 32, 3, hex_rgba("#FFFFFF"))
    c.rect(0, 29, 32, 32, hex_rgba("#C8C0B4"))
    c.rect(15, 4, 17, 28, hex_rgba("#D8D0C4"))
    return c


def make_bone_spine():
    """Segmented vertebral column shading."""
    c = make_bone_surface()
    for y in range(2, 32, 6):
        c.rect(0, y, 32, y + 2, hex_rgba("#BCB4A6"))
        c.rect(4, y - 2, 28, y, hex_rgba("#FFFFFF"))
    return c


def make_bone_ribs():
    """Sculpted rib/sternum shading with subtle bevels."""
    c = make_bone_surface()
    c.rect(0, 0, 32, 4, hex_rgba("#FFFFFF"))
    c.rect(0, 28, 32, 32, hex_rgba("#C4BCB0"))
    c.rect(14, 0, 18, 32, hex_rgba("#EAE4D8"))
    return c


def make_bone_hand():
    """Skeletal finger/knuckle shading."""
    c = make_bone_surface()
    for x in (6, 14, 22):
        c.rect(x, 12, x + 2, 32, hex_rgba("#BCB4A6"))
    c.rect(2, 8, 30, 11, hex_rgba("#FFFFFF"))
    return c


def make_skel_leather(dark=False):
    """Worn brown leather with subtle grain and edge shading."""
    hi = hex_rgba("#8A5436") if not dark else hex_rgba("#6E422A")
    mid = hex_rgba("#6A3E26") if not dark else hex_rgba("#52301E")
    lo = hex_rgba("#4E2C1A") if not dark else hex_rgba("#3A2014")
    c = Canvas(32, 32, mid)
    for by in range(16):
        for bx in range(16):
            dx = abs(bx - 7.5) / 8.0
            col = mix(hi, mid, dx * 0.7)
            r = h2(bx, by, 211)
            if r > 0.76:
                col = mix(col, lo, 0.45)
            elif r < 0.18:
                col = mix(col, hi, 0.35)
            if by == 0 or by == 15:
                col = lo
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    return c


def make_skel_pauldron():
    """Layered brown leather pauldron plates with metal rivets and worn edges."""
    c = make_skel_leather(dark=False)
    trim = hex_rgba("#3E2214")
    stitch = hex_rgba("#A87450")
    rivet_hi = hex_rgba("#C4CCD4")
    rivet_lo = hex_rgba("#68707A")
    for y in (10, 21):
        c.rect(0, y, 32, y + 2, trim)
        c.rect(0, y - 2, 32, y, stitch)
    for rx in (5, 25):
        c.rect(rx, 4, rx + 3, 7, rivet_hi)
        c.rect(rx + 1, 6, rx + 3, 7, rivet_lo)
        c.rect(rx, 15, rx + 3, 18, rivet_hi)
    return c


def make_skel_bracer():
    """Strapped leather forearm bracer with metal bands and rivets."""
    c = make_skel_leather(dark=True)
    strap = hex_rgba("#865032")
    metal = hex_rgba("#8E96A0")
    metal_hi = hex_rgba("#C8D0D8")
    for y in (5, 14, 23):
        c.rect(0, y, 32, y + 4, strap)
        c.rect(0, y + 4, 32, y + 5, hex_rgba("#341C10"))
    c.rect(12, 5, 20, 9, metal)
    c.rect(13, 6, 17, 8, metal_hi)
    c.rect(12, 23, 20, 27, metal)
    c.rect(13, 24, 17, 26, metal_hi)
    return c


def make_skel_loincloth(front=True, side=False):
    """Alpha-cutout jagged tattered brown leather/cloth loincloth."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    base = make_skel_leather(dark=not front)
    if side:
        hem = [16, 18, 20, 18, 14, 12, 14, 16, 18, 16, 14, 12, 14, 16, 18, 16]
    elif front:
        hem = [18, 22, 26, 20, 24, 28, 30, 26, 22, 28, 30, 24, 20, 26, 22, 18]
    else:
        hem = [20, 24, 22, 26, 28, 24, 22, 26, 24, 28, 26, 22, 24, 22, 20, 18]
    edge = hex_rgba("#3E2214")
    for bx in range(16):
        h = hem[bx]
        for y in range(h):
            for dx in range(2):
                x = bx * 2 + dx
                col = base.get(x, y)
                if y >= h - 2:
                    col = edge
                c.set(x, y, col)
    return c


def make_skel_cape(warden=False):
    """Tattered dark cape with jagged bottom hem."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    hi = hex_rgba("#4E4668") if warden else hex_rgba("#44342C")
    mid = hex_rgba("#36304C") if warden else hex_rgba("#342620")
    lo = hex_rgba("#242034") if warden else hex_rgba("#221814")
    hem = [22, 26, 28, 24, 20, 26, 30, 28, 24, 28, 30, 26, 22, 26, 28, 24]
    for bx in range(16):
        h = hem[bx]
        for y in range(h):
            col = mix(hi, mid, y / 31.0)
            if (bx + y // 3) % 4 == 0:
                col = mix(col, lo, 0.35)
            if y >= h - 2:
                col = lo
            c.rect(bx * 2, y, bx * 2 + 2, y + 1, col)
    return c


def make_skel_boot():
    """Chunky brown leather boot with metal cuff studs and dark sole."""
    c = make_skel_leather(dark=False)
    c.rect(0, 0, 32, 6, hex_rgba("#4E2C1A"))
    c.rect(13, 2, 19, 5, hex_rgba("#9AA2AC"))
    c.rect(0, 25, 32, 32, hex_rgba("#2A1B14"))
    return c


def make_skel_iron():
    """Chunky faceted dark iron with subtle nicks and bevel highlights."""
    hi = hex_rgba("#6E7882")
    mid = hex_rgba("#4A525B")
    lo = hex_rgba("#2E343B")
    c = Canvas(32, 32, mid)
    for by in range(16):
        for bx in range(16):
            col = mid
            r = h2(bx, by, 313)
            if r > 0.78:
                col = lo
            elif r < 0.20:
                col = hi
            c.rect(bx * 2, by * 2, bx * 2 + 2, by * 2 + 2, col)
    c.rect(0, 0, 32, 3, hi)
    c.rect(0, 29, 32, 32, lo)
    c.rect(8, 10, 14, 11, lo)
    c.rect(20, 18, 26, 19, hi)
    return c


def make_skel_haft():
    """Carved dark wood haft with grain and leather grip wrap."""
    hi = hex_rgba("#7C4E32")
    mid = hex_rgba("#5C3822")
    lo = hex_rgba("#3E2414")
    c = Canvas(32, 32, mid)
    for x in range(0, 32, 4):
        c.rect(x, 0, x + 1, 32, lo)
        c.rect(x + 2, 0, x + 3, 32, hi)
    for y in (8, 16, 24):
        c.rect(0, y, 32, y + 2, lo)
    return c


def generate_skeleton_textures():
    textures = {
        "bone_surface": make_bone_surface(),
        "bone_joint": make_bone_joint(),
        "bone_spine": make_bone_spine(),
        "bone_ribs": make_bone_ribs(),
        "bone_hand": make_bone_hand(),
        "skel_leather": make_skel_leather(dark=False),
        "skel_leather_dark": make_skel_leather(dark=True),
        "skel_pauldron": make_skel_pauldron(),
        "skel_bracer": make_skel_bracer(),
        "skel_loincloth_front": make_skel_loincloth(front=True, side=False),
        "skel_loincloth_back": make_skel_loincloth(front=False, side=False),
        "skel_loincloth_side": make_skel_loincloth(front=False, side=True),
        "skel_cape": make_skel_cape(warden=False),
        "skel_cape_warden": make_skel_cape(warden=True),
        "skel_boot": make_skel_boot(),
        "skel_iron": make_skel_iron(),
        "skel_haft": make_skel_haft(),
    }
    for tid, canvas in textures.items():
        canvas.save(os.path.join(TEX_DIR, f"{tid}.png"))
    return len(textures)


# ---- 1. Base Skeleton Body (`skeleton.bqmodel`) -------------------------------------------------

def build_skeleton_base():
    """Base skeleton matching MALE_SPEC bone hierarchy, sockets, and sets."""
    sp = MALE_SPEC
    b = Builder({
        "skin": "#DED6BE",
        "primary": "#6A4228",
        "accent": "#8E96A0",
        "material": "#4A525B",
    })

    b.node("root")
    # Sculpted pelvis
    b.node("hips", "root", (0, 0.88, 0), "box", (0.35, 0.11, 0.19), (0, 0.01, 0),
           slot="skin", tex="modular/bone_joint")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"pelvis_{side}", "hips", (sgn * 0.135, 0.055, 0), "box", (0.10, 0.055, 0.21), (0, 0, 0),
               slot="skin", tex="modular/bone_surface")

    # Exposed spine + sculpted ribcage + sternum + collarbones
    b.node("torso", "hips", (0, 0.09, 0), "box", (0.09, 0.426, 0.095), (0, 0.213, 0.045),
           slot="skin", tex="modular/bone_spine")
    b.node("sternum", "torso", (0, 0.26, -0.092), "box", (0.075, 0.24, 0.045), (0, 0, 0),
           slot="skin", tex="modular/bone_ribs")
    for i, (y, w, d) in enumerate(((0.16, 0.34, 0.20), (0.245, 0.40, 0.22), (0.33, 0.43, 0.23))):
        b.node(f"rib_{i}", "torso", (0, y, -0.005), "box", (w, 0.052, d), (0, 0, 0),
               slot="skin", tex="modular/bone_ribs")
    b.node("collar", "torso", (0, 0.40, -0.01), "box", (0.52, 0.055, 0.13), (0, 0, 0),
           slot="skin", tex="modular/bone_joint")
    b.node("neck_spine", "torso", (0, 0.445, 0.02), "box", (0.088, 0.088, 0.088), (0, 0, 0),
           slot="skin", tex="modular/bone_spine")

    # Faceted skull (`head` receives layers.json 2D skull face compositing)
    b.node("head", "torso", (0, sp.head_y, 0), "box", (0.34, 0.30, 0.34), (0, 0.185, 0),
           slot="skin", tex="modular/bone_surface")
    b.node("skull_crown", "head", (0, 0.342, 0), "box", (0.28, 0.036, 0.28), (0, 0, 0),
           slot="skin", tex="modular/bone_joint")
    b.node("jaw", "head", (0, 0.045, -0.02), "box", (0.23, 0.075, 0.25), (0, 0, 0),
           slot="skin", tex="modular/bone_surface")

    # Thin bone arms with chunky joint caps (shoulder, elbow, wrist) + skeletal hands
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_arm_{side}", "torso", (sgn * sp.shoulder_x, sp.arm_y, 0), "box",
               (0.072, 0.33, 0.072), (0, -0.165, 0), slot="skin", tex="modular/bone_surface")
        b.node(f"shoulder_cap_{side}", f"upper_arm_{side}", (0, -0.025, 0), "box",
               (0.106, 0.082, 0.106), (0, 0, 0), slot="skin", tex="modular/bone_joint")
        b.node(f"elbow_cap_{side}", f"upper_arm_{side}", (0, -0.31, 0), "box",
               (0.094, 0.064, 0.094), (0, 0, 0), slot="skin", tex="modular/bone_joint")

        b.node(f"lower_arm_{side}", f"upper_arm_{side}", (0, -0.33, 0), "box",
               (0.066, 0.27, 0.066), (0, -0.135, 0), slot="skin", tex="modular/bone_surface")
        b.node(f"wrist_cap_{side}", f"lower_arm_{side}", (0, -0.25, 0), "box",
               (0.088, 0.056, 0.088), (0, 0, 0), slot="skin", tex="modular/bone_joint")

        b.node(f"hand_{side}", f"lower_arm_{side}", (0, -0.27, 0), "box",
               (0.092, 0.112, 0.086), (0, -0.056, 0), slot="skin", tex="modular/bone_hand")

    # Thin bone legs with chunky joint caps (knee, ankle) + skeletal feet
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_leg_{side}", "hips", (sgn * sp.leg_x, 0, 0), "box",
               (0.082, 0.38, 0.082), (0, -0.19, 0), slot="skin", tex="modular/bone_surface")
        b.node(f"knee_cap_{side}", f"upper_leg_{side}", (0, -0.36, 0), "box",
               (0.118, 0.084, 0.118), (0, 0, 0), slot="skin", tex="modular/bone_joint")

        b.node(f"lower_leg_{side}", f"upper_leg_{side}", (0, -0.38, 0), "box",
               (0.074, 0.36, 0.074), (0, -0.18, 0), slot="skin", tex="modular/bone_surface")
        b.node(f"ankle_cap_{side}", f"lower_leg_{side}", (0, -0.34, 0), "box",
               (0.098, 0.060, 0.098), (0, 0, 0), slot="skin", tex="modular/bone_joint")

        b.node(f"foot_{side}", f"lower_leg_{side}", (0, -0.36, 0), "box",
               (0.124, 0.085, 0.220), (0, -0.0425, -0.028), slot="skin", tex="modular/bone_hand")

    # Standard 9 sockets (matching MALE_SPEC exactly)
    hand_r_x = 0.38 - sp.shoulder_x
    b.socket("head", "head", (0, 0.18, 0))
    b.socket("neck", "torso", (0, 0.40, -0.05))
    b.socket("chest", "torso", (0, 0.08, 0))
    b.socket("back", "torso", (0, 0.03, 0.24))
    b.socket("legs", "hips", (0, -0.46, 0))
    b.socket("feet", "root", (0, 0.08, 0))
    b.socket("hand_r", "hand_r", (hand_r_x, -0.06, -0.14), rotation=(-0.7071068, 0.0, 0.0, 0.7071068))
    b.socket("hand_l", "hand_l", (-hand_r_x, -0.06, -0.14))
    b.socket("finger", "hand_r", (0.058, -0.12, -0.14))

    upper = b.descendants("torso")
    b.sets["upper_body"] = upper
    b.sets["lower_body"] = [n for n in b.descendants("hips") if n not in upper] + ["root"]
    fp = []
    for side in ("l", "r"):
        fp += b.descendants(f"upper_arm_{side}")
    b.sets["first_person"] = fp
    return b


# ---- 2. Skeleton Equipment Wearables -----------------------------------------------------------

def build_armor_skeleton_raider():
    """Layered brown leather pauldrons with metal rivets + shoulder harness + tattered cape."""
    b = wearable_builder(MALE_SPEC, primary="#6A4228", accent="#8E96A0",
                         bones=("torso", "upper_arm_l", "upper_arm_r"))
    for side, sgn in (("l", -1), ("r", 1)):
        # Upper pauldron plate
        b.node(f"pauldron_top_{side}", f"upper_arm_{side}", (sgn * 0.015, 0.02, 0), "box",
               (0.18, 0.10, 0.21), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -sgn * 14), tex="modular/skel_pauldron")
        # Lower layered leather flange
        b.node(f"pauldron_low_{side}", f"upper_arm_{side}", (sgn * 0.028, -0.055, 0), "box",
               (0.155, 0.09, 0.185), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -sgn * 8), tex="modular/skel_pauldron")
        # Metal shoulder stud
        b.node(f"pauldron_stud_{side}", f"upper_arm_{side}", (sgn * 0.05, 0.06, -0.07), "box",
               (0.042, 0.042, 0.042), (0, 0, 0), color="#B4BCC6", tex="modular/skel_iron")
        # Diagonal leather chest strap
        b.node(f"harness_{side}", "torso", (sgn * 0.12, 0.30, -0.01), "box",
               (0.075, 0.26, 0.24), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -sgn * 18), tex="modular/skel_leather_dark")
    # Tattered cape hanging behind the ribcage
    b.node("raider_cape", "torso", (0, 0.40, 0.125), "box", (0.44, 0.62, 0.024), (0, -0.31, 0),
           color="#FFFFFF", euler=(5, 0, 0), tex="modular/skel_cape")
    return b


def build_bracer_skeleton():
    """Chunky strapped brown leather forearm bracers with metal bands, leaving skeletal hands bare."""
    b = wearable_builder(MALE_SPEC, bones=("lower_arm_l", "lower_arm_r"))
    for side in ("l", "r"):
        b.node(f"bracer_{side}", f"lower_arm_{side}", (0, -0.135, 0), "box",
               (0.128, 0.215, 0.128), (0, 0, 0), color="#FFFFFF", tex="modular/skel_bracer")
        b.node(f"bracer_cuff_{side}", f"lower_arm_{side}", (0, -0.055, 0), "box",
               (0.138, 0.046, 0.138), (0, 0, 0), color="#FFFFFF", tex="modular/skel_leather")
    return b


def build_belt_skeleton_skull():
    """Heavy leather belt with 3D skull buckle and jagged tattered loincloth."""
    b = wearable_builder(MALE_SPEC, bones=("hips",))
    b.node("skel_belt", "hips", (0, 0.06, 0), "box", (0.40, 0.088, 0.24), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_leather")
    b.node("skel_belt_strap", "hips", (0, 0.02, -0.005), "box", (0.41, 0.050, 0.245), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_leather_dark")
    # 3D skull buckle
    b.node("buckle_skull", "hips", (0, 0.06, -0.13), "box", (0.115, 0.105, 0.045), (0, 0, 0),
           color="#E2DAC4", tex="modular/bone_surface")
    b.node("buckle_jaw", "hips", (0, 0.005, -0.128), "box", (0.075, 0.036, 0.040), (0, 0, 0),
           color="#D4CCB4", tex="modular/bone_surface")
    for sgn in (-1, 1):
        b.node(f"buckle_eye_{'l' if sgn < 0 else 'r'}", "hips", (sgn * 0.026, 0.068, -0.154), "box",
               (0.028, 0.028, 0.01), (0, 0, 0), color="#1E1A1E")
    # Jagged tattered loincloth
    loin_tex = ("modular/skel_loincloth_side", "modular/skel_loincloth_side", "modular/skel_leather",
                None, "modular/skel_loincloth_back", "modular/skel_loincloth_front")
    b.node("loincloth", "hips", (0, -0.10, -0.01), "box", (0.38, 0.28, 0.23), (0, 0, 0),
           color="#FFFFFF", tex=loin_tex)
    return b


def build_boots_skeleton():
    """Chunky cuffed brown leather boots with metal studs and thick soles."""
    b = wearable_builder(MALE_SPEC, bones=("lower_leg_l", "lower_leg_r", "foot_l", "foot_r"))
    for side in ("l", "r"):
        b.node(f"boot_shaft_{side}", f"lower_leg_{side}", (0, -0.23, 0), "box",
               (0.145, 0.24, 0.155), (0, 0, 0), color="#FFFFFF", tex="modular/skel_boot")
        b.node(f"boot_cuff_{side}", f"lower_leg_{side}", (0, -0.115, 0), "box",
               (0.165, 0.065, 0.175), (0, 0, 0), color="#FFFFFF", tex="modular/skel_leather_dark")
        b.node(f"boot_stud_{side}", f"lower_leg_{side}", (0, -0.115, -0.092), "box",
               (0.038, 0.038, 0.02), (0, 0, 0), color="#B4BCC6", tex="modular/skel_iron")
        b.node(f"boot_foot_{side}", f"foot_{side}", (0, -0.045, -0.032), "box",
               (0.155, 0.105, 0.245), (0, 0, 0), color="#FFFFFF", tex="modular/skel_boot")
    return b


def build_armor_warden():
    """Heavy Bone Warden boss pauldrons with iron trim + long tattered spectral cape."""
    b = wearable_builder(MALE_SPEC, primary="#4A4070", accent="#D0B050",
                         bones=("torso", "upper_arm_l", "upper_arm_r"))
    b.node("warden_chest", "torso", (0, 0.34, 0), "box", (0.48, 0.14, 0.26), (0, 0, 0),
           "primary", tex="creatures/warden_armor")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"warden_pauldron_{side}", f"upper_arm_{side}", (sgn * 0.02, 0.025, 0), "box",
               (0.22, 0.125, 0.25), (0, 0, 0), "primary", euler=(0, 0, -sgn * 12), tex="creatures/warden_armor")
        b.node(f"warden_spike_{side}", f"upper_arm_{side}", (sgn * 0.08, 0.105, 0), "box",
               (0.055, 0.09, 0.055), (0, 0, 0), "accent", euler=(0, 0, -sgn * 18), tex="gear/metal_guard")
    b.node("warden_cape", "torso", (0, 0.41, 0.13), "box", (0.54, 0.88, 0.028), (0, -0.44, 0),
           "primary", euler=(4, 0, 0), tex="modular/skel_cape_warden")
    return b


def build_crown_warden():
    """Spiked iron and gold Bone Warden crown."""
    b = wearable_builder(MALE_SPEC, accent="#D0B050", bones=("head",))
    b.node("crown_band", "head", (0, 0.325, 0), "box", (0.37, 0.055, 0.37), (0, 0, 0),
           "accent", tex="gear/metal_guard")
    for i, x in enumerate((-0.13, -0.045, 0.045, 0.13)):
        h = 0.11 if i in (1, 2) else 0.085
        b.node(f"crown_spire_{i}", "head", (x, 0.35 + h * 0.5, -0.155), "box",
               (0.045, h, 0.045), (0, 0, 0), "accent", tex="gear/metal_guard")
    for sgn in (-1, 1):
        b.node(f"crown_side_{'l' if sgn < 0 else 'r'}", "head", (sgn * 0.155, 0.39, 0), "box",
               (0.045, 0.08, 0.045), (0, 0, 0), "accent", tex="gear/metal_guard")
    return b


# ---- 3. Skeleton Weapons (from Reference Image) ------------------------------------------------

def build_prop_warhammer_iron():
    """Chunky faceted dark iron warhammer with leather-wrapped haft and spiked pommel."""
    b = Builder()
    b.node("root")
    b.node("haft", "root", (0, 0.28, 0), "cylinder", (0.056, 0.96, 0.056), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/skel_haft")
    b.node("collar", "root", (0, 0.58, 0), "cylinder", (0.072, 0.05, 0.072), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/skel_iron")
    b.node("pommel", "root", (0, -0.22, 0), "box", (0.09, 0.10, 0.09), (0, 0, 0),
           color="#FFFFFF", euler=(0, 45, 0), tex="modular/skel_iron")
    b.node("head_core", "root", (0, 0.74, 0), "box", (0.15, 0.22, 0.18), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_iron")
    b.node("head_crest", "root", (0, 0.87, 0), "box", (0.09, 0.06, 0.10), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_iron")
    for sgn in (-1, 1):
        b.node(f"head_face_{'l' if sgn < 0 else 'r'}", "root", (0, 0.74, sgn * 0.15), "box",
               (0.18, 0.27, 0.14), (0, 0, 0), color="#FFFFFF", tex="modular/skel_iron")
    return b


def build_prop_mace_iron():
    """Faceted iron mace on a leather-wrapped wooden handle with spiked pommel."""
    b = Builder()
    b.node("root")
    b.node("haft", "root", (0, 0.16, 0), "cylinder", (0.048, 0.54, 0.048), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/skel_haft")
    b.node("pommel", "root", (0, -0.12, 0), "box", (0.07, 0.07, 0.07), (0, 0, 0),
           color="#FFFFFF", euler=(0, 45, 0), tex="modular/skel_iron")
    b.node("head", "root", (0, 0.45, 0), "box", (0.14, 0.15, 0.14), (0, 0, 0),
           color="#FFFFFF", euler=(0, 45, 0), tex="modular/skel_iron")
    b.node("head_cap", "root", (0, 0.45, 0), "box", (0.16, 0.09, 0.16), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_iron")
    return b


def build_prop_battleaxe_iron():
    """Single-bladed iron battleaxe with top spike, cloth wrap, and leather-wrapped haft."""
    b = Builder()
    b.node("root")
    b.node("haft", "root", (0, 0.22, 0), "cylinder", (0.048, 0.76, 0.048), (0, 0, 0),
           color="#FFFFFF", segments=8, tex="modular/skel_haft")
    b.node("pommel", "root", (0, -0.17, 0), "box", (0.068, 0.065, 0.068), (0, 0, 0),
           color="#FFFFFF", euler=(0, 45, 0), tex="modular/skel_iron")
    b.node("neck_wrap", "root", (0, 0.54, 0), "box", (0.075, 0.085, 0.085), (0, 0, 0),
           color="#E2DAC4", tex="modular/bone_surface")
    b.node("spike", "root", (0, 0.65, 0), "box", (0.032, 0.13, 0.045), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_iron")
    b.node("blade", "root", (0, 0.53, -0.10), "box", (0.034, 0.22, 0.16), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_iron")
    b.node("blade_edge", "root", (0, 0.53, -0.18), "box", (0.022, 0.26, 0.05), (0, 0, 0),
           color="#FFFFFF", tex="modular/skel_iron")
    return b


def build_prop_censer():
    """Grave Acolyte glowing green censer on a short rod."""
    b = Builder({"accent": "#6CF0D8"})
    b.node("root")
    b.node("handle", "root", (0, 0.10, 0), "cylinder", (0.038, 0.34, 0.038), (0, 0, 0),
           color="#6E462C", segments=8, tex="modular/skel_haft")
    b.node("cage", "root", (0, 0.30, 0), "box", (0.12, 0.14, 0.12), (0, 0, 0),
           color="#8E96A0", tex="modular/skel_iron")
    b.node("core", "root", (0, 0.30, 0), "sphere", (0.09, 0.09, 0.09), (0, 0, 0),
           "accent", segments=8, tex="gear/gem_facet")
    return b


def all_skeleton_models():
    return {
        "skeleton": build_skeleton_base(),
        "wearables/armor_skeleton_raider": build_armor_skeleton_raider(),
        "wearables/bracer_skeleton": build_bracer_skeleton(),
        "wearables/belt_skeleton_skull": build_belt_skeleton_skull(),
        "wearables/boots_skeleton": build_boots_skeleton(),
        "wearables/armor_warden": build_armor_warden(),
        "wearables/crown_warden": build_crown_warden(),
        "wearables/prop_warhammer_iron": build_prop_warhammer_iron(),
        "wearables/prop_mace_iron": build_prop_mace_iron(),
        "wearables/prop_battleaxe_iron": build_prop_battleaxe_iron(),
        "wearables/prop_censer": build_prop_censer(),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(ASSETS, "..", "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    args = ap.parse_args()

    tex_count = generate_skeleton_textures()
    print(f"Wrote {tex_count} 32x32 skeleton textures to {TEX_DIR}")

    models = all_skeleton_models()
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
    print(f"Built {len(models) - failures}/{len(models)} modular skeleton models")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
