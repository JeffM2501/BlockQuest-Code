# The Editor

Stage 7. One app, `Editor`, holds the three authoring tools as tabs: **Stamp**, **Model** and
**Animation**. It saves the exact files the Client and Server load, with no conversion step:
- stamps: `assets/stamps/**/*.stamp.json` (plus a `.bqstamp` body when big; see [STAMPS.md](STAMPS.md));
- models: `assets/models/<id>.bqmodel`;
- clips: `assets/animations/<model>/<clip>.bqanim`.

Formats and the editing rules are in [MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md). Why it is
one app sharing the client's renderer: [ADR-0026](decisions/ADR-0026-one-editor-app-and-clientcore.md).

> Draft. The shell (milestone 3) and the Stamp Builder (milestone 4) are done. The Model and
> Animation tabs show and save documents with basic tools until milestones 5 and 6.

Code: `src/tools/editor/` (`EditorApp`, `EditorTool` + `Tools`, `Gizmo`, `SelfTest`), on top of
`ClientCore` (renderer, ImGui glue, `ViewCamera`) and the headless documents in `bq/edit`.

## Running it

```
..\cache\build\bin\Dev-x64\Editor\Editor.exe [--open FILE]
```

The Editor always works on the loose `assets/` folder (never the Release pack), in every build.
Debug and Dev builds are console apps (log in the console); Release is a windowed app.

| Flag | |
|---|---|
| `--open FILE` | open a `.stamp.json`, `.bqmodel` or `.bqanim` in its tab |
| `--dump FILE` | print a `.bqmodel` or `.bqanim` as JSON and exit (no window); for reviewing binary changes |
| `--import IN.json --out OUT.bqmodel` | write a model from the `--dump` JSON form and exit (Model Builder, below) |
| `--selftest` | headless save and reload of one asset of each kind (below); exit code 0 = pass |
| `--hidden` | create the window hidden (smoke tests) |
| `--quit-after N` | quit after N seconds (smoke tests) |
| `--screenshot FILE.png` | also write the 20th frame to a PNG (works with `--hidden`) |
| `--width W --height H` | window size (default 1600×900) |
| `--gpu-driver NAME`, `--gpu-debug` / `--no-gpu-debug` | as for the Client |
| `--assets DIR`, `--cache DIR`, `--log LEVEL` | the shared workspace flags ([BUILD.md](BUILD.md)) |

## Layout

- The **3D view** fills the window behind everything: the game's renderer, a 1 m ground grid and
  the tool's wireframes and markers.
- ImGui windows **dock** over it (drag a title bar onto a dock target). The layout is saved in
  `cache/editor/imgui.ini`. The first run docks Files and the tool palettes on the left and the
  properties on the right. **View > Reset layout** restores that.
- **Menu bar:** File, Edit, View, then the tool tabs and the open file's name (`*` = unsaved).
- **Files** window: every file of the current tab's kind under its folder, with a filter. Double
  click to open.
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
| W / E / R | Model tab gizmo: move / rotate / scale |
| Left drag on a gizmo handle | Model tab: move, turn or scale the node; one undo step per drag |
| Ctrl+N | new document |
| Ctrl+S, Ctrl+Shift+S | save, save as |
| Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z) | undo, redo |

## Files and saving

- **New** makes an untitled document. The first **Save** asks for a path inside the tab's folder.
- **Recent files** (File menu) are kept in `cache/editor/recent.txt`.
- Saves go through a temporary file and a rename, so a crash never leaves half a file.
- **Unsaved changes:** opening, New and quitting ask Save / Discard / Cancel for each tab with
  changes.
- Stamps that reference a body file (`body_file`) open it from the stamp's own folder.

## Undo

Every tab's document keeps its own history (`bq/edit/EditDocument`, 128 steps). A gizmo drag or
typing in a field is one step. The Edit menu names the step that undo or redo will apply. Saving
doesn't clear the history; undoing back to the saved state clears the `*`.

## Stamp Builder

Builds POI stamps and dungeon rooms ([STAMPS.md](STAMPS.md), [DUNGEONS.md](DUNGEONS.md)). The
stamp is drawn with the game's renderer, textures and torch light, at the origin: x east, z south,
layer 0 on the grid.

### Panels

| Panel | |
|---|---|
| Stamp Tools | the mode and the brush |
| Blocks | what Place puts down: a block, air (carves the terrain) or "keep terrain"; the shape (full, partial 25/50/75 %, ramp, inner and outer corner) and the side a ramp faces. Shapes a block doesn't allow are greyed out |
| Layers | the top layer shown (everything above is cut away), solo, and the layer's cell grid with carved air in orange |
| Region | the selection (editable corners), copy, cut, clear, fill, hollow fill, paint, turn left / right, mirror; the clipboard, which can be turned and mirrored before pasting |
| Stamp | id, type, size (resize with a shift of the contents), anchor, blending (foundation depth and block, leveling radius, ramps), placement (weight, max slope, biomes), dungeon room role and doorways; **Test in game** |
| Markers | add (type and tag), select, move, retag and delete markers |
| Problems | everything the game would refuse, live; click one to look at its voxel |
| Terrain preview | the stamp placed on generated terrain (below) |

### Modes and brushes

| Key | Mode | Click | 
|---|---|---|
| 1 | Place | puts down the Blocks panel's choice next to the face under the cursor, or on the floor |
| 2 | Erase | sets cells back to "keep terrain" (drag to erase a stroke) |
| 3 | Paint | changes the block of existing cells, keeping their shapes (drag to paint a stroke) |
| 4 | Pick | takes a cell's block, shape and orientation, then returns to Place |
| 5 | Select | drag a box |
| 6 | Marker | adds a marker; Shift+click moves the selected marker |
| 7 | Door | adds a doorway (dungeon rooms) at the bottom centre of a 3 × 3 opening, facing the R side |
| 8 | Anchor | sets the cell that sits on the terrain surface |

Brushes for Place, Erase and Paint: **voxel**, **line** and **box** / **hollow box** (drag from
corner to corner; the size shows while dragging), and **flood** (fills the connected cells equal
to the clicked one on its layer).

| Input | Does |
|---|---|
| R / Shift+R | turn the ramp direction (while pasting: turn the clipboard) |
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
  so the room may not appear in every layout (`--dungeon-seed N` in a terminal picks another).

## Model Builder

The Model tab edits `.bqmodel` files ([MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md)). The 3D
view draws the model with the game's model pipeline and lighting, next to a 1.8 m player-height
marker and the 1 m grid. Models face -Z, so the tab opens on a three-quarter front view.

### Panels

| Panel | Has |
|---|---|
| Outliner | the node tree. Drag a node onto another to re-parent it (or onto "drop here" to make it a root); Add (any primitive or an empty node), Duplicate (with children), Mirror X, Delete |
| Node | name, pivot position, rotation (degrees), scale, primitive, size, offset, segments, colour source; the Faces header has a colour and a texture per face, with rotation and UV offset / scale |
| Sockets | add a socket (standard names or any name) on the selected node, edit its offset and rotation, and preview a gear model from `assets/models` on it |
| Node sets | make a set from a node and its children, add or remove the selected node, delete |
| Model | the slot preview colours (skin, primary, accent, material) and the model's size |
| Textures | the face textures in `assets/textures/models`; make a new 16×16 or 32×32 one |
| Pixel painter | edits the selected texture: pencil, flood fill, right click to pick a colour, recent colours, undo a stroke, Save PNG |

### Editing

- **Select** a node in the Outliner, or click its shape in the 3D view.
- **Gizmo** (W / E / R): moves, turns or scales the selected node. With a socket selected it moves
  the socket. **P** toggles pivot mode: the gizmo moves the node's pivot and leaves its shape,
  children and sockets where they are.
- **Mirror X** copies the node and its children to the other side, renaming `_l` / `_r` and
  mirroring their sockets.
- **Ctrl+D** duplicates, **Delete** deletes, **Esc** clears the selection.
- Painting a texture updates the 3D view at once; the PNG is written when you press Save PNG.
- Every change is one undo step; a gizmo drag or a colour drag is one step.

### Importing JSON

`Editor --import IN.json --out OUT.bqmodel` writes a model from the JSON that `--dump` prints.
Parents are named and must come before their children. Missing fields take their defaults,
`"euler": [x, y, z]` (degrees) may replace `"rotation"`, and colours are `"#RRGGBB"` or
`"#RRGGBBAA"`. It is for bootstrapping and scripted fixes. Edit models in the tab otherwise.

## Animation tab

| Shows | Edits so far |
|---|---|
| clip summary and a time slider | the clip settings; the timeline arrives in milestone 6 |

## Self-test

`Editor --selftest` needs no window. It works in `cache/editor/selftest/`:
- a stamp: save, reopen, load through `StampLibrary`;
- a 40×24×40 stamp: saves as JSON plus a `.bqstamp` body and loads;
- a model: mirror, a socket, save, reopen, `readModel`, JSON import round trip, its draw list,
  and picking a node with a ray;
- a clip: save, reopen, bind to the model, play in an `Animator` and fire its event;
- Stamp Builder edits: paint keeps shapes, a region turn turns ramps in one undo step;
- the terrain preview finds a spot and its chunks mesh.

It prints one `PASS` / `FAIL` line per check. `scripts\run_tests.ps1` runs it after the unit tests
when no doctest arguments are given.
