# The Editor

Stage 7. One app, `Editor`, holds the authoring tools as tabs: **Stamp**, **Model**,
**Animation**, **VFX**, **Town**, **Quests**, **Tables**, **UI**, **Market**, **Vendors**, **Classes** and **Achievements**. It saves the exact files the Client and Server load, with no conversion step:
- stamps: `assets/stamps/**/*.stamp.json` (plus a `.bqstamp` body when big; see [STAMPS.md](STAMPS.md));
- models: `assets/models/<id>.bqmodel`;
- clips: `assets/animations/<model>/<clip>.bqanim`;
- particle effects: `assets/vfx/*.json` ([VFX.md](VFX.md));
- town types: `assets/data/towns/types/*.town.json` ([TOWNS.md](TOWNS.md));
- quests: `assets/data/quests/*.json` ([QUESTS.md](QUESTS.md));
- data tables and configs: `assets/data/spawns/*.json` and other `assets/data/**/*.json` tables;
- the game UI: `assets/ui/theme.json` and `assets/ui/screens/*.json` ([GAME_UI.md](GAME_UI.md));
- achievements: `assets/data/achievements/*.json` ([ACHIEVEMENTS.md](ACHIEVEMENTS.md));
- the NPC market's basket: `assets/data/market/*.json`, and vendors: `assets/data/vendors/*.json`
  ([SOCIAL.md](SOCIAL.md#the-npc-market)).

Formats and the editing rules are in [MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md). Why it is
one app sharing the client's renderer: [ADR-0026](decisions/ADR-0026-one-editor-app-and-clientcore.md).

This page is the reference for every control and flag. **Step-by-step workflows** for each tab
(build a stamp, a model, a clip) are in [ART_GUIDE.md](ART_GUIDE.md).

Code: `src/tools/editor/` (`EditorApp`, `EditorTool` + `Tools`, `Gizmo`, `SelfTest`, the tabs' `*Tool`), on top of
`ClientCore` (renderer, ImGui glue, `ViewCamera`) and the headless documents in `bq/edit`.

## Running it

```
..\cache\build\bin\Dev-x64\Editor\Editor.exe [--open FILE]
```

The Editor always works on the loose `assets/` folder (never the Release pack), in every build.
Debug and Dev builds are console apps (log in the console); Release is a windowed app.

| Flag | |
|---|---|
| `--open FILE` | open a `.stamp.json`, `.bqmodel`, `.bqanim`, `.town.json` or effect `.json` in its tab (the longest matching extension picks the tab) |
| `--dump FILE` | print a `.bqmodel` or `.bqanim` as JSON and exit (no window); for reviewing binary changes |
| `--import IN.json --out OUT.bqmodel` (or `.bqanim`) | write a model or clip from the `--dump` JSON form and exit (below) |
| `--import-gltf FILE --model ID` | retarget a `.glb` / `.gltf`'s animations onto a model and write the clips, then exit ([below](#importing-animations-from-gltf)) |
| `--selftest` | headless save and reload of one asset of each kind (below); exit code 0 = pass |
| `--hidden` | create the window hidden (smoke tests) |
| `--quit-after N` | quit after N seconds (smoke tests) |
| `--screenshot FILE.png` | also write the 20th frame to a PNG (works with `--hidden`) |
| `--time T`, `--select NODE`, `--curves`, `--onion` | with `--open` on a clip: the playhead, a selected node and the views that otherwise need clicks; `--select NODE` also selects a node on a `.bqmodel` (for screenshots) |
| `--gizmo select\|translate\|rotate\|scale\|bounds` | initial viewport gizmo tool (for screenshots) |
| `--gltf FILE`, `--gltf-anim NAME` | with `--open` on a clip: open the glTF import window on a file and preview one of its animations by clip name (for screenshots) |
| `--effect ID`, `--time T`, `--move`, `--pause` | with `--open` on an effect file: select an effect, run its preview T seconds, move the emitter, pause (for screenshots) |
| `--seed N`, `--layout` | with `--open` on a town type: the world seed, and **Find a site** at once (for screenshots) |
| `--ui-screen NAME`, `--ui-select ID` | with `--open assets/ui/theme.json`: the UI tab's screen, and the first node with that id selected (for screenshots) |
| `--vendor ID` | with `--open` on a vendors file: that vendor selected (for screenshots) |
| `--new` | open the tab's **New** dialog at start (for screenshots) |
| `--no-save-layout` | start from the default layout and leave `cache/editor/imgui.ini` and the recent list untouched (screenshots, smoke tests) |
| `--width W --height H` | window size (default 1600×900) |
| `--gpu-driver NAME`, `--gpu-debug` / `--no-gpu-debug` | as for the Client |
| `--assets DIR`, `--cache DIR`, `--log LEVEL` | the shared workspace flags ([BUILD.md](BUILD.md)) |

## Layout

- The **3D view** fills the window behind everything: the game's renderer, a 1 m ground grid and
  the tool's wireframes and markers.
- ImGui windows **dock** over it (drag a title bar onto a dock target). The layout is saved in
  `cache/editor/imgui.ini`. The first run docks Files and the tool palettes on the left, the
  properties on the right and the Animation tab's timeline at the bottom. **View > Reset layout**
  restores that. A panel added in a newer Editor that a saved layout doesn't know joins an older
  panel's dock (the VFX tab's Effects beside the Outliner, Effect beside Node, Emitter beside Key,
  Preview beside the Timeline; the Town tab's Town layout beside the Outliner, Town type beside
  Node, and its Town map in the middle; the Quests tab's Quest list beside the Outliner, Quest
beside Node, Quest problems and Quest chains beside Layers and its Quest preview in the middle; the UI tab's UI screens beside Files, UI tree beside the
Outliner, UI node beside Node and UI theme beside Layers; the Market and Vendors tabs' Basket and
Vendor list beside the Outliner, Basket entry and Trade terms beside Node, and their problems
beside Layers). The 3D view is centred in the space the
panels leave free; the UI and Quests tabs draw their previews there instead.
- **Menu bar:** File, Edit, View, then the tool tabs and the open file's name (`*` = unsaved).
- **Files** window: every file of the current tab's kind under its folder, with a filter. Double
  click to open; right-click for **Open** and **Duplicate...**.
- Each tab adds its own panels (summary, outliner, properties, problems, ...).
- **Status bar** at the bottom: the last message (saved, opened, errors).

## Controls

| Input | Does |
|---|---|
| Right drag (or Alt + left drag) | orbit |
| Middle drag | pan |
| Wheel | zoom |
| Hold right + W A S D, Q E | fly (Shift: faster) |
| F | frame the document |
| Q / W / E / R / B | Model and Animation viewport tools: select / translate / rotate / scale / bounds (Model tab) |
| X | Toggle World / Local axes for Translate and Rotate |
| Left drag on a gizmo handle | Model tab: translate, rotate, scale or resize the node's bounding box; one undo step per drag |
| Ctrl+N | new file (the **New** dialog) |
| Ctrl+S, Ctrl+Shift+S | save, save as |
| Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z) | undo, redo |

## Files and saving

- **New** (the button at the top of **Files**, File > New..., Ctrl+N) makes a file on disk and
  opens it. Type a name (letters, digits, `_` and `-`, with `/` for a subfolder), and optionally
  pick an existing file under **Start from** to copy it instead of starting blank. The dialog shows
  the path it will write and refuses a file that exists. The new document takes its name from the
  file:

  | Tab | New makes | Named after the file | Copies |
  |---|---|---|---|
  | Stamp | `stamps/<name>/<name>.stamp.json` (a name with `/` goes where it says) | the stamp's id | any stamp |
  | Model | `models/<name>.bqmodel` | (the file is the model's id) | any model |
  | Animation | `animations/<model>/<name>.bqanim`, for the model in **Plays on** | the clip's name | any clip |
  | VFX | `vfx/<name>.json` with one effect | the effect, `vfx.<name>` | none: effect ids are global, a copy would repeat them all |
  | Town | `data/towns/types/<name>.town.json` | its `id`, and a `name` from it (`river_town`: River Town) | any town type |
  | Quests | `data/quests/<name>.json` with one quest | the quest's `id`, and a `name` from it (`cellar_rats`: Cellar Rats) | none: quest ids are global, a copy would repeat them all |
  | Tables | `data/<name>.json` with one spawn table | the first row's `id` | none |
  | Achievements | `data/achievements/<name>.json`, empty | | none: achievement ids are global |
  | UI | `ui/screens/<name>.json` in the open UI (other unsaved screens stay as they are) | the screen's `name` and root id | any screen |

- **Duplicate...** (File menu for the open file, or right-click a file in **Files**) opens the same
  dialog pre-filled from that file (`<name>_copy`), creates the copy on disk, and opens it for
  editing.
- **New untitled** (File menu) makes a document with no file yet; the first **Save** asks for a path
  inside the tab's folder.
- **Recent files** (File menu) are kept in `cache/editor/recent.txt`.
- Saves go through a temporary file and a rename, so a crash never leaves half a file.
- **Unsaved changes:** opening, New and quitting ask Save / Discard / Cancel for each tab with
  changes.
- A `.json` file opens in the tab whose folder holds it: `data/quests/*.json` in Quests,
  `vfx/*.json` in VFX.
- Stamps that reference a body file (`body_file`) open it from the stamp's own folder.

## Undo

Every tab's document keeps its own history (`bq/edit/EditDocument`, 128 steps). A gizmo drag or
typing in a field is one step. The Edit menu names the step that undo or redo will apply. Saving
doesn't clear the history; undoing back to the saved state clears the `*`.

## Stamp Builder

Builds POI stamps, dungeon rooms and town parts ([STAMPS.md](STAMPS.md), [DUNGEONS.md](DUNGEONS.md), [TOWNS.md](TOWNS.md)). The
stamp is drawn with the game's renderer, textures and torch light, at the origin: x east, z south,
layer 0 on the grid.

### Panels

| Panel | |
|---|---|
| Stamp Tools | the mode and the brush |
| Blocks | what Place puts down: a block, air (carves the terrain) or "keep terrain"; the shape (full, partial 25/50/75 %, ramp, inner and outer corner) and the side a ramp or a model block faces. Shapes a block doesn't allow are greyed out. Model blocks (fences) show their models, joined as in game |
| Layers | the top layer shown (everything above is cut away), solo, and the layer's cell grid with carved air in orange |
| Region | the selection (editable corners), copy, cut, clear, fill, hollow fill, paint, turn left / right, mirror; the clipboard, which can be turned and mirrored before pasting |
| Stamp | id, type, size (resize with a shift of the contents), anchor, blending (foundation depth and block, leveling radius, ramps), placement (weight, max slope, biomes), dungeon room role and doorways, town part district, tags, underground and biomes (with the town types that require its district); **Test in game** |
| Markers | add (type and tag), select, move, retag and delete markers |
| Selected block | the block, shape, height (25 / 50 / 75 / 100 %) and facing of the selected blocks; "(mixed)" or no choice shows where a selection differs. A change applies to every block cell in the selection as one undo step; air, "keep terrain", and blocks that don't allow the shape are left alone |
| Problems | everything the game would refuse, live, and water that would spill out; click one to look at its voxel |
| Terrain preview | the stamp placed on generated terrain (below) |

### Modes and brushes

| Key | Mode | Click | 
|---|---|---|
| 1 | Place | puts down the Blocks panel's choice next to the face under the cursor, or on the floor |
| 2 | Erase | sets cells back to "keep terrain": a click erases one block; hold Ctrl and drag to erase a stroke |
| 3 | Paint | changes the block of existing cells, keeping their shapes (drag to paint a stroke) |
| 4 | Pick | takes a cell's block, shape and orientation, then returns to Place |
| 5 | Select | click a block, or drag a box; the Selected block panel edits what is selected |
| 6 | Marker | adds a marker; Shift+click moves the selected marker |
| 7 | Door | adds a doorway (dungeon rooms) at the bottom centre of a 3 × 3 opening, facing the R side |
| 8 | Anchor | sets the cell that sits on the terrain surface |

Brushes for Place, Erase and Paint: **voxel**, **line** and **box** / **hollow box** (drag from
corner to corner; the size shows while dragging), and **flood** (fills the connected cells equal
to the clicked one on its layer).

| Input | Does |
|---|---|
| R / Shift+R | turn the ramp or model block direction (while pasting: turn the clipboard) |
| PgUp / PgDn | top layer up / down |
| Ctrl+C, Ctrl+X, Ctrl+V | copy, cut, paste (click to place; Shift+click keeps pasting) |
| Delete | clear the selection to "keep terrain" |
| Esc | cancel paste, drag or selection |

Every edit is one undo step; a drag stroke or a field you type into is one step too. Turning or
mirroring a region turns its ramps, corners and markers with it and keeps the region's minimum
corner.

### Saving

Stamps save as text layers with a palette made from the blocks used. Over 32,768 cells, or when
the palette runs out of characters, the body goes to `<id>.bqstamp` next to the JSON. Keys the
builder doesn't know are kept. Every shipped stamp opens and saves back the same.

### Terrain preview

Pick a seed, a biome (or any) and a turn, then **Show on terrain**. The preview uses the game's
own `WorldGenerator` and `StampPlacer` on a world where this stamp is the only POI, so the
foundation skirt, leveling band, ramps, caves and trees look exactly as in game. It looks for the
first spot near the world origin with that turn; if none meets the stamp's max slope it shows a
steeper one and says so. Editing is off while the preview shows; **Refresh** after changes,
**Back to editing** to return.

### Test in game

Save first, then **Test in game** starts the client of the same build offline
(`--no-connect --loose-assets`):
- a POI stamp: `--only-stamp <id>` makes every POI in that world this stamp and spawns you next to
  the nearest one;
- a dungeon room: `--dungeon <id>` walks the dungeon whose room pool lists it. Layouts are random,
  so the room may not appear in every layout (`--dungeon-seed N` in a terminal picks another);
- a town part: `--only-town <type>` with the first town type founded in one of the part's biomes.
  The script decides whether it uses the part; the Town tab shows where it went.

The terrain preview shows a town part on its own, as if it were an ordinary POI.

## Model Builder

The Model tab edits `.bqmodel` files ([MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md)). The 3D
view draws the model with the game's model pipeline and lighting, next to a 1.8 m player-height
marker and the 1 m grid. Models face -Z, so the tab opens on a three-quarter front view.

### Panels

| Panel | Has |
|---|---|
| Outliner | the node tree. Drag a node onto another to re-parent it (or onto "drop here" to make it a root); double-click or press F2 to rename inline; right-click any node, socket, or empty area for a context menu (Add Child / Sibling / Socket, Cut, Copy, Paste as Child / Sibling, Duplicate, Mirror X, Rename, Frame in View, Center Pivot on Shape, Reset Transform, Move Up a Level, Make Root, Delete) |
| Node | name, pivot position, rotation (degrees), scale, primitive, size (W, D for planes), offset, segments, colour source; the Faces header has a colour and a texture per face (Front and Back for planes, with Back mirroring Front unless set), with rotation, flip and UV offset / scale |
| Sockets | add a socket (standard names or any name) on the selected node, edit its offset and rotation, and preview a gear model from `assets/models` on it |
| Node sets | make a set from a node and its children, add or remove the selected node, delete |
| Model | the slot preview colours (skin, primary, accent, material) and the model's size |
| Outfits | preview-only reference body underneath when editing hair, accessories or armor (auto-detected for `hair/` and `wearables/` models), plus hair, accessories, armor and weapons overlaid on the body with common equipment configurations, mob presets from `creatures.json`, per-slot overrides and outfit colours |
| Textures | the face textures in `assets/textures/models` (with filter and reload); make a new 16×16 or 32×32 opaque or transparent one |
| Pixel painter | edits the selected texture: pencil, flood fill, eraser (transparent cutout), clear transparent, right click to pick a colour, recent colours, undo a stroke, Apply to selected, Save texture |

### Editing

- **Viewport toolbar** (top of the 3D view): toggle between **Select** (`Q`), **Translate** (`W`),
  **Rotate** (`E`), **Scale** (`R`) and **Bounds** (`B`), plus **World / Local** axes (`X`),
  **Pivot** (`P`), and **Snap** (right-click **Snap** to pick grid steps).
- **Select** a node in the Outliner, or click its shape in the 3D view.
- **ImGuizmo controls** (W / E / R / B): translate, rotate, scale or drag the bounding-box handles
  of the selected node (with its children and sockets moving and scaling together). **Bounds** wraps
  the selected node's subtree and updates its position and scale while keeping the opposite face
  anchored. With a socket selected, Translate and Rotate move or turn the socket. **P** toggles
  pivot mode: the gizmo moves the node's pivot and leaves its shape, children and sockets where they
  are.
- **Mirror X** copies the node and its children to the other side, renaming `_l` / `_r` and
  mirroring their sockets.
- **Context menus:** right-click a node or socket in the Outliner (or short right-click a shape or
  empty space in the 3D view) to add child/sibling primitives or sockets, cut/copy/paste subtrees
  (including children, sockets and face textures, even across models), duplicate, mirror, rename,
  frame in view, center pivot on shape, reset transform, reparent, or delete.
- **Ctrl+X / Ctrl+C / Ctrl+V** cuts, copies and pastes node subtrees, **Ctrl+D** duplicates,
  **F2** renames inline in the Outliner, **Delete** deletes the selected node or socket, **Esc**
  clears the selection.
- Painting a texture updates the 3D view at once; the PNG is written when you press Save PNG.
- Every change is one undo step; a gizmo drag or a colour drag is one step.

### Importing JSON

`Editor --import IN.json --out OUT.bqmodel` writes a model from the JSON that `--dump` prints
(`--out OUT.bqanim` does the same for a clip; its keys may give rotations as `"e": [x, y, z]` degrees).
Parents are named and must come before their children. Missing fields take their defaults,
`"euler": [x, y, z]` (degrees) may replace `"rotation"`, and colours are `"#RRGGBB"` or
`"#RRGGBBAA"`. It is for bootstrapping and scripted fixes. Edit models in the tab otherwise.

## Animation Editor

The Animation tab edits `.bqanim` clips ([MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md)) on a
model. A clip in `animations/<model>/` opens on `models/<model>.bqmodel`; **Plays on** in the Clip
panel picks any other model. Clips bind by node name, so the panel lists the nodes the model
lacks (those tracks are skipped), which is how a clip made on the player is checked on a creature.

### Panels

| Panel | Has |
|---|---|
| Timeline | play / pause, start, end, the playhead time and frame; a ruler to scrub; the **dope sheet** or the **curve view** |
| Clip | name, length (optionally stretching the keys), loop, snap (fps), the model it plays on and the nodes it lacks, onion skins, playback speed, the layered preview |
| Key | the selected key's time, value (degrees for rotations) and easing; easing for several keys; copy, paste, delete |
| Events | add an event at the playhead (`hit`, `footstep`, `cast_release`, `vfx`, `sfx`), edit its time, name and tag, delete |

### Posing and keys

- **Select** a node by clicking it in the 3D view or its row in the dope sheet.
- **Gizmo** (W / E / R): moving, turning or scaling the selected node sets a key at the playhead
  on that channel (position, rotation or scale). One drag is one undo step.
- **K** keys the selected node's position, rotation and scale at the playhead.
- Keys snap to the frame rate set in the Clip panel (30 fps by default; 0 = free).
- Values are relative to the rest pose, so a clip only stores how far each node moves.

### Dope sheet

- One row per node with tracks (and the selected node), with a row per channel under it; click a
  node's arrow to fold it. A node row's diamonds stand for every key of that node at that time.
- The **Events** row shows the events. Drag one to move it; double-click empty space to add one.
- **Click** a key to select it (Ctrl or Shift adds), **drag** to move the selected keys, drag on
  empty space to box-select. Clicking empty space also moves the playhead.
- **Right click** a key: easing (Step, Linear, Ease in/out, Cubic), Copy, Delete. Diamond colours
  show the easing.
- Tracks for nodes the model lacks are listed last, in orange.

### Curve view

Shows the selected key's track (or the selected node's rotation): x, y and z over time, with
rotations in degrees. Drag a key's point up or down to change that component.

### Previews

- **Onion skins:** the pose a step before (blue) and after (orange) the playhead, as wireframes.
- **Layer over a base clip:** pick a base clip and a mask (a node set such as `upper_body`). The
  base loops and this clip plays on the mask's nodes over it, with the game's blend
  (`blendPoses`), as an attack layers over a run.

### Shortcuts

| Key | Does |
|---|---|
| Space | play / pause |
| K | key the selected node |
| Delete | delete the selected keys |
| Ctrl+C, Ctrl+V | copy keys, paste them at the playhead |
| Left / Right | step one frame |
| Home / End | start / end of the clip |
| Esc | clear the selection |

### Importing animations from glTF

**Import from glTF...** in the Clip panel opens a window that turns a skeleton's animations in a
`.glb` or `.gltf` file (Blender, Mixamo and most tools export them) into clips for the model the
tab plays on. How the retargeting works is in
[MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md#importing-from-gltf).

Reading the file, mapping it, previews and imports run on a background thread, so the Editor keeps
drawing. While one runs, a progress bar under the path says what it is doing, with **Cancel**. The
map and options stay editable during a preview: the preview is redone with the new settings. They
are locked while a file is read or clips are written. A 21 MB file with 120 animations reads in
about half a second.

1. **Load** a file: type its path, or use **Browse...**.
2. **Bones:** each of the model's nodes follows at most one bone. **Auto map** fills the table by
   name: an exact name first, then common rig names (Mixamo's `LeftForeArm`, Blender's
   `UpperArm.L`, `thigh_l`, `Spine2` ...) for the standard humanoid nodes. Pick another bone from
   a node's list, or `-` to leave the node in its rest pose. The list is the file's node tree;
   greyed entries are mesh holders, not bones. **Turn** adds a fixed local rotation to a node
   (degrees), for a hand or foot that comes out twisted. With **Show skeleton** on, the source
   skeleton stands beside the model: mapped bones are gold, the selected node's bone is white.
3. **Retargeting:**
   - **Reference pose:** the pose motion is measured from. Use the skin's bind pose, the nodes'
     rest transforms, or the first frame of one of the file's animations (a T-pose clip).
   - **Source faces:** the way the source model faces. glTF models face +Z; ours face -Z.
   - **Point limbs like their bones:** arms and legs turn to point where their bones point, so a
     T-posed source plays right on a model whose arms hang down. Turn it off for a source posed
     like the model, or for a rig whose limb bones don't run along the limb.
   - **Root motion:** the first mapped node off the ground (the hips) takes its bone's movement,
     scaled by the two hip heights (or by **Motion scale**). **In place** keeps only the up and
     down movement.
   - **Keys per second** and **Drop keys within**: the clip is sampled at that rate, then keys
     that a straight blend between their neighbours already gives (to that many degrees) are
     dropped.
4. **Animations:** tick the ones to import, then edit their clip names and the loop flag (both are
   guessed from the animation's name). **Preview** puts that animation's clip in the editor as an
   unsaved clip, so it plays on the model and **Save** writes it to `animations/<model>/<name>.bqanim`.
   With **Live preview** on, the previewed clip updates as the map and settings change. One undo
   step covers all of those updates.
5. **Import N clip(s)** writes every ticked animation to `animations/<model>/`. A clip that
   already exists there is marked and skipped unless **Overwrite existing** is ticked.

The map and settings are kept for each pair of source file and model in
`cache/editor/retarget/<file>__<model>.json`, and come back the next time that file is loaded
on that model.

From the command line:

```
Editor --import-gltf robot.glb --model humanoid [--anims walk,run] [--settings FILE.json] [--out DIR] [--list]
```

This prints the bone map and writes each animation, or only those in `--anims` (by clip name), to
`--out` (default `assets/animations/<model>/`). It uses the window's saved settings for that file
and model when there are any, or `--settings`. `--list` prints the map and the animations without
writing anything.

## VFX tab

Edits one `assets/vfx/*.json` file of particle effects; the format, the names the game plays and
the fallbacks are in [VFX.md](VFX.md). The Files window lists the effect files.

### Panels

| Panel | Has |
|---|---|
| Effects | every effect in the file, with a filter; **+ New**, **Duplicate**, **Delete** |
| Effect | the id (rename with Enter; the tooltip lists the names the game plays), cull distance, comment, the light (on/off and its keys), the emitter list with add, duplicate, delete and move up / down |
| Emitter | every property the emitter sets, one row each with an editor for its kind; **x** removes a key (back to its default), **+ property** adds one. Hover a key for what it does |
| Preview | play / pause, restart, stop emitting, loop, speed, reload sprites; the moving emitter (path radius, speed, aim along motion), the tint and radius an ability would play it with, the height; live counts and timings; the Problems list |

**Editors by kind:**
- numbers drag;
- ranges switch between one value and `[min, max]` (**range** / **single**);
- shapes, blends and aligns are lists;
- sprites list the particle atlas (and "soft dot");
- curves: a key list (t, value) with **+ key**, **x** and **constant**, plus a plot;
- gradients: a key list with a colour or **tint** per key, plus a preview bar.

A drag is one undo step.

### Preview

The selected effect plays at the origin in the 3D view, with:
- a cross and its name;
- a blue arrow showing the direction it plays with;
- an orange circle showing the radius (`scale_with_radius` emitters scale to it).

Every edit re-checks the file with the game's reader. An edit that doesn't load shows its error under Problems, and the preview keeps playing the last good version. Problems also lists emitters whose sprite isn't in `textures/particles`.

**Tips:**
- Turn on **Move** to see trails; with **Aim along motion**, a projectile's effect points along its flight.
- One-shots replay while **Loop** is on.

**Save** (Ctrl+S) refuses a file that doesn't load. Saved files keep the hand-written layout: one line per effect key, and each emitter on one wrapped line. A running client hot-reloads the file at once.

## Town tab

Edits one town type, `assets/data/towns/types/<id>.town.json` ([TOWNS.md](TOWNS.md)), and lays
it out with the game's own planner and Lua script on real terrain. The Files window lists the
town types.

| Panel | Has |
|---|---|
| Town type | id, name, tier, the layout script, weight, the **name style** (with six sample names), **Townsfolk** (pedestrians, which npc creatures, farm workers per farm and their work hours), radius, relief, min parts, biomes, required districts, a theme per biome, and the script parameters as JSON (applied when you leave the box, if it parses) |
| Town layout | the world seed and a centre; **Find a site**: the nearest place within 4 km the game itself would found this town; **Lay out at centre**: the script run on the centre whatever the terrain; **Any biome**; **Re-layout after edits**; **Test in game**. Below: problems, the site and its name, part and road counts, the layout's time and Lua instructions, parts per district, the required districts it missed, and the script's `ctx.log` lines |
| Town map | the layout from above on shaded terrain: parts coloured by district (underground darker), roads and plazas, the square it must stay inside, and the spawn point (blue). **Townsfolk paths** draws the walk graph: links, nodes, farms (green) and the night spot (a star). The wheel zooms, a drag pans, and hovering a part shows its id, district, position, height and turn |

The map replaces the 3D view while this tab is open. The layout reruns after each finished edit,
so a change to a parameter shows at once. **Save** refuses a type the game would reject (no
script, an unknown theme, bad numbers). **Test in game** (after saving) starts the client
offline with `--only-town <id> --seed N`, so every town in that world is this type.

## Quests tab

Edits one quest file, `assets/data/quests/*.json` ([QUESTS.md](QUESTS.md)): every quest in it,
and what each is attached to. The Files window lists the quest files.

| Panel | Has |
|---|---|
| Quest list | the file's quests by name, with their giver; **+ New**, **Duplicate**, **Delete**, move up and down, a filter |
| Quest | id (renamed when you leave the box, and in every quest of the file that requires it and in its chains), name, level, repeatable, **Bounty contract**; **Conditions**: a time limit in seconds (0: none) and **Needs standing** (a faction players have a standing with, and a tier); the **giver**: npc, org (an organization: any of its staff), creature (a mob: offered when killed), block or item, then which one from the game's own lists (with a filter); **Hand in to**: none (completes by itself), an npc, an org or a block; the offer, progress and hand-in texts; **Objectives**: kind (kill, gather, craft, collect, talk, use, visit, script; hover for what counts), target from the list that kind can name (visit: POIs, town parts and town types; script: a key you type), count (for visit: how many different places, 1..50), **party** (whether party members nearby share it; hover for the kind's default; not for collect), order, remove, and the log text; **Rewards**: XP, gold, items with counts, and gear (**+ Gear**: a template, then each part slot's part and material from what it accepts, up to two affixes that fit the slot, and an upgrade; picking another template refills its parts), **+ Standing** (a faction and an amount, negative to cost standing) and **Choose one** (2..6 options the player picks from when handing it in, each an item stack or a piece of gear; the first **+ Choice** adds two); **Requires**: the quests, in this file or others, that must be done first |
| Quest preview | in the middle: how the giver's dialog reads (name, contract mark, standing needed, its chain and chapter, offer, time limit, objectives with `0 / N`, where to hand it in, rewards with faction names and the choice), and what the turn-in says before and when it's handed in |
| Quest problems | what the game would refuse the file for, checked with the game's reader against its creatures, items, blocks, places, factions and the quests in other files (duplicate ids, unknown requires, unknown factions or tiers, chains whose chapters don't require each other), and whether the game's dialogue and rumors still find the quests they name (a quest renamed or removed here) |
| Quest chains | the file's chains: id, name and chapters in order (pick a quest for each, move, remove); **+ Chapter** adds the selected quest; **+ Chain** starts one from the selected quest and the quest it requires |

**Save** refuses a file the game would reject. The game reads quest files when it starts: restart
the server and client to play an edit. `--open assets/data/quests/FILE.json --quest ID` opens on a
quest.

## Market tab

Stage 13. Edits the NPC market's basket, `assets/data/market/npc_market.json`
([SOCIAL.md](SOCIAL.md#the-npc-market)).

| Panel | Has |
|---|---|
| Basket | every entry: item, lot, daily volume, its value, its reference price to start (value × `ref_start`) and what a lot posts for (× `sell_min`..`sell_max`, from `game.json`); add an item (a part also needs its material), remove, move up and down |
| Basket entry | the selected entry's lot (1..1000) and daily volume (1..100000) |
| Market problems | what the game would refuse it for, with the game's reader |

## Vendors tab

Stage 13. Edits a vendors file's trade terms, `assets/data/vendors/*.json`
([SOCIAL.md](SOCIAL.md#merchants)). Other keys (what it sells, its flags) pass through.

| Panel | Has |
|---|---|
| Vendor list | the file's vendors by name, with their id and flags (bank, broker, bazaar, stall, consign, repairs) |
| Trade terms | sell rate and markup; **Prefers**: a tick for every kind it can name (item categories, gear kinds, material categories and every item tag) and the prefer rate. Service vendors (bank, Broker, Bazaar, stall, Consigner) have none |
| Vendor problems | what the game would refuse it for: every item, loot and vendor file with this one in its place, through the game's checks, and each vendor's creature an npc |

Saving writes one line of keys per vendor and one line per item it sells (hand alignment in the
file isn't kept). **Save** refuses a file the game would reject.

## Classes tab

Stage 14 milestone 11. Edits a classes file (`assets/data/classes/*.json`: classes, kits, talent
trees, the progression) or the gear sets (`assets/data/items/sets.json`;
[CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md), [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#gear-sets)).
Keys the tab doesn't know pass through. `--class-entry ID` opens on an entry.

| Panel | Has |
|---|---|
| Class file | the sections the file has (Classes, Kits, Talents, Sets); the entries by name, talents under their tree and branch, keystones marked; a filter; add (a talent goes into the selected one's branch, on the row picked) and remove |
| Class entry | every key of the entry: text, numbers and ticks in place; stat maps (`stats`, `per_level`, `flat`, `percent`) as a number a stat, with add and remove; lists and other maps (abilities, bonuses) as JSON text with Apply; a talent's keystone script |
| Class problems | what the game would refuse it for: the combat data (every classes, abilities, statuses, creatures and spawns file with this one in its place) or the item data, through the game's checks; then every script it names, red when it isn't there |

Saving writes each class, kit and set as a block (its maps and lists a line each), a talent a
line, and the progression a key a line. **Save** refuses a file the game would reject.

## Achievements tab

Stage 15 milestone 12. Edits an achievements file (`assets/data/achievements/*.json`;
[ACHIEVEMENTS.md](ACHIEVEMENTS.md)). Keys the tab doesn't know pass through. `--achievement ID`
opens on one. **New** makes an empty file; there's no copy, since achievement ids are global.

| Panel | Has |
|---|---|
| Achievement categories | each category with how many achievements and points it has; add one, rename it, and remove it once it's empty |
| Achievement list | the chosen category's achievements: name, what it counts, `n`, points and title; add, duplicate (the copy has no title, as titles are unique), remove, and move up or down |
| Achievement | name, text, category, points, kind (picking another clears `of`), the count or value to reach, `of` (each entry from what that kind can name: ids and tags), and the title |
| Achievement problems | what the game would refuse it for: every other achievements file and this one through the game's reader, then the content checks (what `of` names, levels and skill levels in range, unique titles) |

Saving writes each category and achievement on one line. **Save** refuses a file the game would
reject.

## Tables tab: encounters

Stage 15 milestone 12. A dungeons file (`assets/data/dungeons/*.json`) or a creatures file in the
**Tables** tab also gets the game's own checks, with every other file and this one as they'd load:
- a dungeon's boss, rooms, rewards, Heroic rewards and entrances;
- each rare's biomes, timers and unique, and each world boss's biome, places and loot.

What they find shows under **Table problems**. An **Encounters** panel lists the file's dungeons
(level, players, boss and rewards), rares (biomes, respawn and unique) and world bosses (biome,
places, arena and timer).

## UI tab

Edits the whole game UI at once ([GAME_UI.md](GAME_UI.md)): the theme, `assets/ui/theme.json`,
and every screen, `assets/ui/screens/*.json`. The middle of the window is a **live preview**,
drawn by the game's own UI code and renderer at a game resolution you pick, so what you see is
what the client draws. Open it from its tab, or with `--open assets/ui/theme.json`.

| Panel | Has |
|---|---|
| UI screens | **Preview** settings: the game resolution (1280×720 to 3840×2160), the UI scale (the game's rule by height, or a fixed one), **Show hidden nodes** (draw nodes that start hidden, such as the target frame), **Outlines** (every node's box), **Interact** (hover, press and drag windows as in the game; no editing while on), the backdrop colour and **Sample data** (below). Then the screens (`*` = unsaved): click one to edit it, tick others to show them under it (the HUD under a window). **New screen** makes `screens/<name>.json` with a window. The unsaved files are listed at the bottom |
| UI tree | the screen's nodes: type, `#id` and text, greyed when hidden. Click to select; drag a node onto another to move it inside (hold Shift to put it before it instead). Right click: **Add child** / **Add after** (any type, with sensible defaults), **Duplicate**, **Copy**, **Paste as child** / **after**, **Move up** / **down** / **out**, **Wrap in a panel** (the panel takes the node's place and its anchor, pivot, offset and fill), **Delete** |
| UI node | the screen file's name, layer and whether it starts shown; then the selected node's fields, grouped and shown only where they apply to its type: id, type, style; anchor, pivot, offset, size, fill, min / max, padding; stack, spacing, align; text, wrap, text align, font, icon (with a searchable picker of the theme's aliases and RPG Awesome's names), image, value, colour, tooltip; visible, enabled, pass through, draggable. Each set field has an **x** that removes it (back to the default). **JSON** shows the node as text for anything else, applied when it parses |
| UI theme | **Colours** (pick, rename, add, remove), **Fonts** (file and size), **Images** (file and 9-slice margins, one or per side), **Icons** (aliases) and **Styles**: base, the four frames (`(inherit)` leaves it to the base, `(none)` draws none), tint, font, text colours, fill and padding, with the screens that use the style |

**In the preview:**

| Input | Does |
|---|---|
| Click | select the node under the cursor (the deepest one); Alt+click: the one around it |
| Drag | move the selected node: changes its `offset` (only for nodes placed by anchor, not by a stack); one undo step |
| Arrows (Shift: 10 px) | nudge the selected node's offset |
| Wheel, middle drag, double middle click | zoom, pan, fit the view again |
| Del, Ctrl+D, Ctrl+C, Ctrl+V, Esc | delete, duplicate, copy (as JSON), paste after the selection, clear the selection |

The selected node has a gold box, its id, type and size, and a diamond where it hangs from its
parent (its anchor point). Colours can be a theme colour's name or `#RRGGBB(AA)`.

**Sample data.** Many containers are filled by the game's code (the bag, the equipment, chat,
the party, the action bar), so in the files they are empty, and a window would look too small.
With **Sample data** on, the preview fills them from the client's `--ui-screenshot` sample state:
the Editor runs `Client --ui-screenshot ... --ui-dump cache/editor/ui_sample` in the background
(about two seconds; **Make sample** / **Refresh sample**) and grafts each bound container's
children into the preview. A node with an id that is empty in the file takes the sample's
children, and its icon, image, badge, count, bar value and text when the file has none. The
grafted nodes are never saved; clicking one selects its container. Refresh the sample after
changing ids or binding code.

**Saving.** Ctrl+S writes every changed file and nothing else: a file whose contents are back to
what was loaded isn't written. Files are written in a fixed layout: short nodes on one line,
children one per line, theme entries lined up. The first save of a file may reflow its lines;
its contents don't change. A running Dev client hot-reloads `assets/ui` within half a second, so
you can keep the game open beside the Editor. **New untitled** reads the UI from disk again; **New**
(Ctrl+N) adds a screen ([above](#files-and-saving)).

Undo covers every edit, theme and screens together (96 steps); a drag or typing in a field is
one step.

## Self-test

`Editor --selftest` needs no window. It works in `cache/editor/selftest/`:
- a stamp: save, reopen, load through `StampLibrary`;
- a 40×24×40 stamp: saves as JSON plus a `.bqstamp` body and loads;
- a model: mirror, a socket, save, reopen, `readModel`, JSON import round trip, its draw list,
  and picking a node with a ray;
- a clip: save, reopen, bind to the model, play in an `Animator` and fire its event;
- the Animation tab: K keys a node at the playhead, the pose between keys is interpolated,
  selected keys resolve and move;
- Stamp Builder edits: paint keeps shapes, a region turn turns ramps in one undo step;
- the terrain preview finds a spot and its chunks mesh;
- the VFX tab: every `assets/vfx` file opens and loads, every effect makes particles, each file
  saves and reopens unchanged; adding, editing, undoing and renaming work, and an unknown key fails;
- town parts: a shipped part keeps its district, tags, biomes and underground flag through save
  and the game's loader, and shows on the terrain preview;
- the Town tab: every town type opens, validates and saves back unchanged; a walled town lays out
  near the origin with every required district; an edit undoes; a missing script is refused;
- the Quests tab: every quest file opens with no problems, saves, reopens and loads with the
  game's reader; a quest's giver, objectives and requires are edited and load; a rename follows
  through `requires` and undoes; an npc giver that is a mob, and an id another file has, are refused;
  visit offers POIs, town parts and towns but no dungeon rooms; visit and script objectives load, and a
  visit to an unknown place is refused; a gear reward loads and is named as the bag names it, and a
  wooden blade is refused; an objective's party setting overrides its kind's default;
- the Quests tab's Stage 11 fields: standing, a time limit, reputation and a choice of rewards load
  with the game's reader and survive save and reopen with the chains; a faction with no reputation,
  an unknown tier or faction, a choice with no turn-in, a contract an npc gives and a chain whose
  chapters don't require each other are refused; a rename follows into the chains; renaming a quest
  a dialogue offers or a rumor leads to is a problem;
- dialogue and factions: the game's dialogue trees and rumors check out against its npcs, quests,
  factions and items; every faction and tier the quests name, and every creature's faction and org,
  exists; each creature that talks is an npc with one dialogue; enmity is symmetric; factions have
  standings and tiers;
- Stage 12 community data: the `mailbox` and `company_vault` blocks; the `mailbox` part; the
  `company_hall` part with a `hall_clerk` post and a vault; the clerk an npc whose dialogue opens
  the ledger; the guildmaster charters and talks about the world guilds; the Leader may do
  everything with no vault limit; the company settings in range; every world guild has people
  and its halls are stamps; the Community windows' screens exist;
- the Market tab: the shipped basket opens with no problems and survives save and reopen; an item
  already in it, a lot over 1000 and an unknown item are refused, and undo takes them back;
- the Vendors tab: `vendors.json` opens with no problems, survives save and reopen, and as saved
  reads back the same with the game's reader; prefers offers gear kinds and item tags; a valid
  kind is fine, an unknown kind and a creature that isn't an npc are refused;
- the Achievements tab: `achievements.json` opens with no problems, survives save and reopen, and
  as saved reads back the same with the game's reader; a kill of an unknown creature, a title
  another achievement gives, a level achievement with an `of` and a level over the cap are
  refused; a duplicate drops its title; only an empty category goes; undo takes every edit back;
- the Tables tab's encounters: `stronghold.json` lists its dungeon, and a boss that is no boss is
  refused; `creatures.json` lists every rare and world boss, and a rare in an unknown biome is
  refused;
- New files: a blank and a copied stamp, a model, a blank and a copied clip, an effects file, a
  quest file, a copied town type and a blank and a copied UI screen (in a copy of `assets/ui`), each named after
  its file, with the original untouched and an existing name refused.

It prints one `PASS` / `FAIL` line per check. `scripts\run_tests.ps1` runs it after the unit tests
when no doctest arguments are given.
