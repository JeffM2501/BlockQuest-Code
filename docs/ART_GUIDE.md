# BlockQuest Art & Content Guide

This guide is for artists and designers who make block textures, POI stamps, models and
animations. Everything is made either in the **Editor** (one app with three tabs) or as PNG files.
Both save straight into the game's own formats, and a running game shows your change within a
second or two. The data side (stats, loot, recipes, abilities) is in
[ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md).

**One example runs through the guide:** a **wolf den** in the forest, built partly from a new
**slate** block and guarded by **wolves**. Each section ends with the steps for its part of the
example, and the shipped files match them, so you can open the real files and compare. (The wolf's
model and clips were entered as numbers through the Editor's JSON import, `Editor --import`, from
`scripts/make_starter_models.py` and `make_starter_clips.py`. The file is the same as one built by
hand in the Model and Animation tabs.)

## Contents

1. [Setup](#1-setup)
2. [Block textures](#2-block-textures)
3. [POI stamps](#3-poi-stamps)
4. [Models](#4-models)
5. [Animations](#5-animations)
6. [Particle effects](#6-particle-effects)
7. [Checklists](#7-checklists)

## 1. Setup

### The assets repository

Everything the game loads lives in `assets/`, a Git repository with **Git LFS** for binary files.
Install Git LFS once (`git lfs install`). Then work as you would in any repository: pull, edit,
commit, push. JSON and Lua files are plain text with LF line endings, so they diff and review
cleanly. Git LFS stores these extensions, per `assets/.gitattributes`:

`*.png`, `*.bqmodel`, `*.bqanim`, `*.bqstamp`, `*.bqpak`, `*.tga`, `*.ktx2`, `*.dds`, `*.psd`,
`*.blend`, `*.wav`, `*.ogg`

To review a binary model or clip change, print it as JSON:
`Editor --dump assets/models/wolf.bqmodel`.

| Folder | Holds | Made with |
|---|---|---|
| `assets/textures/blocks/` | block textures | any pixel editor |
| `assets/textures/models/` | model face textures | the Model Builder's pixel painter |
| `assets/stamps/<id>/` | POI stamps (`<id>.stamp.json`, plus `<id>.bqstamp` when big) | Stamp Builder |
| `assets/stamps/dungeon/` | dungeon room stamps | Stamp Builder |
| `assets/models/` (`parts/` for gear) | `.bqmodel` | Model Builder |
| `assets/animations/<folder>/` | `.bqanim` clips | Animation Editor |

### Working with the Editor and the game side by side

1. Build once from `code/` with `scripts\build.ps1 -Config Dev`.
2. Start the Editor: `cache\build\bin\Dev-x64\Editor\Editor.exe`.
3. Start the game: `code\play_test.bat`. It runs a local server and a client.
4. Edit and save in the Editor. The running client reloads **models, clips and textures** within
   a second. **Stamps** need a fresh world: use the Stamp Builder's **Test in game** button.

### The Editor

![The Stamp Builder with the shrine open](images/editor_stamp.png)

- **The 3D view** fills the window. It draws your work with the game's own renderer and lighting.
- **Panels** dock around it:
  - **Files** (top left) lists every file of the current tab's kind; double-click to open.
  - The tab's tools sit on the left and its properties on the right.
  - Drag a panel's title bar to move it. **View > Reset layout** puts everything back.
- **The menu bar** has the three tabs, **Stamp**, **Model** and **Animation**. The open file's name
  ends in `*` while it has unsaved changes.
- **The camera:** right-drag to orbit, middle-drag to pan, wheel to zoom. Hold the right button and
  use W A S D (Q E for down and up) to fly. Press **F** to frame the document.
- **Files:** Ctrl+N new, Ctrl+S save, Ctrl+Shift+S save as. Opening a file, New and quitting ask
  before discarding changes.
- **Undo:** Ctrl+Z undo and Ctrl+Y redo, 128 steps per tab. The Edit menu names each step. A whole
  drag counts as one step.

Every control is listed in [TOOLS_EDITOR.md](TOOLS_EDITOR.md).

## 2. Block textures

### Rules

- **64 × 64 px PNG, RGBA, sRGB, straight alpha.** Other sizes are skipped with a warning.
- **The id** is the path under `assets/textures/blocks/` without `.png`, for example `slate`,
  `grass_top` or `plants/dandelion`. Subfolders are fine.
- **Tile seamlessly.** Big faces repeat one tile across many blocks. Keep important detail off the
  outer pixel row, because the edges are stretched into the atlas border.
- **Side textures read from the top down.** Partial blocks (25 / 50 / 75 %) show only the top part
  of a side, so put caps such as grass overhang or snow in the top rows.
- **Plants** (`render: "cross"`): transparent background, with alpha either 0 or 255.
- **Water** (`render: "liquid"`, the `water` texture): an opaque, low-contrast tile. The shader
  darkens it, scrolls it, adds ripples and a sky reflection, and makes it see-through, so keep it
  plain: a few lighter streaks on mid blue ([WATER.md](WATER.md#drawing-water)).
- A face whose texture id doesn't exist shows a **magenta/black checker**, and the client log
  warns. Nothing else breaks.
- You never edit an atlas: the game packs every PNG in the folder when it starts and again when one
  changes.

### Mapping textures to a block's faces

A block's `textures` field in `assets/data/blocks/*.json` maps faces to ids. The most specific key
wins:

| Key | Faces |
|---|---|
| `all` | every face |
| `sides` | east, west, south, north |
| `top` | top, and ramp slopes unless `slope` is set |
| `bottom` | bottom |
| `east`, `west`, `south`, `north` | one side |
| `slope` | ramp and corner slopes |

The other block fields (`solid`, shapes, light, gathering) are in
[ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#51-block-types).

### Step by step: the slate block

1. Paint `slate_top.png`, the top with a cleft pattern, 64 × 64 px. The side, `slate.png` (laid
   courses), was already in the art pack and unused, so the top was painted in its palette. Check
   `assets/textures/blocks/` before painting: saving over a file of the same name replaces it.
2. Save it in `assets/textures/blocks/`.
3. Add the block. If a client is running, a block that already exists picks up a changed
   `textures` mapping live. A new block needs a restart.

   <!-- example: assets:/data/blocks/core.json#slate -->
   ```json
   { "id": 63, "name": "slate", "climbable": true, "debug_color": "#4E555E", "tint_noise": 0.05,
     "textures": { "top": "slate_top", "sides": "slate", "bottom": "slate" } }
   ```

4. Restart `play_test.bat`. The block appears in the Stamp Builder's Blocks list. To see it in the
   world, build it into a stamp (section 3).
5. Now iterate: repaint and save the PNG while the game runs, and the block updates in about a
   second. **F3 → Connection and assets** counts the atlas tiles and the reloads.

**Variants.** To break up the repeat of a block seen in large areas, save extra versions next to
it as `slate~2.png`, `slate~3.png`, ... (up to 16 in all). The block keeps naming `slate`, and
each cell picks one. See [TEXTURES.md](TEXTURES.md#variants), which also covers the script that
derives variants for natural textures.

## 3. POI stamps

A **stamp** is a hand-built structure the world generator places into the terrain: a camp, a
ruin, a shrine, a dungeon entrance. Dungeon rooms and the parts towns are built from are stamps
too.

### The workflow

1. **New stamp:** in the Stamp tab, press **Ctrl+N** (an empty 9 × 6 × 9 volume of "keep terrain"). In the
   **Stamp** panel, set the **Id** and the **Size** (x, layers, z).
2. **Place blocks** with the **Stamp Tools** and **Blocks** panels:
   - Modes: **1** Place, **2** Erase, **3** Paint, **4** Pick, **5** Select, **6** Marker,
     **7** Door, **8** Anchor.
   - Brushes for Place, Erase and Paint: **voxel**, **line**, **box**, **hollow box** (drag corner
     to corner) and **flood** (fills the connected cells of one layer).
   - **Blocks** picks what Place puts down: a block, **air** (carves terrain away) or **keep
     terrain** (the generator leaves that cell alone). It also picks the shape: full, partial
     25 / 50 / 75 %, ramp, inner corner or outer corner. **R** turns ramps and corners; the hover
     shows which way is up. Shapes a block doesn't allow are greyed out.
   - **Erase** removes one block per click. Hold **Ctrl** and drag to erase a stroke.
   - To change blocks already placed, use **Select** (5): click a block, or drag a box. The
     **Selected block** panel then changes their block, shape, height and facing all at once.
3. **Work inside:** **PgDn** / **PgUp** move the top layer shown, and everything above is cut away.
   The **Layers** panel can **Solo** one layer, and draws carved air in orange.
4. **Regions:** select a box, then copy (Ctrl+C), cut, paste (Ctrl+V, click to place), turn or
   mirror it from the **Region** panel. Ramps, corners and markers turn with it.
5. **Markers** (mode 6): pick a type and a tag in the **Markers** panel, then click a cell.
   Shift+click moves the selected marker. See the table below.
6. **Anchor** (mode 8): click the cell that should sit on the ground surface. Its layer is the
   ground level.
7. **Settings** in the **Stamp** panel: type, foundation, leveling, biomes, weight, max slope
   (below).
8. **Problems** lists everything the game would refuse, live. Click a problem to look at its voxel.
   Save when it's empty. **Water** (fountains, wells, moats) is placed like any block; Problems
   warns when it is open to the side or below, or touches the stamp's edge, because in game it
   would spill out ([WATER.md](WATER.md#stamps)).
9. **Terrain preview:** pick a seed, a biome and a turn, then **Show on terrain**. This runs the
   game's own generator, with the foundation skirt, leveling and ramps. Try all four turns, then
   **Back to editing**.
10. **Save** (Ctrl+S), then **Test in game.** A client opens offline, in a world where every POI is
    your stamp, and puts you next to one.

**Test in game is offline, so it shows the build, not the markers.** There is no server, so no
creatures spawn and chests don't open. To see the markers work, find a real placement of the
stamp, then join a local server there:

1. In a terminal, from `code\`:
   `..\cache\build\bin\Dev-x64\Client\Client.exe --no-connect --spawn-stamp wolf_den`.
   The log names the nearest placement in the normal world, for example
   `teleport to POI 15/155: wolf_den at (58, 30, -322)`. If there is none within 1 km, raise the
   stamp's weight for the test.
2. Start a server that allows a chosen spawn point and keeps nothing:
   `..\cache\build\bin\Dev-x64\Server\Server.exe --port 27120 --bind 127.0.0.1 --no-save --allow-debug-spawn`.
3. Join it about 20 m from the stamp, outside the creatures' aggro radius:
   `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27120 --spawn 58,-300`.

`play_test.bat` runs the same kind of server, so a stamp you walk to there works the same way.

### Settings

| Setting | JSON key | Notes |
|---|---|---|
| Id | `id` | the folder and file name: `assets/stamps/<id>/<id>.stamp.json` |
| Type | `type` | free text for overworld POIs (`camp`, `ruin`, `shrine`, `outpost`, `dungeon_entrance`; default `custom`). `dungeon_room` makes it a dungeon room, which needs a `room`; `town_part` makes it a town part, which needs a `town` |
| Size | `size` `[x, y, z]` | y is the number of layers. Over 32,768 cells, the body saves as `<id>.bqstamp` beside the JSON |
| Anchor | `anchor` | `anchor.y` is the layer that sits at ground level |
| Foundation | `blend.foundation_depth`, `blend.foundation_block` | fills down under the bottom layer's cube blocks, so a stamp on a slope stands on a base instead of floating |
| Leveling | `blend.leveling_radius`, `blend.use_ramps` | how far around the footprint the terrain is smoothed back to nature, with ramps or with steps |
| Biomes | `placement.biomes` | biome names (`plains`, `forest`, `hills`, `desert`, `mountains`, `snow`); empty means any |
| Weight | `placement.weight` | its chance among the stamps allowed in that biome |
| Max slope | `placement.max_slope` | how many metres the natural terrain may rise across the footprint |
| Room | `room {role, doors}` | dungeon rooms only: the role, plus doorways placed with mode 7 |
| Town part | `town {district, tags, biomes, underground}` | town parts only: what layout scripts look it up by ([TOWNS.md](TOWNS.md#districts-and-parts)) |

### Markers

| Marker | Tag | In game |
|---|---|---|
| `mob_spawn` | a spawn table id ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#52-creatures-and-ai)) | spawns its creatures; a POI's creatures fight as one group |
| `loot_chest` | — | becomes a chest |
| `npc_anchor` | a vendor id, or an NPC creature id | that merchant stands there; an NPC creature (a town guard, a priest) just stands there |
| `crafting_station` | a station block name | places the station |
| `interactive` | e.g. `lever…` | levers and props that scripts find by tag |
| `custom` | free | for scripts (`return` outside a dungeon waiting room; dungeon rooms use `spawn`, `pillar_N`, `reward`) |

### Zones

Use **Zone** mode (`Z`) or the **Zones** panel to define 3D trigger volumes (`min`..`max` voxel cells):

| Zone | Tag | In game |
|---|---|---|
| `dungeon_entry` | a dungeon id | an architectural waiting room in an overworld stamp where players gather to enter an instance |
| `dungeon_exit` | empty, or `cleared` | an exit waiting area inside a dungeon room (`cleared` activates once the boss dies) |
| `trigger` | a hook tag (required) | fires `OnTriggerEnter` / `OnTriggerExit` to Lua scripts when a player or mob enters or leaves |
| `custom` | free | named volume for scripts |

**Authoring trigger zones.** Select `trigger` in the **Zones** panel (drawn in orange in the
viewport) and give it a non-empty **Tag** matching what your Lua script checks (for example
`ambush_gate`). Zones are inclusive voxel bounds (`min`..`max`) that rotate and translate with the
stamp, and work on overworld POIs, town parts, and dungeon rooms. At runtime the server emits
`OnTriggerEnter` once when a living player or mob enters and `OnTriggerExit` once when it leaves,
dies, despawns, or changes realms, with `kind` set to `"player"` or `"mob"`. Empty tags fail
validation. See [ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#57-other-systems) for a Lua example and
[STAMPS.md](STAMPS.md#zones) for the JSON fields.

### How the game places stamps

- The world is split into 128 m regions, each with at most one POI.
- For a region, the generator picks a stamp allowed in the biome there, by weight.
- It turns the stamp 0, 90, 180 or 270°, and tries spots where the terrain under the footprint
  rises no more than `max_slope`.
- Caves and trees stay clear of the stamp.

Rare stamps get a low weight. A stamp that never appears is usually too large for steep biomes,
or its `max_slope` is too strict. `scripts\world_preview.ps1` draws a map of where every POI
landed. Details are in [STAMPS.md](STAMPS.md).

**Dungeon rooms** are stamps of type `dungeon_room` in `assets/stamps/dungeon/`. Each has a
`room` role and doorways (mode 7 places a 3 × 3 opening facing the R direction). A dungeon's
`pool` lists its rooms ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#57-other-systems)). **Test in
game** walks a dungeon that uses the room. Layouts are random, so the room may take a second try
to appear.

**Town parts** are stamps of type `town_part` in `assets/stamps/towns/`: houses, stalls, temples,
wall pieces, underground halls. Set the **District** (house, temple, market, crafting, farm,
guild, guard, wall, civic, connector), free **Tags** the layout scripts filter by, the town
**Biomes** the part suits, and **Underground** for rooms carved into rock. Build the front door
on the south side (the last rows) with the standing layer at y = 1; scripts turn parts to face
their road. Give underground rooms a solid shell and 3 × 5 doorways in the middle of the sides
that join other rooms. **Test in game** opens a world of the first town type founded in the
part's biomes. The Editor's **Town** tab shows where a layout put each part
([TOWNS.md](TOWNS.md)).

### Step by step: the wolf den

1. Ctrl+N; Id `wolf_den`; Size 13 × 7 × 13.
2. Build a low rocky mound from `slate` and `stone`. Use the **hollow box** brush for the shell,
   **partial** blocks and **ramps** to round its top edges, and an **air** passage for the
   entrance, 3 wide and 2 high. Creatures only notice players they can see, so the wolves come
   out when someone passes the entrance, not through the walls.
3. Inside, put one `mob_spawn` marker tagged `wolf` (the spawn table from the Engineering Guide).
   Each marker spawns the whole table, 2–3 wolves, so a second marker would double the pack. Put
   a `loot_chest` at the back. A few `bone_pile` blocks on the floor make it look lived in.
4. Mode 8: set the anchor on the floor layer.
5. Stamp panel:
   - Type `camp`.
   - Biomes `forest`.
   - Weight 2, max slope 4.
   - Foundation depth 2 with `stone`.
   - Leveling radius 3, with ramps.
6. Terrain preview in all four turns. Problems empty. Save, then **Test in game** to see the den
   in a forest. Then join a local server beside a real den (the steps under the workflow above):
   wolves come out of the den.

## 4. Models

Models are built from **rigid primitives in a node tree**. There is no mesh sculpting and no skin
weights. A node turns around its **pivot**, and its children follow.

![The Model Builder with the humanoid open](images/editor_model.png)

### The workflow

1. **New model:** in the Model tab, press **Ctrl+N**. The view shows a 1.8 m player-height marker
   and the 1 m grid.
2. **Add nodes:** in the **Outliner**, **Add…** picks a primitive (box, wedge, cylinder with 8–24
   sides, low-poly sphere, plane) or an empty node. **Drag a node onto another** to make it a
   child. **Duplicate** (Ctrl+D) copies a node with its children. **Mirror X** copies a node to the
   other side and renames `_l` / `_r`.
3. **Shape and place nodes:**
   - **W / E / R** switch the gizmo between move, turn and scale. Drag a handle.
   - **P** is pivot mode: the gizmo moves the pivot only, leaving the shape where it is. Put each
     pivot where the part turns: shoulder, elbow, hip, knee, neck, the base of a tail.
   - The **Node** panel types exact values: pivot, rotation in degrees, scale, primitive size and
     offset from the pivot.
4. **Colour:** the Node panel gives each node a colour, or a **material slot** (below), per node or
   per face.
5. **Face textures and alpha-cutout planes** (optional): the **Textures** panel lists
   `assets/textures/models/` (with **Reload from disk** if you paint PNGs externally). Make a new
   16 × 16 or 32 × 32 texture there — tick **Start transparent** for hair, fur or leaf cards — and
   paint it in the **Pixel painter**: pencil, fill, eraser, clear transparent, right-click to pick a
   colour. Pixels with alpha under 50 % are cut out. The view updates as you paint; **Apply to
   selected** puts the texture on the selected node, and **Save texture** writes the PNG. For a
   `plane`, setting **Front (+Y)** automatically mirrors the cutout onto **Back (-Y)** with aligned
   UVs unless you assign a separate back texture. In the Node panel's Faces section, you can also
   rotate, flip or adjust UV offset and scale per face.
6. **Sockets:** select a node, then add a socket in the **Sockets** panel. Move it with the gizmo.
   **Preview** loads a gear model onto it, such as a sword in `hand_r`.
7. **Node sets:** the **Node sets** panel makes a set from a node and its children. Animations use
   sets as layer masks.
8. **Save** in `assets/models/` (gear parts in `assets/models/parts/`).

### Conventions

- **Scale:** metres, +Y up, 1 voxel = 1 m. A player is 1.8 m tall.
- **Facing:** a model **faces -Z**, and its right hand is +X. The tab opens on a three-quarter
  front view.
- **Origin:** between the feet for characters and creatures. For gear parts, at the socket, with
  +Y running along the grip.
- **Names:** nodes are `snake_case`, and mirrored pairs end in `_l` / `_r`. Animations find nodes
  **by name**.
- **Root:** give the top node `root` no shape. Scaling `root` resizes the whole creature.

**Material slots** let one model take different colours in game:

| Slot | Filled with |
|---|---|
| `skin` | the character's skin colour |
| `primary` | players: their colour |
| `accent` | trim and gems |
| `material` | gear: the crafted material's colour, so one blade model serves every metal |

**Sockets** are where gear goes: `hand_r`, `hand_l`, `head`, `neck`, `chest`, `back`, `legs`,
`feet`, `finger`. Gear is drawn at its socket and follows the node as it animates.

**Node sets** used by the game: `upper_body` and `lower_body` (an attack plays on the upper body
over running legs), and `first_person` (arms).

**Humanoid node names.** Every humanoid uses these names, so the shared clips play on all of them.
`root` → `hips` → `torso` → `head`. Off `torso`: `upper_arm_l/r` → `lower_arm_l/r` →
`hand_l/r`. Off `hips`: `upper_leg_l/r` → `lower_leg_l/r` → `foot_l/r`. Extra nodes (eyes,
hoods, crowns) can hang off these.

### Linking a model to the game

The id is the path under `assets/models/` without `.bqmodel`:

| For | Field | |
|---|---|---|
| a creature | `model` (and `scale`) in `creatures.json`, plus optional `appearance` block for multi-body-type / modular mobs | |
| a gear part | `model` (optional `models` map for per-body-type fits) and `socket` in `parts.json` | built at the socket origin or bone-bound; the `material` slot takes the crafted material's colour |
| a cosmetic wearable | `model` (and optional `models` map) in `assets/data/appearance/layers.json` | bone-bound or socket-attached; tinted by `primary_tint` / `accent_tint` / `material_tint` |
| players | `player_model` in `game.json` (overridden by `body_types` in `layers.json`) | |

The game refuses to start if a named model is missing or unreadable, and says which. Once a model
is linked, save it while a client runs and every copy in the world updates within a second,
inventory pictures included.

### Mobs with multiple body types & modular equipment

Base bodies and equipment are **100 % data-driven** — `.bqmodel` files stay pure geometry,
bones, and sockets (no gender or species flags baked into the binary), so you can freely share
models and animations across mob types and define as many body types per species as you like
(e.g. `athletic`, `curvy`, `heavy`, `runt`, `elder`).

#### 1. Build the base body models

- Build one `.bqmodel` per body type in `assets/models/` (for example `ork.bqmodel`,
  `ork_female.bqmodel`, `ork_heavy.bqmodel`).
- **Keep the skeleton node names, node sets, and sockets consistent** across body types of the same
  family (for humanoids/orks: `root`, `hips`, `torso`, `head`, `upper_arm_l/r`, `lower_arm_l/r`,
  `hand_l/r`, `upper_leg_l/r`, `lower_leg_l/r`, `foot_l/r`, sets `upper_body`, `lower_body`,
  `first_person`, and the 9 standard sockets). That way every body type shares the same animation
  clips and bone-bound wearables.

#### 2. Register the species & `body_types` in `assets/data/appearance/layers.json`

Add a species entry under `"species"` with a `"body_types"` array. Each body type declares:
- `id` & `name`: internal id and UI display name.
- `model`: base `.bqmodel` id under `assets/models/` (without `.bqmodel`).
- `fit`: ordered fallback list of fit keys used when looking up fitted wearables and crafted gear
  (most specific first, e.g. `["goblin_heavy", "goblin_small"]`). If an item doesn't have a mesh
  for the first key yet, it falls through to the next key, and finally to the item's default
  `"model"`.
- `tags`: free-form trait tags on the body type (e.g. `["facial_hair"]`, `["small"]`, `["elder"]`)
  used to allow or exclude specific parts without any code changes.

```json
"goblin": {
  "body_types": [
    {
      "id": "runt",
      "name": "Runt",
      "model": "goblin_runt",
      "fit": ["goblin_small"],
      "tags": ["small"]
    },
    {
      "id": "bruiser",
      "name": "Bruiser",
      "model": "goblin_bruiser",
      "fit": ["goblin_heavy", "goblin_small"],
      "tags": ["heavy", "facial_hair"]
    }
  ],
  "facial_hair": [
    {
      "id": "chin_tuft",
      "name": "Chin Tuft",
      "model": "hair/beard_goatee",
      "requires_tags": ["facial_hair"]
    }
  ],
  "top": [
    {
      "id": "goblin_rags",
      "name": "Goblin Rags",
      "model": "wearables/goblin_rags",
      "models": {
        "bruiser": "wearables/goblin_rags_heavy"
      },
      "primary_tint": "primary",
      "player": false
    }
  ]
}
```

#### 3. Authoring wearables & per-body-type fits

- **Bone-bound wearables** (tunics, armor, trousers, boots, gloves): create empty anchor nodes
  (`primitive: none`) with the exact bone names from the base body (e.g. `torso`, `upper_arm_l`,
  `upper_leg_r`) and parent the clothing primitives under them. At runtime those anchor nodes snap
  directly to the base body's animated bones.
- **Socket-attached props** (hats, packs, weapons, shields): build at the socket origin and set
  `"socket"` (e.g. `"head"`, `"back"`, `"hand_r"`).
- **Per-body-type model overrides (`models`)**: on any wearable in `layers.json` **or** any
  crafted gear part in `assets/data/items/parts.json`, set `"model"` as the universal default and
  add an optional `"models"` map for body-type-specific meshes:

  ```json
  {
    "id": "chest_plate",
    "model": "parts/chest_plate",
    "models": {
      "humanoid:female": "parts/chest_plate_f",
      "ork_heavy": "parts/chest_plate_ork_heavy"
    }
  }
  ```

  Resolution checks keys in this exact priority order:
  1. `<species>:<body_type>` (e.g. `"ork:female"`)
  2. `<body_type>` id (e.g. `"female"`, `"bruiser"`)
  3. Each key in the body type's `fit` array, in order
  4. Each tag in the body type's `tags` array, in order
  5. The part's default `"model"`

- **Restricting parts to specific body types**: add any combination of `"body_types": ["elder"]`
  (allowlist), `"requires_tags": ["facial_hair"]` (must have all), or `"exclude_tags": ["small"]`
  (must have none) on a part in `layers.json`. Randomization, mob spawning, the Character UI, and
  the Editor all enforce these rules automatically.

#### 4. Wire the species into `assets/data/creatures/creatures.json`

Give the creature an `"appearance"` block naming its `"species"` and weighted pools for
`"body_types"` and any outfit/colour categories you want randomized per spawn:

```json
"appearance": {
  "species": "goblin",
  "body_types": [
    { "id": "runt", "w": 6 },
    { "id": "bruiser", "w": 4 }
  ],
  "top": ["goblin_rags"]
}
```

#### 5. Previewing in the Model Editor

- Opening any base body `.bqmodel` registered in `layers.json` automatically selects its species
  and body type in the **Outfit** panel, where you can switch **Body variant** and test wearables.
- Opening any wearable or crafted part `.bqmodel` registered in `layers.json` or `parts.json`
  automatically loads its matching reference body underneath.

### Step by step: the wolf

The wolf is the first four-legged creature, so it has its own node names:

| Node | Parent | Shape and pivot |
|---|---|---|
| `root` | — | no shape, at the ground |
| `body` | `root` | box about 0.45 × 0.42 × 1.0 m; pivot at the hips, 0.6 m up |
| `neck` | `body` | pivot at the front top of the body |
| `belly` | `body` | a lighter box under the body |
| `head` | `neck` | box |
| `snout`, `nose`, `jaw` | `head` | the snout is a wedge turned 180° (tall against the head, thin at the nose), `nose` a small dark box at its tip; `jaw` pivots at its back end, under the snout |
| `ear_l`, `ear_r` | `head` | small wedges |
| `leg_front_l/r` | `body` | pivot at the shoulder; `paw_front_l/r` below at the knee |
| `leg_back_l/r` | `body` | pivot at the hip; `paw_back_l/r` below at the hock |
| `tail` | `body` | pivot at the base, turned 35° down (X) so it hangs; `tail_tip` a lighter end |

A node has one shape, so a part with a second shape or colour (the snout, the belly) is its own
child node. Keep each node's rest rotation simple: clips rotate nodes relative to the rest pose,
so a tail built hanging needs only small turns to wag.

1. Build the left legs and ear, then use **Mirror X** for the right side.
2. Colour the coat grey and the muzzle and belly lighter, with dark paws.
3. Make the node sets `upper_body` (neck, head, snout, nose, jaw, ears) and `lower_body` (the legs
   and paws). Add the `head` and `neck` sockets so a collar or hat could be attached later.
4. Save as `assets/models/wolf.bqmodel`, the id `wolf`.

The hitbox is set separately, by the creature's `size` in data. Keep the model about as big as
its `size`.

## 5. Animations

A clip moves nodes over time. It is saved per model folder:
`assets/animations/<folder>/<clip>.bqanim`. Values are **relative to the rest pose**, so a clip
stores only how far each node moves. A clip made on one model plays on any model with the same
node names.

![The Animation Editor with the humanoid attack open](images/editor_anim.png)

### The workflow

1. **Open or create a clip** in the Animation tab. A clip in `animations/wolf/` opens on
   `models/wolf.bqmodel`. **Plays on** in the **Clip** panel picks another model, and lists any
   nodes that model lacks.
2. **Set the clip:** in the Clip panel, set the name, the length in seconds, **Loops**, and the
   snap rate (30 fps by default).
3. **Pose and key:** move the playhead (click the ruler, or **Left** / **Right** for one frame),
   select a node (click it in the view or its row in the dope sheet), then turn or move it with the
   gizmo (**W / E / R**). A key is set at the playhead. **K** keys the node's position, rotation and
   scale together.
4. **Edit keys in the dope sheet:**
   - Click a key to select it; Ctrl or Shift adds to the selection. Drag on empty space to
     box-select. Drag keys to move them.
   - **Right-click** a key to set its easing, copy or delete it. The diamond's colour shows the
     easing.
   - Ctrl+C and Ctrl+V copy keys and paste them at the playhead.
5. **Curves:** switch the timeline to **Curves** to see x / y / z over time (rotations in
   degrees). Drag a point to change one component.
6. **Events:** the **Events** row marks moments the game reacts to. Double-click to add one, drag
   to move it. The Events panel sets the name and tag.
7. **Check it:**
   - **Space** plays and pauses.
   - **Onion skins** show the pose a step before (blue) and after (orange) the playhead.
   - **Layer over a base clip** plays your clip on a node set (such as `upper_body`) over a looping
     base (such as `run`), the way the game layers an attack over running.
8. **Save.** A running client picks up the clip at once.

**Easing** (per key, for the way to the next key): `step` holds; `linear` blends evenly; 
`ease_in_out` is slow at both ends; `cubic` makes a smooth curve through the neighbouring keys.

### Clip names and when the game plays them

The game picks clips **by file name**:

| Clip | Plays when | Stand-in if missing |
|---|---|---|
| `idle` | standing still (and slowed while stunned) | — |
| `walk` | faster than 0.3 m/s; speed 1 at 2.2 m/s | `idle` |
| `run` | faster than 4 m/s; speed 1 at 5 m/s | `walk` |
| `jump` | off the ground | `idle` |
| `attack` | a melee swing, stretched so its `hit` event lands when the damage does | — |
| `shoot` | a bow shot | `attack` |
| `cast` | a spell with a cast time, stretched so `cast_release` lands at the end | `attack` |
| `block` | holding block | `idle` |
| `dodge` | dodging | `idle` |
| `climb` | on a wall ([CLIMBING.md](CLIMBING.md)), facing it; speed 1 at 2 m/s, still while hanging | `jump` |
| `loot_loop` | a player checking a corpse, standing still; `crouch_enter` plays before it and `crouch_exit` after it, both at 1.6 times their speed | `crouch_idle_loop`, then `idle` |
| `hit` | taking a hit (on `upper_body` while moving, else the whole body) | — |
| `death` | dying; it holds its last frame | — |
| any name | an ability whose `anim` names it (the Bone Warden's `slam`) | — |

**Events:**

| Event | Use |
|---|---|
| `hit` | in `attack`: the moment the blow connects. **Every attack clip needs one**; the game stretches the clip to line it up with the server's timing |
| `cast_release` | in `cast`: the moment the spell leaves |
| `footstep` | feet landing |
| `vfx:<id>`, `sfx:<id>` | effects and sounds: `sfx:<id>` plays the sound event `<id>` at the model, `vfx:<id>` the particle effect `vfx.<id>` and the sound event of the same name; define the effect in `assets/vfx` ([VFX.md](VFX.md)) and the sound in `assets/audio/events` ([AUDIO.md](AUDIO.md)) |

**Where clips are found:** a creature searches the folders in its `clips` list, in order. By
default that's its model's own folder, then `humanoid`. A humanoid creature only needs its own
special clips (the Bone Warden adds `slam` beside the shared humanoid set). **A non-humanoid lists
only its own folder** (`"clips": ["wolf"]`). Otherwise the humanoid clips stand in for the ones it
lacks, and they don't move its nodes.

### Step by step: the wolf's clips

All in `assets/animations/wolf/`, on `models/wolf.bqmodel`:

| Clip | Length | Loops | Motion |
|---|---|---|---|
| `idle` | 2.0 s | yes | breathing (body scale), slow tail sway, an ear flick |
| `walk` | 0.8 s | yes | diagonal legs move together; head bobs |
| `run` | 0.5 s | yes | a gallop: front pair then back pair, body pitching, tail out |
| `attack` | 0.6 s | no | crouch, lunge forward, jaw snaps; `hit` event at 0.35 s |
| `hit` | 0.3 s | no | head and body jerk back |
| `death` | 1.0 s | no | legs buckle, rolls onto its side |

Wolves never jump, block, dodge, shoot or cast, so those clips are left out. If one were ever
needed, the stand-ins (`idle`, `attack`) cover it. Check each clip with **Plays on: wolf**: the
missing-nodes list should be empty.

## 6. Particle effects

Spells, fire, statuses, hits and block debris are particle effects in `assets/vfx/*.json`. Each is
named after the moment it plays: `ability.meteor.area`, `status.burning`, `block.campfire`,
`vfx.ground_slam`. The format and the names are in [VFX.md](VFX.md).

**Sprites** are PNGs in `assets/textures/particles/`:
- up to 256 px;
- white shapes with soft alpha edges, so the emitter's colour tints them;
- a flipbook is its frames side by side in one file (`flame.png` is four 32×48 frames).

`scripts/make_particle_textures.py` drew the starter set: soft, glow, spark, smoke, star, ring, rune, shard, leaf, plus, snowflake, chunk, bubble and flame. Replace any of them with hand-drawn art of the same name and every effect picks it up.

**The workflow:**
1. Open the effect file in the Editor's **VFX** tab ([TOOLS_EDITOR.md](TOOLS_EDITOR.md#vfx-tab)).
2. Pick an effect close to what you want, **Duplicate** it and rename it to the moment it plays.
3. Edit emitters in the Emitter panel while the preview plays:
   - set **Tint** and **Radius** to the ability's colour and radius;
   - turn on **Move** for projectile trails.
4. Save. A running client reloads it on the spot.

**Blend tips:**
- Flames that must read in daylight use `emit`.
- Glows and magic use `add` with `intensity` above 1.
- Smoke and debris use `alpha`, so they are lit like the world.

## 7. Checklists

**Before pushing a block texture:**
- 64 × 64 px PNG in `assets/textures/blocks/`, tiling cleanly.
- The block's `textures` names it, and a running client shows it (no checker).
- `scripts\run_tests.ps1` passes. "Real block textures decode and pack" covers every mapping.

**Before pushing a stamp:**
- The Problems panel is empty.
- The terrain preview looks right in all four turns.
- **Test in game** shows it. On a local server ([section 3](#3-poi-stamps)) its markers work:
  creatures spawn, chests open.
- `scripts\run_tests.ps1` passes. Every stamp is loaded and saved back as part of it.

**Before pushing a model:**
- It faces -Z, its origin is at the feet (or at the socket for gear), and its size matches the
  data's `size`.
- Mirrored names end in `_l` / `_r`.
- For multi-body-type mobs, every body type shares the same skeleton node names, sets, and sockets;
  each body type is registered under `species.<id>.body_types` in `layers.json` with `fit` and
  `tags`, and fitted wearables/parts map their overrides via `"models": { ... }`.
- It loads in a running client, and the data's `model` (or `models`) names it.
- `scripts\cook.ps1` passes, since every model must read cleanly.

**Before pushing a clip:**
- The file name is the role the game should play (or an ability's `anim`).
- `attack` has a `hit` event, and `cast` has a `cast_release` event.
- **Plays on** shows no missing nodes on every model meant to use it.
- Loops are set for `idle`, `walk`, `run` and `climb`, and not for one-shots.
- The cook passes.

**Every push:** binary files go through LFS. `git lfs ls-files` in `assets/` lists them.
