# Writes the Stage 5 crypt room stamps (assets/stamps/dungeon/*.stamp.json) as text layers.
# Until the Stage 7 Stamp Builder exists, room geometry is easier to keep consistent from code.
#   python scripts/make_crypt_rooms.py ../assets/stamps/dungeon
import json, os, sys

OUT = sys.argv[1]
os.makedirs(OUT, exist_ok=True)

PALETTE = {
    ".": "air",
    "B": "crypt_bricks",
    "W": "crypt_stone",
    "P": "stone_bricks",
    "t": "torch",
    "o": "bone_pile",
    "F": "portal_frame",
    "h": {"block": "crypt_bricks", "shape": "partial", "height": 2},
    "n": {"block": "crypt_bricks", "shape": "ramp", "orient": "N"},
    "s": {"block": "crypt_bricks", "shape": "ramp", "orient": "S"},
    "e": {"block": "crypt_bricks", "shape": "ramp", "orient": "E"},
    "w": {"block": "crypt_bricks", "shape": "ramp", "orient": "W"},
}


class Room:
    def __init__(self, sx, sy, sz):
        self.sx, self.sy, self.sz = sx, sy, sz
        self.g = [[[" "] * sx for _ in range(sz)] for _ in range(sy)]
        self.doors, self.markers = [], []

    def set(self, x, y, z, c):
        if 0 <= x < self.sx and 0 <= y < self.sy and 0 <= z < self.sz:
            self.g[y][z][x] = c

    def fill(self, x0, y0, z0, x1, y1, z1, c):
        for y in range(y0, y1 + 1):
            for z in range(z0, z1 + 1):
                for x in range(x0, x1 + 1):
                    self.set(x, y, z, c)

    def shell(self, floor=0, ceiling=None):
        ceiling = self.sy - 1 if ceiling is None else ceiling
        self.fill(0, 0, 0, self.sx - 1, self.sy - 1, self.sz - 1, "W")
        self.fill(1, floor + 1, 1, self.sx - 2, ceiling - 1, self.sz - 2, ".")
        self.fill(1, floor, 1, self.sx - 2, floor, self.sz - 2, "B")

    def door(self, x, y, z, d):
        alongX = d in "NS"
        for dy in range(3):
            for s in (-1, 0, 1):
                self.set(x + s if alongX else x, y + dy, z if alongX else z + s, ".")
        self.doors.append({"pos": [x, y, z], "dir": d})

    def marker(self, t, x, y, z, tag):
        self.markers.append({"type": t, "pos": [x, y, z], "tag": tag})

    def write(self, rid, role, anchor):
        data = {
            "id": rid, "type": "dungeon_room", "size": [self.sx, self.sy, self.sz], "anchor": anchor,
            "placement": {"weight": 0},
            "room": {"role": role, "doors": self.doors},
            "markers": self.markers,
            "palette": PALETTE,
            "layers": [["".join(row) for row in layer] for layer in self.g],
        }
        # One layer per line, rows on their own lines: readable diffs.
        lines = ["{"]
        for k in ["id", "type", "size", "anchor", "placement", "room", "markers", "palette"]:
            lines.append(f'  "{k}": {json.dumps(data[k])},')
        lines.append('  "layers": [')
        for li, layer in enumerate(data["layers"]):
            rows = ",\n      ".join(json.dumps(r) for r in layer)
            lines.append(f"    [ {rows} ]" + ("," if li + 1 < len(data["layers"]) else ""))
        lines.append("  ]")
        lines.append("}")
        with open(os.path.join(OUT, rid + ".stamp.json"), "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines) + "\n")


def torches(r, y=1, inset=1):
    for x, z in [(inset, inset), (r.sx - 1 - inset, inset), (inset, r.sz - 1 - inset), (r.sx - 1 - inset, r.sz - 1 - inset)]:
        r.set(x, y, z, "t")


# 1. Entrance: the exit portal on the north wall, one door south.
r = Room(11, 6, 11)
r.shell()
r.door(5, 1, 10, "S")
r.fill(4, 1, 1, 6, 4, 1, "F")
r.fill(5, 1, 1, 5, 3, 1, ".")  # portal blocks go here (marker)
r.marker("dungeon_portal", 5, 1, 1, "exit")
r.marker("custom", 5, 1, 6, "spawn")
torches(r)
r.set(3, 1, 8, "o")
r.write("crypt_antechamber", "entrance", [5, 1, 5])

# 2. Hall: a straight corridor.
r = Room(5, 6, 13)
r.shell()
r.door(2, 1, 0, "N")
r.door(2, 1, 12, "S")
r.set(1, 1, 6, "t")
r.set(3, 1, 6, "t")
r.write("crypt_hall", "corridor", [2, 1, 6])

# 3. Stairs: half steps and a ramp up one storey (exercises navigation).
r = Room(7, 9, 15)
r.shell()
r.fill(1, 1, 5, 5, 1, 5, "h")    # 0.5 m step
r.fill(1, 1, 6, 5, 1, 13, "B")   # 1.0 m
r.fill(1, 2, 7, 5, 2, 7, "s")    # ramp rising south to 2.0 m
r.fill(1, 2, 8, 5, 2, 13, "B")   # upper floor (top at 3)
r.door(3, 1, 0, "N")
r.door(3, 3, 14, "S")
r.set(1, 3, 12, "t")
r.set(5, 3, 12, "t")
r.set(1, 1, 2, "t")
r.marker("mob_spawn", 3, 3, 11, "crypt_guard")
r.write("crypt_stairs", "corridor", [3, 1, 7])

# 4. Junction: four ways.
r = Room(9, 6, 9)
r.shell()
for x, y, z, d in [(4, 1, 0, "N"), (8, 1, 4, "E"), (4, 1, 8, "S"), (0, 1, 4, "W")]:
    r.door(x, y, z, d)
r.fill(4, 1, 4, 4, 4, 4, "P")
torches(r)
r.write("crypt_junction", "corridor", [4, 1, 4])

# 5. Ossuary: pillars and bones, three doors.
r = Room(15, 6, 15)
r.shell()
r.door(7, 1, 0, "N")
r.door(7, 1, 14, "S")
r.door(14, 1, 7, "E")
for x, z in [(4, 4), (10, 4), (4, 10), (10, 10)]:
    r.fill(x, 1, z, x, 4, z, "P")
for x, z in [(2, 2), (12, 3), (3, 12), (11, 11), (6, 8)]:
    r.set(x, 1, z, "o")
torches(r)
r.marker("mob_spawn", 7, 1, 5, "crypt_guard")
r.marker("mob_spawn", 7, 1, 10, "crypt_guard")
r.write("crypt_ossuary", "combat", [7, 1, 7])

# 6. Ledge hall: raised half-metre ledges along both sides, reached by ramps.
r = Room(15, 7, 17)
r.shell()
r.fill(1, 1, 1, 4, 1, 15, "h")       # west ledge (top 1.5)
r.fill(10, 1, 1, 13, 1, 15, "h")     # east ledge
r.fill(1, 1, 6, 3, 1, 10, "B")       # a full-height dais on the west side (top 2.0) ...
r.fill(4, 1, 6, 4, 1, 10, "w")       # ... with a ramp up to it from the floor (rises west)
r.door(7, 1, 0, "N")
r.door(7, 1, 16, "S")
torches(r, y=2)
r.marker("mob_spawn", 2, 2, 8, "crypt_casters")
r.marker("mob_spawn", 7, 1, 8, "crypt_guard")
r.write("crypt_ledge_hall", "combat", [7, 1, 8])

# 7. Chapel: an altar and the elite pack.
r = Room(13, 6, 13)
r.shell()
r.door(6, 1, 0, "N")
r.door(6, 1, 12, "S")
r.door(0, 1, 6, "W")
r.fill(5, 1, 9, 7, 1, 10, "P")
r.fill(5, 2, 9, 7, 2, 9, "h")
torches(r)
r.marker("mob_spawn", 6, 1, 6, "crypt_elite")
r.write("crypt_chapel", "combat", [6, 1, 6])

# 8. Vault: treasure behind a guard.
r = Room(9, 6, 9)
r.shell()
r.door(4, 1, 0, "N")
r.marker("loot_chest", 2, 1, 7, "crypt_chest")
r.marker("loot_chest", 6, 1, 7, "crypt_chest")
r.marker("mob_spawn", 4, 1, 4, "crypt_guard")
torches(r)
r.write("crypt_vault", "treasure", [4, 1, 4])

# 9. Boss arena: tall, four pillars where the Warden's archers appear.
r = Room(23, 9, 23)
r.shell()
r.door(11, 1, 0, "N")
pillars = [(6, 6), (16, 6), (6, 16), (16, 16)]
for i, (x, z) in enumerate(pillars):
    r.fill(x, 1, z, x, 7, z, "P")
    r.marker("custom", x + (1 if x < 11 else -1), 1, z + (1 if z < 11 else -1), f"pillar_{i + 1}")
for x in range(2, 21, 6):
    r.set(x, 1, 21, "t")
    r.set(x, 1, 1, "t")
for x, z in [(4, 11), (18, 11), (11, 18), (9, 4), (14, 19)]:
    r.set(x, 1, z, "o")
r.marker("mob_spawn", 11, 1, 13, "crypt_boss")
r.marker("custom", 11, 1, 19, "reward")
r.marker("custom", 11, 1, 3, "exit")
r.write("crypt_boss_arena", "boss", [11, 1, 11])
print("rooms written to", OUT)
