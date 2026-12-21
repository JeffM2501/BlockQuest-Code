"""One-time bootstrap: writes the Stage 7 starter models (docs/MODELS_AND_ANIMATION.md).

From here on the models are edited in the Editor's Model tab; this script only exists to make the
first set, and running it again overwrites any edits. It writes the --dump JSON form of each model
to cache/starter_models and converts it with `Editor --import IN.json --out OUT.bqmodel`.

  python scripts/make_starter_models.py [--editor PATH] [--only ID[,ID...]]

Conventions (shared with the game's attach points in ClientNet.cpp):
  * metres, +Y up, the model faces -Z, +X is its right hand;
  * humanoids share node names (root, hips, torso, head, upper_arm_l/r, lower_arm_l/r, hand_l/r,
    upper_leg_l/r, lower_leg_l/r, foot_l/r) so clips play on all of them;
  * sockets sit where today's attach points are in the rest pose;
  * gear part models are built at their socket's origin, +Y along the grip.
"""

import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(CODE)
ASSETS = os.path.join(WORKSPACE, "assets")
OUT_JSON = os.path.join(WORKSPACE, "cache", "starter_models")


class Builder:
    def __init__(self):
        self.nodes = []
        self.sockets = []
        self.sets = {}
        self.slots = {}

    def node(self, name, parent=None, pos=(0, 0, 0), prim="none", size=None, offset=None, slot=None,
             color=None, euler=None, scale=None, segments=None, tex=None):
        n = {"name": name, "position": list(pos), "primitive": prim}
        if parent:
            n["parent"] = parent
        if euler:
            n["euler"] = list(euler)
        if scale:
            n["scale"] = list(scale) if isinstance(scale, (list, tuple)) else [scale] * 3
        if prim != "none":
            n["size"] = list(size or (1, 1, 1))
            n["offset"] = list(offset or (0, 0, 0))
            n["slot"] = slot or ("fixed" if color else "primary")
            if color:
                n["color"] = color
            if segments:
                n["segments"] = segments
            if tex is not None:
                self.set_tex(n, tex)
        self.nodes.append(n)
        return name

    @staticmethod
    def set_tex(node, tex):
        """Attach face textures: pass a texture id string (applied to all 6 faces) or a 6-tuple/list
        for [+X, -X, +Y, -Y, +Z, -Z] where None leaves a face untextured."""
        faces = [tex] * 6 if isinstance(tex, str) else list(tex)
        assert len(faces) == 6
        node["face_textures"] = [
            None if t is None else {"texture": t, "rotation": 0, "uv": [0, 0, 1, 1]}
            for t in faces
        ]

    def socket(self, name, node, pos, euler=None):
        s = {"name": name, "node": node, "position": list(pos)}
        if euler:
            s["euler"] = list(euler)
        self.sockets.append(s)

    def find(self, name):
        return next(n for n in self.nodes if n["name"] == name)

    def descendants(self, root):
        out, frontier = [root], [root]
        while frontier:
            kids = [n["name"] for n in self.nodes if n.get("parent") in frontier]
            out += kids
            frontier = kids
        return out

    def json(self):
        return {"slot_colors": self.slots, "nodes": self.nodes, "sockets": self.sockets, "sets": self.sets}


# ---- humanoids ----------------------------------------------------------------------------------

def humanoid(skin="#E0B48C", primary="#5A78B4", accent="#4A4A5A", boots="#5A3A22", width=1.0, limb=1.0,
             bones=False):
    """The shared humanoid skeleton. `width` widens the torso and shoulders, `limb` thickens limbs;
    `bones` makes the thin skeleton build (ribs, spine, skull)."""
    b = Builder()
    b.slots = {"skin": skin, "primary": primary, "accent": accent}
    w, t = width, limb
    sx = 0.34 * w  # shoulder x
    b.node("root")
    if bones:
        b.node("hips", "root", (0, 0.88, 0), "box", (0.36 * w, 0.1, 0.16), (0, 0.02, 0), "skin")
        b.node("torso", "hips", (0, 0.1, 0), "box", (0.07, 0.46, 0.07), (0, 0.23, 0.04), "skin")  # spine
        for i, y in enumerate((0.16, 0.26, 0.36)):
            b.node(f"rib_{i}", "torso", (0, y, 0), "box", ((0.42 - 0.06 * (i == 0)) * w, 0.05, 0.24), (0, 0, 0), "skin")
        b.node("collar", "torso", (0, 0.43, 0), "box", (0.58 * w, 0.05, 0.12), (0, 0, 0), "skin")
        b.node("head", "torso", (0, 0.46, 0), "box", (0.32, 0.34, 0.34), (0, 0.18, 0), "skin")
        b.node("jaw", "head", (0, 0.02, -0.02), "box", (0.24, 0.07, 0.26), (0, 0, 0), "skin")
        for side, x in (("l", -0.08), ("r", 0.08)):
            b.node(f"eye_{side}", "head", (x, 0.2, -0.171), "box", (0.08, 0.07, 0.01), (0, 0, 0), color="#1A1418")
        limb_w = 0.06
    else:
        b.node("hips", "root", (0, 0.88, 0), "box", (0.46 * w, 0.16, 0.28), (0, 0.02, 0), "accent")
        b.node("torso", "hips", (0, 0.1, 0), "box", (0.52 * w, 0.46, 0.3 * min(w, 1.25)), (0, 0.23, 0), "primary")
        b.node("head", "torso", (0, 0.46, 0), "box", (0.36, 0.36, 0.36), (0, 0.18, 0), "skin")
        for side, x in (("l", -0.08), ("r", 0.08)):
            b.node(f"eye_{side}", "head", (x, 0.2, -0.181), "box", (0.06, 0.05, 0.01), (0, 0, 0), color="#20202A")
        limb_w = 0.13 * t
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"upper_arm_{side}", "torso", (sgn * sx, 0.42, 0), "box", (limb_w + 0.01, 0.34, limb_w + 0.01), (0, -0.17, 0),
               "skin" if bones else "primary")
        b.node(f"lower_arm_{side}", f"upper_arm_{side}", (0, -0.34, 0), "box", (limb_w, 0.28, limb_w), (0, -0.14, 0), "skin")
        hand = 0.08 if bones else 0.12 * t
        b.node(f"hand_{side}", f"lower_arm_{side}", (0, -0.28, 0), "box", (hand, 0.12, hand), (0, -0.06, 0), "skin")
    for side, sgn in (("l", -1), ("r", 1)):
        lx = 0.13 * w
        b.node(f"upper_leg_{side}", "hips", (sgn * lx, 0, 0), "box", (limb_w + 0.04, 0.40, limb_w + 0.06), (0, -0.2, 0),
               "skin" if bones else "accent")
        b.node(f"lower_leg_{side}", f"upper_leg_{side}", (0, -0.40, 0), "box", (limb_w + 0.02, 0.36, limb_w + 0.04), (0, -0.18, 0),
               "skin" if bones else "accent")
        if bones:
            b.node(f"foot_{side}", f"lower_leg_{side}", (0, -0.36, 0), "box", (0.1, 0.08, 0.24), (0, -0.04, -0.04), "skin")
        else:
            b.node(f"foot_{side}", f"lower_leg_{side}", (0, -0.36, 0), "box", (0.18 * t, 0.12, 0.28), (0, -0.06, -0.04), color=boots)
    # Sockets where ClientNet.cpp's attachPoint() puts gear today (rest pose).
    b.socket("head", "head", (0, 0.18, 0))
    b.socket("neck", "torso", (0, 0.40, -0.05))
    b.socket("chest", "torso", (0, 0.07, 0))
    b.socket("back", "torso", (0, 0.02, 0.26 * min(w, 1.25)))
    b.socket("legs", "hips", (0, -0.46, 0))
    b.socket("feet", "root", (0, 0.08, 0))
    b.socket("hand_r", "hand_r", (0.04 * w, -0.06, -0.14))
    b.socket("hand_l", "hand_l", (-0.04 * w, -0.06, -0.14))
    b.socket("finger", "hand_r", (0.06 * w, -0.14, -0.14))
    upper = b.descendants("torso")
    b.sets["upper_body"] = upper
    b.sets["lower_body"] = [n for n in b.descendants("hips") if n not in upper] + ["root"]
    b.sets["first_person"] = [n for n in upper if n.startswith(("upper_arm", "lower_arm", "hand"))]
    return b


def strip_box_eyes(b):
    """Remove legacy flat box eyes so 32x32 painted faces on `head` (-Z) render cleanly."""
    b.nodes = [n for n in b.nodes if n["name"] not in ("eye_l", "eye_r")]
    if "upper_body" in b.sets:
        b.sets["upper_body"] = [n for n in b.sets["upper_body"] if n not in ("eye_l", "eye_r")]


def skin_humanoid(b, face_tex, head_other=None, torso_front="player/tunic_front", torso_back="player/tunic_back",
                  torso_side="player/tunic_side", sleeve="player/sleeve", forearm="player/forearm",
                  hand="player/hand", trouser="player/trouser", shin="player/shin", leather_boots=True):
    """Apply painterly 32x32 face textures across all standard humanoid limbs."""
    strip_box_eyes(b)
    if head_other is None:
        b.set_tex(b.find("head"), (None, None, None, None, None, face_tex))
    elif isinstance(head_other, tuple):
        b.set_tex(b.find("head"), head_other)
    else:
        b.set_tex(b.find("head"), (head_other, head_other, head_other, head_other, head_other, face_tex))
    b.set_tex(b.find("torso"), (torso_side, torso_side, torso_side, None, torso_back, torso_front))
    b.set_tex(b.find("hips"), trouser)
    for side in ("l", "r"):
        b.set_tex(b.find(f"upper_arm_{side}"), sleeve)
        b.set_tex(b.find(f"lower_arm_{side}"), forearm)
        b.set_tex(b.find(f"hand_{side}"), hand)
        b.set_tex(b.find(f"upper_leg_{side}"), trouser)
        b.set_tex(b.find(f"lower_leg_{side}"), shin)
        foot = b.find(f"foot_{side}")
        if leather_boots:
            foot["color"] = "#FFFFFF"
            b.set_tex(foot, ("player/boot_side", "player/boot_side", "player/boot_side",
                             "player/boot_side", "player/boot_side", "player/boot_front"))
        else:
            b.set_tex(foot, shin)


def skin_skeleton(b, face="creatures/skull_front", bone="creatures/bone_surface"):
    """Apply aged/mossy/spectral bone & distinct skull face textures across the thin skeleton build."""
    strip_box_eyes(b)
    b.set_tex(b.find("head"), (bone, bone, bone, bone, bone, face))
    for name in ("hips", "torso", "rib_0", "rib_1", "rib_2", "collar", "jaw"):
        b.set_tex(b.find(name), bone)
    for side in ("l", "r"):
        for part_n in ("upper_arm", "lower_arm", "hand", "upper_leg", "lower_leg", "foot"):
            b.set_tex(b.find(f"{part_n}_{side}"), bone)


def hood(b, color_slot="primary", deep=False, tex="creatures/bandit_hood"):
    b.node("hood", "head", (0, 0.18, 0.0), "box", (0.42, 0.42, 0.34), (0, 0.02, 0.06), color_slot, tex=tex)  # open at the face
    if deep:
        b.node("hood_peak", "hood", (0, 0.2, 0.12), "wedge", (0.3, 0.14, 0.2), (0, 0.04, 0), color_slot, euler=(0, 180, 0), tex=tex)
    b.sets["upper_body"] += ["hood"] + (["hood_peak"] if deep else [])


def robe(b, color_slot="primary", length=0.66):
    robe_tex = ("npcs/robe_side", "npcs/robe_side", "npcs/robe_side", None, "npcs/robe_side", "npcs/robe_front")
    b.node("robe", "hips", (0, 0.02, 0), "box", (0.5, length, 0.34), (0, -length / 2, 0), color_slot, tex=robe_tex)
    b.node("robe_hem", "robe", (0, -length, 0), "box", (0.56, 0.08, 0.4), (0, 0.04, 0), "accent", tex="npcs/stole")
    b.sets["lower_body"] += ["robe", "robe_hem"]


def player():
    b = humanoid(boots="#FFFFFF")
    skin_humanoid(b, "player/head_front",
                  head_other=("player/head_side_r", "player/head_side_l", "player/head_top", None,
                              "player/head_back", "player/head_front"))
    return b


def bandit(archer=False):
    b = humanoid(primary="#6A7A3A" if archer else "#8A5A3A", accent="#3C3228")
    skin_humanoid(b,
                  "creatures/bandit_archer_face" if archer else "creatures/bandit_eyepatch_face",
                  torso_front="creatures/bandit_archer_tunic" if archer else "creatures/bandit_jerkin_front",
                  torso_back="creatures/bandit_hood",
                  torso_side="creatures/bandit_hood")
    hood(b, "primary", tex="creatures/bandit_hood")
    b.node("mask", "head", (0, 0.1, -0.19), "box", (0.34, 0.12, 0.03), (0, 0, 0), color="#3A2D2A", tex="creatures/bandit_mask")
    b.node("belt", "hips", (0, 0.1, 0), "box", (0.5, 0.06, 0.31), (0, 0, 0), color="#4A3020", tex="gear/leather_grip")
    b.sets["upper_body"] += ["mask"]
    b.sets["lower_body"] += ["belt"]
    if archer:
        b.node("quiver", "torso", (0.1, 0.22, 0.2), "cylinder", (0.12, 0.44, 0.12), (0, 0, 0), color="#6E4A2C",
               euler=(0, 0, -20), segments=8, tex="gear/leather_grip")
        b.node("arrows", "quiver", (0, 0.24, 0), "box", (0.08, 0.1, 0.08), (0, 0, 0), color="#D8D0B8", tex="gear/wood_grain")
        b.sets["upper_body"] += ["quiver", "arrows"]
    return b


def brute():
    b = humanoid(skin="#7A9A50", primary="#5E7A3A", accent="#4A3A28", width=1.35, limb=1.35)
    b.find("root")["scale"] = [1.1, 1.1, 1.1]
    b.find("head")["size"] = [0.4, 0.34, 0.38]
    skin_humanoid(b, "creatures/brute_warpaint_face", torso_front="creatures/brute_skull_armor",
                  torso_back="creatures/brute_armor", torso_side="creatures/brute_armor",
                  sleeve="creatures/brute_armor", forearm="gear/leather_grip", hand="creatures/bandit_mask")
    for side, x in (("l", -0.1), ("r", 0.1)):
        b.node(f"tusk_{side}", "head", (x, 0.04, -0.19), "box", (0.04, 0.09, 0.04), (0, 0.04, 0), color="#F0E8D0", tex="creatures/bone_surface")
        b.sets["upper_body"].append(f"tusk_{side}")
    b.node("belt", "hips", (0, 0.1, 0), "box", (0.66, 0.08, 0.4), (0, 0, 0), color="#4A3622", tex="gear/leather_grip")
    b.sets["lower_body"].append("belt")
    return b


def skeleton(color="#D8D0B8", face="creatures/skull_front"):
    b = humanoid(skin=color, primary="#6A5A48", accent="#4A4038", bones=True)
    skin_skeleton(b, face=face, bone="creatures/bone_surface")
    return b


def bone_mage():
    b = humanoid(skin="#D8D0B8", primary="#8C78C0", accent="#4A3A70", bones=True)
    b.find("root")["scale"] = [1.03, 1.03, 1.03]
    skin_skeleton(b, face="creatures/skull_mage_front", bone="creatures/bone_surface")
    robe(b)
    b.node("mantle", "torso", (0, 0.34, 0), "box", (0.56, 0.16, 0.34), (0, 0, 0), "primary", tex="creatures/bandit_hood")
    hood(b, "primary", deep=True, tex="creatures/bandit_hood")
    b.sets["upper_body"].append("mantle")
    return b


def grave_acolyte():
    b = humanoid(skin="#D8D0B8", primary="#5C9A70", accent="#2E4A38", bones=True)
    b.find("root")["scale"] = [1.03, 1.03, 1.03]
    skin_skeleton(b, face="creatures/skull_acolyte_front", bone="creatures/bone_mossy")
    robe(b, length=0.72)
    hood(b, "primary", tex="creatures/bandit_hood")
    b.node("censer", "hips", (0.3, -0.1, -0.06), "sphere", (0.12, 0.12, 0.12), (0, 0, 0), color="#7ACF90", segments=8, tex="gear/gem_facet")
    b.sets["lower_body"].append("censer")
    return b


def bone_warden():
    b = humanoid(skin="#B8B0E0", primary="#4A4070", accent="#D0B050", width=1.2, bones=True)
    b.find("root")["scale"] = [1.72, 1.72, 1.72]
    skin_skeleton(b, face="creatures/skull_warden_front", bone="creatures/bone_spectral")
    for i in range(4):
        x = -0.12 + i * 0.08
        b.node(f"crown_{i}", "head", (x, 0.36, 0), "box", (0.05, 0.1, 0.05), (0, 0.05, 0), "accent", tex="gear/metal_guard")
    b.node("crown_band", "head", (0, 0.34, 0), "box", (0.36, 0.05, 0.36), (0, 0, 0), "accent", tex="gear/metal_guard")
    for side, sgn in (("l", -1), ("r", 1)):
        b.node(f"pauldron_{side}", f"upper_arm_{side}", (0, 0.02, 0), "box", (0.24, 0.12, 0.28), (sgn * 0.02, 0, 0), "primary",
               tex="creatures/warden_armor")
    b.node("cape", "torso", (0, 0.42, 0.1), "box", (0.56, 0.9, 0.04), (0, -0.45, 0.02), "primary", tex="creatures/warden_cape")
    b.sets["upper_body"] += [f"crown_{i}" for i in range(4)] + ["crown_band", "pauldron_l", "pauldron_r", "cape"]
    return b


def trader(primary="#D9A441", accent="#6A4A2A", apron="#E8DCC0", hat="#7A5A30", pack="#8A6A40",
           face="npcs/mustache_face", torso="player/tunic_front"):
    """The travelling trader; town tradesfolk are recoloured traders (None leaves a piece off)."""
    b = humanoid(primary=primary, accent=accent)
    skin_humanoid(b, face, torso_front=torso)
    extra = []
    if apron:
        b.node("apron", "torso", (0, 0.0, -0.16), "box", (0.42, 0.62, 0.02), (0, 0.12, 0), color=apron, tex="npcs/apron")
        extra.append("apron")
    if hat:
        b.node("hat_brim", "head", (0, 0.36, 0), "cylinder", (0.56, 0.03, 0.56), (0, 0, 0), color=hat, segments=12, tex="npcs/hat_weave")
        b.node("hat_top", "hat_brim", (0, 0.015, 0), "cylinder", (0.34, 0.16, 0.34), (0, 0.08, 0), color=hat, segments=12, tex="npcs/hat_weave")
        extra += ["hat_brim", "hat_top"]
    if pack:
        b.node("pack", "torso", (0, 0.24, 0.2), "box", (0.4, 0.42, 0.14), (0, 0, 0), color=pack, tex="npcs/pack")
        extra.append("pack")
    b.sets["upper_body"] += extra
    return b


def keeper(primary="#7FB2E5", accent="#E8E0F0", face="npcs/elder_face", torso="npcs/robe_front"):
    """The robed keeper; the temple, guild and enchanting masters wear its robe in their colours."""
    b = humanoid(primary=primary, accent=accent)
    skin_humanoid(b, face, torso_front=torso, torso_back="npcs/robe_side", torso_side="npcs/robe_side")
    robe(b, length=0.78)
    hood(b, "primary", tex="creatures/bandit_hood")
    b.node("stole", "torso", (0, 0.42, -0.16), "box", (0.12, 0.5, 0.02), (0, -0.25, 0), "accent", tex="npcs/stole")
    b.sets["upper_body"].append("stole")
    return b


def town_guard():
    """Town guards (docs/TOWNS.md): steel helmet and a heraldic crimson tabard over chain/plate."""
    b = humanoid(primary="#7A7E8A", accent="#464A58", boots="#2A2A30")
    skin_humanoid(b, "npcs/guard_face", torso_front="gear/armor_chest_front", torso_back="gear/armor_chest_back",
                  torso_side="gear/armor_plate", sleeve="player/chainmail", forearm="gear/armor_plate",
                  trouser="player/chainmail", shin="gear/armor_plate", leather_boots=False)
    helm_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                "gear/armor_plate", "gear/armor_helm_front")
    b.node("helmet", "head", (0, 0.2, 0), "box", (0.4, 0.2, 0.4), (0, 0.1, 0), color="#B4BCC6", tex=helm_tex)
    b.node("helmet_crest", "helmet", (0, 0.2, 0), "box", (0.06, 0.08, 0.34), (0, 0.04, 0), color="#B83834", tex="creatures/bandit_hood")
    b.node("tabard", "torso", (0, 0.0, -0.16), "box", (0.34, 0.66, 0.02), (0, 0.1, 0), color="#FFFFFF", tex="npcs/guard_tabard")
    b.sets["upper_body"] += ["helmet", "helmet_crest", "tabard"]
    return b


def villager(skin, primary, accent, boots="#5A3A22", hair=None, scarf=None, skirt=None,
             face="npcs/friendly_face", torso="player/tunic_front"):
    """Townsfolk who walk the roads (docs/TOWNS.md): the shared humanoid with distinct faces & outfits."""
    b = humanoid(skin=skin, primary=primary, accent=accent, boots=boots)
    skin_humanoid(b, face, torso_front=torso)
    extra = []
    if hair:
        b.node("hair", "head", (0, 0.3, 0.02), "box", (0.38, 0.1, 0.38), (0, 0.04, 0), color=hair, tex="npcs/hair_cap")
        extra.append("hair")
    if scarf:
        b.node("scarf", "torso", (0, 0.42, 0), "box", (0.4, 0.08, 0.34), (0, 0, 0), color=scarf, tex="creatures/bandit_hood")
        extra.append("scarf")
    if skirt:
        b.node("skirt", "hips", (0, 0.0, 0), "box", (0.5, 0.42, 0.32), (0, -0.16, 0), color=skirt, tex="npcs/robe_side")
        b.sets["lower_body"].append("skirt")
    b.sets["upper_body"] += extra
    return b


def farmhand():
    """Farm workers (docs/TOWNS.md): straw hat, overalls and a hoe."""
    b = trader(primary="#C8B070", accent="#3E5A8A", apron=None, hat="#E0C878", pack=None,
               face="npcs/freckles_face", torso="npcs/overalls")
    b.node("hoe_shaft", "hand_r", (0, -0.06, 0), "box", (0.05, 0.05, 1.1), (0, 0, -0.3), color="#8A6638", tex="gear/wood_grain")
    b.node("hoe_blade", "hoe_shaft", (0, -0.08, -0.84), "box", (0.16, 0.16, 0.04), (0, 0, 0), color="#A4AAB4", tex="gear/metal_blade")
    b.sets["upper_body"] += ["hoe_shaft", "hoe_blade"]
    return b


# ---- dummies ------------------------------------------------------------------------------------

def dummy(color, kind):
    b = Builder()
    b.slots = {"primary": color, "accent": "#9AA0AA" if kind == "armored" else "#9A7AE8", "skin": "#C8A878"}
    b.node("root")
    b.node("base", "root", (0, 0, 0), "cylinder", (0.6, 0.1, 0.6), (0, 0.05, 0), color="#6B523A", segments=10, tex="gear/wood_grain")
    b.node("post", "base", (0, 0.1, 0), "cylinder", (0.12, 0.8, 0.12), (0, 0.4, 0), color="#7A5E42", segments=8, tex="gear/wood_grain")
    b.node("torso", "post", (0, 0.8, 0), "box", (0.56, 0.6, 0.36), (0, 0.3, 0), "primary", tex="dummies/burlap")
    b.node("head", "torso", (0, 0.62, 0), "sphere", (0.36, 0.36, 0.36), (0, 0.18, 0), "skin", segments=10, tex="dummies/burlap")
    b.node("arm_l", "torso", (-0.28, 0.5, 0), "cylinder", (0.1, 0.5, 0.1), (-0.25, 0, 0), color="#7A5E42",
           euler=(0, 0, 90), segments=6, tex="gear/wood_grain")
    b.node("arm_r", "torso", (0.28, 0.5, 0), "cylinder", (0.1, 0.5, 0.1), (0.25, 0, 0), color="#7A5E42",
           euler=(0, 0, -90), segments=6, tex="gear/wood_grain")
    for name in ("arm_l", "arm_r"):
        n = b.find(name)
        n["offset"] = [0, 0.25, 0]  # along the cylinder, which the rotation lays sideways
    b.node("target", "torso", (0, 0.3, -0.185), "cylinder", (0.22, 0.01, 0.22), (0, 0, 0), color="#FFFFFF",
           euler=(90, 0, 0), segments=12, tex="dummies/target")
    if kind == "armored":
        chest_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                     "gear/armor_chest_back", "gear/armor_chest_front")
        b.node("plate", "torso", (0, 0.32, 0), "box", (0.62, 0.44, 0.42), (0, 0, 0), "accent", tex=chest_tex)
        helm_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                    "gear/armor_plate", "gear/armor_helm_front")
        b.node("helm", "head", (0, 0.24, 0), "box", (0.4, 0.2, 0.4), (0, 0, 0), "accent", tex=helm_tex)
    if kind == "warded":
        b.node("rune", "torso", (0, 0.78, 0), "sphere", (0.14, 0.14, 0.14), (0, 0.3, 0), "accent", segments=8, tex="gear/gem_facet")
        b.node("rune_ring", "base", (0, 0.11, 0), "cylinder", (0.7, 0.02, 0.7), (0, 0, 0), "accent", segments=16, tex="gear/metal_guard")
    if kind == "sparring":
        for side, sgn in (("l", -1), ("r", 1)):
            b.node(f"pad_{side}", f"arm_{side}", (0, 0.48, 0), "box", (0.16, 0.16, 0.16), (0, 0, 0), color="#5C402C", tex="gear/leather_grip")
    b.socket("head", "head", (0, 0.18, 0))
    b.socket("chest", "torso", (0, 0.3, 0))
    b.sets["upper_body"] = b.descendants("torso")
    return b


# ---- wolf (Stage 8 worked example, docs/ART_GUIDE.md "Step by step: the wolf") -------------------

def wolf():
    coat = "#D6DAE2"       # bright silver-grey main coat
    mid = "#B6BCC8"        # mid-grey shading for limbs / haunches
    light = "#F2F4F8"      # crisp white/silver mane, ruff, belly & tail tip
    dark = "#6E7480"       # slate-grey under-fur / paw base
    claw_col = "#242830"   # dark charcoal claws
    lip_col = "#2A2D34"    # snarling dark lips & eye socket framing
    nose_col = "#1D1F25"   # black nose tip
    eye_col = "#36B8FF"    # glowing ice-blue eyes
    eye_hi = "#DCF8FF"     # crisp eye glint
    ear_pink = "#DC8E9C"   # soft pink inner ear
    tongue_col = "#C82C3C" # rich red snarling tongue
    tooth_col = "#F6F4EC"  # bright ivory fangs & teeth

    b = Builder()
    b.node("root")

    # ---- Torso & Layered Back / Haunch Fur -----------------------------------------------------
    # Pivot is at the hips (back end, 0.60 m up); the body box runs forward along -Z.
    b.node("body", "root", (0, 0.60, 0.40), "box", (0.48, 0.44, 1.00), (0, 0, -0.45), color=coat, tex="creatures/wolf_fur")
    b.node("belly", "body", (0, -0.17, -0.45), "box", (0.40, 0.12, 0.84), color=light, tex="creatures/wolf_belly")
    b.node("chest_front", "body", (0, 0.00, -0.84), "box", (0.42, 0.40, 0.16), color=light, tex="creatures/wolf_belly")

    # Spine / back hackle tufts running along upper torso toward hips
    for i, (z, w, h, ln, tilt) in enumerate((
        (-0.80, 0.30, 0.11, 0.24, 14),
        (-0.62, 0.28, 0.10, 0.24, 16),
        (-0.44, 0.26, 0.08, 0.24, 18),
        (-0.26, 0.22, 0.07, 0.22, 20),
        (-0.08, 0.18, 0.06, 0.20, 22),
    )):
        b.node(f"hackle_{i}", "body", (0, 0.21, z), "wedge", (w, h, ln), (0, h * 0.32, 0),
               color=light if i < 3 else coat, euler=(tilt, 0, 0), tex="creatures/wolf_fur")

    # Layered shoulder & flank fur tufts on left and right sides
    for side, sx in (("l", -1), ("r", 1)):
        # Broad shoulder ruff overlapping front torso
        b.node(f"shoulder_fur_{side}", "body", (0.22 * sx, 0.04, -0.76), "wedge",
               (0.11, 0.26, 0.28), (0.02 * sx, 0, 0.05), color=light,
               euler=(10, 12 * sx, -10 * sx), tex="creatures/wolf_fur")
        b.node(f"shoulder_tuft_{side}", "body", (0.23 * sx, -0.06, -0.60), "wedge",
               (0.08, 0.20, 0.26), (0.01 * sx, 0, 0.04), color=light,
               euler=(18, 10 * sx, -12 * sx), tex="creatures/wolf_fur")
        # Flank & hip shaggy fur tufts sweeping over hind quarters
        b.node(f"flank_tuft_{side}", "body", (0.22 * sx, 0.03, -0.22), "wedge",
               (0.08, 0.18, 0.28), (0.01 * sx, 0, 0.04), color=coat,
               euler=(14, 8 * sx, -10 * sx), tex="creatures/wolf_fur")
        b.node(f"haunch_bulk_{side}", "body", (0.20 * sx, -0.02, -0.08), "box",
               (0.12, 0.30, 0.34), (0, 0, 0), color=coat, tex="creatures/wolf_fur")
        b.node(f"haunch_tuft_{side}", "body", (0.23 * sx, -0.10, -0.02), "wedge",
               (0.08, 0.16, 0.22), (0.01 * sx, 0, 0.04), color=light,
               euler=(20, 8 * sx, -10 * sx), tex="creatures/wolf_fur")

    # ---- Neck & Shaggy Layered Mane ------------------------------------------------------------
    b.node("neck", "body", (0, 0.14, -0.86), "box", (0.30, 0.32, 0.28), (0, 0.10, -0.06),
           color=coat, tex="creatures/wolf_fur")

    # Chest beard / bib hanging forward and down beneath the throat (multi-tier jagged tufts)
    b.node("mane_chest_c", "neck", (0, -0.18, -0.19), "pyramid", (0.14, 0.28, 0.14), (0, -0.14, 0),
           color=light, euler=(166, 0, 0), tex="creatures/wolf_belly")
    b.node("mane_chest_upper", "neck", (0, -0.02, -0.19), "wedge", (0.28, 0.22, 0.18), (0, -0.05, 0),
           color=light, euler=(164, 0, 0), tex="creatures/wolf_belly")
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"mane_chest_{side}", "neck", (0.105 * sx, -0.14, -0.17), "pyramid", (0.12, 0.24, 0.12), (0, -0.12, 0),
               color=light, euler=(164, -10 * sx, 10 * sx), tex="creatures/wolf_belly")
        b.node(f"mane_chest_out_{side}", "neck", (0.175 * sx, -0.08, -0.12), "pyramid", (0.10, 0.20, 0.10), (0, -0.10, 0),
               color=coat, euler=(158, -14 * sx, 16 * sx), tex="creatures/wolf_fur")
        # Upper & lower side mane ruff sweeping backward around neck
        b.node(f"mane_side_hi_{side}", "neck", (0.17 * sx, 0.16, -0.04), "wedge", (0.13, 0.24, 0.30), (0.02 * sx, 0, 0.08),
               color=light, euler=(8, 16 * sx, -12 * sx), tex="creatures/wolf_fur")
        b.node(f"mane_side_lo_{side}", "neck", (0.195 * sx, 0.02, -0.06), "wedge", (0.13, 0.24, 0.28), (0.02 * sx, 0, 0.07),
               color=light, euler=(14, 14 * sx, -16 * sx), tex="creatures/wolf_fur")
        # Cheek/collar ruff flares right under ears
        b.node(f"mane_collar_{side}", "neck", (0.15 * sx, 0.23, -0.10), "wedge", (0.12, 0.18, 0.24), (0.02 * sx, 0, 0.05),
               color=light, euler=(-6, 20 * sx, -14 * sx), tex="creatures/wolf_belly")

    # Dorsal mane / nape crest swept dramatically backward
    b.node("mane_top_0", "neck", (0, 0.30, 0.00), "wedge", (0.26, 0.18, 0.28), (0, 0.06, 0.06),
           color=light, euler=(18, 0, 0), tex="creatures/wolf_fur")
    b.node("mane_top_1", "neck", (0, 0.22, 0.14), "wedge", (0.22, 0.16, 0.26), (0, 0.05, 0.05),
           color=coat, euler=(28, 0, 0), tex="creatures/wolf_fur")

    # ---- Head, Eyes, Brows, Cheek Ruffs, Ears, Snout & Snarling Jaw ----------------------------
    wolf_head_tex = ("creatures/wolf_fur", "creatures/wolf_fur", "creatures/wolf_fur",
                     "creatures/wolf_belly", "creatures/wolf_fur", "creatures/wolf_face")
    b.node("head", "neck", (0, 0.30, -0.14), "box", (0.34, 0.30, 0.32), (0, 0, -0.10),
           color=coat, tex=wolf_head_tex)

    # Crown / forehead tufts sweeping back between the ears
    b.node("crown_tuft_c", "head", (0, 0.17, -0.02), "wedge", (0.16, 0.13, 0.22), (0, 0.03, 0.04),
           color=light, euler=(16, 0, 0), tex="creatures/wolf_belly")
    b.node("crown_tuft_back", "head", (0, 0.15, 0.09), "wedge", (0.20, 0.14, 0.22), (0, 0.03, 0.06),
           color=light, euler=(26, 0, 0), tex="creatures/wolf_fur")

    # 3D glowing ice-blue eyes, dark sockets & fierce furrowed brows on front face (-Z = -0.26)
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"eye_socket_{side}", "head", (0.088 * sx, 0.036, -0.260), "box",
               (0.082, 0.064, 0.018), color=lip_col)
        b.node(f"eye_{side}", "head", (0.088 * sx, 0.036, -0.268), "box",
               (0.056, 0.040, 0.014), color=eye_col)
        b.node(f"eye_glint_{side}", "head", (0.080 * sx, 0.044, -0.274), "box",
               (0.020, 0.018, 0.010), color=eye_hi)
        b.node(f"brow_{side}", "head", (0.092 * sx, 0.082, -0.266), "box",
               (0.114, 0.034, 0.044), color=light, euler=(0, 0, -18 * sx), tex="creatures/wolf_belly")

        # Pointed outer ear + pink inner ear inset
        b.node(f"ear_{side}", "head", (0.112 * sx, 0.145, -0.01), "wedge",
               (0.105, 0.19, 0.090), (0, 0.095, 0), color=light,
               euler=(8, 0, -10 * sx), tex="creatures/wolf_fur")
        b.node(f"ear_inner_{side}", f"ear_{side}", (0, 0.004, -0.040), "wedge",
               (0.062, 0.14, 0.026), (0, 0.072, 0), color=ear_pink)

        # Layered cheek ruffs flaring outward and backward
        b.node(f"cheek_hi_{side}", "head", (0.175 * sx, 0.02, -0.08), "wedge",
               (0.11, 0.15, 0.22), (0.02 * sx, 0, 0.04), color=light,
               euler=(6, 30 * sx, -14 * sx), tex="creatures/wolf_belly")
        b.node(f"cheek_lo_{side}", "head", (0.170 * sx, -0.08, -0.10), "wedge",
               (0.10, 0.12, 0.20), (0.02 * sx, 0, 0.04), color=light,
               euler=(14, 24 * sx, -18 * sx), tex="creatures/wolf_belly")

    # Upper snout, nose bridge, black nose tip, dark snarling lips & upper fangs
    b.node("snout", "head", (0, -0.036, -0.36), "wedge", (0.19, 0.13, 0.22),
           color=light, euler=(0, 180, 0), tex="creatures/wolf_belly")
    b.node("nose_bridge", "head", (0, 0.005, -0.335), "box", (0.088, 0.040, 0.175),
           color=coat, euler=(-14, 0, 0), tex="creatures/wolf_fur")
    b.node("nose", "head", (0, -0.072, -0.466), "box", (0.086, 0.056, 0.050), color=nose_col)
    b.node("lip_upper_front", "head", (0, -0.102, -0.456), "box", (0.150, 0.026, 0.036), color=lip_col)
    b.node("teeth_upper", "head", (0, -0.114, -0.448), "box", (0.086, 0.022, 0.020), color=tooth_col)
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"lip_upper_{side}", "head", (0.084 * sx, -0.098, -0.355), "box",
               (0.028, 0.030, 0.205), color=lip_col)
        b.node(f"fang_upper_{side}", "head", (0.056 * sx, -0.114, -0.432), "pyramid",
               (0.030, 0.068, 0.030), (0, -0.034, 0), color=tooth_col, euler=(180, 0, 0))

    # Open snarling lower jaw with dark lip rim, red tongue, lower fangs & chin beard tuft
    b.node("jaw", "head", (0, -0.118, -0.22), "box", (0.152, 0.048, 0.225), (0, -0.024, -0.112),
           color=light, euler=(-22, 0, 0), tex="creatures/wolf_belly")
    b.node("mouth_inner", "jaw", (0, 0.002, -0.110), "box", (0.130, 0.014, 0.195), color=lip_col)
    b.node("tongue", "jaw", (0, 0.024, -0.135), "box", (0.092, 0.030, 0.180),
           color="#D92E42", euler=(-8, 0, 0))
    b.node("lip_lower_front", "jaw", (0, -0.002, -0.218), "box", (0.146, 0.026, 0.028), color=lip_col)
    b.node("teeth_lower", "jaw", (0, 0.014, -0.208), "box", (0.078, 0.020, 0.018), color=tooth_col)
    b.node("chin_tuft", "jaw", (0, -0.052, -0.185), "wedge", (0.110, 0.070, 0.120),
           color=light, euler=(155, 0, 0), tex="creatures/wolf_belly")
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"fang_lower_{side}", "jaw", (0.048 * sx, 0.012, -0.192), "pyramid",
               (0.026, 0.052, 0.026), (0, 0.026, 0), color=tooth_col)

    # ---- Legs & Chunky Clawed Paws -------------------------------------------------------------
    for side, sx in (("l", -1), ("r", 1)):
        # Front leg
        b.node(f"leg_front_{side}", "body", (0.155 * sx, -0.08, -0.82), "box",
               (0.142, 0.30, 0.156), (0, -0.13, 0), color=coat, tex="creatures/wolf_fur")
        b.node(f"elbow_tuft_{side}", f"leg_front_{side}", (0, -0.22, 0.085), "wedge",
               (0.09, 0.11, 0.09), (0, 0, 0.02), color=light, euler=(160, 0, 0), tex="creatures/wolf_fur")
        b.node(f"paw_front_{side}", f"leg_front_{side}", (0, -0.27, 0), "box",
               (0.118, 0.25, 0.132), (0, -0.125, -0.005), color=mid, tex="creatures/wolf_paw")
        b.node(f"foot_front_{side}", f"paw_front_{side}", (0, -0.208, -0.036), "box",
               (0.148, 0.084, 0.190), color=coat, tex="creatures/wolf_fur")
        for ci, cx in enumerate((-0.048, 0.0, 0.048)):
            b.node(f"claw_front_{side}_{ci}", f"foot_front_{side}", (cx, -0.018, -0.106), "box",
                   (0.026, 0.046, 0.038), color=claw_col)

        # Back leg
        b.node(f"leg_back_{side}", "body", (0.155 * sx, -0.08, -0.04), "box",
               (0.152, 0.30, 0.190), (0, -0.13, 0.01), color=coat, tex="creatures/wolf_fur")
        b.node(f"hock_tuft_{side}", f"leg_back_{side}", (0, -0.22, 0.108), "wedge",
               (0.095, 0.11, 0.09), (0, 0, 0.02), color=light, euler=(160, 0, 0), tex="creatures/wolf_fur")
        b.node(f"paw_back_{side}", f"leg_back_{side}", (0, -0.27, 0.02), "box",
               (0.118, 0.25, 0.132), (0, -0.125, -0.01), color=mid, tex="creatures/wolf_paw")
        b.node(f"foot_back_{side}", f"paw_back_{side}", (0, -0.208, -0.040), "box",
               (0.148, 0.084, 0.190), color=coat, tex="creatures/wolf_fur")
        for ci, cx in enumerate((-0.048, 0.0, 0.048)):
            b.node(f"claw_back_{side}_{ci}", f"foot_back_{side}", (cx, -0.018, -0.106), "box",
                   (0.026, 0.046, 0.038), color=claw_col)

    # ---- Bushy Multi-Layered Tail --------------------------------------------------------------
    b.node("tail", "body", (0, 0.15, 0.04), "box", (0.18, 0.18, 0.44), (0, 0, 0.22),
           color=coat, euler=(10, 0, 0), tex="creatures/wolf_fur")
    b.node("tail_plume_top", "tail", (0, 0.09, 0.20), "wedge", (0.17, 0.13, 0.30), (0, 0, 0),
           color=light, euler=(16, 0, 0), tex="creatures/wolf_belly")
    b.node("tail_plume_bot", "tail", (0, -0.09, 0.22), "wedge", (0.15, 0.12, 0.28), (0, 0, 0),
           color=coat, euler=(164, 0, 0), tex="creatures/wolf_fur")
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"tail_tuft_{side}", "tail", (0.095 * sx, 0.0, 0.22), "wedge", (0.10, 0.17, 0.30),
               (0.02 * sx, 0, 0), color=light, euler=(0, 18 * sx, -12 * sx), tex="creatures/wolf_fur")
    b.node("tail_tip", "tail", (0, 0, 0.44), "box", (0.13, 0.13, 0.16), (0, 0, 0.06),
           color=light, tex="creatures/wolf_belly")
    b.node("tail_tip_point", "tail_tip", (0, 0.0, 0.14), "pyramid", (0.15, 0.22, 0.15), (0, 0.11, 0),
           color=light, euler=(90, 0, 0), tex="creatures/wolf_belly")

    b.socket("head", "head", (0, 0.14, -0.10))
    b.socket("neck", "neck", (0, 0.10, -0.06))
    b.sets["upper_body"] = b.descendants("neck")
    b.sets["lower_body"] = (
        b.descendants("leg_front_l") + b.descendants("leg_front_r") +
        b.descendants("leg_back_l") + b.descendants("leg_back_r")
    )
    return b


# ---- gear parts ---------------------------------------------------------------------------------

def part(nodes, material="#A0A4AA", accent="#C8A050"):
    b = Builder()
    b.slots = {"material": material, "accent": accent}
    b.node("root")
    for n in nodes:
        n = dict(n)
        name = n.pop("name")
        b.node(name, n.pop("parent", "root"), **n)
    return b


def m(name, pos, prim, size, offset=(0, 0, 0), slot="material", **kw):
    return dict(name=name, pos=pos, prim=prim, size=size, offset=offset, slot=slot, **kw)


def gear_parts():
    p = {}
    p["blade"] = part([m("blade", (0, 0.11, 0), "box", (0.03, 0.62, 0.11), (0, 0.31, 0), tex="gear/metal_blade"),
                       m("tip", (0, 0.73, 0), "box", (0.03, 0.078, 0.078), euler=(45, 0, 0), tex="gear/metal_blade"),
                       m("fuller", (0, 0.14, 0), "box", (0.034, 0.48, 0.02), (0, 0.24, 0), slot="accent", tex="gear/metal_guard")])
    # Stage 14: a stand-in for the Rogue's dagger until the art agent's model replaces it.
    p["dagger_blade"] = part([m("blade", (0, 0.1, 0), "box", (0.025, 0.24, 0.08), (0, 0.12, 0), tex="gear/metal_blade"),
                              m("tip", (0, 0.34, 0), "box", (0.025, 0.057, 0.057), euler=(45, 0, 0), tex="gear/metal_blade")])
    p["warden_blade"] = part([m("blade", (0, 0.13, 0), "box", (0.05, 0.8, 0.16), (0, 0.4, 0), tex="gear/warden_blade"),
                              m("tip", (0, 0.93, 0), "box", (0.05, 0.113, 0.113), euler=(45, 0, 0), tex="gear/warden_blade"),
                              m("fuller", (0, 0.18, 0), "box", (0.054, 0.62, 0.03), (0, 0.31, 0), slot="accent", tex="gear/gem_facet")])
    p["hilt"] = part([m("grip", (0, 0, 0), "cylinder", (0.05, 0.22, 0.05), segments=8, tex="gear/leather_grip"),
                      m("pommel", (0, -0.12, 0), "sphere", (0.07, 0.07, 0.07), segments=8, tex="gear/metal_guard")])
    p["guard"] = part([m("guard", (0, 0.12, 0), "box", (0.06, 0.05, 0.26), tex="gear/metal_guard"),
                       m("end_f", (0, 0.12, -0.14), "box", (0.07, 0.07, 0.04), tex="gear/metal_guard"),
                       m("end_b", (0, 0.12, 0.14), "box", (0.07, 0.07, 0.04), tex="gear/metal_guard")])
    p["haft"] = part([m("haft", (0, 0.3, 0), "cylinder", (0.05, 0.78, 0.05), segments=8, tex="gear/wood_grain"),
                      m("cap", (0, -0.09, 0), "cylinder", (0.06, 0.04, 0.06), segments=8, slot="accent", tex="gear/metal_guard")])
    # Axe: two wedges make a head that is tall at the edge (-Z) and narrows to the haft.
    p["axe_head"] = part([m("socket_block", (0, 0.6, 0), "box", (0.07, 0.12, 0.08), tex="gear/metal_guard"),
                          m("head_top", (0, 0.6, -0.12), "wedge", (0.045, 0.12, 0.2), (0, 0.06, 0), tex="gear/metal_blade"),
                          m("head_bottom", (0, 0.6, -0.12), "wedge", (0.045, 0.12, 0.2), (0, 0.06, 0), euler=(0, 0, 180), tex="gear/metal_blade")])
    p["pick_head"] = part([m("core", (0, 0.66, 0), "box", (0.07, 0.07, 0.16), tex="gear/metal_guard"),
                           m("spike_f", (0, 0.66, -0.08), "wedge", (0.05, 0.06, 0.18), (0, 0, 0.09), euler=(0, 180, 0), tex="gear/metal_blade"),
                           m("spike_b", (0, 0.66, 0.08), "wedge", (0.05, 0.06, 0.18), (0, 0, 0.09), tex="gear/metal_blade")])
    p["staff_shaft"] = part([m("shaft", (0, 0.3, 0), "cylinder", (0.06, 1.5, 0.06), segments=8, tex="gear/wood_grain"),
                             m("wrap", (0, 0.0, 0), "cylinder", (0.07, 0.2, 0.07), segments=8, slot="accent", tex="gear/leather_grip"),
                             m("crook", (0, 1.04, 0), "cylinder", (0.08, 0.06, 0.08), segments=8, tex="gear/metal_guard")])
    p["focus_gem"] = part([m("gem", (0, 1.12, 0), "sphere", (0.16, 0.16, 0.16), slot="accent", segments=10, tex="gear/gem_facet"),
                           m("cradle", (0, 1.04, 0), "cylinder", (0.12, 0.03, 0.12), segments=10, tex="gear/metal_guard")])
    # Bow: a grip and two limbs bent back toward the string (+Z).
    p["bow_limbs"] = part([m("grip", (0, 0.1, 0), "box", (0.05, 0.16, 0.08), tex="gear/leather_grip"),
                           m("limb_top", (0, 0.18, 0), "box", (0.04, 0.44, 0.06), (0, 0.22, 0), euler=(9, 0, 0), tex="gear/wood_grain"),
                           m("limb_bottom", (0, 0.02, 0), "box", (0.04, 0.44, 0.06), (0, -0.22, 0), euler=(-9, 0, 0), tex="gear/wood_grain")])
    p["bowstring"] = part([m("string", (0, 0.1, 0.07), "box", (0.015, 0.9, 0.015), slot="fixed", color="#E8E0C8")])
    p["shield_face"] = part([m("face", (-0.04, 0.1, 0), "box", (0.05, 0.56, 0.46), tex="gear/shield_face"),
                             m("boss", (-0.07, 0.1, 0), "sphere", (0.06, 0.12, 0.12), slot="accent", segments=10, tex="gear/metal_guard")])
    p["rim"] = part([m("top", (-0.07, 0.395, 0), "box", (0.02, 0.03, 0.52), tex="gear/armor_plate"),
                     m("bottom", (-0.07, -0.195, 0), "box", (0.02, 0.03, 0.52), tex="gear/armor_plate"),
                     m("front", (-0.07, 0.1, -0.245), "box", (0.02, 0.56, 0.03), tex="gear/armor_plate"),
                     m("back", (-0.07, 0.1, 0.245), "box", (0.02, 0.56, 0.03), tex="gear/armor_plate")])
    helm_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                "gear/armor_plate", "gear/armor_helm_front")
    p["helm_shell"] = part([m("dome", (0, 0.13, 0), "box", (0.42, 0.2, 0.42), tex=helm_tex),
                            m("crown", (0, 0.24, 0), "box", (0.3, 0.06, 0.3), tex="gear/armor_plate"),
                            m("neck_guard", (0, -0.02, 0.2), "box", (0.42, 0.2, 0.06), tex="gear/armor_plate"),
                            m("cheek_l", (-0.2, 0.0, -0.06), "box", (0.04, 0.18, 0.22), tex="gear/armor_plate"),
                            m("cheek_r", (0.2, 0.0, -0.06), "box", (0.04, 0.18, 0.22), tex="gear/armor_plate"),
                            m("nasal", (0, 0.02, -0.22), "box", (0.05, 0.16, 0.03), slot="accent", tex="gear/metal_guard")])
    chest_tex = ("gear/armor_plate", "gear/armor_plate", "gear/armor_plate", "gear/armor_plate",
                 "gear/armor_chest_back", "gear/armor_chest_front")
    p["chest_plate"] = part([m("plate", (0, 0.05, 0), "box", (0.58, 0.5, 0.36), tex=chest_tex),
                             m("fauld", (0, -0.24, 0), "box", (0.54, 0.12, 0.34), tex="gear/armor_plate"),
                             m("pauldron_l", (-0.36, 0.32, 0), "box", (0.2, 0.1, 0.32), tex="gear/armor_plate"),
                             m("pauldron_r", (0.36, 0.32, 0), "box", (0.2, 0.1, 0.32), tex="gear/armor_plate"),
                             m("trim", (0, 0.31, 0), "box", (0.6, 0.04, 0.38), slot="accent", tex="gear/metal_guard")])
    p["leg_guards"] = part([m("belt", (0, 0.24, 0), "box", (0.52, 0.06, 0.32), slot="accent", tex="gear/leather_grip"),
                            m("guard_l", (-0.13, 0, 0), "box", (0.22, 0.42, 0.24), tex="gear/armor_plate"),
                            m("guard_r", (0.13, 0, 0), "box", (0.22, 0.42, 0.24), tex="gear/armor_plate")])
    p["boot_soles"] = part([m("boot_l", (-0.13, 0, -0.04), "box", (0.21, 0.16, 0.32), tex="gear/armor_plate"),
                            m("boot_r", (0.13, 0, -0.04), "box", (0.21, 0.16, 0.32), tex="gear/armor_plate"),
                            m("cuff_l", (-0.13, 0.1, 0), "box", (0.22, 0.05, 0.22), slot="accent", tex="gear/metal_guard"),
                            m("cuff_r", (0.13, 0.1, 0), "box", (0.22, 0.05, 0.22), slot="accent", tex="gear/metal_guard")])
    # Hide wrap (Stage 8 worked example): a leather-wound grip; `material` takes the hide's colour.
    p["hide_wrap"] = part([m("grip", (0, 0, 0), "cylinder", (0.06, 0.24, 0.06), segments=8, tex="gear/leather_grip"),
                           m("wrap_low", (0, -0.07, 0), "cylinder", (0.075, 0.035, 0.075), segments=8, tex="gear/leather_grip"),
                           m("wrap_mid", (0, 0.0, 0), "cylinder", (0.075, 0.035, 0.075), segments=8, tex="gear/leather_grip"),
                           m("wrap_high", (0, 0.07, 0), "cylinder", (0.075, 0.035, 0.075), segments=8, tex="gear/leather_grip"),
                           m("thong", (0, -0.14, 0.02), "box", (0.02, 0.08, 0.02), euler=(-20, 0, 0), slot="accent", tex="gear/leather_grip")],
                          material="#8A6A48", accent="#5A4030")
    p["band"] = part([m("band", (0, 0, 0), "cylinder", (0.07, 0.04, 0.07), segments=10, tex="gear/metal_chain")])
    p["gem_setting"] = part([m("gem", (0, 0.045, 0), "sphere", (0.05, 0.05, 0.05), slot="accent", segments=8, tex="gear/gem_facet")])
    p["chain"] = part([m("side_l", (-0.16, 0.1, 0.18), "box", (0.02, 0.02, 0.36), tex="gear/metal_chain"),
                       m("side_r", (0.16, 0.1, 0.18), "box", (0.02, 0.02, 0.36), tex="gear/metal_chain"),
                       m("back", (0, 0.1, 0.35), "box", (0.34, 0.02, 0.02), tex="gear/metal_chain"),
                       m("front_l", (-0.08, 0.05, 0.0), "box", (0.18, 0.02, 0.02), euler=(0, 0, -32), tex="gear/metal_chain"),
                       m("front_r", (0.08, 0.05, 0.0), "box", (0.18, 0.02, 0.02), euler=(0, 0, 32), tex="gear/metal_chain")])
    p["pendant"] = part([m("pendant", (0, 0, 0), "box", (0.09, 0.12, 0.03), tex="gear/metal_guard"),
                         m("stone", (0, -0.005, -0.02), "sphere", (0.05, 0.05, 0.03), slot="accent", segments=8, tex="gear/gem_facet")])
    return p


# ---- ranch animals (docs/TOWNS.md "Ranches") ---------------------------------------------------
# Four-legged like the wolf and with its node names (body, neck, head, jaw, ear_*, leg_*/paw_*,
# tail, tail_tip), so they play the wolf's walk, run and idle: clips are relative to the rest pose.

def quadruped(b, *, hip_y, hip_z, body, coat, legs, leg_x, front_z, back_z, leg_w, upper, lower, hoof):
    """Body, belly-less trunk and four two-part legs that reach the ground. `body` = (w, h, length)."""
    w, h, length = body
    b.node("root")
    b.node("body", "root", (0, hip_y, hip_z), "box", (w, h, length), (0, 0, -length * 0.45), color=coat)
    top = -h * 0.3  # legs leave the lower part of the trunk
    leg_y = hip_y + top
    for side, sx in (("l", -1), ("r", 1)):
        for part, z in (("front", front_z), ("back", back_z)):
            b.node(f"leg_{part}_{side}", "body", (leg_x * sx, top, z), "box", (leg_w, upper + 0.02, leg_w * 1.08), (0, -upper / 2, 0), color=legs)
            # The lower leg reaches the ground: leg_y - upper - lower = 0.
            low = leg_y - upper
            b.node(f"paw_{part}_{side}", f"leg_{part}_{side}", (0, -upper, 0), "box", (leg_w * 0.9, low, leg_w), (0, -low / 2, 0), color=legs)
            b.node(f"hoof_{part}_{side}", f"paw_{part}_{side}", (0, -low + 0.04, 0), "box", (leg_w * 0.95, 0.08, leg_w * 1.05), color=hoof)


def cow():
    white, black, pink, horn, hoof = "#F2EEE6", "#2B2B2E", "#E2A6A0", "#E6DCC0", "#3A3028"
    b = Builder()
    quadruped(b, hip_y=1.0, hip_z=0.7, body=(0.8, 0.72, 1.55), coat=white, legs=white, leg_x=0.26,
              front_z=-1.28, back_z=-0.12, leg_w=0.2, upper=0.42, lower=0.4, hoof=hoof)
    b.set_tex(b.find("body"), "creatures/cow_hide")
    for p in ("leg_front", "paw_front", "leg_back", "paw_back"):
        for s in ("l", "r"):
            b.set_tex(b.find(f"{p}_{s}"), "creatures/cow_hide")
    for p in ("hoof_front", "hoof_back"):
        for s in ("l", "r"):
            b.set_tex(b.find(f"{p}_{s}"), "creatures/cow_hoof")
    b.node("udder", "body", (0, -0.4, -0.2), "box", (0.3, 0.12, 0.3), color=pink, tex="creatures/cow_hide")
    b.node("neck", "body", (0, 0.12, -1.3), "box", (0.42, 0.46, 0.34), (0, 0.04, -0.1), color=white, tex="creatures/cow_hide")
    b.node("head", "neck", (0, 0.12, -0.26), "box", (0.4, 0.42, 0.44), (0, 0, -0.18), color="#FFFFFF",
           tex=("creatures/cow_hide", "creatures/cow_hide", "creatures/cow_hide", "creatures/cow_hide", "creatures/cow_hide", "creatures/cow_head_front"))
    b.node("snout", "head", (0, -0.1, -0.44), "box", (0.34, 0.2, 0.14), color="#FFFFFF", tex="creatures/cow_snout")
    b.node("jaw", "head", (0, -0.2, -0.28), "box", (0.3, 0.06, 0.24), (0, -0.02, -0.08), color=white, tex="creatures/cow_hide")
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"ear_{side}", "head", (0.24 * sx, 0.1, -0.08), "box", (0.14, 0.07, 0.1), (0.05 * sx, 0, 0), color=white, tex="creatures/cow_hide")
        b.node(f"horn_{side}", "head", (0.15 * sx, 0.23, -0.1), "box", (0.06, 0.12, 0.06), (0.02 * sx, 0.05, 0), color="#FFFFFF", euler=(0, 0, -25 * sx), tex="creatures/cow_horn")
    b.node("tail", "body", (0, 0.3, 0.05), "box", (0.06, 0.06, 0.55), (0, 0, 0.26), color=white, euler=(70, 0, 0), tex="creatures/cow_hide")
    b.node("tail_tip", "tail", (0, 0, 0.55), "box", (0.11, 0.11, 0.14), color=black, tex="creatures/horse_mane")
    b.socket("head", "head", (0, 0.21, -0.18))
    b.sets["upper_body"] = ["neck", "head", "snout", "jaw", "ear_l", "ear_r", "horn_l", "horn_r"]
    b.sets["lower_body"] = [f"{p}_{s}" for p in ("leg_front", "paw_front", "hoof_front", "leg_back", "paw_back", "hoof_back") for s in ("l", "r")]
    return b


def sheep():
    wool, wool_dark, face, hoof = "#ECE5D3", "#D8D0BC", "#3A332E", "#2A2420"
    b = Builder()
    quadruped(b, hip_y=0.66, hip_z=0.45, body=(0.62, 0.56, 0.95), coat=wool, legs=face, leg_x=0.18,
              front_z=-0.76, back_z=-0.08, leg_w=0.1, upper=0.26, lower=0.24, hoof=hoof)
    b.set_tex(b.find("body"), "creatures/sheep_wool")
    for p in ("leg_front", "paw_front", "leg_back", "paw_back"):
        for s in ("l", "r"):
            b.set_tex(b.find(f"{p}_{s}"), "creatures/cow_hide")
    for p in ("hoof_front", "hoof_back"):
        for s in ("l", "r"):
            b.set_tex(b.find(f"{p}_{s}"), "creatures/cow_hoof")
    # Fleece tufts on the back.
    b.node("fleece_a", "body", (0, 0.3, -0.2), "box", (0.5, 0.1, 0.36), color=wool_dark, tex="creatures/sheep_wool")
    b.node("fleece_b", "body", (0, 0.3, -0.62), "box", (0.46, 0.1, 0.3), color=wool_dark, tex="creatures/sheep_wool")
    b.node("neck", "body", (0, 0.1, -0.86), "box", (0.3, 0.3, 0.24), (0, 0.06, -0.04), color=wool, tex="creatures/sheep_wool")
    b.node("head", "neck", (0, 0.2, -0.16), "box", (0.24, 0.28, 0.32), (0, 0, -0.12), color="#FFFFFF",
           tex=("creatures/sheep_head_side", "creatures/sheep_head_side", "creatures/sheep_wool", "creatures/cow_hide", "creatures/sheep_wool", "creatures/sheep_head_front"))
    b.node("poll", "head", (0, 0.16, -0.04), "box", (0.28, 0.1, 0.22), color=wool, tex="creatures/sheep_wool")
    b.node("jaw", "head", (0, -0.12, -0.2), "box", (0.16, 0.05, 0.16), (0, -0.02, -0.04), color=face, tex="creatures/cow_hide")
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"ear_{side}", "head", (0.15 * sx, 0.06, -0.04), "box", (0.14, 0.05, 0.08), (0.06 * sx, 0, 0), color=face, euler=(0, 0, 20 * sx), tex="creatures/cow_hide")
    b.node("tail", "body", (0, 0.12, 0.04), "box", (0.12, 0.12, 0.16), (0, 0, 0.06), color=wool, euler=(50, 0, 0), tex="creatures/sheep_wool")
    b.node("tail_tip", "tail", (0, 0, 0.14), "box", (0.1, 0.1, 0.06), color=wool_dark, tex="creatures/sheep_wool")
    b.socket("head", "head", (0, 0.14, -0.12))
    b.sets["upper_body"] = ["neck", "head", "poll", "jaw", "ear_l", "ear_r"]
    b.sets["lower_body"] = [f"{p}_{s}" for p in ("leg_front", "paw_front", "hoof_front", "leg_back", "paw_back", "hoof_back") for s in ("l", "r")]
    return b


def horse():
    coat, mane, muzzle, hoof = "#7A4E2C", "#2E1E14", "#4A3020", "#2A2420"
    b = Builder()
    quadruped(b, hip_y=1.32, hip_z=0.75, body=(0.62, 0.66, 1.65), coat=coat, legs=coat, leg_x=0.2,
              front_z=-1.36, back_z=-0.1, leg_w=0.16, upper=0.55, lower=0.55, hoof=hoof)
    b.set_tex(b.find("body"), "creatures/horse_coat")
    for p in ("leg_front", "paw_front", "leg_back", "paw_back"):
        for s in ("l", "r"):
            b.set_tex(b.find(f"{p}_{s}"), "creatures/horse_coat")
    for p in ("hoof_front", "hoof_back"):
        for s in ("l", "r"):
            b.set_tex(b.find(f"{p}_{s}"), "creatures/horse_hoof")
    # The neck rises forward (-X tips +Y towards -Z); the head is turned back level.
    b.node("neck", "body", (0, 0.18, -1.42), "box", (0.3, 0.82, 0.38), (0, 0.36, -0.02), color=coat, euler=(-32, 0, 0), tex="creatures/horse_coat")
    b.node("mane", "neck", (0, 0.42, 0.21), "box", (0.1, 0.78, 0.08), color=mane, tex="creatures/horse_mane")
    b.node("head", "neck", (0, 0.76, -0.04), "box", (0.26, 0.3, 0.62), (0, 0, -0.22), color="#FFFFFF", euler=(-18, 0, 0),
           tex=("creatures/horse_head_side", "creatures/horse_head_side", "creatures/horse_head_top", "creatures/horse_coat", "creatures/horse_coat", "creatures/horse_head_top"))
    b.node("snout", "head", (0, -0.03, -0.53), "box", (0.24, 0.24, 0.1), color=muzzle, tex="creatures/horse_snout")
    b.node("jaw", "head", (0, -0.15, -0.3), "box", (0.2, 0.06, 0.4), (0, -0.02, -0.1), color=coat, tex="creatures/horse_coat")
    for side, sx in (("l", -1), ("r", 1)):
        b.node(f"ear_{side}", "head", (0.09 * sx, 0.18, 0.02), "box", (0.06, 0.14, 0.05), (0, 0.06, 0), color=coat, tex="creatures/horse_coat")
    b.node("tail", "body", (0, 0.24, 0.05), "box", (0.14, 0.12, 0.8), (0, 0, 0.38), color=mane, euler=(62, 0, 0), tex="creatures/horse_mane")
    b.node("tail_tip", "tail", (0, 0, 0.78), "box", (0.12, 0.1, 0.12), color=mane, tex="creatures/horse_mane")
    b.socket("head", "head", (0, 0.15, -0.22))
    b.socket("saddle", "body", (0, 0.33, -0.7))
    b.sets["upper_body"] = ["neck", "mane", "head", "snout", "jaw", "ear_l", "ear_r"]
    b.sets["lower_body"] = [f"{p}_{s}" for p in ("leg_front", "paw_front", "hoof_front", "leg_back", "paw_back", "hoof_back") for s in ("l", "r")]
    return b


# ---- model blocks (docs/ENGINEERING_GUIDE.md 5.1, "Model blocks") ------------------------------
# Origin at the middle of the cell's floor, +Y up, facing -Z; a connect model reaches from the
# middle toward -Z (the game turns it to each joined side).

def fence_post():
    b = Builder()
    b.slots = {"primary": "#8A6A44"}
    b.node("root")
    b.node("post", "root", (0, 0, 0), "box", (0.24, 1.0, 0.24), (0, 0.5, 0), color="#8A6A44", tex="gear/wood_grain")
    b.node("cap", "post", (0, 1.0, 0), "box", (0.3, 0.06, 0.3), (0, 0.03, 0), color="#6E5234", tex="gear/wood_grain")
    return b


def fence_rail():
    b = Builder()
    b.slots = {"primary": "#9A7A50"}
    b.node("root")
    for i, y in enumerate((0.38, 0.76)):
        b.node(f"rail{i}", "root", (0, y, 0), "box", (0.09, 0.14, 0.5), (0, 0, -0.25), color="#9A7A50", tex="gear/wood_grain")
    return b


def gate(open_):
    """A plank gate across the cell (west to east). Open, it has swung on its west hinge to lie
    along the west side, pointing north (-Z)."""
    b = Builder()
    b.slots = {"primary": "#9A7A50"}
    b.node("root")
    b.node("hinge", "root", (-0.46, 0, 0), euler=(0, 90, 0) if open_ else None)
    wood, dark = "#9A7A50", "#6E5234"
    for i, y in enumerate((0.3, 0.82)):
        b.node(f"bar{i}", "hinge", (0.46, y, 0), "box", (0.9, 0.12, 0.08), color=dark, tex="gear/wood_grain")
    for i, x in enumerate((0.06, 0.32, 0.6, 0.86)):
        b.node(f"slat{i}", "hinge", (x, 0.58, 0), "box", (0.1, 0.8, 0.06), color=wood, tex="gear/wood_grain")
    b.node("brace", "hinge", (0.46, 0.56, 0.05), "box", (0.08, 0.72, 0.04), color=dark, euler=(0, 0, 56), tex="gear/wood_grain")
    return b


def window_block(frame_col, bar_col, pane_col, tex, v_bars=(0.0,), h_bars=(0.5,)):
    """A 1x1m window across the cell (west to east) with outer frame, opaque bars, and a thin
    transparent glass pane."""
    b = Builder()
    b.slots = {"primary": frame_col}
    b.node("root")
    # Outer frame (0.14m deep)
    b.node("sill", "root", (0, 0.04, 0), "box", (1.0, 0.08, 0.14), color=frame_col, tex=tex)
    b.node("lintel", "root", (0, 0.96, 0), "box", (1.0, 0.08, 0.14), color=frame_col, tex=tex)
    b.node("jamb_l", "root", (-0.46, 0.5, 0), "box", (0.08, 0.84, 0.14), color=frame_col, tex=tex)
    b.node("jamb_r", "root", (0.46, 0.5, 0), "box", (0.08, 0.84, 0.14), color=frame_col, tex=tex)
    # Bars (0.08m deep, proud of the glass)
    for i, x in enumerate(v_bars):
        b.node(f"bar_v{i}", "root", (x, 0.5, 0), "box", (0.055, 0.84, 0.08), color=bar_col, tex=tex)
    for i, y in enumerate(h_bars):
        b.node(f"bar_h{i}", "root", (0, y, 0), "box", (0.84, 0.055, 0.08), color=bar_col, tex=tex)
    # Transparent glass pane (0.03m deep)
    b.node("pane", "root", (0, 0.5, 0), "box", (0.84, 0.84, 0.03), color=pane_col)
    return b


def all_models():
    models = {
        "humanoid": player(),
        "bandit": bandit(),
        "bandit_archer": bandit(archer=True),
        "brute": brute(),
        "skeleton": skeleton(),
        "skeleton_archer": skeleton("#C0B898", face="creatures/skull_archer_front"),
        "bone_mage": bone_mage(),
        "grave_acolyte": grave_acolyte(),
        "bone_warden": bone_warden(),
        "trader_npc": trader(face="npcs/mustache_face", torso="npcs/quilted_vest"),
        "keeper_npc": keeper(face="npcs/elder_face", torso="player/healer_tunic_front"),
        # Town NPCs (docs/TOWNS.md): vendors, craft trainers, priests, guildmasters, guards, farmers.
        "merchant_npc": trader(primary="#3C78B4", accent="#2A3A5A", hat="#2A3A5A", face="npcs/glasses_face", torso="npcs/quilted_vest"),
        "smith_npc": trader(primary="#5A5A60", accent="#3A2A1A", apron="#4E3824", hat=None, pack=None, face="npcs/bearded_face", torso="player/gambeson_front"),
        "carpenter_npc": trader(primary="#6B8E23", accent="#5A3A22", apron="#C8B088", pack=None, face="npcs/mustache_face", torso="player/ranger_tunic_front"),
        "farmer_npc": trader(primary="#B08850", accent="#5A4A2A", apron="#8A7A50", hat="#D8C060", pack=None, face="npcs/friendly_face", torso="npcs/overalls"),
        "enchanter_npc": keeper(primary="#5B2A86", accent="#C8A0E8", face="npcs/elder_face", torso="player/mage_tunic_front"),
        "priest_npc": keeper(primary="#F0F0F0", accent="#D4AF37", face="npcs/elder_face", torso="player/healer_tunic_front"),
        "guildmaster_npc": keeper(primary="#8A2020", accent="#D4AF37", face="npcs/veteran_face", torso="npcs/guild_robe_front"),
        "town_guard": town_guard(),
        "villager": villager("#E0B48C", "#8A5A3A", "#4A4A3A", hair="#5A3A22", face="npcs/friendly_face", torso="player/tunic_front"),
        "villager_b": villager("#C68E62", "#6A8A5A", "#5A4A3A", hair="#2A1A12", skirt="#5A6A4A", face="npcs/mustache_face", torso="npcs/quilted_vest"),
        "villager_c": villager("#F0C8A0", "#A04A4A", "#3A3A4A", hair="#C89A50", scarf="#E8D8B0", face="npcs/freckles_face", torso="player/healer_tunic_front"),
        "villager_d": villager("#8A5A3A", "#4A6A9A", "#3A3A3A", hair="#1A1410", skirt="#3A4A6A", face="npcs/glasses_face", torso="npcs/quilted_vest"),
        "farmhand": farmhand(),
        "training_dummy": dummy("#B08A5A", "plain"),
        "armored_dummy": dummy("#7C7F86", "armored"),
        "warded_dummy": dummy("#6B5BB0", "warded"),
        "sparring_dummy": dummy("#A8553A", "sparring"),
        "wolf": wolf(),
        # Ranch animals (docs/TOWNS.md): the wolf's node names, so the wolf's clips play on them.
        "cow": cow(),
        "sheep": sheep(),
        "horse": horse(),
    }
    models["props/fence_post"] = fence_post()
    models["props/fence_rail"] = fence_rail()
    models["props/gate"] = gate(False)
    models["props/gate_open"] = gate(True)
    models["props/window_wood"] = window_block("#9A7A50", "#7D603C", "#B4E2F45C", "gear/wood_grain", v_bars=(0.0,), h_bars=(0.5,))
    models["props/window_dark"] = window_block("#6B4A2C", "#4E341E", "#D6E8B85C", "gear/wood_grain", v_bars=(-0.16, 0.16), h_bars=(0.5,))
    models["props/window_iron"] = window_block("#5A5E66", "#42464E", "#9CC8DC64", "gear/armor_plate", v_bars=(-0.22, 0.0, 0.22), h_bars=(0.5,))
    for pid, b in gear_parts().items():
        models["parts/" + pid] = b
    return models


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(WORKSPACE, "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    only = set(filter(None, args.only.split(",")))
    failures = 0
    for mid, b in all_models().items():
        if only and mid not in only:
            continue
        js = os.path.join(OUT_JSON, mid + ".json")
        out = os.path.join(ASSETS, "models", mid + ".bqmodel")
        os.makedirs(os.path.dirname(js), exist_ok=True)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(js, "w", encoding="utf-8", newline="\n") as f:
            json.dump(b.json(), f, indent=2)
        r = subprocess.run([args.editor, "--import", js, "--out", out], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode != 0:
            sys.stderr.write(r.stderr)
            failures += 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
