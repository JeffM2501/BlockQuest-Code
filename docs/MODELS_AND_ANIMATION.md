# Models and animation

Stage 7. Players, creatures, gear parts and props are **primitive models**: a hierarchy of rigid
nodes, each optionally carrying one shape. Animation moves the nodes (no vertex skinning). The
Editor writes both formats; the client reads them as they are, with no conversion step.

Code: `bq/model/Model` (format, evaluation), `bq/model/Animation` (clips, sampling, blending,
`Animator`), and the Editor's documents in `bq/edit`. Byte layouts are in [SCHEMAS.md](SCHEMAS.md).

> Written with milestones 2 (formats and editing core), 5 (the Model Builder and starter
> models) and 6 (the Animation Editor and starter clips). The game's use of models arrives in milestone 7. The Editor is described in
> [TOOLS_EDITOR.md](TOOLS_EDITOR.md).

## Files

| File | Where | Format |
|---|---|---|
| Model | `assets/models/<id>.bqmodel` | binary `BQMD`, Git LFS |
| Clip | `assets/animations/<model>/<clip>.bqanim` | binary `BQAN`, Git LFS |
| Face texture | `assets/textures/models/<id>.png` | PNG, packed at runtime |

Both binary formats print as readable JSON with `dumpAssetJson` (the Editor's `--dump FILE`), for
reviewing a change in a pull request. Models and clips also read back from that JSON
(`parseModelJson`, `parseClipJson`: the Editor's `--import`). Models and clips are client presentation, like block
textures, so they stay out of the server's content hash. The data that names them (a creature's
or part's `model`) is hashed as usual.

The readers refuse a bad file and say why: wrong magic, a newer version, truncation, trailing
bytes, or any rule below broken.

## Models

### Nodes

Nodes are stored **parent-first**: a node's `parent` is an earlier node or -1 (a root). That makes
evaluating the whole hierarchy one pass over the array.

Each node has:
- a unique, non-empty **name**. Clips find nodes by name;
- a **rest transform** relative to its parent: the pivot's `position`, then `rotation` (a unit
  quaternion) and `scale` around that pivot;
- an optional **primitive**: `box`, `wedge`, `cylinder`, `sphere` or `plane`, with a `size` (before
  the node's scale) and an `offset` of its centre from the pivot. Cylinders and spheres have
  3–64 `segments`. A wedge is a ramp: full height at -Z, nothing at +Z (like a voxel ramp facing
  north);
- a **colour source**: `fixed` uses the node's six face colours; `skin`, `primary`, `accent` and
  `material` take a slot colour (below);
- an optional **texture per face** (an index into the model's texture list, quarter-turn rotation,
  UV offset and scale).

Faces are ordered +X, -X, +Y, -Y, +Z, -Z. Colours are `0xRRGGBBAA`.

### Material slots

A model stores a preview colour for each slot. In game:
- `skin`, `primary` and `accent` come from the character or creature;
- `material` takes the crafted material's colour, so one blade model serves iron, bronze and
  every other metal.

### Sockets

A socket is a named attachment point on a node with its own offset and rotation: `hand_r`,
`hand_l`, `head`, `neck`, `chest`, `back`, `legs`, `feet`, `finger`. Gear models draw at the
socket's transform, so they follow the animated node. Sockets replace the fixed attach points
the Stage 3 gear boxes used.

### Node sets

A node set is a named list of nodes, used as an animation layer mask (`upper_body`,
`lower_body`) and for the first-person arms (`first_person`).

### Bounds

Rest-pose bounds of every primitive, recomputed on save, for culling and for framing item icons.

## Conventions

- Metres, +Y up. A model **faces -Z** and its right hand is +X, like the game's entities.
- The origin is between the feet (creatures) or at the socket (gear parts).
- Gear part models are built in socket space with +Y along the grip, matching the Stage 3
  `visuals` boxes in `parts.json`.

### Standard node names

Clips bind by node name, so every humanoid uses the same names:

| Node | Parent | Notes |
|---|---|---|
| `root` | — | no shape; scale it to size a creature |
| `hips` | `root` | pivot at 0.88 m |
| `torso` | `hips` | |
| `head` | `torso` | |
| `upper_arm_l/r`, `lower_arm_l/r`, `hand_l/r` | `torso`, then each other | pivots at the shoulder, elbow, wrist |
| `upper_leg_l/r`, `lower_leg_l/r`, `foot_l/r` | `hips`, then each other | pivots at the hip, knee, ankle |

Extra nodes (eyes, ribs, hoods, robes, crowns) hang off these and are not animated by shared clips.
Every humanoid has the sets `upper_body` (the torso and everything under it), `lower_body`
(the hips, legs and `root`) and `first_person` (arms and hands), and all nine sockets. In the rest
pose the player's sockets sit where the Stage 3 attach points were (`head` at 1.62 m, `hand_r` at
(0.38, 0.72, -0.14)), so gear lines up before any clip plays.

### Starter models

| Models | In `assets/models/` |
|---|---|
| Player | `humanoid` |
| Creatures | `bandit`, `bandit_archer`, `brute`, `skeleton`, `skeleton_archer`, `bone_mage`, `grave_acolyte`, `bone_warden` |
| NPCs | `trader_npc`, `keeper_npc` |
| Dummies | `training_dummy`, `armored_dummy`, `warded_dummy`, `sparring_dummy` (own nodes: `base`, `post`, `torso`, `head`, `arm_l/r`) |
| Gear parts | `parts/<part id>` for every part with `visuals` in `parts.json` |

Each creature model is named after its creature id. The skeleton family uses the humanoid names
with thin bones; the boss is the skeleton build scaled 1.72 on `root`. Gear part shapes use the
`material` slot (the crafted material's colour) and `accent` for gems and trim.

`scripts/make_starter_models.py` wrote the first set through `Editor --import`. It is a one-time
bootstrap: running it again overwrites edits made in the Editor.

## Drawing models

`bq/model/ModelDraw` turns models into draw data, and `RendererModels` (ClientCore) draws it:

- **Meshes:** one unit mesh per primitive (and per segment count for cylinders and spheres),
  built on first use. Every vertex carries its face index (+X ... -Z) and a UV across that face.
- **Instances:** each primitive becomes one 80-byte `ModelInstance`: a 3×4 world matrix, six face
  colours (slot colours resolved, tint applied) and texture flags. Draws are sorted by mesh and
  drawn instanced, up to 16,384 per frame.
- **Face textures:** PNGs in `textures/models` (16×16 or 32×32; 16 px ones are doubled) are packed
  into one atlas with a 2 px gutter. A textured face looks up its rectangle in a storage buffer,
  applying the face's UV offset, scale and quarter turns. Pixels with alpha under 0.5 are cut out.
- **Lighting:** the same sun, ambient and fog as the entity shader ([SHADERS.md](SHADERS.md)).

## Animation clips

A clip has a name, a length in seconds, a loop flag, tracks and events.

### Tracks and keys

A track animates one channel of one node, found **by name**:
- **position:** added to the rest position;
- **rotation:** applied after the rest rotation (`rest * key`);
- **scale:** multiplies the rest scale.

Values are relative to the rest pose, so an empty clip is the rest pose and a clip made on one
model plays on any model with the same node names. Nodes a model lacks are listed when the clip
is bound and skipped when it plays.

Each key has a time, a value and an easing for the way to the next key:

| Easing | Between this key and the next |
|---|---|
| `step` | holds this key's value |
| `linear` | straight blend (rotations: shortest-arc slerp) |
| `ease_in_out` | smoothstep, slow at both ends |
| `cubic` | Catmull-Rom through the neighbouring keys |

Keys are strictly increasing in time and inside the clip. Before the first key a track holds the
first value; after the last, the last value.

### Events

Events mark moments the game reacts to: `hit`, `footstep`, `cast_release`, `vfx` and `sfx` (the
tag names the effect). They are sorted by time. Each fires **once per pass**: a frame that steps
past an event still fires it, a looping clip fires it again each loop, and a clip that just started
fires its events at time 0.

### Playing clips: the Animator

`Animator` plays one model:
- **base clip:** `play()` cross-fades from the previous clip over the given time. Playing the clip
  that is already on doesn't restart it unless asked;
- **layer:** `playLayer()` plays a second clip on the nodes of one node set only, for example an
  attack on `upper_body` over a run. A layer clip that doesn't loop fades out by itself when it
  ends; `stopLayer()` fades it out early;
- `update(dt)` advances both, reports events, and leaves the blended local pose in `pose()`.
  `evaluate()` turns that into model-space matrices.

The game's choice of clip (from movement speed and the replicated state flags) arrives with the
game integration milestone.

### Starter clips

| Clips | In `assets/animations/` |
|---|---|
| Humanoid | `humanoid/`: `idle`, `walk`, `run`, `block` (loop); `jump`, `attack`, `shoot`, `cast`, `dodge`, `hit`, `death` (play once) |
| Boss | `bone_warden/slam` |
| Dummies | `training_dummy/hit` (a wobble; every dummy has the same nodes) |

The humanoid clips use only the standard node names, so they play on every humanoid model: the
player, bandits, the brute, the skeleton family, the boss and the NPCs (a test checks each).
Events: `footstep` in walk and run (tag `l` / `r`) and when landing a jump; `hit` at the swing's
contact in attack and at the release in shoot (tag `release`); `cast_release` in cast; `sfx`
`body_fall` in death; `hit` and `vfx` `ground_slam` in the boss's slam. Looping clips end on the
pose they start with. Death ends lying on the back (the root turned 90° about X, raised so the
body rests on the ground) and holds.

Posing conventions (the model faces -Z): +X swings a hanging limb forward and bends an elbow, -X
bends a knee, +Z moves a hanging limb toward +X, +Y turns the body to its left. Clips that hold a
weapon turn the hand back by the arm's swing so gear stays upright.

`scripts/make_starter_clips.py` wrote the first set through `Editor --import`, as whole poses
(every node a clip moves is keyed at every pose time). It is a one-time bootstrap like the model
script: running it again overwrites edits made in the Editor.

## Editing core (`bq/edit`)

The Editor's three documents are plain Shared code, so tests cover every edit without a window:

| Document | Edits |
|---|---|
| `StampDocument` | voxel, line, box (filled or hollow) and layer flood-fill brushes; copy, cut, paste; region rotation and mirroring (ramps, corners and markers turn with them); resize with a shift; settings and markers; validation with voxel positions; saving in the runtime format |
| `ModelDocument` | add, delete (whole subtree), duplicate, mirror across x (names and sockets swap `_l` / `_r`), re-parent (refuses cycles, keeps parent-first order), rename, node properties, sockets, node sets, textures, slot colours |
| `AnimDocument` | set and replace keys, key a whole pose, delete, move (a moved key replaces one it lands on), easing, copy and paste, clip length (trim or stretch), loop, rename, events |

**Undo** (`EditDocument`) records the whole state before each edit. That keeps undo exact for any
operation; history is capped at 128 steps. Edits with the same merge key in a row (a gizmo drag,
typing in a field) share one undo step until `breakMerge()`. `dirty()` tracks unsaved changes
through undo and redo.

**Stamps save in the runtime format** ([STAMPS.md](STAMPS.md)): JSON text layers with a palette
generated from the blocks used (each block's initial where free), or `body_file` and a `.bqstamp`
once the stamp is over **32,768 voxels** or the palette runs out of characters. Keys the editor
doesn't know are kept. Every shipped stamp opens and saves back to the same voxels and settings
(`test_edit_stamp.cpp`).
