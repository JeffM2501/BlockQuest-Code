"""Writes the starter town-part stamps (docs/TOWNS.md) to assets/stamps/towns/.

    python code/tools/stampgen/town_parts.py [--assets ../assets] [--only id,id]

The output is ordinary text-layer stamps (type "town_part"), the same format the Editor's Stamp
Builder writes. This script is only a starting point: once written, edit the parts in the Stamp
Builder. Running it again overwrites them.

Conventions every part follows (the layout scripts rely on them):
  - the front door faces south (+z, the last row) as authored; ctx.facing(dir) turns it;
  - anchor y = 1: layer 0 is the floor or foundation, layer 1 the first walkable level (parts with
    water at ground level are sunk a layer, Part.sink: anchor y = 2, so the water has a floor);
  - underground parts ("underground": true) carve their own room with a stone shell, and open
    3-wide, 3-tall doorways in the middle of the sides named in their tags (door_n/e/s/w), whose
    walking level is the anchor layer.
Standard library only.
"""

import argparse
import json
import os
import sys

# Block specs: None = keep terrain, "air", a block name, or (block, shape, orient-or-height).
KEEP = None
AIR = "air"


def ramp(block, orient):
    return (block, "ramp", orient)


def outer(block, orient):
    return (block, "outer", orient)


def slab(block, height=2):
    return (block, "partial", height)


class Part:
    def __init__(self, pid, size, district, tags=(), biomes=(), underground=False, foundation="cobblestone",
                 foundation_depth=3, leveling=2, max_slope=5):
        self.id = pid
        self.sx, self.sy, self.sz = size
        self.cells = [[[KEEP for _ in range(self.sx)] for _ in range(self.sz)] for _ in range(self.sy)]
        self.district = district
        self.tags = list(tags)
        self.biomes = list(biomes)
        self.underground = underground
        self.markers = []
        self.foundation = foundation
        self.foundation_depth = 0 if underground else foundation_depth
        self.leveling = 0 if underground else leveling
        self.max_slope = max_slope
        self.anchor_y = 1

    def sink(self, block):
        """Put a solid layer of `block` under the whole part and anchor it a layer higher, so
        water in its old bottom layer has a floor inside the stamp (it never drains into the
        terrain) and still sits at ground level."""
        self.cells.insert(0, [[block for _ in range(self.sx)] for _ in range(self.sz)])
        self.sy += 1
        self.anchor_y += 1
        for m in self.markers:
            m["pos"][1] += 1

    # ---- primitives ------------------------------------------------------------------------
    def inside(self, x, y, z):
        return 0 <= x < self.sx and 0 <= y < self.sy and 0 <= z < self.sz

    def set(self, x, y, z, spec):
        if self.inside(x, y, z):
            self.cells[y][z][x] = spec

    def get(self, x, y, z):
        return self.cells[y][z][x] if self.inside(x, y, z) else KEEP

    def fill(self, x0, y0, z0, x1, y1, z1, spec):
        for y in range(min(y0, y1), max(y0, y1) + 1):
            for z in range(min(z0, z1), max(z0, z1) + 1):
                for x in range(min(x0, x1), max(x0, x1) + 1):
                    self.set(x, y, z, spec)

    def walls(self, x0, y0, z0, x1, y1, z1, spec, corner=None):
        """Hollow box sides (no floor or ceiling); corner posts in `corner` if given."""
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                self.set(x, y, z0, spec)
                self.set(x, y, z1, spec)
            for z in range(z0, z1 + 1):
                self.set(x0, y, z, spec)
                self.set(x1, y, z, spec)
            if corner:
                for (x, z) in ((x0, z0), (x1, z0), (x0, z1), (x1, z1)):
                    self.set(x, y, z, corner)

    def marker(self, mtype, pos, tag=""):
        m = {"type": mtype, "pos": list(pos)}
        if tag:
            m["tag"] = tag
        self.markers.append(m)

    def gable_roof(self, x0, z0, x1, z1, ybase, mat, wall=None, wx=None, axis="x"):
        """Gable roof over [x0..x1] x [z0..z1] (overhang included), eaves at ybase. The ridge
        runs along `axis`. `wall` fills the gable triangles in the end walls at wx = (a, b)."""
        if axis == "x":
            depth = z1 - z0 + 1
            half = depth // 2
            for k in range(half):
                y = ybase + k
                for x in range(x0, x1 + 1):
                    self.set(x, y, z1 - k, ramp(mat, "N"))
                    self.set(x, y, z0 + k, ramp(mat, "S"))
                if wall and wx:
                    for z in (z1 - k, z0 + k):
                        for xx in wx:
                            for yy in range(ybase, y):
                                if self.get(xx, yy, z) in (KEEP, AIR):
                                    self.set(xx, yy, z, wall)
            if depth % 2 == 1:
                y = ybase + half
                for x in range(x0, x1 + 1):
                    self.set(x, y, z0 + half, slab(mat, 2))
                if wall and wx:
                    for xx in wx:
                        for yy in range(ybase, y):
                            if self.get(xx, yy, z0 + half) in (KEEP, AIR):
                                self.set(xx, yy, z0 + half, wall)
        else:
            width = x1 - x0 + 1
            half = width // 2
            for k in range(half):
                y = ybase + k
                for z in range(z0, z1 + 1):
                    self.set(x1 - k, y, z, ramp(mat, "W"))
                    self.set(x0 + k, y, z, ramp(mat, "E"))
                if wall and wx:
                    for x in (x1 - k, x0 + k):
                        for zz in wx:
                            for yy in range(ybase, y):
                                if self.get(x, yy, zz) in (KEEP, AIR):
                                    self.set(x, yy, zz, wall)
            if width % 2 == 1:
                y = ybase + half
                for z in range(z0, z1 + 1):
                    self.set(x0 + half, y, z, slab(mat, 2))
                if wall and wx:
                    for zz in wx:
                        for yy in range(ybase, y):
                            if self.get(x0 + half, yy, zz) in (KEEP, AIR):
                                self.set(x0 + half, yy, zz, wall)

    def crenels(self, x0, z0, x1, z1, y, mat):
        """Battlements: every other cell of the rim at height y."""
        for x in range(x0, x1 + 1):
            for z in (z0, z1):
                if (x + z) % 2 == 0:
                    self.set(x, y, z, mat)
        for z in range(z0, z1 + 1):
            for x in (x0, x1):
                if (x + z) % 2 == 0:
                    self.set(x, y, z, mat)

    def clear_above(self, y0):
        """Carve air over the whole footprint from layer y0 up (clean space around a building)."""
        for y in range(y0, self.sy):
            for z in range(self.sz):
                for x in range(self.sx):
                    if self.cells[y][z][x] is KEEP:
                        self.cells[y][z][x] = AIR

    # ---- output ----------------------------------------------------------------------------
    def to_json(self):
        pool = "#ABDEFGHIJKMNOPQRSUVXYZabcdfghijkmnopqruvxyz0123456789@$%&*+=?!~^<>;:/|-_(){}[],'`\""
        chars = {AIR: "."}
        palette = {".": "air"}
        nxt = iter(pool)

        def char_of(spec):
            if spec is KEEP:
                return " "
            key = spec if isinstance(spec, str) else tuple(spec)
            if key not in chars:
                c = next(nxt)
                chars[key] = c
                if isinstance(spec, str):
                    palette[c] = spec
                else:
                    block, shape, extra = spec
                    v = {"block": block, "shape": shape}
                    if shape == "partial":
                        v["height"] = extra
                    else:
                        v["orient"] = extra
                    palette[c] = v
            return chars[key]

        layers = []
        for y in range(self.sy):
            rows = []
            for z in range(self.sz):
                rows.append("".join(char_of(self.cells[y][z][x]) for x in range(self.sx)))
            layers.append(rows)

        town = {"district": self.district}
        if self.tags:
            town["tags"] = self.tags
        if self.biomes:
            town["biomes"] = self.biomes
        if self.underground:
            town["underground"] = True
        blend = {"foundation_depth": self.foundation_depth, "leveling_radius": self.leveling, "use_ramps": True}
        if self.foundation and not self.underground:
            blend["foundation_block"] = self.foundation
        meta = [
            ("id", json.dumps(self.id)),
            ("type", json.dumps("town_part")),
            ("size", json.dumps([self.sx, self.sy, self.sz])),
            ("anchor", json.dumps([self.sx // 2, self.anchor_y, self.sz // 2])),
            ("blend", json.dumps(blend, separators=(", ", ": ")).replace("{", "{ ").replace("}", " }")),
            ("placement", json.dumps({"biomes": [], "weight": 1, "max_slope": self.max_slope}, separators=(", ", ": "))
             .replace("{", "{ ").replace("}", " }")),
        ]
        out = "{\n"
        for k, v in meta:
            out += f'  "{k}": {v},\n'
        if self.markers:
            out += '  "markers": [\n'
            out += ",\n".join("    " + json.dumps(m, separators=(", ", ": ")).replace("{", "{ ").replace("}", " }")
                              for m in self.markers)
            out += "\n  ],\n"
        else:
            out += '  "markers": [],\n'
        out += '  "town": ' + json.dumps(town, separators=(", ", ": ")).replace("{", "{ ").replace("}", " }") + ",\n"
        out += '  "palette": {\n'
        out += ",\n".join(f"    {json.dumps(k)}: {json.dumps(v, separators=(', ', ': ')) if isinstance(v, dict) else json.dumps(v)}"
                          for k, v in palette.items())
        out += "\n  },\n"
        out += '  "layers": [\n'
        out += ",\n".join("    [\n" + ",\n".join("      " + json.dumps(r) for r in layer) + "\n    ]" for layer in layers)
        out += "\n  ]\n}\n"
        return out


# ---- surface buildings --------------------------------------------------------------------------

def house(pid, w, d, wall_h=3, roof="thatch", wall="wood_planks", post="stripped_log", floor="planks_dark",
          district="house", tags=("house",), biomes=(), npc=None, light="torch", door_w=1, extras=None):
    """A timber house: cobble footing, plank walls on log posts, gable roof with a 1-cell overhang."""
    sx, sz = w + 2, d + 2                      # +1 overhang each side
    roof_h = (sz // 2) + 1
    p = Part(pid, (sx, 1 + wall_h + roof_h + 1, sz), district, tags, biomes)
    x0, z0, x1, z1 = 1, 1, sx - 2, sz - 2      # wall rectangle
    p.clear_above(1)
    p.fill(x0, 0, z0, x1, 0, z1, "cobblestone")
    p.fill(x0 + 1, 0, z0 + 1, x1 - 1, 0, z1 - 1, floor)
    p.walls(x0, 1, z0, x1, wall_h, z1, wall, corner=post)
    # Door in the front (south) wall, windows on the sides.
    cx = (x0 + x1) // 2
    for i in range(door_w):
        dx = cx - door_w // 2 + i
        p.set(dx, 1, z1, AIR)
        p.set(dx, 2, z1, AIR)
    if (x1 - x0) >= 6:
        for wx in (x0 + 2, x1 - 2):
            if abs(wx - cx) > door_w // 2 + 1:
                p.set(wx, 2, z1, AIR)
    for wz in range(z0 + 2, z1 - 1, 3):
        p.set(x0, 2, wz, AIR)
        p.set(x1, 2, wz, AIR)
    # Ceiling beam line and roof.
    p.gable_roof(0, 0, sx - 1, sz - 1, wall_h + 1, roof, wall=wall, wx=(x0, x1))
    if light:
        p.set(x0 + 1, 1, z0 + 1, light)
        p.set(cx + door_w // 2 + 1, 1, z1 + 1, "torch") if door_w < 3 else None
    if npc:
        p.marker("npc_anchor", (cx, 1, z0 + 2), npc)
    if extras:
        extras(p, x0, z0, x1, z1)
    return p


def desert_house(pid, w, d, tags=("house",), npc=None, storeys=1, extras=None, district="house"):
    """Flat-roofed sandstone house with a parapet and a roof terrace (desert only)."""
    sx, sz = w, d
    hgt = 1 + 3 * storeys + 2
    p = Part(pid, (sx, hgt + 1, sz), district, tags, ("desert",), foundation="sandstone_bricks")
    p.clear_above(1)
    p.fill(0, 0, 0, sx - 1, 0, sz - 1, "sandstone_bricks")
    top = 3 * storeys
    p.walls(0, 1, 0, sx - 1, top, sz - 1, "sandstone", corner="sandstone_bricks")
    p.fill(0, top + 1, 0, sx - 1, top + 1, sz - 1, "sandstone_tiles")
    p.crenels(0, 0, sx - 1, sz - 1, top + 2, "sandstone_bricks")
    cx = sx // 2
    p.set(cx, 1, sz - 1, AIR)
    p.set(cx, 2, sz - 1, AIR)
    p.set(1, 2, sz - 1, AIR) if sx > 6 else None
    p.set(sx - 2, 2, sz - 1, AIR) if sx > 6 else None
    p.set(0, 2, sz // 2, AIR)
    p.set(sx - 1, 2, sz // 2, AIR)
    p.set(1, 1, 1, "lantern")
    # Awning over the door.
    for x in range(cx - 1, cx + 2):
        p.set(x, 3, sz, "cloth_yellow") if p.inside(x, 3, sz) else None
    if npc:
        p.marker("npc_anchor", (cx, 1, 2), npc)
    if extras:
        extras(p)
    return p


def longhouse(pid):
    """Snow longhouse: log walls, steep slate roof down to the ground line, a hearth inside."""
    w, d = 13, 7
    sx, sz = w + 2, d + 2
    p = Part(pid, (sx, 10, sz), "house", ("house", "longhouse"), ("snow",))
    p.clear_above(1)
    p.fill(1, 0, 1, sx - 2, 0, sz - 2, "cobblestone")
    p.fill(2, 0, 2, sx - 3, 0, sz - 3, "planks_dark")
    p.walls(1, 1, 1, sx - 2, 2, sz - 2, "pine_log")
    p.gable_roof(0, 0, sx - 1, sz - 1, 3, "slate_tiles", wall="planks_dark", wx=(1, sx - 2))
    cx = sx // 2
    p.set(cx, 1, sz - 2, AIR)
    p.set(cx, 2, sz - 2, AIR)
    p.set(cx, 1, sz // 2, "campfire")
    p.set(2, 1, 2, "lantern")
    p.set(sx - 3, 1, 2, "lantern")
    p.set(cx + 1, 1, sz - 1, "torch")
    return p


def market_stall(pid, vendor, cloth):
    """Open stall: log posts, a plank counter at half height, a cloth awning sloping to the front."""
    p = Part(pid, (7, 6, 6), "market", ("stall", vendor), leveling=1, foundation_depth=2, max_slope=4)
    p.clear_above(1)
    p.fill(0, 0, 0, 6, 0, 5, "cobblestone")
    for (x, z) in ((0, 0), (6, 0), (0, 4), (6, 4)):
        p.fill(x, 1, z, x, 3, z, "stripped_log")
    for x in range(1, 6):
        p.set(x, 1, 3, slab("wood_planks", 2))   # counter
        p.set(x, 1, 0, "wood_planks")            # back shelf
        p.set(x, 2, 0, slab("wood_planks", 1))
    p.set(1, 2, 0, "lantern")
    for x in range(0, 7):
        p.set(x, 4, 0, cloth)
        p.set(x, 4, 1, cloth)
        p.set(x, 4, 2, ramp(cloth, "N"))
        p.set(x, 4, 3, ramp(cloth, "N"))
    p.set(0, 4, 4, ramp(cloth, "N"))
    p.set(6, 4, 4, ramp(cloth, "N"))
    for x in range(1, 6):
        p.set(x, 4, 4, ramp(cloth, "N"))
    p.marker("npc_anchor", (3, 1, 1), vendor)
    return p


def well():
    p = Part("market_well", (5, 6, 5), "market", ("centerpiece", "well"), leveling=1, foundation_depth=2)
    p.clear_above(1)
    p.fill(0, 0, 0, 4, 0, 4, "cobblestone")
    p.walls(0, 1, 0, 4, 1, 4, "stone_bricks")
    p.fill(1, 0, 1, 3, 0, 3, "stone_bricks")
    for (x, z) in ((0, 0), (4, 0), (0, 4), (4, 4)):
        p.fill(x, 2, z, x, 3, z, "stripped_log")
    p.gable_roof(0, 0, 4, 4, 4, "wood_planks")
    p.set(2, 2, 2, "lantern")
    p.fill(1, 0, 1, 3, 0, 3, "water")              # the water down the shaft
    p.sink("cobblestone")
    return p


def small_well():
    """A plain roofed well for the streets: a stone ring over water, two posts and a little roof."""
    p = Part("well", (3, 5, 3), "water", ("well", "water"), leveling=1, foundation_depth=2)
    p.clear_above(1)
    p.fill(0, 0, 0, 2, 0, 2, "cobblestone")
    p.set(1, 0, 1, "water")
    p.walls(0, 1, 0, 2, 1, 2, "stone_bricks")
    p.set(1, 1, 1, AIR)
    for x in (0, 2):
        p.set(x, 2, 1, "stripped_log")
        p.set(x, 3, 1, "stripped_log")
    for z in range(3):
        p.set(1, 3, z, slab("wood_planks", 2) if z != 1 else "wood_planks")
    p.sink("cobblestone")
    for x in (0, 2):
        p.set(x, 4, 0, AIR)
    p.fill(0, 4, 0, 2, 4, 0, ramp("wood_planks", "S"))
    p.fill(0, 4, 2, 2, 4, 2, ramp("wood_planks", "N"))
    p.fill(0, 4, 1, 2, 4, 1, slab("wood_planks", 2))
    return p


def town_sign():
    """A signpost by the road into town: a 5 x 2 m board of light planks on two posts, under a dark
    cap. The client writes the town's name on both faces of the board (layers 3-4, the whole
    width; docs/TOWNS.md "Signposts"), so keep the board where it is if you change the look."""
    p = Part("town_sign", (5, 6, 1), "civic", ("sign",), leveling=3, foundation_depth=4)
    p.clear_above(1)
    for x in (0, 4):
        p.set(x, 0, 0, "cobblestone")
        p.fill(x, 1, 0, x, 2, 0, "stripped_log")
    p.fill(0, 3, 0, 4, 4, 0, "beech_planks")
    p.fill(0, 5, 0, 4, 5, 0, slab("planks_dark", 1))
    return p


def fountain():
    """A square's fountain: a sunken pool in a low stone rim, a pillar with a brimming bowl on
    top, and lanterns on the rim's corners."""
    s = 7
    p = Part("fountain", (s, 6, s), "water", ("centerpiece", "fountain", "water"), leveling=1, foundation="stone_bricks",
             foundation_depth=2)
    p.clear_above(1)
    p.fill(0, 0, 0, s - 1, 0, s - 1, "stone_bricks")
    p.fill(1, 0, 1, s - 2, 0, s - 2, "water")       # the pool, its surface level with the ground
    p.walls(0, 1, 0, s - 1, 1, s - 1, slab("stone_bricks", 2))
    for (x, z) in ((0, 0), (s - 1, 0), (0, s - 1), (s - 1, s - 1)):
        p.set(x, 1, z, "stone_bricks")
        p.set(x, 2, z, "lantern")
    c = s // 2
    p.fill(c, 0, c, c, 3, c, "marble_bricks")      # the pillar
    p.fill(c - 1, 4, c - 1, c + 1, 4, c + 1, "marble_bricks")
    p.set(c, 4, c, "water")                        # the bowl, brimming
    p.sink("stone_bricks")
    return p


def garden_pond():
    """A small pond among the houses: rounded, its surface level with the ground, a mossy stone
    edge with gaps for the grass, and reeds and ferns round it."""
    w, d = 9, 7
    p = Part("garden_pond", (w, 3, d), "water", ("pond", "water"), leveling=2, foundation="dirt", foundation_depth=2)
    p.clear_above(1)
    p.fill(0, 0, 0, w - 1, 0, d - 1, "dirt")
    # The 7 x 5 middle less its corners, in layer 0: the surface sits at ground level.
    for z in range(1, d - 1):
        for x in range(1, w - 1):
            if (x in (1, w - 2)) and (z in (1, d - 2)):
                continue
            p.set(x, 0, z, "water")
    edge = [(x, z) for z in range(d) for x in range(w) if p.get(x, 0, z) == "dirt"]
    for i, (x, z) in enumerate(edge):
        p.set(x, 0, z, "mossy_cobblestone" if i % 3 != 1 else "grass")
    for (x, z, plant) in ((0, 1, "sedge"), (0, 4, "fern"), (w - 1, 2, "sedge"), (w - 1, 5, "fern"), (3, 0, "sedge"),
                          (6, d - 1, "sedge"), (1, 1, "fern"), (w - 2, d - 2, "forget_me_not")):
        p.set(x, 1, z, plant)
    p.sink("dirt")
    return p


def temple_small():
    w, d = 11, 15
    p = Part("temple_small", (w + 2, 12, d + 2), "temple", ("temple", "shrine"), max_slope=5)
    p.clear_above(1)
    x0, z0, x1, z1 = 1, 1, w, d
    p.fill(0, 0, 0, w + 1, 0, d + 1, "stone_bricks")
    p.fill(x0, 1, z0, x1, 1, z1, "marble")  # raised floor (one step)
    for x in range(x0, x1 + 1):
        p.set(x, 1, z1 + 1, slab("stone_bricks", 2))  # front step
    p.walls(x0, 2, z0, x1, 5, z1, "marble_bricks", corner="stone_bricks")
    cx = (x0 + x1) // 2
    for y in (2, 3, 4):
        for dx in (-1, 0, 1):
            p.set(cx + dx, y, z1, AIR)
    for wz in range(z0 + 3, z1 - 2, 3):
        p.set(x0, 4, wz, AIR)
        p.set(x1, 4, wz, AIR)
    p.gable_roof(0, 0, w + 1, d + 1, 6, "slate_tiles", wall="marble_bricks", wx=(x0, x1), axis="z")
    # Altar and lights.
    p.fill(cx - 1, 2, z0 + 2, cx + 1, 2, z0 + 2, "marble_bricks")
    p.set(cx, 3, z0 + 2, "crystal")
    for z in range(z0 + 4, z1 - 1, 3):
        p.set(x0 + 1, 2, z, "lantern")
        p.set(x1 - 1, 2, z, "lantern")
    p.set(cx - 2, 2, z1 + 1, "torch")
    p.set(cx + 2, 2, z1 + 1, "torch")
    p.marker("npc_anchor", (cx, 2, z0 + 4), "priest_npc")
    p.marker("custom", (cx, 2, z0 + 3), "altar")
    return p


def temple_large():
    w, d = 17, 23
    p = Part("temple_large", (w + 4, 16, d + 4), "temple", ("temple", "cathedral", "city"), max_slope=5)
    p.clear_above(1)
    x0, z0, x1, z1 = 2, 2, w + 1, d + 1
    p.fill(0, 0, 0, w + 3, 0, d + 3, "stone_bricks")
    p.fill(1, 1, 1, w + 2, 1, d + 2, "marble")
    p.walls(x0, 2, z0, x1, 8, z1, "marble_bricks", corner="marble")
    cx = (x0 + x1) // 2
    for y in range(2, 7):
        for dx in (-1, 0, 1):
            p.set(cx + dx, y, z1, AIR)
    for wz in range(z0 + 3, z1 - 2, 4):
        for y in (4, 5, 6):
            p.set(x0, y, wz, AIR)
            p.set(x1, y, wz, AIR)
    # Columns down the nave.
    for z in range(z0 + 4, z1 - 3, 4):
        for x in (x0 + 4, x1 - 4):
            p.fill(x, 2, z, x, 8, z, "marble")
    p.gable_roof(1, 1, w + 2, d + 2, 9, "slate_tiles", wall="marble_bricks", wx=(x0, x1), axis="z")
    p.fill(cx - 2, 2, z0 + 2, cx + 2, 2, z0 + 3, "marble_bricks")
    p.set(cx, 3, z0 + 2, "crystal")
    p.set(cx - 2, 3, z0 + 2, "lantern")
    p.set(cx + 2, 3, z0 + 2, "lantern")
    for z in range(z0 + 2, z1 - 1, 4):
        p.set(x0 + 1, 2, z, "lantern")
        p.set(x1 - 1, 2, z, "lantern")
    for (x, z) in ((cx - 3, z1 + 1), (cx + 3, z1 + 1)):
        p.set(x, 2, z, "torch")
    p.marker("npc_anchor", (cx, 2, z0 + 5), "priest_npc")
    p.marker("npc_anchor", (cx - 3, 2, z0 + 7), "priest_npc")
    p.marker("custom", (cx, 2, z0 + 4), "altar")
    return p


def workshop(pid, station, trainer, tags, roof="thatch", light="lantern", w=11, d=9, extras=None):
    """Open-fronted workshop: three walls, a roof on posts, the station and its trainer."""
    sx, sz = w + 2, d + 2
    p = Part(pid, (sx, 4 + sz // 2 + 2, sz), "crafting", tags)
    p.clear_above(1)
    x0, z0, x1, z1 = 1, 1, sx - 2, sz - 2
    p.fill(x0, 0, z0, x1, 0, z1, "cobblestone")
    p.walls(x0, 1, z0, x1, 3, z1, "wood_planks", corner="stripped_log")
    for x in range(x0 + 1, x1):
        for y in (1, 2, 3):
            p.set(x, y, z1, AIR)        # open front
    p.set(x0 + 3, 3, z1, "wood_planks")
    p.set(x1 - 3, 3, z1, "wood_planks")
    p.gable_roof(0, 0, sx - 1, sz - 1, 4, roof, wall="wood_planks", wx=(x0, x1))
    cx = (x0 + x1) // 2
    p.marker("crafting_station", (cx, 1, z0 + 1), station)
    p.marker("npc_anchor", (cx, 1, z0 + 3), trainer)
    p.set(x0 + 1, 1, z0 + 1, light)
    p.set(x1 - 1, 1, z1 - 1, "torch")
    if extras:
        extras(p, x0, z0, x1, z1)
    return p


def smithy():
    def extras(p, x0, z0, x1, z1):
        # Chimney over the forge, an anvil-ish block, coal and ore heaps.
        cx = (x0 + x1) // 2
        for y in range(4, p.sy):
            p.set(cx, y, z0, "stone_bricks")
        p.set(cx + 2, 1, z0 + 1, "stone_bricks")
        p.set(cx - 2, 1, z0 + 1, slab("stone_bricks", 3))
        p.set(x1 - 1, 1, z0 + 1, "coal_ore")
        p.set(x0 + 1, 1, z1 - 1, "iron_ore")
        p.set(x0 + 2, 1, z0 + 1, "workbench")
        p.marker("npc_anchor", (cx + 2, 1, z0 + 4), "metal_merchant")
    return workshop("smithy", "forge", "smith_trainer", ("smith", "trainer"), roof="slate_tiles", extras=extras)


def carpentry():
    def extras(p, x0, z0, x1, z1):
        p.fill(x1 - 1, 1, z0 + 1, x1 - 1, 2, z0 + 3, "stripped_log")    # timber stack
        p.set(x0 + 1, 1, z1 - 2, slab("wood_planks", 2))
        p.set(x0 + 2, 1, z1 - 2, slab("wood_planks", 2))
    return workshop("carpentry", "workbench", "carpenter_trainer", ("carpenter", "trainer"), w=9, d=9, extras=extras)


def tailor_shop():
    def extras(p, x0, z0, x1, z1):
        p.set(x0 + 1, 1, z0 + 2, "cloth_red")
        p.set(x0 + 1, 1, z0 + 3, "cloth_blue")
        p.set(x1 - 1, 1, z0 + 2, "cloth_green")
    return workshop("tailor_shop", "workbench", "tailor", ("tailor", "shop"), w=9, d=7, extras=extras)


def enchanter_tower():
    w = 9
    p = Part("enchanter_tower", (w, 15, w), "crafting", ("enchanter", "trainer", "tower"))
    p.clear_above(1)
    p.fill(0, 0, 0, w - 1, 0, w - 1, "stone_bricks")
    p.walls(0, 1, 0, w - 1, 9, w - 1, "marble_bricks", corner="stone_bricks")
    p.fill(1, 0, 1, w - 2, 0, w - 2, "marble")
    c = w // 2
    p.set(c, 1, w - 1, AIR)
    p.set(c, 2, w - 1, AIR)
    for y in (4, 7):
        for (x, z) in ((0, c), (w - 1, c), (c, 0)):
            p.set(x, y, z, AIR)
    p.fill(0, 10, 0, w - 1, 10, w - 1, "stone_bricks")
    p.crenels(0, 0, w - 1, w - 1, 11, "stone_bricks")
    # Pointed roof cap.
    p.gable_roof(1, 1, w - 2, w - 2, 11, "slate_tiles")
    p.marker("crafting_station", (c, 1, 2), "runeforge")
    p.marker("npc_anchor", (c, 1, 4), "enchanter_trainer")
    p.set(1, 1, 1, "crystal")
    p.set(w - 2, 1, 1, "crystal")
    p.set(1, 1, w - 2, "lantern")
    p.marker("npc_anchor", (c - 2, 1, 5), "jeweler")
    return p


def farm_field(pid, crop, w=13, d=9):
    p = Part(pid, (w, 3, d), "farm", ("field", crop), leveling=2, foundation="dirt", foundation_depth=2, max_slope=4)
    p.clear_above(1)
    p.fill(0, 0, 0, w - 1, 0, d - 1, "dirt")
    p.walls(0, 1, 0, w - 1, 1, d - 1, slab("wood_planks", 2))
    p.set(w // 2, 1, d - 1, AIR)  # gate
    for z in range(1, d - 1):
        for x in range(1, w - 1):
            if z % 3 == 2:
                p.set(x, 0, z, "gravel")         # path between rows
            else:
                p.set(x, 0, z, "farmland")
                p.set(x, 1, z, "wheat_crop" if crop == "wheat" else "carrot_crop")
    p.set(0, 2, 0, "torch")
    return p


def farmhouse():
    return house("farmhouse", 9, 7, npc="farmer_npc", district="farm", tags=("farmhouse",))


def barn():
    def extras(p, x0, z0, x1, z1):
        cx = (x0 + x1) // 2
        for dx in (-1, 0, 1):
            for y in (1, 2, 3):
                p.set(cx + dx, y, z1, AIR)
        p.fill(x0 + 1, 1, z0 + 1, x0 + 2, 2, z0 + 2, "thatch")
        p.fill(x1 - 2, 1, z0 + 1, x1 - 1, 1, z0 + 2, "thatch")
    return house("barn", 11, 9, wall_h=4, wall="planks_dark", district="farm", tags=("barn",), light="lantern", extras=extras)


# Ranches (docs/TOWNS.md "Ranches"): a fenced paddock with a shelter, hay bales and a trough, and a
# herd of npc animals (creatures.json: cow, sheep, horse) on npc_anchor markers. Their patrol_radius
# keeps them near their marker and they never jump (GameServerAI.cpp), and the rails are 0.75 m,
# over the 0.51 m a creature can step. The gate gap lets farmhands in.
RANCH_HERDS = {
    "cows": ("cow", [(6, 5), (10, 6), (7, 8)]),
    "sheep": ("sheep", [(6, 5), (9, 5), (6, 8), (10, 8)]),
    "horses": ("horse", [(6, 6), (9, 7)]),
}


def ranch(herd, w=15, d=13):
    animal, spots = RANCH_HERDS[herd]
    p = Part("ranch_" + herd, (w, 4, d), "farm", ("ranch", herd), leveling=2, foundation="dirt", foundation_depth=2, max_slope=4)
    p.clear_above(1)
    gx = w // 2
    p.fill(0, 0, 0, w - 1, 0, d - 1, "grass")
    p.fill(gx - 1, 0, d - 3, gx + 1, 0, d - 1, "dirt")   # the trodden way in
    p.fill(1, 0, 1, 4, 0, 3, "cobblestone")              # the shelter's floor
    for x, z in ((10, 3), (11, 3), (11, 4)):
        p.set(x, 0, z, "dirt")                           # mud by the trough
    # The fence: rails, log posts every 4 m and by the gate; the corner and gate posts are 2 high.
    p.walls(0, 1, 0, w - 1, 1, d - 1, slab("beech_planks", 2))
    for x in range(0, w, 4):
        p.set(x, 1, 0, "stripped_log")
        p.set(x, 1, d - 1, "stripped_log")
    for z in range(0, d, 4):
        p.set(0, 1, z, "stripped_log")
        p.set(w - 1, 1, z, "stripped_log")
    for x, z in ((0, 0), (w - 1, 0), (0, d - 1), (w - 1, d - 1), (gx - 1, d - 1), (gx + 1, d - 1)):
        p.fill(x, 1, z, x, 2, z, "stripped_log")
    p.set(gx, 1, d - 1, AIR)                             # the gate
    p.set(gx - 1, 3, d - 1, "torch")
    p.set(gx + 1, 3, d - 1, "torch")
    # A lean-to shelter in the back corner: two walls, a post and a thatch roof.
    p.fill(1, 1, 1, 4, 2, 1, "planks_dark")
    p.fill(1, 1, 1, 1, 2, 3, "planks_dark")
    p.fill(4, 1, 3, 4, 2, 3, "stripped_log")
    p.fill(0, 3, 0, 5, 3, 4, slab("thatch", 1))
    # Hay bales and a trough along the back fence.
    for x, z in ((12, 1), (13, 1), (13, 2)):
        p.set(x, 1, z, "hay_bale")
    p.set(13, 2, 1, "hay_bale")
    p.fill(8, 1, 1, 10, 1, 1, slab("wood_planks", 1))
    for x, z in spots:
        p.marker("npc_anchor", (x, 1, z), animal)
    return p


def guild_hall(pid, tags, banner, npc, station=None, w=13, d=11):
    def extras(p, x0, z0, x1, z1):
        cx = (x0 + x1) // 2
        for y in (1, 2, 3):
            p.set(cx - 1, y, z1, AIR)
            p.set(cx + 1, y, z1, AIR)
            p.set(cx, 3, z1, AIR)
        # Banners either side of the door, a long table, a chest of guild loot.
        for x in (cx - 3, cx + 3):
            p.set(x, 3, z1 + 1, banner)
            p.set(x, 2, z1 + 1, banner)
        for z in range(z0 + 3, z1 - 2):
            p.set(cx, 1, z, slab("wood_planks", 3))
        p.marker("loot_chest", (x1 - 1, 1, z0 + 1), "loot_outpost_t1")
        if station:
            p.marker("crafting_station", (x0 + 1, 1, z0 + 2), station)
        p.set(x0 + 1, 1, z1 - 1, "lantern")
        p.set(x1 - 1, 1, z1 - 1, "lantern")
    return house(pid, w, d, wall_h=4, roof="slate_tiles", wall="stone_bricks", post="stone_bricks", district="guild", tags=tags,
                 npc=npc, light="lantern", extras=extras)


def company_hall(pid="company_hall", w=11, d=9):
    """Stage 12: a hall a player company leases from the Hall Clerk who stands inside. A copy of the
    guild hall's look for the art agent to restyle: green banners, a long table, the company vault
    block in the back corner (milestone 10 opens it) and no loot."""
    def extras(p, x0, z0, x1, z1):
        cx = (x0 + x1) // 2
        for y in (1, 2, 3):
            p.set(cx - 1, y, z1, AIR)
            p.set(cx + 1, y, z1, AIR)
            p.set(cx, 3, z1, AIR)
        for x in (cx - 3, cx + 3):
            p.set(x, 3, z1 + 1, "cloth_green")
            p.set(x, 2, z1 + 1, "cloth_green")
        for z in range(z0 + 4, z1 - 1):
            p.set(cx, 1, z, slab("wood_planks", 3))
        p.set(x1 - 1, 1, z0 + 1, "company_vault")
        p.set(x0 + 1, 1, z1 - 1, "lantern")
        p.set(x1 - 1, 1, z1 - 1, "lantern")
    return house(pid, w, d, wall_h=4, roof="slate_tiles", wall="stone_bricks", post="stone_bricks", district="guild",
                 tags=("company_hall",), npc="hall_clerk", light="lantern", extras=extras)


def inn():
    def extras(p, x0, z0, x1, z1):
        p.set((x0 + x1) // 2, 1, z0 + 1, "campfire")
        for z in range(z0 + 3, z1 - 1, 2):
            p.set(x0 + 2, 1, z, slab("wood_planks", 3))
            p.set(x1 - 2, 1, z, slab("wood_planks", 3))
        p.marker("npc_anchor", (x1 - 2, 1, z0 + 2), "general_store")
    return house("inn", 13, 11, wall_h=4, district="civic", tags=("inn",), light="lantern", extras=extras)


def guard_tower(pid="guard_tower", w=7, h=10, district="guard", tags=("tower", "guard"), mat="stone_bricks", guards=2,
                door=True):
    """A square tower with a ramp stair spiralling up the inside walls to a deck at layer h, a
    parapet and battlements above it. `door=False` leaves the ground floor shut (reached only by
    the stair from the deck)."""
    p = Part(pid, (w, h + 3, w), district, tags, max_slope=5)
    p.clear_above(1)
    p.fill(0, 0, 0, w - 1, 0, w - 1, mat)
    p.walls(0, 1, 0, w - 1, h + 1, w - 1, mat)
    p.fill(1, h, 1, w - 2, h, w - 2, mat)          # deck
    p.crenels(0, 0, w - 1, w - 1, h + 2, mat)
    c = w // 2
    if door:
        p.set(c, 1, w - 1, AIR)
        p.set(c, 2, w - 1, AIR)
    # The inner ring, clockwise from beside the door (the cell inside the door stays free).
    lo, hi = 1, w - 2
    ring = [(x, hi) for x in range(c + 1, hi + 1)] + [(hi, z) for z in range(hi - 1, lo - 1, -1)] +            [(x, lo) for x in range(hi - 1, lo - 1, -1)] + [(lo, z) for z in range(lo + 1, hi)]
    dirs = {(1, 0): "E", (-1, 0): "W", (0, 1): "S", (0, -1): "N"}
    level = 1          # walking level (layer of the air cell a walker stands in)
    steps = []
    for i, (x, z) in enumerate(ring):
        if level > h:
            break
        if i + 1 >= len(ring):
            break
        nx, nz = ring[i + 1]
        px, pz = ring[i - 1] if i > 0 else (x - 1, z)
        d_in, d_out = (x - px, z - pz), (nx - x, nz - z)
        for yy in range(1, level):
            p.set(x, yy, z, mat)
        if d_in != d_out:
            p.set(x, level, z, AIR)             # landing at a corner
        else:
            p.set(x, level, z, ramp(mat, dirs[d_out]))
            level += 1
        steps.append((x, z, level))
    # Headroom: open the deck over the last steps, so the stair comes out on top of it.
    for (x, z, lvl) in steps:
        if lvl >= h - 1:
            for y in range(lvl, h + 1):
                if p.get(x, y, z) == mat:
                    p.set(x, y, z, AIR)
    p.set(c, 1, c, "lantern")
    if guards >= 1:
        p.marker("npc_anchor", (c, h + 1, c), "town_guard")
    if guards >= 2:
        p.marker("npc_anchor", (c + 1, 1, c - 1), "town_guard")
    return p


def barracks():
    def extras(p, x0, z0, x1, z1):
        for x in range(x0 + 2, x1 - 1, 2):
            p.set(x, 1, z0 + 1, slab("cloth_red", 2))   # bunks
        p.marker("npc_anchor", ((x0 + x1) // 2 - 2, 1, z1 + 1), "town_guard")
        p.marker("npc_anchor", ((x0 + x1) // 2 + 2, 1, z1 + 1), "town_guard")
        p.marker("loot_chest", (x1 - 1, 1, z1 - 1), "loot_outpost_t1")
    return house("barracks", 13, 9, wall_h=4, roof="slate_tiles", wall="stone_bricks", post="stone_bricks", district="guard",
                 tags=("barracks",), light="lantern", extras=extras)


# ---- walls -----------------------------------------------------------------------------------

WALL_H = 6


def wall_segment(length):
    """A straight curtain wall along x, 3 thick, with a walk on top and battlements."""
    p = Part(f"wall_{length}", (length, WALL_H + 3, 3), "wall", ("segment", f"len{length}"), leveling=2, max_slope=6)
    p.fill(0, 0, 0, length - 1, WALL_H, 2, "stone_bricks")
    p.fill(0, WALL_H + 1, 0, length - 1, WALL_H + 1, 2, AIR)
    for x in range(length):
        if x % 2 == 0:
            p.set(x, WALL_H + 1, 0, "stone_bricks")
            p.set(x, WALL_H + 1, 2, "stone_bricks")
    p.fill(0, WALL_H + 2, 0, length - 1, WALL_H + 2, 2, AIR)
    return p


def wall_gate():
    """Gatehouse: a 5-wide, 5-tall passage (front = south), towers either side, guards."""
    w, d = 15, 7
    p = Part("wall_gate", (w, WALL_H + 6, d), "wall", ("gate",), leveling=2, max_slope=5)
    p.clear_above(1)
    p.fill(0, 0, 0, w - 1, WALL_H + 2, d - 1, "stone_bricks")
    c = w // 2
    p.fill(c - 2, 1, 0, c + 2, 5, d - 1, AIR)
    p.fill(c - 2, 0, 0, c + 2, 0, d - 1, "cobblestone")
    # Tower tops either side.
    p.fill(0, WALL_H + 3, 0, 4, WALL_H + 3, d - 1, "stone_bricks")
    p.fill(w - 5, WALL_H + 3, 0, w - 1, WALL_H + 3, d - 1, "stone_bricks")
    p.crenels(0, 0, 4, d - 1, WALL_H + 4, "stone_bricks")
    p.crenels(w - 5, 0, w - 1, d - 1, WALL_H + 4, "stone_bricks")
    # Ramps up from the rampart walk (standing on layer WALL_H + 1, the wall segments' walk) to the
    # tower tops, in the three middle rows where the 3-thick wall meets each end.
    top = WALL_H + 4                                   # standing layer on the tower tops
    for z in range(c_row := d // 2 - 1, c_row + 3):
        for (x, orient) in ((0, "E"), (w - 1, "W")):
            step = 1 if orient == "E" else -1
            for i in range(top - (WALL_H + 1)):        # one ramp a cell, a layer higher each time
                xx, yy = x + step * i, WALL_H + 1 + i
                p.set(xx, yy, z, ramp("stone_bricks", orient))
                p.fill(xx, yy + 1, z, xx, top, z, AIR)
    p.fill(5, WALL_H + 3, 0, w - 6, WALL_H + 3, d - 1, AIR)
    for x in range(5, w - 5):
        if x % 2 == 1:
            p.set(x, WALL_H + 3, 0, "stone_bricks")
            p.set(x, WALL_H + 3, d - 1, "stone_bricks")
    for x in (c - 3, c + 3):
        p.set(x, 1, d, "torch") if p.inside(x, 1, d) else None
    p.set(c - 3, 4, d - 1, "lantern")
    p.set(c + 3, 4, d - 1, "lantern")
    p.marker("npc_anchor", (c - 2, 1, d - 1), "town_guard")
    p.marker("npc_anchor", (c + 2, 1, d - 1), "town_guard")
    return p


def wall_corner():
    """The corner tower. The walls meet its east and south sides (wall_ring turns it to suit each
    corner): there the parapet is cut and a ramp climbs from the rampart walk (layer WALL_H + 1) to
    the deck. The ground-floor door would open into a wall, so there is none."""
    w, h = 7, WALL_H + 2
    p = guard_tower("wall_tower", w=w, h=h, district="wall", tags=("corner", "tower"), guards=1, door=False)
    c = w // 2
    for k in (-1, 0, 1):
        for (x, z, orient) in ((w - 1, c + k, "W"), (c + k, w - 1, "N")):
            p.set(x, WALL_H + 1, z, ramp("stone_bricks", orient))
            p.fill(x, WALL_H + 2, z, x, h + 2, z, AIR)
    return p


# ---- the mountain hold (underground) ----------------------------------------------------------

def room(pid, w, d, h, district, tags, doors, floor="granite_bricks", shell="basalt_bricks", extras=None):
    """An underground room: carved interior with a stone shell, doorways on the named sides."""
    p = Part(pid, (w, h + 3, d), district, list(tags) + [f"door_{s.lower()}" for s in doors], ("mountains", "hills"),
             underground=True)
    p.fill(0, 0, 0, w - 1, h + 2, d - 1, shell)
    p.fill(1, 1, 1, w - 2, h, d - 2, AIR)
    p.fill(1, 0, 1, w - 2, 0, d - 2, floor)
    cx, cz = w // 2, d // 2
    for side in doors:
        for k in (-1, 0, 1):
            for y in (1, 2, 3):
                if side == "N":
                    p.set(cx + k, y, 0, AIR)
                elif side == "S":
                    p.set(cx + k, y, d - 1, AIR)
                elif side == "W":
                    p.set(0, y, cz + k, AIR)
                else:
                    p.set(w - 1, y, cz + k, AIR)
    # Lights in the corners.
    for (x, z) in ((1, 1), (w - 2, 1), (1, d - 2), (w - 2, d - 2)):
        p.set(x, 1, z, "lantern")
    if extras:
        extras(p, w, d, h)
    return p


def hold_hall():
    def extras(p, w, d, h):
        # Pillars, a raised dais, and market stalls along the walls.
        for x in (6, w - 7):
            for z in (6, d - 7):
                p.fill(x, 1, z, x + 1, h, z + 1, "granite_bricks")
                p.set(x, 1, z - 1, "torch")
        c = w // 2
        stalls = (("general_store", "cloth_red", 3, 3), ("metal_merchant", "cloth_blue", w - 4, 3),
                  ("tailor", "cloth_green", 3, d - 4), ("jeweler", "cloth_yellow", w - 4, d - 4))
        for vendor, cloth, x, z in stalls:
            p.fill(x - 1, 1, z, x + 1, 1, z, slab("wood_planks", 2))
            p.fill(x - 1, 3, z - 1, x + 1, 3, z + 1, cloth)
            p.marker("npc_anchor", (x, 1, z - 1 if z < d // 2 else z + 1), vendor)
        p.fill(c - 1, 1, c - 1, c + 1, 1, c + 1, slab("granite_bricks", 2))
        p.set(c, 2, c, "crystal")
        p.marker("custom", (c, 1, c + 3), "hall")
    return room("hold_hall", 25, 25, 8, "market", ("hold", "hall"), "NESW", extras=extras)


def hold_forge():
    def extras(p, w, d, h):
        c = w // 2
        p.marker("crafting_station", (c, 1, 2), "forge")
        p.marker("crafting_station", (c - 3, 1, 2), "forge")
        p.marker("crafting_station", (c + 3, 1, 2), "workbench")
        p.marker("npc_anchor", (c, 1, 4), "smith_trainer")
        p.marker("npc_anchor", (c - 3, 1, 4), "carpenter_trainer")
        for x in range(2, w - 2, 3):
            p.set(x, 1, d - 2, "coal_ore")
        p.fill(c - 1, h, 1, c + 1, h + 1, 1, "basalt_bricks")
    return room("hold_forge", 15, 13, 6, "crafting", ("hold", "smith", "trainer"), "NESW", extras=extras)


def hold_temple():
    def extras(p, w, d, h):
        c = w // 2
        p.fill(c - 1, 1, 2, c + 1, 1, 2, "marble_bricks")
        p.set(c, 2, 2, "crystal")
        for z in range(4, d - 2, 3):
            p.fill(2, 1, z, 2, h, z, "marble")
            p.fill(w - 3, 1, z, w - 3, h, z, "marble")
        p.marker("npc_anchor", (c, 1, 4), "priest_npc")
        p.marker("crafting_station", (c + 3, 1, 2), "runeforge")
        p.marker("npc_anchor", (c + 3, 1, 4), "enchanter_trainer")
    return room("hold_temple", 13, 15, 8, "temple", ("hold", "temple"), "NESW", floor="marble", extras=extras)


def hold_dwellings():
    def extras(p, w, d, h):
        # Sleeping alcoves along the long walls.
        for x in range(2, w - 2, 3):
            p.set(x, 1, 1, slab("cloth_red", 2))
            p.set(x, 1, d - 2, slab("cloth_blue", 2))
        p.set(w // 2, 1, d // 2 - 2, "campfire")
        p.marker("loot_chest", (w - 3, 1, 2), "loot_outpost_t1")
    return room("hold_dwellings", 15, 11, 5, "house", ("hold", "house"), "NESW", extras=extras)


def hold_farm():
    def extras(p, w, d, h):
        for z in range(2, d - 2):
            for x in range(2, w - 2):
                if (x // 2 + z) % 3 != 0 and not (abs(x - w // 2) <= 1 or abs(z - d // 2) <= 1):
                    p.set(x, 0, z, "dirt")
                    p.set(x, 1, z, "glowcap" if (x + z) % 2 else "mushroom_brown")
        p.marker("npc_anchor", (w // 2, 1, d // 2 + 2), "farmer_npc")
    return room("hold_farm", 15, 15, 6, "farm", ("hold", "farm"), "NESW", floor="granite_bricks", extras=extras)


def hold_barracks():
    def extras(p, w, d, h):
        for x in range(2, w - 2, 2):
            p.set(x, 1, 1, slab("cloth_red", 2))
        p.marker("npc_anchor", (w // 2 - 2, 1, d // 2), "town_guard")
        p.marker("npc_anchor", (w // 2 + 2, 1, d // 2), "town_guard")
        p.marker("loot_chest", (w - 3, 1, d - 3), "loot_outpost_t1")
    return room("hold_barracks", 13, 11, 5, "guard", ("hold", "barracks"), "NESW", extras=extras)


def hold_guildhall():
    def extras(p, w, d, h):
        c = w // 2
        for z in range(3, d - 3):
            p.set(c, 1, z, slab("wood_planks", 3))
        p.marker("npc_anchor", (c, 1, 2), "guildmaster_npc")
        p.set(c - 2, 3, 1, "cloth_blue")
        p.set(c + 2, 3, 1, "cloth_blue")
    return room("hold_guildhall", 13, 13, 6, "guild", ("hold", "guild"), "NESW", extras=extras)


def hold_corridor(length=8):
    """A flat connecting tunnel along z (N-S), 3 wide inside, open at both ends."""
    p = Part(f"hold_corridor_{length}", (5, 7, length), "connector", ("hold", "corridor", "door_n", "door_s"),
             ("mountains", "hills"), underground=True)
    p.fill(0, 0, 0, 4, 6, length - 1, "basalt_bricks")
    p.fill(1, 1, 0, 3, 4, length - 1, AIR)
    p.fill(1, 0, 0, 3, 0, length - 1, "granite_bricks")
    p.set(1, 1, length // 2, "torch")
    return p


def hold_tunnel(drop=6):
    """A descending tunnel along z: its north end is at the anchor level, the south end `drop`
    blocks higher, rising one block every two cells on ramps. Open at both ends."""
    length = 2 * drop + 2
    hgt = 1 + drop + 6
    p = Part(f"hold_tunnel_{drop}", (5, hgt, length), "connector", ("hold", "tunnel", "door_n", "door_s", f"drop{drop}"),
             ("mountains", "hills"), underground=True)
    for i in range(length):
        w = 1 + i // 2                  # walking level of this row
        p.fill(0, 0, i, 4, hgt - 1, i, "basalt_bricks")
        p.fill(1, w, i, 3, min(hgt - 2, w + 4), i, AIR)
        p.fill(1, w - 1, i, 3, w - 1, i, "granite_bricks")
        if i % 2 == 1 and i + 1 < length:
            for x in (1, 2, 3):
                p.set(x, w, i, ramp("granite_bricks", "S"))
    p.set(3, 1 + (length // 2) // 2, length // 2 - 1, "torch")
    return p


def hold_gate():
    """The hold's front: a carved stone facade (front = south) with a 3-wide passage running back
    to its north side, where the first tunnel starts. Placed on the surface, it levels the slope."""
    w, d = 13, 9
    p = Part("hold_gate", (w, 11, d), "guard", ("hold", "gate", "door_n", "door_s"), ("mountains", "hills"), max_slope=12,
             foundation="granite_bricks")
    c = w // 2
    p.fill(0, 0, 0, w - 1, 8, d - 1, "granite_bricks")
    p.fill(1, 9, 0, w - 2, 9, d - 1, "granite_bricks")
    p.crenels(0, 0, w - 1, d - 1, 9, "granite_bricks")
    p.fill(c - 1, 1, 0, c + 1, 4, d - 1, AIR)
    p.fill(c - 2, 1, d - 2, c + 2, 5, d - 1, AIR)    # wide outer arch
    p.fill(c - 1, 0, 0, c + 1, 0, d - 1, "cobblestone")
    for x in (c - 3, c + 3):
        p.fill(x, 1, d - 1, x, 6, d - 1, "basalt_bricks")
    p.set(c - 1, 1, 2, "torch")
    p.set(c + 1, 1, 2, "torch")
    # Open ground in front (clears the slope) and the guards.
    p.marker("npc_anchor", (c - 2, 1, d - 1), "town_guard")
    p.marker("npc_anchor", (c + 2, 1, d - 1), "town_guard")
    p.marker("custom", (c, 1, d - 1), "gate")
    return p


# ---- the catalogue ---------------------------------------------------------------------------

def all_parts():
    parts = [
        house("house_small", 7, 5),
        house("house_medium", 9, 7, light="lantern"),
        house("house_long", 11, 5, tags=("house", "row")),
        house("house_tall", 7, 7, wall_h=5, tags=("house", "tall")),
        inn(),
        temple_small(),
        temple_large(),
        market_stall("stall_general", "general_store", "cloth_red"),
        market_stall("stall_metal", "metal_merchant", "cloth_blue"),
        market_stall("stall_tailor", "tailor", "cloth_green"),
        market_stall("stall_jeweler", "jeweler", "cloth_yellow"),
        well(),
        small_well(),
        fountain(),
        town_sign(),
        garden_pond(),
        smithy(),
        carpentry(),
        tailor_shop(),
        enchanter_tower(),
        farm_field("field_wheat", "wheat"),
        farm_field("field_carrot", "carrot", w=11, d=9),
        farmhouse(),
        barn(),
        ranch("cows"),
        ranch("sheep"),
        ranch("horses"),
        guild_hall("guild_adventurers", ("guild", "adventurers"), "cloth_red", "guildmaster_npc"),
        guild_hall("guild_mages", ("guild", "mages"), "cloth_blue", "guildmaster_npc", station="runeforge", w=11, d=11),
        company_hall(),
        guard_tower(),
        barracks(),
        wall_segment(12),
        wall_segment(6),
        wall_segment(3),
        wall_segment(1),
        wall_gate(),
        wall_corner(),
        desert_house("desert_house", 7, 7),
        desert_house("desert_house_wide", 11, 9, tags=("house", "wide")),
        desert_house("desert_house_tall", 9, 9, storeys=2, tags=("house", "tall")),
        longhouse("snow_longhouse"),
        hold_gate(),
        hold_tunnel(6),
        hold_corridor(8),
        hold_hall(),
        hold_forge(),
        hold_temple(),
        hold_dwellings(),
        hold_farm(),
        hold_barracks(),
        hold_guildhall(),
    ]
    return parts


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--assets", default=os.path.normpath(os.path.join(here, "..", "..", "..", "assets")))
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    only = set(filter(None, args.only.split(",")))
    root = os.path.join(args.assets, "stamps", "towns")
    count = 0
    for p in all_parts():
        if only and p.id not in only:
            continue
        d = os.path.join(root, p.id)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, p.id + ".stamp.json"), "w", encoding="utf-8", newline="\n") as f:
            f.write(p.to_json())
        count += 1
    print(f"wrote {count} town parts to {root}")


if __name__ == "__main__":
    sys.exit(main())
