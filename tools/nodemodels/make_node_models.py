"""Generates the gather-node models: ore pieces sticking out of a block face.

Each model stands on a top face (origin at the face's centre, +Y out of the block), as the
client expects (docs/ENGINEERING_GUIDE.md 5.1, "Node models"). The client turns it onto every
face of the block that is open to the air, with its own quarter turn per face.

Writes JSON, then the Editor's --import turns it into assets/models/nodes/<id>.bqmodel.

    python tools/nodemodels/make_node_models.py [--editor PATH]
"""

import argparse
import json
import math
import random
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]  # the workspace: code/, assets/, cache/
OUT = ROOT / "assets" / "models" / "nodes"
TMP = ROOT / "cache" / "nodemodels"
EDITOR = ROOT / "cache" / "build" / "bin" / "Dev-x64" / "Editor" / "Editor.exe"

# id: (seed, pieces, [(top, side, bottom) colour sets, picked per piece; the first most often], piece size range)
ORES = {
    "coal_ore": (11, 6, [("#6A6A78", "#3A3A44", "#202026"), ("#5A5A66", "#30303A", "#1A1A20")], (0.10, 0.20)),
    "copper_ore": (23, 5, [("#E8A06A", "#B5683A", "#7A4223"), ("#D88A55", "#A35A2E", "#6E3A1D"),
                           ("#7DBFA4", "#4F8E76", "#2F5A4A")], (0.08, 0.17)),
    "iron_ore": (37, 5, [("#E6CDB6", "#B8977C", "#7E6552"), ("#D9B89C", "#A8836A", "#6F5545")], (0.08, 0.16)),
}


def quat(axis, angle):
    s = math.sin(angle / 2)
    n = math.sqrt(sum(a * a for a in axis)) or 1.0
    return [axis[0] / n * s, axis[1] / n * s, axis[2] / n * s, math.cos(angle / 2)]


def qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz]


def model(ore):
    seed, count, palettes, (lo, hi) = ORES[ore]
    rng = random.Random(seed)
    nodes = [{"name": "root", "parent": None, "primitive": "none"}]
    placed = []
    tries = 0
    while len(placed) < count and tries < 400:
        tries += 1
        size = rng.uniform(lo, hi)
        # Keep inside the face (the block's edges stay clean) and apart from the other pieces.
        x, z = rng.uniform(-0.36, 0.36), rng.uniform(-0.36, 0.36)
        if any(math.hypot(x - px, z - pz) < (size + ps) * 0.55 for px, pz, ps in placed):
            continue
        placed.append((x, z, size))
        top, side, bottom = palettes[0] if rng.random() < 0.6 else rng.choice(palettes)
        w, d = size * rng.uniform(0.8, 1.2), size * rng.uniform(0.8, 1.2)
        h = size * rng.uniform(0.9, 1.5)
        # Sunk half way into the block, tipped a little, turned any way.
        rot = qmul(quat([0, 1, 0], rng.uniform(0, math.tau)),
                   quat([rng.uniform(-1, 1), 0, rng.uniform(-1, 1)], math.radians(rng.uniform(5, 22))))
        nodes.append({
            "name": f"piece{len(placed)}", "parent": "root",
            "position": [round(x, 4), 0.0, round(z, 4)],
            "rotation": [round(v, 6) for v in rot],
            "primitive": "box",
            "size": [round(w, 4), round(h, 4), round(d, 4)],
            "offset": [0.0, round(h * 0.3, 4), 0.0],
            "slot": "fixed",
            "face_colors": [side, side, top, bottom, side, side],
        })
    return {"format": "BQMD", "version": 1, "nodes": nodes, "sockets": [], "sets": {}, "textures": []}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--editor", type=Path, default=EDITOR)
    args = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    TMP.mkdir(parents=True, exist_ok=True)
    for ore in ORES:
        src = TMP / f"{ore}.json"
        src.write_text(json.dumps(model(ore), indent=2), encoding="utf-8")
        dst = OUT / f"{ore}.bqmodel"
        r = subprocess.run([str(args.editor), "--import", str(src), "--out", str(dst)], capture_output=True, text=True)
        if r.returncode != 0 or not dst.exists():
            sys.exit(f"{ore}: import failed\n{r.stdout}{r.stderr}")
        print(f"{dst.relative_to(ROOT)}: {len(model(ore)['nodes']) - 1} pieces")


if __name__ == "__main__":
    main()
