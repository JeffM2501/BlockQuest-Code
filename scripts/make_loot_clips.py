"""Makes the clips for checking a corpse (docs/MODELS_AND_ANIMATION.md, "Playing clips"):

  crouch_enter, crouch_idle_loop, crouch_exit   get the hips' height. They were imported without it,
                                                so the legs bent and the body hung in the air.
  loot_loop                                     crouched as in crouch_idle_loop, but leaning over with
                                                both hands searching at the ground.

  python scripts/make_loot_clips.py [--editor PATH]

Reads the crouch clips and the humanoid model with `Editor --dump` and writes with `Editor --import`.
Running it again gives the same clips. It overwrites edits made to loot_loop and to the hips' height.
"""

import argparse
import json
import math
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
WORKSPACE = os.path.dirname(os.path.dirname(HERE))
CLIPS = os.path.join(WORKSPACE, "assets", "animations", "humanoid")
MODEL = os.path.join(WORKSPACE, "assets", "models", "humanoid.bqmodel")
OUT_JSON = os.path.join(WORKSPACE, "cache", "starter_clips", "humanoid")
CROUCH = ("crouch_enter", "crouch_idle_loop", "crouch_exit")


def mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def turn(q, v):
    return mul(mul(q, (v[0], v[1], v[2], 0.0)), (-q[0], -q[1], -q[2], q[3]))[:3]


def sample(track, t):
    keys = track["keys"]
    if t <= keys[0]["t"]:
        return keys[0]["v"]
    for a, b in zip(keys, keys[1:]):
        if t <= b["t"]:
            f = (t - a["t"]) / (b["t"] - a["t"])
            va, vb = a["v"], b["v"]
            if len(va) == 4:
                s = -1.0 if sum(x * y for x, y in zip(va, vb)) < 0 else 1.0
                v = [x + (s * y - x) * f for x, y in zip(va, vb)]
                n = math.sqrt(sum(x * x for x in v))
                return [x / n for x in v]
            return [x + (y - x) * f for x, y in zip(va, vb)]
    return keys[-1]["v"]


def lowest_foot(model, tracks, t):
    """Height of the lowest corner of the two feet, with the hips at their rest height."""
    turns = {tr["node"]: sample(tr, t) for tr in tracks if tr["channel"] == "rotation"}
    world, low = {}, 1e9
    for n in model["nodes"]:
        q = mul(n["rotation"], turns.get(n["name"], (0, 0, 0, 1)))
        pp, pq = world.get(n["parent"], ((0, 0, 0), (0, 0, 0, 1)))
        p = [a + b for a, b in zip(pp, turn(pq, n["position"]))]
        q = mul(pq, q)
        world[n["name"]] = (p, q)
        if n["name"] in ("foot_l", "foot_r"):
            for i in range(8):
                c = [n.get("offset", (0, 0, 0))[a] + n["size"][a] * (0.5 if i >> a & 1 else -0.5) for a in range(3)]
                low = min(low, p[1] + turn(q, c)[1])
    return low


def plant(model, clip):
    """Lowers the hips so that the lower foot stays on the ground all along."""
    clip["tracks"] = [t for t in clip["tracks"] if (t["node"], t["channel"]) != ("hips", "position")]
    rest = lowest_foot(model, [], 0.0)
    count = max(2, round(clip["length"] * 12) + 1)
    keys = []
    for i in range(count):
        t = clip["length"] * i / (count - 1)
        keys.append({"t": t, "v": [0.0, rest - lowest_foot(model, clip["tracks"], t), 0.0], "ease": "linear"})
    clip["tracks"].append({"node": "hips", "channel": "position", "keys": keys})


def euler(x=0, y=0, z=0):
    return {"e": [x, y, z]}


def arms(ru, rl, ro, lu, ll, lo):
    """Upper arm forward, elbow, and the upper arm outward, right then left."""
    return {"upper_arm_r": euler(ru, 0, ro), "lower_arm_r": euler(rl), "hand_r": euler(0),
            "upper_arm_l": euler(lu, 0, -lo), "lower_arm_l": euler(ll), "hand_l": euler(0)}


def loot_loop(idle):
    """The crouch's hips and legs held still, with the upper body leaning over and searching."""
    both = {"torso": euler(-34, 4), "head": euler(-6, 0), **arms(62, 14, 2, 62, 14, 2)}
    right = {"torso": euler(-40, 14), "head": euler(-4, -8), **arms(74, 4, -6, 44, 44, 8)}
    left = {"torso": euler(-40, -6), "head": euler(-4, 6), **arms(44, 44, 8, 74, 4, -6)}
    poses = [(0.0, both), (0.45, right), (0.8, both), (1.25, left), (1.6, both)]
    tracks = []
    for t in idle["tracks"]:
        if t["node"] in ("root", "hips") or "leg" in t["node"] or "foot" in t["node"]:
            tracks.append({"node": t["node"], "channel": t["channel"],
                           "keys": [{"t": 0.0, "v": t["keys"][0]["v"], "ease": "linear"}]})
    for node in both:
        tracks.append({"node": node, "channel": "rotation",
                       "keys": [{"t": t, **p[node], "ease": "ease_in_out"} for t, p in poses]})
    return {"name": "loot_loop", "length": 1.6, "loop": True, "tracks": tracks, "events": []}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(WORKSPACE, "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    args = ap.parse_args()

    def dump(path):
        return json.loads(subprocess.run([args.editor, "--dump", path], capture_output=True, check=True).stdout)

    model = dump(MODEL)
    clips = {name: dump(os.path.join(CLIPS, name + ".bqanim")) for name in CROUCH}
    for c in clips.values():
        plant(model, c)
    clips["loot_loop"] = loot_loop(clips["crouch_idle_loop"])
    os.makedirs(OUT_JSON, exist_ok=True)
    for name, c in clips.items():
        js = os.path.join(OUT_JSON, name + ".json")
        with open(js, "w", encoding="utf-8") as f:
            json.dump(c, f, indent=1)
        subprocess.run([args.editor, "--import", js, "--out", os.path.join(CLIPS, name + ".bqanim")], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
