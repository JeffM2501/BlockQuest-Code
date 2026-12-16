"""Build starter decorative prop models for BlockQuest stamps (tables, chairs, torches, chests, etc.).

Generates `.bqmodel` files under `assets/models/props/` with named VFX sockets (`flame`, `shimmer`,
`top`) so stamps can attach particle systems and lights cleanly.

Usage:
  python code/scripts/make_stamp_props.py [--editor PATH]
"""

import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from make_modular_humanoids import ASSETS, Builder, OUT_JSON_DIR


def build_table_wood():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#58606A", "material": "#7A5438"})
    b.node("root")
    b.node("top", "root", (0, 0.78, 0), "box", (1.48, 0.08, 0.88), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_wood")
    b.node("apron_f", "root", (0, 0.70, -0.36), "box", (1.30, 0.09, 0.05), (0, 0, 0), color="#E6D8C8", tex="modular/gobo_wood")
    b.node("apron_b", "root", (0, 0.70, 0.36), "box", (1.30, 0.09, 0.05), (0, 0, 0), color="#E6D8C8", tex="modular/gobo_wood")
    for sx in (-1, 1):
        for sz in (-1, 1):
            b.node(f"leg_{sx}_{sz}", "root", (sx * 0.62, 0.37, sz * 0.34), "box", (0.10, 0.74, 0.10), (0, 0, 0),
                   color="#D6C6B4", tex="modular/gobo_wood")
    b.socket("top", "root", (0, 0.82, 0))
    return b


def build_chair_wood():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#58606A", "material": "#7A5438"})
    b.node("root")
    b.node("seat", "root", (0, 0.46, 0), "box", (0.48, 0.06, 0.48), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_wood")
    for sx in (-1, 1):
        for sz in (-1, 1):
            b.node(f"leg_{sx}_{sz}", "root", (sx * 0.19, 0.22, sz * 0.19), "box", (0.07, 0.44, 0.07), (0, 0, 0),
                   color="#D6C6B4", tex="modular/gobo_wood")
        b.node(f"post_{sx}", "root", (sx * 0.19, 0.70, 0.20), "box", (0.07, 0.46, 0.07), (0, 0, 0),
               color="#E0D0BE", tex="modular/gobo_wood")
    b.node("back_top", "root", (0, 0.86, 0.20), "box", (0.46, 0.10, 0.06), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_wood")
    b.node("back_mid", "root", (0, 0.68, 0.20), "box", (0.42, 0.08, 0.05), (0, 0, 0), color="#EFE4D6", tex="modular/gobo_wood")
    return b


def build_stool_wood():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#58606A", "material": "#7A5438"})
    b.node("root")
    b.node("seat", "root", (0, 0.48, 0), "cylinder", (0.42, 0.07, 0.42), (0, 0, 0), color="#FFFFFF", segments=10, tex="modular/gobo_wood")
    for sx in (-1, 1):
        for sz in (-1, 1):
            b.node(f"leg_{sx}_{sz}", "root", (sx * 0.12, 0.23, sz * 0.12), "box", (0.06, 0.46, 0.06), (0, 0, 0),
                   color="#D6C6B4", euler=(sz * 6, 0, -sx * 6), tex="modular/gobo_wood")
    return b


def build_bench_wood():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#58606A", "material": "#7A5438"})
    b.node("root")
    b.node("plank", "root", (0, 0.46, 0), "box", (1.40, 0.07, 0.40), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_wood")
    for sx in (-1, 1):
        b.node(f"support_{sx}", "root", (sx * 0.54, 0.22, 0), "box", (0.09, 0.44, 0.34), (0, 0, 0), color="#D6C6B4", tex="modular/gobo_wood")
    b.node("stretcher", "root", (0, 0.18, 0), "box", (1.06, 0.06, 0.06), (0, 0, 0), color="#C8B6A4", tex="modular/gobo_wood")
    return b


def build_chest_wood():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#DCA032", "material": "#58606A"})
    b.node("root")
    b.node("base", "root", (0, 0.22, 0), "box", (0.82, 0.44, 0.54), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_wood")
    b.node("lid", "root", (0, 0.51, 0), "box", (0.84, 0.16, 0.56), (0, 0, 0), color="#EFE4D6", tex="modular/gobo_wood")
    b.node("lid_ridge", "root", (0, 0.61, 0), "box", (0.80, 0.06, 0.42), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_wood")
    for sx in (-1, 1):
        b.node(f"band_{sx}", "root", (sx * 0.34, 0.32, 0), "box", (0.07, 0.62, 0.58), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_iron")
    b.node("lock_plate", "root", (0, 0.42, -0.285), "box", (0.12, 0.14, 0.04), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_gold")
    b.socket("shimmer", "root", (0, 0.68, 0))
    return b


def build_wall_torch():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#FF9A1E", "material": "#58606A"})
    b.node("root")
    b.node("bracket", "root", (0, 0.12, 0.04), "box", (0.10, 0.26, 0.06), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_iron")
    b.node("ring", "root", (0, 0.16, -0.04), "box", (0.12, 0.06, 0.14), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_iron")
    b.node("stick", "root", (0, 0.26, -0.10), "box", (0.07, 0.46, 0.07), (0, 0, 0), color="#FFFFFF", euler=(-24, 0, 0), tex="modular/gobo_wood")
    b.node("head", "root", (0, 0.48, -0.20), "box", (0.11, 0.12, 0.11), (0, 0, 0), color="#FFFFFF", euler=(-24, 0, 0), tex="modular/gobo_flame")
    b.socket("flame", "root", (0, 0.56, -0.23))
    return b


def build_brazier():
    b = Builder({"skin": "#C8A078", "primary": "#58606A", "accent": "#FF9A1E", "material": "#58606A"})
    b.node("root")
    for i, ang in enumerate((0, 120, 240)):
        b.node(f"leg_{i}", "root", (0, 0.26, 0), "box", (0.08, 0.54, 0.08), (0.18, 0, 0), color="#FFFFFF", euler=(0, ang, -16), tex="modular/gobo_iron")
    b.node("bowl", "root", (0, 0.56, 0), "cylinder", (0.64, 0.22, 0.64), (0, 0, 0), color="#FFFFFF", segments=10, tex="modular/gobo_iron")
    b.node("coals", "root", (0, 0.66, 0), "cylinder", (0.52, 0.08, 0.52), (0, 0, 0), color="#FFFFFF", segments=10, tex="modular/gobo_flame")
    b.socket("flame", "root", (0, 0.72, 0))
    return b


def build_candle_cluster():
    b = Builder({"skin": "#F5ECD8", "primary": "#F5ECD8", "accent": "#DCA032", "material": "#DCA032"})
    b.node("root")
    b.node("saucer", "root", (0, 0.02, 0), "cylinder", (0.24, 0.04, 0.24), (0, 0, 0), color="#FFFFFF", segments=10, tex="modular/gobo_gold")
    b.node("candle_tall", "root", (-0.02, 0.14, 0.0), "cylinder", (0.07, 0.22, 0.07), (0, 0, 0), color="#F5ECD8", segments=8)
    b.node("candle_mid", "root", (0.05, 0.10, -0.04), "cylinder", (0.06, 0.15, 0.06), (0, 0, 0), color="#EFE4CC", segments=8)
    b.node("candle_sm", "root", (0.03, 0.08, 0.05), "cylinder", (0.055, 0.11, 0.055), (0, 0, 0), color="#F8F0DF", segments=8)
    b.node("wick_glow", "root", (-0.02, 0.27, 0.0), "box", (0.035, 0.05, 0.035), (0, 0, 0), color="#FFFFFF", tex="modular/gobo_flame")
    b.socket("flame", "root", (-0.02, 0.29, 0.0))
    return b


def build_barrel():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#58606A", "material": "#7A5438"})
    b.node("root")
    b.node("body", "root", (0, 0.41, 0), "cylinder", (0.62, 0.82, 0.62), (0, 0, 0), color="#FFFFFF", segments=10, tex="modular/gobo_wood")
    b.node("hoop_top", "root", (0, 0.68, 0), "cylinder", (0.65, 0.06, 0.65), (0, 0, 0), color="#FFFFFF", segments=10, tex="modular/gobo_iron")
    b.node("hoop_bot", "root", (0, 0.16, 0), "cylinder", (0.65, 0.06, 0.65), (0, 0, 0), color="#FFFFFF", segments=10, tex="modular/gobo_iron")
    b.socket("top", "root", (0, 0.82, 0))
    return b


def build_mug():
    b = Builder({"skin": "#C8A078", "primary": "#7A5438", "accent": "#58606A", "material": "#7A5438"})
    b.node("root")
    b.node("cup", "root", (0, 0.10, 0), "cylinder", (0.14, 0.20, 0.14), (0, 0, 0), color="#FFFFFF", segments=8, tex="modular/gobo_wood")
    b.node("band", "root", (0, 0.12, 0), "cylinder", (0.15, 0.04, 0.15), (0, 0, 0), color="#FFFFFF", segments=8, tex="modular/gobo_iron")
    b.node("handle", "root", (0.09, 0.10, 0), "box", (0.05, 0.11, 0.03), (0, 0, 0), color="#E6D8C8", tex="modular/gobo_wood")
    return b


def all_prop_models():
    return {
        "props/table_wood": build_table_wood(),
        "props/chair_wood": build_chair_wood(),
        "props/stool_wood": build_stool_wood(),
        "props/bench_wood": build_bench_wood(),
        "props/chest_wood": build_chest_wood(),
        "props/wall_torch": build_wall_torch(),
        "props/brazier": build_brazier(),
        "props/candle_cluster": build_candle_cluster(),
        "props/barrel": build_barrel(),
        "props/mug": build_mug(),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(ASSETS, "..", "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    args = ap.parse_args()

    models = all_prop_models()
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
    print(f"Built {len(models) - failures}/{len(models)} stamp prop models")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
