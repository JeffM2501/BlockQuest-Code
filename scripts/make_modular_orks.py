"""Build BlockQuest's modular male & female ork base models, hair, equipment, and textures.

Generates:
  * Base male ork body -> `assets/models/ork.bqmodel`
  * Base female ork body (from concept art) -> `assets/models/ork_female.bqmodel`
  * Voluminous wavy dark hair -> `assets/models/hair/orc_wavy.bqmodel`
  * Male & female-fitted equipment wearables -> `assets/models/wearables/ork_*.bqmodel`
  * 32x32 RGBA pixel-art textures -> `assets/textures/models/modular/` & `assets/textures/layers/`

Usage:
  python code/scripts/make_modular_orks.py [--editor PATH]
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
    BodySpec,
    Builder,
    Canvas,
    HAIR_TEX,
    OUT_JSON_DIR,
    TEX_DIR,
    clamp,
    h2,
    hair_builder,
    hex_rgba,
    mix,
    scale_rgb,
    wearable_builder,
)

LAYERS_DIR = os.path.join(ASSETS, "textures", "layers")

# Brawny male ork proportions: wide barrel chest, thick arms/neck, square jaw.
ORK_MALE_SPEC = BodySpec(
    female=False,
    skin_default="#6E8C3E",
    hips_size=(0.480, 0.160, 0.270),
    torso_size=(0.460, 0.440, 0.260),
    chest_upper_size=(0.540, 0.220, 0.280),
    head_y=0.47,
    head_size=(0.390, 0.360, 0.380),
    neck_size=(0.185, 0.090, 0.175),
    shoulder_x=0.355,
    arm_y=0.410,
    upper_arm_w=0.155,
    lower_arm_w=0.140,
    hand_w=0.128,
    leg_x=0.138,
    upper_leg_size=(0.232, 0.380, 0.262),
    lower_leg_size=(0.196, 0.360, 0.210),
    foot_size=(0.192, 0.120, 0.262),
)

# Muscular female ork proportions (from concept art): athletic-broad shoulders, defined waist.
ORK_FEMALE_SPEC = BodySpec(
    female=True,
    skin_default="#7E9A44",
    hips_size=(0.480, 0.160, 0.270),
    torso_size=(0.390, 0.430, 0.230),
    chest_upper_size=(0.470, 0.210, 0.250),
    head_y=0.47,
    head_size=(0.370, 0.350, 0.360),
    neck_size=(0.155, 0.090, 0.145),
    shoulder_x=0.315,
    arm_y=0.405,
    upper_arm_w=0.135,
    lower_arm_w=0.122,
    hand_w=0.112,
    leg_x=0.130,
    upper_leg_size=(0.228, 0.380, 0.260),
    lower_leg_size=(0.184, 0.360, 0.198),
    foot_size=(0.182, 0.120, 0.254),
)


# ---- 32x32 modular textures ---------------------------------------------------------------------

def make_orc_skin_smooth():
    """Luminance-based muscular skin with subtle pixel grain (tintable via slot='skin')."""
    c = Canvas(32, 32, hex_rgba("#FAF6F0"))
    for y in range(32):
        for x in range(32):
            bx, by = x // 2, y // 2
            dx = abs(bx - 7.5) / 8.0
            v = 0.99 - 0.09 * dx * dx - 0.04 * (by / 16.0)
            v += (h2(bx, by, 43) - 0.5) * 0.03
            g = clamp(int(round(252 * v)))
            c.set(x, y, (g, clamp(int(g * 0.99)), clamp(int(g * 0.96)), 255))
    return c


def make_orc_skin_torso():
    """Muscular ork torso shading with collarbone and core definition."""
    c = make_orc_skin_smooth()
    c.rect(5, 3, 27, 5, hex_rgba("#FFFFFF"))
    c.rect(6, 5, 26, 7, hex_rgba("#DFDBD4"))
    c.rect(14, 7, 18, 25, hex_rgba("#EAE6DF"))
    c.rect(9, 20, 14, 29, hex_rgba("#E4E0D8"))
    c.rect(18, 20, 23, 29, hex_rgba("#E4E0D8"))
    return c


def make_orc_skin_hand():
    c = make_orc_skin_smooth()
    c.rect(2, 10, 30, 14, hex_rgba("#FFFFFF"))
    for x in (8, 15, 22):
        c.rect(x, 14, x + 2, 32, hex_rgba("#D0CCC4"))
    return c


def make_orc_skin_foot():
    c = make_orc_skin_smooth()
    c.rect(0, 26, 32, 32, hex_rgba("#B6B0A6"))
    c.rect(4, 2, 28, 7, hex_rgba("#FFFFFF"))
    return c


def make_orc_head_front():
    c = make_orc_skin_smooth()
    c.rect(14, 16, 18, 21, hex_rgba("#FFFFFF"))
    c.hline(14, 18, 21, hex_rgba("#DCD8CE"))
    c.rect(4, 26, 28, 32, hex_rgba("#E4E0D6"))
    return c


def make_orc_head_side():
    c = make_orc_skin_smooth()
    c.rect(0, 24, 32, 32, hex_rgba("#E0DCD2"))
    return c


def make_orc_base_under():
    """Modest dark charcoal-brown linen underlayer."""
    c = Canvas(32, 32, hex_rgba("#38302E"))
    for y in range(32):
        for x in range(32):
            v = 0.96 - 0.08 * (abs(x - 15.5) / 16.0)
            if (x // 2 + y // 2) % 2 == 0:
                v += 0.03
            c.set(x, y, scale_rgb(hex_rgba("#3E3532"), v))
    c.rect(0, 0, 32, 3, hex_rgba("#504440"))
    return c


def make_orc_tunic_cream():
    """Cream/off-white sleeveless V-neck tunic with subtle fabric folds (tintable via primary)."""
    c = Canvas(32, 32, hex_rgba("#F6F1EA"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            v = 0.99 - 0.10 * dx * dx - 0.04 * (y / 32.0)
            if x in (10, 11, 20, 21):
                v -= 0.05
            c.set(x, y, scale_rgb((250, 246, 240, 255), v))
    for y in range(0, 9):
        half = max(1, 5 - y // 2)
        c.rect(16 - half, y, 16 + half, y + 1, hex_rgba("#D6CCC0"))
    c.rect(15, 0, 17, 10, hex_rgba("#C4B8AA"))
    return c


def make_orc_corset_brown():
    """Dark brown segmented leather with subtle bevels and bronze bottom trim."""
    hi = hex_rgba("#5E3D30")
    mid = hex_rgba("#442B22")
    lo = hex_rgba("#2C1B15")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            col = mix(hi, mid, dx * 0.75)
            if y % 8 == 0:
                col = lo
            elif y % 8 == 1:
                col = hi
            c.set(x, y, col)
    c.rect(15, 0, 17, 29, lo)
    c.rect(0, 29, 32, 32, hex_rgba("#C87E38"))
    c.rect(0, 28, 32, 29, lo)
    return c


def make_orc_bronze():
    """Burnished bronze/gold metal with warm specular highlight."""
    hi = hex_rgba("#F2BA66")
    mid = hex_rgba("#C87C32")
    lo = hex_rgba("#7E4618")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            col = mix(hi, mid, dx)
            if y < 4 or y > 27:
                col = lo
            elif 8 <= y <= 12:
                col = mix(col, hi, 0.5)
            c.set(x, y, col)
    return c


def make_orc_bracer():
    """Segmented dark brown leather forearm bracer with bronze cuff trim."""
    c = make_orc_corset_brown()
    c.rect(0, 0, 32, 3, hex_rgba("#C87C32"))
    c.rect(0, 28, 32, 32, hex_rgba("#C87C32"))
    c.rect(0, 3, 32, 4, hex_rgba("#2C1B15"))
    c.rect(0, 27, 32, 28, hex_rgba("#2C1B15"))
    return c


def make_orc_loincloth():
    """Tattered crimson-red cloth with vertical folds and frayed hem (tintable via primary)."""
    c = Canvas(32, 32, hex_rgba("#EAEAEA"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            v = 0.96 - 0.14 * dx * dx - 0.08 * (y / 32.0)
            if x in (8, 9, 22, 23):
                v -= 0.08
            if y > 26 and ((x // 3) % 2 == 0):
                v -= 0.25
            g = clamp(int(round(248 * v)))
            c.set(x, y, (g, g, g, 255))
    return c


def make_orc_skirt():
    """Dark charcoal-brown pleated war skirt."""
    hi = hex_rgba("#463832")
    mid = hex_rgba("#322824")
    lo = hex_rgba("#201816")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            pleat = (x // 4) % 2
            col = mix(hi, mid, 0.4) if pleat == 0 else mix(mid, lo, 0.5)
            if y > 28:
                col = lo
            c.set(x, y, col)
    return c


def make_orc_bone_trophy():
    """Weathered bone/skull hip trophy."""
    hi = hex_rgba("#D8CEB6")
    mid = hex_rgba("#B2A48A")
    lo = hex_rgba("#766854")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            r = h2(x // 2, y // 2, 91)
            col = mix(hi, mid, abs(x - 15.5) / 16.0)
            if r > 0.78:
                col = mix(col, lo, 0.45)
            c.set(x, y, col)
    c.rect(6, 12, 11, 17, lo)
    c.rect(21, 12, 26, 17, lo)
    return c


def make_orc_pauldron():
    """Rugged dark leather & iron-studded warlord pauldron."""
    c = make_orc_corset_brown()
    c.rect(0, 0, 32, 4, hex_rgba("#7C848E"))
    c.rect(4, 6, 8, 10, hex_rgba("#B4BCC6"))
    c.rect(24, 6, 28, 10, hex_rgba("#B4BCC6"))
    return c


def make_orc_boot():
    """Rugged dark leather boot with bronze strap."""
    c = make_orc_corset_brown()
    c.rect(0, 8, 32, 11, hex_rgba("#C87C32"))
    c.rect(0, 27, 32, 32, hex_rgba("#1E1410"))
    return c


# ---- 2D Face Layer Textures (`assets/textures/layers/`) ----------------------------------------

def make_face_skin(face="front"):
    c = Canvas(32, 32, (255, 255, 255, 255))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 15.5) / 16.0
            if face == "top":
                v = 0.98 - 0.06 * dx
            elif face == "back":
                v = 0.92 - 0.08 * dx - 0.06 * max(0.0, dy)
            elif face == "side":
                v = 0.94 - 0.08 * dx - 0.06 * max(0.0, dy)
            else:
                v = 0.97 - 0.07 * dx - 0.05 * max(0.0, dy)
            v += (h2(x, y, 17) - 0.5) * 0.03
            g = clamp(int(round(252 * v)))
            c.set(x, y, (g, clamp(int(g * 0.99)), clamp(int(g * 0.96)), 255))
    if face == "front":
        c.rect(15, 16, 17, 20, (255, 255, 255, 255))
        c.hline(15, 17, 20, (220, 214, 202, 255))
        for fx, fy in ((10, 19), (12, 20), (19, 20), (21, 19)):
            c.set(fx, fy, (214, 206, 192, 255))
    return c


def make_orc_fierce_eyes():
    """Fierce orc eyes: crisp sclera, winged dark lashes, warm iris, under-eye marks."""
    sclera = Canvas(32, 32, (0, 0, 0, 0))
    iris = Canvas(32, 32, (0, 0, 0, 0))
    lash = (28, 22, 22, 255)
    for side, x0 in enumerate((6, 21)):
        sclera.rect(x0, 13, x0 + 5, 18, (250, 250, 252, 255))
        sclera.hline(x0, x0 + 5, 13, lash)
        wing_x = x0 - 1 if side == 0 else x0 + 5
        sclera.set(wing_x, 12, lash)
        sclera.set(wing_x, 13, lash)
        ix = x0 + (1 if side == 0 else 0)
        sclera.rect(ix, 14, ix + 4, 18, (36, 26, 24, 255))
        iris.rect(ix + 1, 14, ix + 3, 17, (245, 245, 245, 255))
        iris.hline(ix + 1, ix + 3, 17, (185, 185, 185, 255))
        sclera.set(ix + 1, 14, (255, 255, 255, 255))
        mx = x0 + 2
        sclera.set(mx, 19, (40, 36, 28, 190))
        sclera.set(mx, 20, (40, 36, 28, 130))
    return sclera, iris


def make_orc_arched_brows():
    """Sharp expressive arched brows (grayscale, tintable by hair)."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    for side, x0 in enumerate((5, 20)):
        for i in range(7):
            dy = 1 if (side == 0 and i >= 5) or (side == 1 and i <= 1) else 0
            y = 10 + dy
            c.set(x0 + i, y, (200, 200, 200, 250))
            c.set(x0 + i, y - 1, (235, 235, 235, 210))
    return c


def make_orc_smirk():
    """Confident white-toothed smirk/grin matching the concept art."""
    c = Canvas(32, 32, (0, 0, 0, 0))
    outline = (42, 34, 28, 240)
    teeth = (248, 244, 234, 255)
    c.hline(12, 20, 23, outline)
    c.hline(13, 20, 24, teeth)
    c.hline(13, 19, 25, outline)
    c.set(20, 22, outline)
    c.set(21, 22, outline)
    return c


def generate_textures():
    modular = {
        "orc_skin_smooth": make_orc_skin_smooth(),
        "orc_skin_torso": make_orc_skin_torso(),
        "orc_skin_hand": make_orc_skin_hand(),
        "orc_skin_foot": make_orc_skin_foot(),
        "orc_head_front": make_orc_head_front(),
        "orc_head_side": make_orc_head_side(),
        "orc_base_under": make_orc_base_under(),
        "orc_tunic_cream": make_orc_tunic_cream(),
        "orc_corset_brown": make_orc_corset_brown(),
        "orc_bronze": make_orc_bronze(),
        "orc_bracer": make_orc_bracer(),
        "orc_loincloth": make_orc_loincloth(),
        "orc_skirt": make_orc_skirt(),
        "orc_bone_trophy": make_orc_bone_trophy(),
        "orc_pauldron": make_orc_pauldron(),
        "orc_boot": make_orc_boot(),
    }
    for tid, canvas in modular.items():
        canvas.save(os.path.join(TEX_DIR, f"{tid}.png"))

    sclera, iris = make_orc_fierce_eyes()
    layer_files = {
        os.path.join("skin", "brute_front.png"): make_face_skin("front"),
        os.path.join("skin", "brute_top.png"): make_face_skin("top"),
        os.path.join("skin", "brute_side.png"): make_face_skin("side"),
        os.path.join("skin", "brute_back.png"): make_face_skin("back"),
        os.path.join("eyes", "brute_sclera.png"): sclera,
        os.path.join("eyes", "brute_iris.png"): iris,
        os.path.join("brows", "orc_arched.png"): make_orc_arched_brows(),
        os.path.join("mouth", "orc_smirk.png"): make_orc_smirk(),
    }
    for rel, canvas in layer_files.items():
        canvas.save(os.path.join(LAYERS_DIR, rel))

    return len(modular), len(layer_files)


# ---- 1. Base Male & Female Ork Bodies (`ork.bqmodel`, `ork_female.bqmodel`) ----------------------

def build_ork_base(sp: BodySpec):
    """Muscular male or female ork base body with pointed ears, 16 bones, 9 sockets, and sets."""
    b = Builder({
        "skin": sp.skin_default,
        "primary": "#EAE2D6" if sp.female else "#523828",
        "accent": "#C87E34",
        "material": "#A0A4AA",
    })

    b.node("root", scale=1.1 if sp.female else 1.15)
    b.node("hips", "root", (0, 0.88, 0), "box", sp.hips_size, (0, 0.01, 0),
           color="#FFFFFF", tex="modular/orc_base_under")

    b.node("torso", "hips", (0, 0.09, 0), "box", sp.torso_size, (0, 0.213, 0),
           slot="skin",
           tex=("modular/orc_skin_smooth", "modular/orc_skin_smooth", "modular/orc_skin_smooth",
                None, "modular/orc_skin_smooth", "modular/orc_skin_torso"))
    b.node("chest_base", "torso", (0, 0.315, 0), "box", sp.chest_upper_size, (0, 0, 0),
           slot="skin",
           tex=("modular/orc_skin_smooth", "modular/orc_skin_smooth", "modular/orc_skin_smooth",
                None, "modular/orc_skin_smooth", "modular/orc_skin_torso"))
    b.node("neck_skin", "torso", (0, 0.445, 0), "box", sp.neck_size, (0, 0, 0),
           slot="skin", tex="modular/orc_skin_smooth")
    if sp.female:
        b.node("base_bandeau", "torso", (0, 0.242, -0.024), "box", (0.415, 0.118, 0.232), (0, 0, 0),
               color="#FFFFFF", euler=(-6, 0, 0), tex="modular/orc_base_under")
    else:
        b.node("base_pecs", "torso", (0, 0.252, -0.012), "box", (0.495, 0.130, 0.268), (0, 0, 0),
               slot="skin", euler=(-2, 0, 0), tex="modular/orc_skin_torso")

    # Head (`head` receives layers.json 2D face compositing) + pointed orc ears
    b.node("head", "torso", (0, sp.head_y, 0), "box", sp.head_size, (0, sp.head_size[1] * 0.5, 0),
           slot="skin",
           tex=("modular/orc_head_side", "modular/orc_head_side", "modular/orc_skin_smooth",
                None, "modular/orc_skin_smooth", "modular/orc_head_front"))
    ear_x = sp.head_size[0] * 0.5 + 0.02
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"ear_{side}", "head", (sgn * ear_x, 0.185, 0.01), "box",
               (0.115, 0.056, 0.044), (sgn * 0.03, 0, 0),
               slot="skin", euler=(0, -sgn * 14, sgn * 20), tex="modular/orc_skin_smooth")
        b.node(f"ear_tip_{side}", "head", (sgn * (ear_x + 0.06), 0.208, 0.018), "box",
               (0.055, 0.032, 0.028), (0, 0, 0),
               slot="skin", euler=(0, -sgn * 14, sgn * 26), tex="modular/orc_skin_smooth")

    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_arm_{side}", "torso", (sgn * sp.shoulder_x, sp.arm_y, 0), "box",
               (sp.upper_arm_w, 0.33, sp.upper_arm_w), (0, -0.165, 0),
               slot="skin", tex="modular/orc_skin_smooth")
        b.node(f"lower_arm_{side}", f"upper_arm_{side}", (0, -0.33, 0), "box",
               (sp.lower_arm_w, 0.27, sp.lower_arm_w), (0, -0.135, 0),
               slot="skin", tex="modular/orc_skin_smooth")
        b.node(f"hand_{side}", f"lower_arm_{side}", (0, -0.27, 0), "box",
               (sp.hand_w, 0.116, sp.hand_w), (0, -0.058, 0),
               slot="skin", tex="modular/orc_skin_hand")

    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_leg_{side}", "hips", (sgn * sp.leg_x, 0, 0), "box",
               sp.upper_leg_size, (0, -0.19, 0), slot="skin", tex="modular/orc_skin_smooth")
        b.node(f"base_short_{side}", f"upper_leg_{side}", (0, -0.075, 0), "box",
               (sp.upper_leg_size[0] + 0.006, 0.16, sp.upper_leg_size[2] + 0.006), (0, 0, 0),
               color="#FFFFFF", tex="modular/orc_base_under")
        if sp.female:
            b.node(f"thigh_curve_{side}", f"upper_leg_{side}", (sgn * 0.104, -0.135, 0), "box",
                   (0.042, 0.24, 0.230), (0, 0, 0), slot="skin", euler=(0, 0, -sgn * 7),
                   tex="modular/orc_skin_smooth")
        b.node(f"lower_leg_{side}", f"upper_leg_{side}", (0, -0.38, 0), "box",
               sp.lower_leg_size, (0, -0.18, 0), slot="skin", tex="modular/orc_skin_smooth")
        b.node(f"foot_{side}", f"lower_leg_{side}", (0, -0.36, 0), "box",
               sp.foot_size, (0, -0.06, -0.028), slot="skin",
               tex=("modular/orc_skin_smooth", "modular/orc_skin_smooth", "modular/orc_skin_foot",
                    "modular/orc_skin_smooth", "modular/orc_skin_smooth", "modular/orc_skin_foot"))

    b.socket("head", "head", (0, 0.175, 0))
    b.socket("neck", "torso", (0, 0.40, -0.05))
    b.socket("chest", "torso", (0, 0.08, 0))
    b.socket("back", "torso", (0, 0.03, 0.23))
    b.socket("legs", "hips", (0, -0.46, 0))
    b.socket("feet", "root", (0, 0.08, 0))
    b.socket("hand_r", "hand_r", (0.0, -0.06, -0.14), rotation=(-0.7071068, 0.0, 0.0, 0.7071068))
    b.socket("hand_l", "hand_l", (-0.02, -0.06, -0.14))
    b.socket("finger", "hand_r", (0.058, -0.12, -0.14))

    upper = b.descendants("torso")
    b.sets["upper_body"] = upper
    b.sets["lower_body"] = [n for n in b.descendants("hips") if n not in upper] + ["root"]
    fp = []
    for side in ("l", "r"):
        fp += b.descendants(f"upper_arm_{side}")
    b.sets["first_person"] = fp
    return b


# ---- 2. Voluminous Wavy Orc Hair (`hair/orc_wavy.bqmodel`) --------------------------------------

def build_hair_orc_wavy():
    """Voluminous wavy dark hair parted off-center, framing face and cascading over shoulders."""
    b = hair_builder(preview_hair="#1E1C22")
    b.node("crown_top", "head", (0, 0.365, 0.01), "box", (0.42, 0.10, 0.42), (0, 0, 0),
           "primary", tex=HAIR_TEX)
    b.node("crown_crest", "head", (-0.04, 0.415, -0.02), "box", (0.30, 0.07, 0.34), (0, 0, 0),
           "primary", euler=(0, 0, 6), tex=HAIR_TEX)
    b.node("bangs_l", "head", (-0.11, 0.305, -0.195), "box", (0.20, 0.12, 0.08), (0, 0, 0),
           "primary", euler=(-10, 0, 14), tex=HAIR_TEX)
    b.node("bangs_r", "head", (0.09, 0.315, -0.195), "box", (0.18, 0.11, 0.08), (0, 0, 0),
           "primary", euler=(-10, 0, -16), tex=HAIR_TEX)
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"side_upper_{side}", "head", (sgn * 0.21, 0.21, 0.05), "box", (0.09, 0.26, 0.28), (0, 0, 0),
               "primary", euler=(0, 0, -sgn * 8), tex=HAIR_TEX)
        b.node(f"side_wave_{side}", "head", (sgn * 0.235, 0.05, 0.04), "box", (0.11, 0.24, 0.24), (0, 0, 0),
               "primary", euler=(6, 0, -sgn * 14), tex=HAIR_TEX)
    b.node("back_upper", "head", (0, 0.18, 0.205), "box", (0.43, 0.34, 0.09), (0, 0, 0),
           "primary", euler=(8, 0, 0), tex=HAIR_TEX)
    b.node("back_lower", "head", (0, -0.03, 0.235), "box", (0.47, 0.28, 0.10), (0, 0, 0),
           "primary", euler=(12, 0, 0), tex=HAIR_TEX)
    return b


# ---- 3. Parametric Male & Female Ork Equipment Wearables -----------------------------------------

def build_ork_hoop_earrings(sp: BodySpec):
    """Gold/bronze hoop earrings hanging from pointed orc ears."""
    b = wearable_builder(sp, accent="#D89238", bones=("head",))
    ear_x = sp.head_size[0] * 0.5 + 0.03
    for side, sgn in (("l", -1), ("r", 1)):
        x = sgn * ear_x
        b.node(f"hoop_top_{side}", "head", (x, 0.145, 0.01), "box", (0.022, 0.018, 0.056), (0, 0, 0),
               "accent", tex="modular/orc_bronze")
        b.node(f"hoop_bot_{side}", "head", (x, 0.072, 0.01), "box", (0.022, 0.018, 0.056), (0, 0, 0),
               "accent", tex="modular/orc_bronze")
        b.node(f"hoop_f_{side}", "head", (x, 0.108, -0.022), "box", (0.022, 0.068, 0.018), (0, 0, 0),
               "accent", tex="modular/orc_bronze")
        b.node(f"hoop_b_{side}", "head", (x, 0.108, 0.042), "box", (0.022, 0.068, 0.018), (0, 0, 0),
               "accent", tex="modular/orc_bronze")
    return b


def build_ork_raider_top(sp: BodySpec):
    """Female: cream V-neck tunic + leather corset + armbands. Male: brawny leather harness + armbands."""
    if sp.female:
        b = wearable_builder(sp, primary="#EAE2D6", accent="#C87E34",
                             bones=("torso", "upper_arm_l", "upper_arm_r"))
        b.node("tunic_chest", "torso", (0, 0.315, 0), "box", (0.486, 0.216, 0.266), (0, 0, 0),
               "primary", tex="modular/orc_tunic_cream")
        b.node("tunic_bust", "torso", (0, 0.245, -0.022), "box", (0.440, 0.120, 0.246), (0, 0, 0),
               "primary", euler=(-6, 0, 0), tex="modular/orc_tunic_cream")
        b.node("corset_body", "torso", (0, 0.115, 0), "box", (0.418, 0.228, 0.254), (0, 0, 0),
               color="#FFFFFF", tex="modular/orc_corset_brown")
        b.node("corset_trim", "torso", (0, 0.015, 0), "box", (0.426, 0.030, 0.260), (0, 0, 0),
               "accent", tex="modular/orc_bronze")
    else:
        b = wearable_builder(sp, primary="#523828", accent="#C87E34",
                             bones=("torso", "upper_arm_l", "upper_arm_r"))
        # Rugged diagonal leather chest strap + abdominal leather girdle leaving muscular chest/arms bare
        b.node("chest_strap", "torso", (0.02, 0.285, 0), "box", (0.11, 0.34, 0.298), (0, 0, 0),
               "primary", euler=(0, 0, 28), tex="modular/orc_corset_brown")
        b.node("strap_buckle", "torso", (0, 0.285, -0.152), "box", (0.08, 0.08, 0.03), (0, 0, 0),
               "accent", tex="modular/orc_bronze")
        b.node("waist_wrap", "torso", (0, 0.095, 0), "box", (0.482, 0.180, 0.278), (0, 0, 0),
               color="#FFFFFF", tex="modular/orc_corset_brown")
        b.node("waist_trim", "torso", (0, 0.015, 0), "box", (0.490, 0.030, 0.284), (0, 0, 0),
               "accent", tex="modular/orc_bronze")

    band_w = sp.upper_arm_w + 0.015
    for side in ("l", "r"):
        b.node(f"armband_hi_{side}", f"upper_arm_{side}", (0, -0.105, 0), "box",
               (band_w, 0.028, band_w), (0, 0, 0), "accent", tex="modular/orc_bronze")
        b.node(f"armband_lo_{side}", f"upper_arm_{side}", (0, -0.155, 0), "box",
               (band_w - 0.002, 0.024, band_w - 0.002), (0, 0, 0), "accent", tex="modular/orc_bronze")
    return b


def build_ork_pauldron_harness(sp: BodySpec):
    """Rugged leather chest harness + spiked pauldrons for warlords/ogres/variants (female includes tunic + corset)."""
    b = wearable_builder(sp, primary="#EAE2D6" if sp.female else "#523828", accent="#8C949E",
                         bones=("torso", "upper_arm_l", "upper_arm_r"))
    if sp.female:
        b.node("tunic_chest", "torso", (0, 0.315, 0), "box", (0.486, 0.216, 0.266), (0, 0, 0),
               "primary", tex="modular/orc_tunic_cream")
        b.node("tunic_bust", "torso", (0, 0.245, -0.022), "box", (0.440, 0.120, 0.246), (0, 0, 0),
               "primary", euler=(-6, 0, 0), tex="modular/orc_tunic_cream")
        b.node("corset_body", "torso", (0, 0.115, 0), "box", (0.418, 0.228, 0.254), (0, 0, 0),
               color="#FFFFFF", tex="modular/orc_corset_brown")
        b.node("corset_trim", "torso", (0, 0.015, 0), "box", (0.426, 0.030, 0.260), (0, 0, 0),
               "accent", tex="modular/orc_bronze")
    hx = 0.15 if not sp.female else 0.13
    hd = sp.chest_upper_size[2] + (0.034 if sp.female else 0.020)
    pw = sp.upper_arm_w + 0.068
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"harness_{side}", "torso", (sgn * hx, 0.30, -0.005), "box",
               (0.090, 0.28, hd), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -sgn * 18),
               tex="modular/orc_corset_brown")
        b.node(f"pauldron_top_{side}", f"upper_arm_{side}", (sgn * 0.02, 0.02, 0), "box",
               (pw, 0.12, pw + 0.02), (0, 0, 0), color="#523828" if sp.female else "#FFFFFF",
               slot="fixed" if sp.female else "primary", euler=(0, 0, -sgn * 14),
               tex="modular/orc_pauldron")
        b.node(f"pauldron_spike_{side}", f"upper_arm_{side}", (sgn * (pw * 0.42), 0.095, 0), "box",
               (0.050, 0.085, 0.050), (0, 0, 0), "accent", euler=(0, 0, -sgn * 20),
               tex="modular/orc_bronze")
    return b


def build_ork_bracers(sp: BodySpec):
    """Segmented dark brown leather forearm bracers with bronze cuffs, leaving hands bare."""
    b = wearable_builder(sp, accent="#C87E34", bones=("lower_arm_l", "lower_arm_r"))
    bw = sp.lower_arm_w + 0.020
    for side in ("l", "r"):
        b.node(f"bracer_{side}", f"lower_arm_{side}", (0, -0.135, 0), "box",
               (bw, 0.225, bw), (0, 0, 0), color="#FFFFFF", tex="modular/orc_bracer")
        b.node(f"bracer_rim_{side}", f"lower_arm_{side}", (0, -0.032, 0), "box",
               (bw + 0.008, 0.028, bw + 0.008), (0, 0, 0), "accent", tex="modular/orc_bronze")
    return b


def build_ork_war_belt(sp: BodySpec):
    """Dark leather belt + bronze winged buckle + side skull trophies + crimson loincloth."""
    b = wearable_builder(sp, primary="#8E221E", accent="#C87E34", bones=("hips",))
    hw, _, hd = sp.hips_size
    b.node("orc_belt", "hips", (0, 0.065, 0), "box", (hw + 0.025, 0.082, hd + 0.022), (0, 0, 0),
           color="#FFFFFF", tex="modular/orc_corset_brown")
    bz = -(hd * 0.5 + 0.021)
    b.node("buckle_core", "hips", (0, 0.065, bz), "box", (0.105, 0.088, 0.036), (0, 0, 0),
           "accent", tex="modular/orc_bronze")
    tx = hw * 0.5 + 0.028
    for sgn in (-1, 1):
        side = "l" if sgn < 0 else "r"
        b.node(f"buckle_wing_{side}", "hips", (sgn * 0.072, 0.075, bz + 0.002), "box",
               (0.065, 0.055, 0.028), (0, 0, 0), "accent", euler=(0, 0, sgn * 16),
               tex="modular/orc_bronze")
        b.node(f"trophy_{side}", "hips", (sgn * tx, 0.005, 0.0), "box",
               (0.068, 0.165, 0.135), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -sgn * 10),
               tex="modular/orc_bone_trophy")
        b.node(f"trophy_horn_{side}", "hips", (sgn * (tx + 0.01), 0.115, 0.01), "box",
               (0.036, 0.090, 0.038), (0, 0, 0), color="#E6DEC8", euler=(0, 0, -sgn * 18),
               tex="modular/orc_bone_trophy")
    lz = hd * 0.5 + 0.010
    b.node("loin_front", "hips", (0, -0.14, -lz), "box", (0.28, 0.34, 0.028), (0, 0, 0),
           "primary", euler=(-3, 0, 0), tex="modular/orc_loincloth")
    b.node("loin_back", "hips", (0, -0.14, lz), "box", (0.30, 0.34, 0.028), (0, 0, 0),
           "primary", euler=(4, 0, 0), tex="modular/orc_loincloth")
    return b


def build_ork_war_skirt(sp: BodySpec):
    """Dark charcoal-brown war skirt/kilt panels over hips and upper thighs."""
    b = wearable_builder(sp, bones=("hips", "upper_leg_l", "upper_leg_r"))
    hw, _, hd = sp.hips_size
    uw, _, ud = sp.upper_leg_size
    b.node("skirt_hips", "hips", (0, -0.02, 0), "box", (hw + 0.018, 0.14, hd + 0.016), (0, 0, 0),
           color="#FFFFFF", tex="modular/orc_skirt")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"skirt_thigh_{side}", f"upper_leg_{side}", (sgn * 0.015, -0.145, 0), "box",
               (uw + 0.030, 0.29, ud + 0.022), (0, 0, 0), color="#FFFFFF", euler=(0, 0, -sgn * 4),
               tex="modular/orc_skirt")
    return b


def build_ork_boots(sp: BodySpec):
    """Rugged dark leather cuffed boots with bronze straps."""
    b = wearable_builder(sp, accent="#C87E34",
                         bones=("lower_leg_l", "lower_leg_r", "foot_l", "foot_r"))
    lw, _, ld = sp.lower_leg_size
    fw, fh, fd = sp.foot_size
    for side in ("l", "r"):
        b.node(f"boot_shaft_{side}", f"lower_leg_{side}", (0, -0.22, 0), "box",
               (lw + 0.020, 0.25, ld + 0.020), (0, 0, 0), color="#FFFFFF", tex="modular/orc_boot")
        b.node(f"boot_cuff_{side}", f"lower_leg_{side}", (0, -0.10, 0), "box",
               (lw + 0.036, 0.062, ld + 0.036), (0, 0, 0), color="#FFFFFF", tex="modular/orc_corset_brown")
        b.node(f"boot_foot_{side}", f"foot_{side}", (0, -0.062, -0.030), "box",
               (fw + 0.020, fh + 0.010, fd + 0.018), (0, 0, 0), color="#FFFFFF", tex="modular/orc_boot")
    return b


def all_ork_models():
    models = {
        "ork": build_ork_base(ORK_MALE_SPEC),
        "ork_female": build_ork_base(ORK_FEMALE_SPEC),
        "hair/orc_wavy": build_hair_orc_wavy(),
    }
    for sfx, sp in (("", ORK_MALE_SPEC), ("_f", ORK_FEMALE_SPEC)):
        models[f"wearables/ork_hoop_earrings{sfx}"] = build_ork_hoop_earrings(sp)
        models[f"wearables/ork_raider_top{sfx}"] = build_ork_raider_top(sp)
        models[f"wearables/ork_pauldron_harness{sfx}"] = build_ork_pauldron_harness(sp)
        models[f"wearables/ork_bracers{sfx}"] = build_ork_bracers(sp)
        models[f"wearables/ork_war_belt{sfx}"] = build_ork_war_belt(sp)
        models[f"wearables/ork_war_skirt{sfx}"] = build_ork_war_skirt(sp)
        models[f"wearables/ork_boots{sfx}"] = build_ork_boots(sp)
    return models


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(ASSETS, "..", "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    args = ap.parse_args()

    mod_count, layer_count = generate_textures()
    print(f"Wrote {mod_count} modular textures to {TEX_DIR} and {layer_count} face layers to {LAYERS_DIR}")

    models = all_ork_models()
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
    print(f"Built {len(models) - failures}/{len(models)} modular ork models")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
