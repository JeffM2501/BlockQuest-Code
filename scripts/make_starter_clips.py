"""One-time bootstrap: writes the Stage 7 starter animation clips (docs/MODELS_AND_ANIMATION.md).

From here on the clips are edited in the Editor's Animation tab; running this again overwrites
those edits. It writes the --dump JSON form of each clip to cache/starter_clips and converts it
with `Editor --import IN.json --out OUT.bqanim`.

  python scripts/make_starter_clips.py [--editor PATH] [--only humanoid/walk,...]

Clips are written as whole poses: every node a clip moves gets a key at every pose time, and a
node a pose leaves out is at rest there. Rotations are XYZ euler degrees relative to the rest
pose. With the model facing -Z: +X swings a hanging limb forward (and bends an elbow), -X bends a
knee, +Z moves a hanging limb toward +X (the right), +Y turns the body to its left.
"""

import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
WORKSPACE = os.path.dirname(os.path.dirname(HERE))
ASSETS = os.path.join(WORKSPACE, "assets")
OUT_JSON = os.path.join(WORKSPACE, "cache", "starter_clips")


def clip(name, length, loop, poses, events=(), ease="ease_in_out"):
    """poses: [(time, {node: {"r": (x, y, z), "p": (x, y, z)}}), ...]; an optional third item
    overrides the easing out of that pose."""
    channels = {}
    for pose in poses:
        for node, chans in pose[1].items():
            for ch in chans:
                channels.setdefault((node, ch), None)
    tracks = []
    for (node, ch) in channels:
        keys = []
        for pose in poses:
            t, nodes = pose[0], pose[1]
            e = pose[2] if len(pose) > 2 else ease
            v = nodes.get(node, {}).get(ch, (1, 1, 1) if ch == "s" else (0, 0, 0))
            if ch == "r":
                keys.append({"t": t, "e": list(v), "ease": e})
            else:
                keys.append({"t": t, "v": list(v), "ease": e})
        channel = {"r": "rotation", "p": "position", "s": "scale"}[ch]
        tracks.append({"node": node, "channel": channel, "keys": keys})
    return {"name": name, "length": length, "loop": loop, "tracks": tracks,
            "events": [{"t": t, "name": n, "tag": tag} for (t, n, tag) in events]}


def r(x=0, y=0, z=0):
    return {"r": (x, y, z)}


def rp(rot=(0, 0, 0), pos=(0, 0, 0)):
    return {"r": rot, "p": pos}


# Holding something upright: the hand turns back by the forearm and upper arm's swing.
def arm(side, upper=0, lower=0, out=0, keep_hand_up=True):
    sgn = 1 if side == "r" else -1
    d = {f"upper_arm_{side}": r(upper, 0, sgn * out), f"lower_arm_{side}": r(lower)}
    if keep_hand_up:
        d[f"hand_{side}"] = r(-(upper + lower))
    return d


def merge(*ds):
    out = {}
    for d in ds:
        for k, v in d.items():
            out.setdefault(k, {}).update(v)
    return out


IDLE_ARMS = merge(arm("r", 0, 25, 4), arm("l", 0, 20, 4))


def humanoid_clips():
    c = {}
    c["idle"] = clip("idle", 2.0, True, [
        (0.0, merge(IDLE_ARMS, {"torso": r(0), "hips": rp((0, 0, 0), (0, 0, 0)), "head": r(0)})),
        (1.0, merge(arm("r", 2, 28, 6), arm("l", 2, 23, 6), {"torso": r(-2), "hips": rp((0, 0, 0), (0, -0.01, 0)), "head": r(2)})),
        (2.0, merge(IDLE_ARMS, {"torso": r(0), "hips": rp((0, 0, 0), (0, 0, 0)), "head": r(0)})),
    ])

    def walk_pose(phase):  # phase 0: left leg forward
        s = 1 if phase == 0 else -1
        return merge(arm("r", 20 * s, 20, 3), arm("l", -20 * s, 20, 3), {
            "upper_leg_l": r(25 * s), "upper_leg_r": r(-25 * s),
            "lower_leg_l": r(-5), "lower_leg_r": r(-5),
            "hips": rp((0, 4 * s, 0), (0, 0, 0)), "torso": r(-2, -6 * s, 0)})

    def walk_pass(phase):  # legs passing, the back leg's knee bent
        s = 1 if phase == 0 else -1
        return merge(arm("r", 0, 20, 3), arm("l", 0, 20, 3), {
            "upper_leg_l": r(-5 if s > 0 else 15), "upper_leg_r": r(15 if s > 0 else -5),
            "lower_leg_l": r(-5 if s > 0 else -45), "lower_leg_r": r(-45 if s > 0 else -5),
            "hips": rp((0, 0, 0), (0, 0.03, 0)), "torso": r(-2)})
    c["walk"] = clip("walk", 1.0, True, [
        (0.0, walk_pose(0)), (0.25, walk_pass(0)), (0.5, walk_pose(1)), (0.75, walk_pass(1)), (1.0, walk_pose(0))],
        events=[(0.0, "footstep", "l"), (0.5, "footstep", "r")], ease="linear")

    def run_pose(phase):
        s = 1 if phase == 0 else -1
        return merge(arm("r", 40 * s, 75, 6, False), arm("l", -40 * s, 75, 6, False), {
            "upper_leg_l": r(45 * s), "upper_leg_r": r(-35 * s),
            "lower_leg_l": r(-15 if s > 0 else -80), "lower_leg_r": r(-80 if s > 0 else -15),
            "hips": rp((0, 6 * s, 0), (0, -0.02, 0)), "torso": r(-12, -8 * s, 0)})

    def run_air(phase):
        s = 1 if phase == 0 else -1
        return merge(arm("r", 0, 75, 6, False), arm("l", 0, 75, 6, False), {
            "upper_leg_l": r(10 if s > 0 else 30), "upper_leg_r": r(30 if s > 0 else 10),
            "lower_leg_l": r(-60 if s > 0 else -30), "lower_leg_r": r(-30 if s > 0 else -60),
            "hips": rp((0, 0, 0), (0, 0.06, 0)), "torso": r(-12)})
    c["run"] = clip("run", 0.6, True, [
        (0.0, run_pose(0)), (0.15, run_air(0)), (0.3, run_pose(1)), (0.45, run_air(1)), (0.6, run_pose(0))],
        events=[(0.0, "footstep", "l"), (0.3, "footstep", "r")], ease="linear")

    crouch = {"hips": rp((0, 0, 0), (0, -0.14, 0)), "upper_leg_l": r(35), "upper_leg_r": r(35),
              "lower_leg_l": r(-60), "lower_leg_r": r(-60), "foot_l": r(25), "foot_r": r(25), "torso": r(-15)}
    c["jump"] = clip("jump", 0.8, False, [
        (0.0, IDLE_ARMS),
        (0.12, merge(crouch, arm("r", -25, 20, 8), arm("l", -25, 20, 8))),
        (0.3, merge(arm("r", 110, 20, 12), arm("l", 110, 20, 12), {"upper_leg_l": r(-5), "upper_leg_r": r(-5), "foot_l": r(-20), "foot_r": r(-20)})),
        (0.5, merge(arm("r", 70, 30, 20), arm("l", 70, 30, 20), {"upper_leg_l": r(40), "upper_leg_r": r(30), "lower_leg_l": r(-60), "lower_leg_r": r(-50)})),
        (0.68, merge(crouch, arm("r", 10, 30, 10), arm("l", 10, 30, 10))),
        (0.8, IDLE_ARMS),
    ], events=[(0.68, "footstep", "land")])

    c["attack"] = clip("attack", 0.6, False, [
        (0.0, merge(IDLE_ARMS, {"torso": r(0)})),
        (0.22, merge(arm("r", 160, 30, 25), arm("l", 20, 40, 10), {"torso": r(5, -25, 0), "hips": rp((0, -10, 0), (0, 0, 0)), "upper_leg_r": r(-10), "upper_leg_l": r(15)}), "cubic"),
        (0.32, merge(arm("r", 75, 5, -10), arm("l", -10, 30, 10), {"torso": r(-15, 25, 0), "hips": rp((0, 10, 0), (0, -0.04, 0)), "upper_leg_r": r(-10), "upper_leg_l": r(25), "lower_leg_l": r(-20)})),
        (0.6, merge(IDLE_ARMS, {"torso": r(0)})),
    ], events=[(0.32, "hit", "")])

    draw = merge({"upper_arm_l": r(90, 0, 0), "lower_arm_l": r(0), "hand_l": r(-90)},
                 {"upper_arm_r": r(85, 0, 25), "lower_arm_r": r(120), "hand_r": r(-150)},
                 {"torso": r(0, 35, 0), "head": r(0, -30, 0)})
    c["shoot"] = clip("shoot", 0.8, False, [
        (0.0, IDLE_ARMS),
        (0.2, merge({"upper_arm_l": r(85), "hand_l": r(-85)}, arm("r", 80, 60, 10), {"torso": r(0, 30, 0), "head": r(0, -25, 0)})),
        (0.5, draw),
        (0.56, merge(draw, {"upper_arm_r": r(70, 0, 35), "lower_arm_r": r(60)})),
        (0.8, IDLE_ARMS),
    ], events=[(0.5, "hit", "release")])

    c["cast"] = clip("cast", 0.9, False, [
        (0.0, merge(IDLE_ARMS, {"torso": r(0)})),
        (0.35, merge(arm("r", 60, 100, 25, False), arm("l", 60, 100, 25, False), {"torso": r(8), "head": r(5)})),
        (0.5, merge(arm("r", 95, 5, 8, False), arm("l", 95, 5, 8, False), {"torso": r(-10), "head": r(-4)})),
        (0.9, merge(IDLE_ARMS, {"torso": r(0)})),
    ], events=[(0.5, "cast_release", "")])

    guard = merge({"upper_arm_l": r(70, 0, 10), "lower_arm_l": r(60), "hand_l": r(-40)}, arm("r", 30, 50, 15),
                  {"torso": r(-6, 10, 0), "upper_leg_l": r(15), "upper_leg_r": r(5), "lower_leg_l": r(-20), "lower_leg_r": r(-20),
                   "hips": rp((0, 0, 0), (0, -0.05, 0))})
    c["block"] = clip("block", 0.5, True, [(0.0, guard), (0.25, merge(guard, {"torso": r(-8, 10, 0)})), (0.5, guard)])

    tuck = merge(arm("r", 40, 70, 25, False), arm("l", 40, 70, 25, False),
                 {"hips": rp((0, 0, 0), (0, -0.3, 0)), "torso": r(-40), "head": r(-10), "upper_leg_l": r(70), "upper_leg_r": r(60),
                  "lower_leg_l": r(-90), "lower_leg_r": r(-80)})
    c["dodge"] = clip("dodge", 0.5, False, [
        (0.0, IDLE_ARMS), (0.12, tuck, "linear"), (0.32, tuck), (0.5, IDLE_ARMS)])

    c["hit"] = clip("hit", 0.35, False, [
        (0.0, merge(IDLE_ARMS, {"torso": r(0), "head": r(0)})),
        (0.07, merge(arm("r", -15, 35, 18), arm("l", -15, 35, 18), {"torso": r(14, -5, 0), "head": r(12)}), "linear"),
        (0.35, merge(IDLE_ARMS, {"torso": r(0), "head": r(0)})),
    ])

    fallen = {"root": rp((90, 0, 0), (0, 0.16, 0)), "upper_arm_l": r(0, 0, -70), "upper_arm_r": r(0, 0, 75), "lower_arm_l": r(20),
              "lower_arm_r": r(15), "upper_leg_l": r(8), "upper_leg_r": r(-4), "lower_leg_l": r(-10), "head": r(-15, 20, 0)}
    c["death"] = clip("death", 1.2, False, [
        (0.0, IDLE_ARMS),
        (0.3, merge(arm("r", -10, 30, 15), arm("l", -10, 30, 15), {"hips": rp((0, 0, 0), (0, -0.2, 0)), "upper_leg_l": r(40), "upper_leg_r": r(35),
                                                                  "lower_leg_l": r(-60), "lower_leg_r": r(-55), "torso": r(-15), "head": r(-10)})),
        (0.85, merge(fallen, {"root": rp((80, 0, 0), (0, 0.16, 0))}), "cubic"),
        (1.0, merge(fallen, {"root": rp((93, 0, 0), (0, 0.16, 0))})),
        (1.2, fallen),
    ], events=[(0.85, "sfx", "body_fall")])
    # Climbing (docs/CLIMBING.md): facing the wall, hands reach up in turn while the opposite knee
    # lifts. Played at a speed set by how fast the player moves on the wall (0 = hanging still).
    def climb_pose(phase):
        s = 1 if phase == 0 else -1
        hi, lo = (170, 15), (115, 55)
        ar, al = (hi, lo) if s > 0 else (lo, hi)
        return merge(arm("r", ar[0], ar[1], 10, False), arm("l", al[0], al[1], 10, False), {
            "upper_leg_l": r(55 if s > 0 else 15), "upper_leg_r": r(15 if s > 0 else 55),
            "lower_leg_l": r(-85 if s > 0 else -30), "lower_leg_r": r(-30 if s > 0 else -85),
            "foot_l": r(20), "foot_r": r(20),
            "hips": rp((0, 0, 0), (0, 0, 0.06)), "torso": r(6, -4 * s, 0), "head": r(-15)})
    c["climb"] = clip("climb", 1.0, True, [
        (0.0, climb_pose(0)), (0.5, climb_pose(1)), (1.0, climb_pose(0))])

    # ---- gathering clips (looping while harvesting a resource node) -----------------------------
    # Mining: overhead pickaxe swing striking forward/downward into rock or ore.
    mine_ready = merge(arm("r", 70, 50, 12), arm("l", 55, 55, -14), {
        "torso": r(-8, -10, 0), "head": r(-6, 8, 0),
        "hips": rp((0, -6, 0), (0, -0.04, 0)),
        "upper_leg_l": r(16), "lower_leg_l": r(-22), "foot_l": r(6),
        "upper_leg_r": r(-10), "lower_leg_r": r(-14), "foot_r": r(10)})
    mine_back = merge(arm("r", 155, 35, 18), arm("l", 125, 45, -10), {
        "torso": r(12, -20, 0), "head": r(6, 14, 0),
        "hips": rp((0, -10, 0), (0, 0.01, 0)),
        "upper_leg_l": r(10), "lower_leg_l": r(-12), "foot_l": r(2),
        "upper_leg_r": r(-14), "lower_leg_r": r(-16), "foot_r": r(14)})
    mine_hit = merge(arm("r", 52, 12, -6), arm("l", 48, 28, -12), {
        "torso": r(-24, 16, 0), "head": r(-12, -10, 0),
        "hips": rp((0, 8, 0), (0, -0.09, 0)),
        "upper_leg_l": r(28), "lower_leg_l": r(-40), "foot_l": r(12),
        "upper_leg_r": r(-12), "lower_leg_r": r(-20), "foot_r": r(16)})
    c["gather_mine"] = clip("gather_mine", 1.0, True, [
        (0.0, mine_ready),
        (0.28, mine_back, "cubic"),
        (0.50, mine_hit),
        (0.62, mine_hit),
        (1.0, mine_ready),
    ], events=[(0.50, "hit", "")])

    # Woodcutting: diagonal/horizontal axe chop across the torso into a tree trunk.
    chop_ready = merge(arm("r", 65, 45, 22), arm("l", 60, 50, -18), {
        "torso": r(-6, -14, 0), "head": r(-4, 10, 0),
        "hips": rp((0, -8, 0), (0, -0.03, 0)),
        "upper_leg_l": r(18), "lower_leg_l": r(-20), "foot_l": r(4),
        "upper_leg_r": r(-12), "lower_leg_r": r(-14), "foot_r": r(12)})
    chop_windup = merge(arm("r", 88, 42, 54), arm("l", 76, 54, -24), {
        "torso": r(4, -38, 0), "head": r(0, 28, 0),
        "hips": rp((0, -16, 0), (0, -0.02, 0)),
        "upper_leg_l": r(14), "lower_leg_l": r(-16), "foot_l": r(4),
        "upper_leg_r": r(-16), "lower_leg_r": r(-22), "foot_r": r(16)})
    chop_hit = merge(arm("r", 78, 14, -22), arm("l", 68, 24, 18), {
        "torso": r(-12, 32, 0), "head": r(-4, -22, 0),
        "hips": rp((0, 14, 0), (0, -0.06, 0)),
        "upper_leg_l": r(26), "lower_leg_l": r(-36), "foot_l": r(10),
        "upper_leg_r": r(-10), "lower_leg_r": r(-16), "foot_r": r(14)})
    c["gather_chop"] = clip("gather_chop", 1.0, True, [
        (0.0, chop_ready),
        (0.30, chop_windup, "cubic"),
        (0.50, chop_hit),
        (0.62, chop_hit),
        (1.0, chop_ready),
    ], events=[(0.50, "hit", "")])

    # Foraging: stooped gathering motion reaching down to pluck herbs, flax, or scoop clay.
    forage_base = {
        "hips": rp((0, 0, 0), (0, -0.22, 0)),
        "upper_leg_l": r(46), "lower_leg_l": r(-72), "foot_l": r(26),
        "upper_leg_r": r(40), "lower_leg_r": r(-66), "foot_r": r(26),
        "torso": r(-32, 0, 0), "head": r(-14, 0, 0),
    }
    forage_mid = merge(forage_base, arm("r", 72, 24, 6, False), arm("l", 72, 24, 6, False))
    forage_pluck_r = merge(forage_base, arm("r", 90, 14, -4, False), arm("l", 56, 48, 10, False), {
        "hips": rp((0, 6, 0), (0, -0.25, 0)), "torso": r(-36, 8, 0), "head": r(-16, -6, 0)})
    forage_pluck_l = merge(forage_base, arm("r", 44, 68, 12, False), arm("l", 90, 14, -4, False), {
        "hips": rp((0, -6, 0), (0, -0.25, 0)), "torso": r(-36, -8, 0), "head": r(-16, 6, 0)})
    forage_tuck = merge(forage_base, arm("r", 48, 62, 6, False), arm("l", 48, 62, 6, False), {
        "hips": rp((0, 0, 0), (0, -0.20, 0)), "torso": r(-26, 0, 0), "head": r(-10, 0, 0)})
    c["gather_forage"] = clip("gather_forage", 1.2, True, [
        (0.0, forage_mid),
        (0.32, forage_pluck_r),
        (0.60, forage_pluck_l),
        (0.92, forage_tuck),
        (1.2, forage_mid),
    ])

    # ---- crafting clips (one-shot actions at stations or by hand) -------------------------------
    # Smithing: rhythmic anvil hammering with right hand while left hand steadies tongs.
    smith_stance = {
        "hips": rp((0, -6, 0), (0, -0.04, 0)),
        "upper_leg_l": r(14), "lower_leg_l": r(-18), "foot_l": r(4),
        "upper_leg_r": r(-8), "lower_leg_r": r(-12), "foot_r": r(8),
        "torso": r(-14, -6, 0), "head": r(-14, 4, 0),
    }
    smith_raise = merge(smith_stance, arm("r", 136, 42, 12), arm("l", 52, 56, -6), {
        "torso": r(-6, -12, 0), "head": r(-10, 8, 0)})
    smith_strike = merge(smith_stance, arm("r", 58, 22, -4), arm("l", 54, 54, -6), {
        "torso": r(-18, 6, 0), "head": r(-16, -4, 0),
        "hips": rp((0, 4, 0), (0, -0.06, 0))})
    c["craft_smith"] = clip("craft_smith", 1.0, False, [
        (0.0, IDLE_ARMS),
        (0.18, smith_raise, "cubic"),
        (0.32, smith_strike),
        (0.56, smith_raise, "cubic"),
        (0.72, smith_strike),
        (1.0, IDLE_ARMS),
    ], events=[(0.32, "hit", ""), (0.72, "hit", "")])

    # Carpentry: sawing / planing wood back and forth on a workbench.
    carp_base = {
        "hips": rp((0, -10, 0), (0, -0.05, 0)),
        "upper_leg_l": r(18), "lower_leg_l": r(-22), "foot_l": r(4),
        "upper_leg_r": r(-10), "lower_leg_r": r(-14), "foot_r": r(10),
        "head": r(-16, 10, 0),
    }
    carp_push = merge(carp_base, arm("r", 86, 14, 4), arm("l", 62, 30, -8, False), {
        "torso": r(-22, 6, 0)})
    carp_pull = merge(carp_base, arm("r", 26, 80, 10), arm("l", 62, 30, -8, False), {
        "torso": r(-12, -16, 0)})
    c["craft_carpentry"] = clip("craft_carpentry", 1.1, False, [
        (0.0, IDLE_ARMS),
        (0.22, carp_push),
        (0.46, carp_pull),
        (0.70, carp_push),
        (0.90, carp_pull),
        (1.1, IDLE_ARMS),
    ])

    # Tailoring: stitching fabric or leather, left hand holding work and right drawing thread out.
    tailor_base = {
        "torso": r(-12, 0, 0), "head": r(-16, 0, 0),
        "hips": rp((0, 0, 0), (0, -0.02, 0)),
    }
    tailor_in = merge(tailor_base, arm("r", 58, 62, -6, False), arm("l", 56, 64, -8, False))
    tailor_out = merge(tailor_base, arm("r", 82, 34, 38, False), arm("l", 56, 64, -8, False), {
        "torso": r(-10, -8, 0), "head": r(-14, -6, 0)})
    c["craft_tailor"] = clip("craft_tailor", 1.1, False, [
        (0.0, IDLE_ARMS),
        (0.20, tailor_in),
        (0.44, tailor_out),
        (0.68, tailor_in),
        (0.90, tailor_out),
        (1.1, IDLE_ARMS),
    ])

    # Enchanting: weaving arcane energy with both hands and imbuing a rune at the runeforge.
    ench_gather = merge(arm("r", 76, 62, 30, False), arm("l", 76, 62, 30, False), {
        "torso": r(6, 0, 0), "head": r(4, 0, 0), "hips": rp((0, 0, 0), (0, 0.01, 0))})
    ench_weave = merge(arm("r", 104, 34, 14, False), arm("l", 104, 34, 14, False), {
        "torso": r(10, 0, 0), "head": r(6, 0, 0), "hips": rp((0, 0, 0), (0, 0.02, 0))})
    ench_imbue = merge(arm("r", 78, 12, 6, False), arm("l", 78, 12, 6, False), {
        "torso": r(-14, 0, 0), "head": r(-10, 0, 0), "hips": rp((0, 0, 0), (0, -0.04, 0))})
    c["craft_enchant"] = clip("craft_enchant", 1.2, False, [
        (0.0, IDLE_ARMS),
        (0.28, ench_gather),
        (0.54, ench_weave, "cubic"),
        (0.72, ench_imbue),
        (0.90, ench_imbue),
        (1.2, IDLE_ARMS),
    ], events=[(0.72, "cast_release", "")])

    # Cooking: leaning over a campfire and stirring in smooth circular motions.
    cook_base = {
        "hips": rp((0, 0, 0), (0, -0.09, 0)),
        "upper_leg_l": r(22), "lower_leg_l": r(-32), "foot_l": r(10),
        "upper_leg_r": r(18), "lower_leg_r": r(-28), "foot_r": r(10),
        "torso": r(-18, 0, 0), "head": r(-16, 0, 0),
    }
    cook_left = merge(cook_base, arm("r", 72, 42, -12), arm("l", 38, 52, 10, False), {
        "torso": r(-18, 8, 0)})
    cook_fwd = merge(cook_base, arm("r", 84, 30, 8), arm("l", 38, 52, 10, False), {
        "torso": r(-20, 0, 0)})
    cook_right = merge(cook_base, arm("r", 68, 48, 24), arm("l", 38, 52, 10, False), {
        "torso": r(-18, -8, 0)})
    c["craft_cook"] = clip("craft_cook", 1.1, False, [
        (0.0, IDLE_ARMS),
        (0.22, cook_left),
        (0.44, cook_fwd),
        (0.66, cook_right),
        (0.88, cook_left),
        (1.1, IDLE_ARMS),
    ])

    # Alchemy: holding a flask in the left hand, pouring a reagent with the right, then swirling.
    alch_base = {
        "torso": r(-10, 0, 0), "head": r(-14, 0, 0),
        "hips": rp((0, 0, 0), (0, -0.02, 0)),
    }
    alch_lift = merge(alch_base, arm("r", 88, 52, 14), arm("l", 58, 66, -6))
    alch_pour = merge(alch_base, {"upper_arm_r": r(86, 0, 4), "lower_arm_r": r(58, 0, -28), "hand_r": r(-110, 0, -45)},
                      arm("l", 58, 66, -6), {"torso": r(-12, 4, 0)})
    alch_swirl = merge(alch_base, arm("r", 64, 58, 12), arm("l", 64, 62, 8), {
        "torso": r(-8, -6, 0)})
    c["craft_alchemy"] = clip("craft_alchemy", 1.2, False, [
        (0.0, IDLE_ARMS),
        (0.26, alch_lift),
        (0.52, alch_pour),
        (0.76, alch_pour),
        (0.96, alch_swirl),
        (1.2, IDLE_ARMS),
    ])
    return c


def warden_clips():
    raised = merge(arm("r", 170, 20, 10), arm("l", 170, 20, 10), {"torso": r(12), "head": r(10), "hips": rp((0, 0, 0), (0, 0.03, 0))})
    slammed = merge(arm("r", 25, 10, 5), arm("l", 25, 10, 5), {"torso": r(-35), "head": r(-15), "hips": rp((0, 0, 0), (0, -0.14, 0)),
                                                                "upper_leg_l": r(30), "upper_leg_r": r(30), "lower_leg_l": r(-45), "lower_leg_r": r(-45)})
    return {"slam": clip("slam", 1.4, False, [
        (0.0, IDLE_ARMS), (0.6, raised, "cubic"), (0.85, slammed), (1.05, slammed), (1.4, IDLE_ARMS)],
        events=[(0.85, "hit", ""), (0.85, "vfx", "ground_slam")])}


def dummy_clips():
    return {"hit": clip("hit", 0.5, False, [
        (0.0, {"torso": r(0), "head": r(0)}),
        (0.06, {"torso": r(12), "head": r(6)}, "linear"),
        (0.2, {"torso": r(-6), "head": r(-8)}),
        (0.32, {"torso": r(3), "head": r(4)}),
        (0.5, {"torso": r(0), "head": r(0)}),
    ])}


# ---- wolf (Stage 8 worked example, docs/ART_GUIDE.md "Step by step: the wolf's clips") ----------
# On models/wolf.bqmodel: the legs hang, so +X swings a leg forward; the body points along -Z, so +X
# lifts the nose; the jaw points along -Z, so -X opens it; the tail's rest pose already hangs it
# 35 degrees down, and -X lifts it.

LEGS = [f"{p}_{s}" for p in ("leg_front", "leg_back") for s in ("l", "r")]


def wolf_clips():
    c = {}
    breathe = {"body": {"s": (1.025, 1.02, 1.0)}}
    c["idle"] = clip("idle", 2.0, True, [
        (0.0, {"body": {"s": (1, 1, 1)}, "tail": r(0, -10), "ear_r": r(0)}),
        (1.0, merge(breathe, {"tail": r(0, 10), "ear_r": r(0)})),
        (1.3, merge({"body": {"s": (1.015, 1.012, 1.0)}}, {"tail": r(0, 6), "ear_r": r(0)})),
        (1.4, merge({"body": {"s": (1.01, 1.008, 1.0)}}, {"tail": r(0, 3), "ear_r": r(0, 0, 25)}), "linear"),
        (1.55, merge({"body": {"s": (1.005, 1.004, 1.0)}}, {"tail": r(0, -2), "ear_r": r(0)})),
        (2.0, {"body": {"s": (1, 1, 1)}, "tail": r(0, -10), "ear_r": r(0)}),
    ])

    def walk_pose(phase, mid=False):
        # Diagonal pairs: front left with back right, front right with back left.
        s = 1 if phase == 0 else -1
        if mid:  # legs passing under the body; the pair that swings forward lifts its paws
            a, b = ("r", "l") if phase == 0 else ("l", "r")
            return {"leg_front_l": r(0), "leg_front_r": r(0), "leg_back_l": r(0), "leg_back_r": r(0),
                    f"paw_front_{a}": r(-35), f"paw_back_{b}": r(30),
                    "body": rp((0, 0, 0), (0, -0.02, 0)), "neck": r(-4), "tail": r(0, 6 * s)}
        return {"leg_front_l": r(22 * s), "leg_back_r": r(22 * s), "leg_front_r": r(-22 * s), "leg_back_l": r(-22 * s),
                "body": rp((0, 0, 0), (0, 0, 0)), "neck": r(2), "tail": r(0, -6 * s)}
    paws = {f"paw_{p}_{s}": r(0) for p in ("front", "back") for s in ("l", "r")}
    c["walk"] = clip("walk", 0.8, True, [
        (0.0, merge(paws, walk_pose(0))), (0.2, merge(paws, walk_pose(0, True))),
        (0.4, merge(paws, walk_pose(1))), (0.6, merge(paws, walk_pose(1, True))),
        (0.8, merge(paws, walk_pose(0)))],
        events=[(0.0, "footstep", "l"), (0.4, "footstep", "r")], ease="linear")

    reach = merge(paws, {"leg_front_l": r(42), "leg_front_r": r(36), "leg_back_l": r(-34), "leg_back_r": r(-28),
                         "body": rp((6, 0, 0), (0, 0, 0)), "neck": r(-6), "tail": r(-28)})
    flight = merge(paws, {"leg_front_l": r(10), "leg_front_r": r(5), "leg_back_l": r(-5), "leg_back_r": r(0),
                          "paw_front_l": r(-50), "paw_front_r": r(-45),
                          "body": rp((0, 0, 0), (0, 0.05, 0)), "neck": r(0), "tail": r(-30)})
    gather = merge(paws, {"leg_front_l": r(-30), "leg_front_r": r(-36), "leg_back_l": r(40), "leg_back_r": r(34),
                          "paw_back_l": r(35), "paw_back_r": r(30),
                          "body": rp((-6, 0, 0), (0, -0.02, 0)), "neck": r(8), "tail": r(-22)})
    c["run"] = clip("run", 0.5, True, [(0.0, reach), (0.15, flight), (0.3, gather), (0.42, flight), (0.5, reach)],
                    events=[(0.0, "footstep", "front"), (0.3, "footstep", "back")])

    rest = merge(paws, {n: r(0) for n in LEGS}, {"body": rp(), "neck": r(0), "head": r(0), "jaw": r(0)})
    crouch = merge(rest, {"body": rp((-4, 0, 0), (0, -0.07, 0.08)), "leg_front_l": r(12), "leg_front_r": r(12),
                          "leg_back_l": r(-12), "leg_back_r": r(-12), "paw_front_l": r(-20), "paw_front_r": r(-20),
                          "paw_back_l": r(20), "paw_back_r": r(20), "neck": r(-12), "head": r(6)})
    lunge = merge(rest, {"body": rp((6, 0, 0), (0, 0.03, -0.32)), "leg_front_l": r(48), "leg_front_r": r(42),
                         "leg_back_l": r(-34), "leg_back_r": r(-30), "neck": r(10), "head": r(-4)})
    c["attack"] = clip("attack", 0.6, False, [
        (0.0, rest), (0.2, crouch, "cubic"),
        (0.3, merge(lunge, {"jaw": r(-30)}), "linear"),
        (0.35, merge(lunge, {"jaw": r(2)})),
        (0.6, rest)],
        events=[(0.35, "hit", "")])

    c["hit"] = clip("hit", 0.3, False, [
        (0.0, {"body": rp(), "neck": r(0), "head": r(0)}),
        (0.06, {"body": rp((5, 0, 0), (0, 0, 0.07)), "neck": r(16), "head": r(10)}, "linear"),
        (0.18, {"body": rp((-2, 0, 0), (0, 0, 0.02)), "neck": r(-4), "head": r(-3)}),
        (0.3, {"body": rp(), "neck": r(0), "head": r(0)}),
    ])

    buckled = merge(paws, {"root": rp(), "body": rp((-6, 0, 0), (0, -0.18, 0)), "neck": r(-14), "head": r(-6),
                           "leg_front_l": r(-25), "leg_front_r": r(-30), "leg_back_l": r(30), "leg_back_r": r(25),
                           "paw_front_l": r(60), "paw_front_r": r(65), "paw_back_l": r(-55), "paw_back_r": r(-50),
                           "tail": r(10), "jaw": r(-10)})
    fallen = merge(buckled, {"root": rp((0, 0, 88), (0.05, 0.2, 0)), "body": rp((0, 0, 0), (0, -0.18, 0)),
                             "neck": r(-20, 0, -10), "head": r(-10),
                             "leg_front_l": r(20), "leg_front_r": r(30), "leg_back_l": r(-15), "leg_back_r": r(-25),
                             "paw_front_l": r(-20), "paw_front_r": r(-15), "paw_back_l": r(25), "paw_back_r": r(20)})
    start = merge(paws, {"root": rp(), "body": rp(), "neck": r(0), "head": r(0), "tail": r(0), "jaw": r(0)},
                  {n: r(0) for n in LEGS})
    c["death"] = clip("death", 1.0, False, [
        (0.0, start), (0.35, buckled, "cubic"),
        (0.8, merge(fallen, {"root": rp((0, 0, 94), (0.05, 0.2, 0))})),
        (1.0, fallen)],
        events=[(0.8, "sfx", "body_fall")])
    return c


def all_clips():
    out = {}
    for name, c in humanoid_clips().items():
        out["humanoid/" + name] = c
    for name, c in warden_clips().items():
        out["bone_warden/" + name] = c
    for name, c in dummy_clips().items():
        out["training_dummy/" + name] = c
    for name, c in wolf_clips().items():
        out["wolf/" + name] = c
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--editor", default=os.path.join(WORKSPACE, "cache", "build", "bin", "Dev-x64", "Editor", "Editor.exe"))
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    only = set(filter(None, args.only.split(",")))
    failures = 0
    for cid, c in all_clips().items():
        if only and cid not in only:
            continue
        js = os.path.join(OUT_JSON, cid + ".json")
        out = os.path.join(ASSETS, "animations", cid + ".bqanim")
        os.makedirs(os.path.dirname(js), exist_ok=True)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(js, "w", encoding="utf-8", newline="\n") as f:
            json.dump(c, f, indent=2)
        r = subprocess.run([args.editor, "--import", js, "--out", out], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode != 0:
            sys.stderr.write(r.stderr)
            failures += 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
