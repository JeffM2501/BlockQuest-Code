"""Makes loot_loop, the clip for checking a corpse (docs/MODELS_AND_ANIMATION.md, "Playing clips"):
crouched as in crouch_idle_loop, but leaning over with both hands searching at the ground.

  python scripts/make_loot_clip.py [--editor PATH]

Reads crouch_idle_loop with `Editor --dump` and writes loot_loop with `Editor --import`. Running it
again overwrites edits made to loot_loop.
"""

import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
WORKSPACE = os.path.dirname(os.path.dirname(HERE))
CLIPS = os.path.join(WORKSPACE, "assets", "animations", "humanoid")
OUT_JSON = os.path.join(WORKSPACE, "cache", "starter_clips", "humanoid")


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

    idle = json.loads(subprocess.run([args.editor, "--dump", os.path.join(CLIPS, "crouch_idle_loop.bqanim")],
                                     capture_output=True, check=True).stdout)
    os.makedirs(OUT_JSON, exist_ok=True)
    js = os.path.join(OUT_JSON, "loot_loop.json")
    with open(js, "w", encoding="utf-8") as f:
        json.dump(loot_loop(idle), f, indent=1)
    return subprocess.run([args.editor, "--import", js, "--out", os.path.join(CLIPS, "loot_loop.bqanim")]).returncode


if __name__ == "__main__":
    sys.exit(main())
