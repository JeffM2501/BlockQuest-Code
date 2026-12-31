# Models and animation

Stage 7. Players, creatures, gear parts and props are **primitive models**: a hierarchy of rigid
nodes, each optionally carrying one shape. Animation moves the nodes (no vertex skinning). The
Editor writes both formats; the client reads them as they are, with no conversion step.

Code: `bq/model/Model` (format, evaluation), `bq/model/Animation` (clips, sampling, blending,
`Animator`), and the Editor's documents in `bq/edit`. Byte layouts are in [SCHEMAS.md](SCHEMAS.md).

> Written with milestones 2 (formats and editing core), 5 (the Model Builder and starter
> models), 6 (the Animation Editor and starter clips) and 7 (game integration). The game's use of models arrives in milestone 7. The Editor is described in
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
  north). A plane is a flat double-sided XZ quad whose front (+Y) and back (-Y) share matching UVs;
  assigning a texture to front mirrors it onto the back unless back has its own texture, so
  alpha-cutout hair, fur and foliage cards line up on both sides;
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
| Creatures | `bandit`, `bandit_archer`, `brute`, `skeleton`, `skeleton_archer`, `bone_mage`, `grave_acolyte`, `bone_warden`; Stage 11's biome creatures (`dune_raider`, `sand_revenant`, `frost_ogre`, `barrow_king`, ...) reuse these models with their own appearance and `scale` |
| NPCs | `trader_npc`, `keeper_npc`; town NPCs `merchant_npc`, `smith_npc`, `carpenter_npc`, `farmer_npc`, `enchanter_npc`, `priest_npc`, `guildmaster_npc`, `town_guard`; townsfolk `villager`, `villager_b` to `_d` (the `villager` builder, in four colourings) and `farmhand` (the `farmhand` builder: straw hat, apron) (from the `trader`, `keeper` and `town_guard` builders in `scripts/make_starter_models.py`, which take colours and optional apron, hat and pack) |
| Stage 11 copies | `pilgrim` (a copy of `villager`), `bounty_hunter` (a copy of `town_guard`) and `artificer` (a copy of `smith_npc`), for the art agent to replace |
| Dummies | `training_dummy`, `armored_dummy`, `warded_dummy`, `sparring_dummy` (own nodes: `base`, `post`, `torso`, `head`, `arm_l/r`) |
| Four-legged (Stage 8) | `wolf` (own nodes: `body`, `neck`, `head`, `jaw`, legs and paws, `tail`; [ART_GUIDE.md](ART_GUIDE.md#4-models) has the table) |
| Ranch animals | `cow`, `sheep`, `horse` (the wolf's node names plus hooves, horns, fleece or mane, so the wolf's clips play on them; plain colours, no face textures yet; [TOWNS.md](TOWNS.md#ranches)) |
| Gear parts | `parts/<part id>` for every part with `visuals` in `parts.json` |

Each creature model is named after its creature id. The skeleton family uses the humanoid names
with thin bones; the boss is the skeleton build scaled 1.72 on `root`. Gear part shapes use the
`material` slot (the crafted material's colour) and `accent` for gems and trim.

`scripts/make_starter_models.py` wrote the first set through `Editor --import` (Stage 8 added the
wolf and `parts/hide_wrap`). It is a bootstrap: running it again overwrites edits made in the
Editor, so pass `--only ID[,ID...]` to write just the models you mean to.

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
tag names the effect). The client plays a sound event for each one it sees fire
([AUDIO.md](AUDIO.md#events-the-game-posts)), and a `vfx:<tag>` event also plays the particle effect
`vfx.<tag>` at the model ([VFX.md](VFX.md)). They are sorted by time. Each fires **once per pass**: a frame that steps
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

How the game picks clips is under [In the game](#in-the-game).

### Starter clips

| Clips | In `assets/animations/` |
|---|---|
| Humanoid | `humanoid/`: `idle`, `walk`, `run`, `block`, `climb` (loop); `jump`, `attack`, `shoot`, `cast`, `dodge`, `hit`, `death` (play once) |
| Boss | `bone_warden/slam` |
| Dummies | `training_dummy/hit` (a wobble; every dummy has the same nodes) |
| Wolf (Stage 8) | `wolf/`: `idle`, `walk`, `run` (loop); `attack` (`hit` at 0.35 s), `hit`, `death` (play once); the wolf lists only this folder in `clips`; so do the ranch animals, which share its node names |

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
(every node a clip moves is keyed at every pose time; position, rotation and scale channels). It
is a bootstrap like the model script: running it again overwrites edits made in the Editor, so
use `--only folder/clip[,...]`.

### Importing from glTF

Clips can also come from skeletal animations in `.glb` / `.gltf` files, through the Animation
tab's import window or `Editor --import-gltf` ([TOOLS_EDITOR.md](TOOLS_EDITOR.md#importing-animations-from-gltf)).
`bq/model/Gltf` reads the node tree, the skin's bind pose and the animation channels. It reads
linear, step and cubic-spline keys, and ignores meshes and materials. `bq/model/Retarget` turns
the result into a clip:

- **Bone map:** each model node follows at most one bone, or none. The skeleton may have many
  more bones than the model has nodes.
- **Rotations:** a mapped node takes its bone's change of world-space rotation from the
  reference pose. That makes the bones between two mapped ones fold in by themselves. A spine of
  `Spine`, `Spine1`, `Spine2` and `Neck` mapped as `torso` ← `Spine2` and `head` ← `Head` bends
  the torso by all three spine bones, and the neck's bend goes to the head. Unmapped nodes keep
  their rest pose relative to their parent.
- **Facing:** the source's world turns are converted from its facing (glTF models face +Z) to
  ours (-Z).
- **Limb alignment:** each arm and leg node with one mapped node below it is turned so that it
  points the way its bone points in the reference pose. Hands, feet and heads take their
  limb's turn. The hips and torso keep their own direction. So a source rigged in T-pose plays
  on our arms-down models with the arms where the source has them.
- **Root motion:** the first mapped node (the hips) takes its bone's movement. The movement is
  scaled by the ratio of the two hip heights and turned into the parent's space. **In place**
  keeps only the vertical part.
- **Keys:** the clip is sampled at a fixed rate (30 per second by default). Keys a linear blend
  of their neighbours predicts within a tolerance are dropped. A track that never leaves the
  rest pose is dropped.

The result is an ordinary clip: rotation tracks per mapped node and one position track, all
relative to the rest pose. It plays on any model with the same node names, like a clip made in
the Editor.

**Making models and clips** in the Editor, with the wolf as the worked example, is in
[ART_GUIDE.md, sections 4 and 5](ART_GUIDE.md#4-models).

## In the game

Players, creatures and gear are drawn as these models (milestone 7). Boxes remain only as the
fallback for data with no model, and with the client's `--box-avatars`.

### Which model

| Who | From |
|---|---|
| Players | `game.json` `player_model` (default `humanoid`), the primary slot in the player's colour |
| Creatures | `creatures.json` `model`, times `scale`; the model's own slot colours. `size` stays the hitbox and the box drawn without a model |
| Gather nodes | `blocks/*.json` `gather.model` (`nodes/<block>`), on each face of the block open to the air, until it is gathered ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#node-models)) |
| Gear | `parts.json` `model` (`parts/<part id>`) on the wearer's socket `socket` (default: the first `visuals` box's attach point, else `hand_r`), its `material` slot in the crafted material's colour (brighter per upgrade). Parts without a model keep their `visuals` boxes |

Content loading refuses a `model` that is missing or doesn't read, so the cooker and the server
catch a bad name. The data that names models is in the content hash; the model and clip files are
client presentation and are not.

### Clips

`bq/model/AvatarAnim` (Shared, tested in `test_animator.cpp`):

- **`ModelLibrary`** loads models and clips from the VFS once. A model's clips come from the
  folders in the creature's `clips` (default: `animations/<model>/`, then `animations/humanoid/`);
  the first folder that has a name wins, so the boss's own `slam` sits beside the humanoid set and
  dummies (`"clips": ["training_dummy"]`) get only their wobble. Clips are known by file name.
- **`chooseBase`** picks the full-body clip every frame, with no protocol change:

| In order | Plays |
|---|---|
| dead (state bit) | `death`, once, holding the last frame (an entity first seen dead is already lying down) |
| dodging | `dodge` |
| blocking | `block` |
| stunned | `idle`, slowed |
| off the ground (players: the replicated flag; creatures: climbing or falling faster than 2.5 m/s) | `jump` |
| faster than 4 m/s | `run`, scaled with the speed (1 at 5 m/s) |
| faster than 0.3 m/s | `walk`, scaled with the speed (1 at 2.2 m/s) |
| checking a corpse (players: `kEntityLooting`) | `crouch_enter`, then `loot_loop` (leaning over, both hands searching at the ground); `crouch_exit` afterwards |
| otherwise | `idle` |

  A looter crouches while the corpse's loot window is open, and for 1.2 s (`kLootPoseSeconds`) when they take
  everything at once. Walking off, and any attack or cast, comes first. Loot chests don't crouch.
  `scripts/make_loot_clips.py` made `loot_loop`, and gave the three `crouch_*` clips it needs the hips'
  height, which their import had left out.
  The speed is the interpolated position's, smoothed. A clip a model lacks has a stand-in:
  `loot_loop` falls back to `crouch_idle_loop`, `run` to `walk`, `walk`, `jump`, `block` and `dodge` to
  `idle`, `shoot` and `cast` to `attack`.
- **The layer** plays hits and actions over the base: on `upper_body` while moving (the legs keep
  walking), on the whole body when standing. A hit (the client's hit flash) plays `hit` unless an
  action is playing.
- **Actions** come from what the client already receives:
  - the windup state bit's rising edge plays `attack`, sped up or slowed so its `hit` event lands
    when the swing does (`CreatureDef::windup`);
  - a cast with a cast time or channel (`CastEvent` Start) plays `cast`, fitted so `cast_release`
    lands at the end;
  - an instant ability (`CastEvent` Complete) plays `attack` for `melee_arc` and `dash`, `shoot`
    for a `projectile` needing a bow, `cast` otherwise. An ability's `anim` names its own clip
    (the Bone Warden's `cleaving_slam` plays `slam`, fitted to the ground AoE's `delay`).

  The server's timing stays authoritative: clips only line the visuals up with it. Speeds are
  clamped to 0.25 .. 4.
- **Distance detail:** the clip choice runs every frame, but the pose is re-sampled every frame
  within 24 m, at 20 Hz to 56 m, 10 Hz to 110 m and 5 Hz beyond (time is not lost between
  samples). Node matrices are only evaluated when the pose changed. Avatars beyond 220 m are not
  drawn, as before.

### Drawing

`ClientModels.cpp` keeps an `AvatarAnimator` per entity (our own body too), appends each body and
its gear parts to the frame's `ModelDrawList` (`translate(position) * rotateY(-yaw) * scale`,
gear at `world * socketMatrix`), and stops adding avatars when the next one could pass the
16,384-instance budget. Hit flashes tint the model red; a creature winding up a swing is tinted
red too, as the boxes were.

**Our own avatar:** drawn in third person only. It is hidden while the camera is within 0.6 m of
the eye (a wall pressed it in, or it is just easing out of first person), where it would fill the
view from inside. First person draws nothing of the player.

**First-person arms** (off; `--first-person-arms` turns them on): only the `first_person` node
set (arms and hands) of our own model, with the gear on those sockets. The body turns with the view and is tipped about 50° forward about the
shoulders, which sit just above and behind the eye, so the forearms and what they hold show in
the lower corners and swing with the same clips.

**Item icons:** slots for parts and gear show a picture of the parts' models in their materials
(`bq/model/ModelIcon`: a CPU rasterizer, 64 px, three-quarter view; held weapons lean so the grip
runs to the upper right; shields and bows stand upright). Pictures are made the first time a
slot needs one and kept in the UI atlas; items without a model keep their RPG Awesome glyph
([GAME_UI.md](GAME_UI.md)).

**Face preview:** the Character window shows the player model's head wearing the look being
edited (`ClientApp::lookPortrait`). It uses the same rasterizer in its `Portrait` view (from the
front, a little to the right and above, 128 px), drawing only the `head` node and what hangs from
it (`IconPart::only`). Each face the look paints is composited on the CPU with `compositeLayers`
and handed over as an `IconFaceImage`, sampled the way the GPU samples a `FaceOverride`: the
face's own UVs, unrotated, on a white base. It is redrawn whenever the look changes.

**Hot reload (Dev):** the client watches `assets/models`, `assets/animations` and
`assets/textures/models`. A save in the Editor drops every animator, the library and the icons,
re-packs the face textures, and the next frame loads the new files.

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
