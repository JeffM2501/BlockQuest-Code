#!/usr/bin/env python3
"""Generate the overworld plains Mob Zoo stamp (assets/stamps/mob_zoo/mob_zoo.stamp.json)."""

import json
from pathlib import Path

SIZE_X = 33
SIZE_Y = 5
SIZE_Z = 33

PALETTE = {
    " ": "keep",
    ".": "air",
    "G": "grass",
    "D": "dirt",
    "C": "cobblestone",
    "g": "gravel",
    "S": "stone_bricks",
    "s": "stone",
    "L": "slate",
    "l": "slate_tiles",
    "N": "snow",
    "A": "sand",
    "a": "sandstone_bricks",
    "K": "crypt_stone",
    "k": "crypt_bricks",
    "M": "marble_bricks",
    "B": "basalt_bricks",
    "R": "granite_bricks",
    "W": "water",
    "P": "wood_planks",
    "p": "planks_dark",
    "O": "stripped_log",
    "o": "pine_log",
    "T": "thatch",
    "H": "hay_bale",
    "F": "fence",
    "E": "gate",
    "t": "torch",
    "n": "lantern",
    "f": "wildflower",
    "d": "daisy",
    "u": "lupine",
    "r": "short_grass",
    "c": "cactus",
    "b": "bone_pile",
    "m": "glowcap",
    "x": "amethyst_cluster",
    "y": "crystal",
    "i": "iron_ore",
    "h": {"block": "stone_bricks", "shape": "partial", "height": 2},
    "w": {"block": "wood_planks", "shape": "partial", "height": 2},
}


def make_grid():
    return [[["." for _ in range(SIZE_X)] for _ in range(SIZE_Z)] for _ in range(SIZE_Y)]


def set_cell(grid, x, y, z, ch):
    grid[y][z][x] = ch


def fill_rect(grid, x0, x1, y, z0, z1, ch):
    for z in range(z0, z1 + 1):
        for x in range(x0, x1 + 1):
            grid[y][z][x] = ch


def main():
    grid = make_grid()
    markers = []

    # Base ground layer: cobblestone walkways everywhere by default
    fill_rect(grid, 0, SIZE_X - 1, 0, 0, SIZE_Z - 1, "C")

    # Gravel center strip on main N-S and E-W promenades
    fill_rect(grid, 15, 17, 0, 0, SIZE_Z - 1, "g")
    fill_rect(grid, 0, SIZE_X - 1, 0, 15, 17, "g")

    # Outer perimeter wall (stone_bricks + fence + corner posts)
    for x in range(SIZE_X):
        for z in (0, SIZE_Z - 1):
            if 15 <= x <= 17:
                continue
            set_cell(grid, x, 1, z, "S" if x % 4 == 0 else "F")
            if x % 8 == 0:
                set_cell(grid, x, 2, z, "t")
    for z in range(SIZE_Z):
        for x in (0, SIZE_X - 1):
            if 15 <= z <= 17:
                continue
            set_cell(grid, x, 1, z, "S" if z % 4 == 0 else "F")
            if z % 8 == 0:
                set_cell(grid, x, 2, z, "t")

    # Four grand entrance arches (N, S, W, E)
    for z in (0, SIZE_Z - 1):
        set_cell(grid, 14, 1, z, "S")
        set_cell(grid, 18, 1, z, "S")
        set_cell(grid, 14, 2, z, "S")
        set_cell(grid, 18, 2, z, "S")
        set_cell(grid, 14, 3, z, "S")
        set_cell(grid, 18, 3, z, "S")
        fill_rect(grid, 14, 18, 4, z, z, "S")
        set_cell(grid, 16, 3, z, "n")
    for x in (0, SIZE_X - 1):
        set_cell(grid, x, 1, 14, "S")
        set_cell(grid, x, 1, 18, "S")
        set_cell(grid, x, 2, 14, "S")
        set_cell(grid, x, 2, 18, "S")
        set_cell(grid, x, 3, 14, "S")
        set_cell(grid, x, 3, 18, "S")
        fill_rect(grid, x, x, 4, 14, 18, "S")
        set_cell(grid, x, 3, 16, "n")

    # Central Fountain Plaza (x=15..17, z=15..17): enclosed 3x3 stone_bricks basin with water center
    fill_rect(grid, 15, 17, 0, 15, 17, "S")
    fill_rect(grid, 15, 17, 1, 15, 17, "S")
    set_cell(grid, 16, 1, 16, "W")
    for cx in (15, 17):
        for cz in (15, 17):
            set_cell(grid, cx, 2, cz, "t")

    # Benches along the central plaza
    set_cell(grid, 14, 1, 14, "w")
    set_cell(grid, 18, 1, 14, "w")
    set_cell(grid, 14, 1, 18, "w")
    set_cell(grid, 18, 1, 18, "w")

    # Zoo Keeper in the central plaza
    markers.append({"type": "npc_anchor", "pos": [14, 1, 16], "tag": "keeper_npc"})

    # 16 enclosures (4 quadrants x 4 enclosures each)
    # Each enclosure has outer bounds [x0..x1, z0..z1] of size 7x7 and interior 5x5
    sections = [
        # NW Quadrant (Farm & Timber Wolves)
        {
            "name": "Cow Pasture",
            "bounds": (1, 7, 1, 7),
            "floor": "G",
            "wall": "F",
            "post": "O",
            "gate": (7, 4),
            "props": [(2, 1, 2, "H"), (3, 1, 2, "H"), (2, 1, 5, "d"), (5, 1, 2, "r")],
            "mobs": [("cow", 4, 3), ("cow", 5, 5)],
        },
        {
            "name": "Sheep Meadow",
            "bounds": (7, 13, 1, 7),
            "floor": "G",
            "wall": "F",
            "post": "O",
            "gate": (10, 7),
            "props": [(9, 1, 2, "f"), (11, 1, 2, "u"), (12, 1, 5, "H")],
            "mobs": [("sheep", 9, 4), ("sheep", 11, 5)],
        },
        {
            "name": "Horse Paddock",
            "bounds": (1, 7, 7, 13),
            "floor": "G",
            "wall": "F",
            "post": "O",
            "gate": (4, 13),
            "props": [(2, 1, 8, "H"), (2, 1, 9, "P"), (5, 1, 8, "D")],
            "mobs": [("horse", 3, 11), ("horse", 5, 10)],
        },
        {
            "name": "Timber Wolf Den",
            "bounds": (7, 13, 7, 13),
            "floor": "G",
            "wall": "F",
            "post": "O",
            "gate": (13, 10),
            "props": [(8, 1, 8, "L"), (9, 1, 8, "b"), (12, 1, 12, "L")],
            "mobs": [("zoo_wolf", 9, 10), ("zoo_wolf", 11, 11)],
        },
        # NE Quadrant (Dire/Frost Wolves, Gobos, Brute/Ogre)
        {
            "name": "Dire & Frost Wolf Habitat",
            "bounds": (19, 25, 1, 7),
            "floor": "N",
            "wall": "F",
            "post": "o",
            "gate": (19, 4),
            "props": [(20, 1, 2, "L"), (24, 1, 2, "o"), (24, 1, 5, "L")],
            "mobs": [("zoo_dire_wolf", 21, 4), ("zoo_frost_wolf", 23, 3), ("zoo_grey_mother", 22, 5)],
        },
        {
            "name": "Gobo Camp",
            "bounds": (25, 31, 1, 7),
            "floor": "D",
            "wall": "F",
            "post": "O",
            "gate": (28, 7),
            "props": [(26, 1, 2, "T"), (27, 1, 2, "T"), (30, 1, 2, "t")],
            "mobs": [("zoo_gobo", 27, 4), ("zoo_gobo", 29, 5)],
        },
        {
            "name": "Gobo Embermage Sanctum",
            "bounds": (19, 25, 7, 13),
            "floor": "S",
            "wall": "F",
            "post": "S",
            "gate": (19, 10),
            "props": [(24, 1, 8, "x"), (20, 1, 12, "m"), (24, 1, 12, "t")],
            "mobs": [("zoo_gobo_mage", 21, 9), ("zoo_gobo_mage", 23, 11)],
        },
        {
            "name": "Ork Brute Arena",
            "bounds": (25, 31, 7, 13),
            "floor": "g",
            "wall": "F",
            "post": "O",
            "gate": (28, 13),
            "props": [(26, 1, 8, "C"), (30, 1, 8, "b"), (26, 1, 12, "s")],
            "mobs": [("zoo_brute", 27, 10), ("zoo_crag_brute", 29, 9), ("zoo_hill_warlord", 29, 11)],
        },
        # SW Quadrant (Frost Ogres, Bandits, Desert Raiders, Mountain Reavers)
        {
            "name": "Frost Ogre Tundra",
            "bounds": (1, 7, 19, 25),
            "floor": "N",
            "wall": "F",
            "post": "o",
            "gate": (4, 19),
            "props": [(2, 1, 20, "o"), (6, 1, 20, "L"), (2, 1, 24, "N")],
            "mobs": [("zoo_frost_ogre", 3, 22), ("zoo_winter_ogre", 5, 23)],
        },
        {
            "name": "Bandit Outlaw Camp",
            "bounds": (7, 13, 19, 25),
            "floor": "D",
            "wall": "F",
            "post": "O",
            "gate": (13, 22),
            "props": [(8, 1, 20, "P"), (9, 1, 20, "H"), (8, 1, 24, "t")],
            "mobs": [("zoo_bandit", 9, 22), ("zoo_bandit_archer", 11, 21), ("zoo_bandit_ringleader", 11, 23)],
        },
        {
            "name": "Desert Raider Oasis",
            "bounds": (1, 7, 25, 31),
            "floor": "A",
            "wall": "a",
            "post": "a",
            "gate": (7, 28),
            "props": [(2, 1, 30, "c"), (6, 1, 26, "a"), (2, 1, 26, "a")],
            "mobs": [("zoo_dune_raider", 4, 27), ("zoo_dune_archer", 5, 29)],
        },
        {
            "name": "Mountain Reaver Crag",
            "bounds": (7, 13, 25, 31),
            "floor": "s",
            "wall": "R",
            "post": "R",
            "gate": (13, 28),
            "props": [(8, 1, 26, "i"), (8, 1, 30, "R"), (12, 1, 30, "s")],
            "mobs": [("zoo_mountain_reaver", 10, 27), ("zoo_reaver_archer", 11, 29)],
        },
        # SE Quadrant (Undead & Royal Crypt)
        {
            "name": "Skeleton Crypt",
            "bounds": (19, 25, 19, 25),
            "floor": "K",
            "wall": "k",
            "post": "k",
            "gate": (19, 22),
            "props": [(20, 1, 20, "b"), (24, 1, 20, "k"), (24, 1, 24, "b")],
            "mobs": [("zoo_skeleton", 21, 22), ("zoo_skeleton_archer", 23, 23)],
        },
        {
            "name": "Necromancer & Cultist Pen",
            "bounds": (25, 31, 19, 25),
            "floor": "k",
            "wall": "k",
            "post": "k",
            "gate": (28, 19),
            "props": [(26, 1, 24, "y"), (30, 1, 24, "m"), (30, 1, 20, "b")],
            "mobs": [("zoo_bone_mage", 27, 21), ("zoo_grave_acolyte", 29, 22), ("zoo_barrow_wight", 27, 23)],
        },
        {
            "name": "Sands & Frost Undead Exhibit",
            "bounds": (19, 25, 25, 31),
            "floor": "l",
            "wall": "k",
            "post": "S",
            "gate": (19, 28),
            "props": [(20, 1, 26, "a"), (24, 1, 26, "N"), (24, 1, 30, "b")],
            "mobs": [("zoo_sand_revenant", 21, 28), ("zoo_sun_priest", 23, 27), ("zoo_ice_revenant", 22, 29)],
        },
        {
            "name": "Royal Undead Vault",
            "bounds": (25, 31, 25, 31),
            "floor": "M",
            "wall": "B",
            "post": "M",
            "gate": (25, 28),
            "props": [(30, 1, 26, "x"), (30, 1, 30, "y"), (26, 1, 30, "B")],
            "mobs": [("zoo_bone_warden", 27, 27), ("zoo_sun_king", 29, 28), ("zoo_barrow_king", 28, 29)],
        },
    ]

    for sec in sections:
        x0, x1, z0, z1 = sec["bounds"]
        # Floor
        fill_rect(grid, x0 + 1, x1 - 1, 0, z0 + 1, z1 - 1, sec["floor"])
        # Perimeter walls (only overwrite air or fence so shared walls look clean)
        for x in range(x0, x1 + 1):
            for z in (z0, z1):
                if grid[1][z][x] == ".":
                    set_cell(grid, x, 1, z, sec["wall"])
        for z in range(z0, z1 + 1):
            for x in (x0, x1):
                if grid[1][z][x] == ".":
                    set_cell(grid, x, 1, z, sec["wall"])
        # Corner posts + torches
        for cx in (x0, x1):
            for cz in (z0, z1):
                set_cell(grid, cx, 1, cz, sec["post"])
                set_cell(grid, cx, 2, cz, "t")
        # Gate
        gx, gz = sec["gate"]
        set_cell(grid, gx, 1, gz, "E")
        # Props
        for px, py, pz, pch in sec["props"]:
            set_cell(grid, px, py, pz, pch)
        # Mobs
        for mob_id, mx, mz in sec["mobs"]:
            assert grid[1][mz][mx] == ".", f"Mob {mob_id} at ({mx},1,{mz}) collides with {grid[1][mz][mx]}"
            assert grid[0][mz][mx] not in (".", "W"), f"Mob {mob_id} floor at ({mx},0,{mz}) is {grid[0][mz][mx]}"
            markers.append({"type": "npc_anchor", "pos": [mx, 1, mz], "tag": mob_id})

    layers = []
    for y in range(SIZE_Y):
        rows = ["".join(grid[y][z]) for z in range(SIZE_Z)]
        layers.append(rows)

    stamp = {
        "id": "mob_zoo",
        "type": "outpost",
        "size": [SIZE_X, SIZE_Y, SIZE_Z],
        "anchor": [16, 1, 16],
        "blend": {
            "foundation_depth": 3,
            "leveling_radius": 4,
            "use_ramps": True,
            "foundation_block": "cobblestone",
        },
        "placement": {
            "biomes": ["plains"],
            "weight": 2.0,
            "max_slope": 3,
        },
        "markers": markers,
        "palette": PALETTE,
        "layers": layers,
    }

    out_path = Path("assets/stamps/mob_zoo/mob_zoo.stamp.json")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("w", encoding="utf-8") as f:
        json.dump(stamp, f, indent=2)
        f.write("\n")

    print(f"Wrote {out_path} ({SIZE_X}x{SIZE_Y}x{SIZE_Z} = {SIZE_X*SIZE_Y*SIZE_Z} cells, {len(markers)} markers)")


if __name__ == "__main__":
    main()
