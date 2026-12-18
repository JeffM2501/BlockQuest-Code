"""Generates the prop door models: closed door, open door, and upper-cell collider placeholder.

A door is 2 blocks tall (y in [0, 2]) and 1 block wide (x in [-0.5, 0.5]), standing on the
bottom cell's floor and facing north (-Z) when its voxel orientation is North.
`door` and `door_open` hold the full 2m model (with a `hinge` node so art can swing or
redesign it easily); `door_top` is an empty root-only model for the upper cell so raycasts
hit the top half of the doorway without drawing duplicate geometry.

Writes JSON, then the Editor's --import turns it into assets/models/props/<id>.bqmodel.

    python tools/nodemodels/make_door_models.py [--editor PATH]
"""

import argparse
import json
import math
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]  # the workspace: code/, assets/, cache/
OUT = ROOT / "assets" / "models" / "props"
TMP = ROOT / "cache" / "nodemodels"
EDITOR = ROOT / "cache" / "build" / "bin" / "Debug-x64" / "Editor" / "Editor.exe"


def wood_box(name, parent, pos, size, color, rot=None):
    tex = {"texture": "gear/wood_grain", "uv": [0.0, 0.0, 1.0, 1.0], "rotation": 0}
    return {
        "name": name,
        "parent": parent,
        "position": pos,
        "rotation": rot or [0.0, 0.0, 0.0, 1.0],
        "scale": [1.0, 1.0, 1.0],
        "primitive": "box",
        "size": size,
        "offset": [0.0, 0.0, 0.0],
        "slot": "fixed",
        "color": color,
        "face_textures": [tex] * 6,
    }


def iron_box(name, parent, pos, size, color="#4A4E56FF"):
    return {
        "name": name,
        "parent": parent,
        "position": pos,
        "rotation": [0.0, 0.0, 0.0, 1.0],
        "scale": [1.0, 1.0, 1.0],
        "primitive": "box",
        "size": size,
        "offset": [0.0, 0.0, 0.0],
        "slot": "fixed",
        "color": color,
    }


def door_model(open_state: bool):
    s = math.sin(math.pi / 4.0)
    hinge_rot = [0.0, s, 0.0, s] if open_state else [0.0, 0.0, 0.0, 1.0]
    nodes = [
        {"name": "root", "parent": None, "position": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 0.0, 1.0], "scale": [1.0, 1.0, 1.0], "primitive": "none"},
        # Door frame stays fixed in the doorway when the leaf swings open.
        wood_box("frame_left", "root", [-0.47, 1.0, 0.0], [0.06, 2.0, 0.14], "#5E4328FF"),
        wood_box("frame_right", "root", [0.47, 1.0, 0.0], [0.06, 2.0, 0.14], "#5E4328FF"),
        wood_box("frame_top", "root", [0.0, 1.97, 0.0], [0.88, 0.06, 0.14], "#5E4328FF"),
        # Hinge on the left jamb; rotating +90 deg around Y swings the door into -Z.
        {"name": "hinge", "parent": "root", "position": [-0.44, 0.0, 0.0], "rotation": hinge_rot, "scale": [1.0, 1.0, 1.0], "primitive": "none"},
        wood_box("panel", "hinge", [0.44, 0.97, 0.0], [0.86, 1.92, 0.07], "#8A643CFF"),
        wood_box("rail_top", "hinge", [0.44, 1.84, 0.0], [0.86, 0.14, 0.09], "#6E4E2EFF"),
        wood_box("rail_mid", "hinge", [0.44, 0.97, 0.0], [0.86, 0.12, 0.09], "#6E4E2EFF"),
        wood_box("rail_bot", "hinge", [0.44, 0.12, 0.0], [0.86, 0.14, 0.09], "#6E4E2EFF"),
        iron_box("hinge_top", "hinge", [0.10, 1.62, 0.0], [0.20, 0.07, 0.10]),
        iron_box("hinge_bot", "hinge", [0.10, 0.34, 0.0], [0.20, 0.07, 0.10]),
        iron_box("handle_plate", "hinge", [0.76, 0.95, 0.0], [0.06, 0.16, 0.10]),
        iron_box("handle_front", "hinge", [0.76, 0.95, 0.07], [0.05, 0.04, 0.06], "#6A707AFF"),
        iron_box("handle_back", "hinge", [0.76, 0.95, -0.07], [0.05, 0.04, 0.06], "#6A707AFF"),
    ]
    return {
        "format": "BQMD",
        "version": 1,
        "nodes": nodes,
        "sockets": [],
        "sets": {},
        "textures": ["gear/wood_grain"],
    }


def door_top_model():
    return {
        "format": "BQMD",
        "version": 1,
        "nodes": [
            {"name": "root", "parent": None, "position": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 0.0, 1.0], "scale": [1.0, 1.0, 1.0], "primitive": "none"},
        ],
        "sockets": [],
        "sets": {},
        "textures": [],
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--editor", type=Path, default=EDITOR)
    args = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    TMP.mkdir(parents=True, exist_ok=True)
    models = {
        "door": door_model(False),
        "door_open": door_model(True),
        "door_top": door_top_model(),
    }
    for name, data in models.items():
        src = TMP / f"{name}.json"
        src.write_text(json.dumps(data, indent=2), encoding="utf-8")
        dst = OUT / f"{name}.bqmodel"
        r = subprocess.run([str(args.editor), "--import", str(src), "--out", str(dst)], capture_output=True, text=True)
        if r.returncode != 0 or not dst.exists():
            sys.exit(f"{name}: import failed\n{r.stdout}{r.stderr}")
        print(f"{dst.relative_to(ROOT)}: {len(data['nodes'])} nodes")


if __name__ == "__main__":
    main()
