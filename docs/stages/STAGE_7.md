# Stage 7: The content authoring tools

**Definition of Done:** each tool can create, edit, preview, save and load assets in the exact
runtime formats the Client and Server use, with no manual conversion step.

Built in ten milestones, 2026-12-03 to 2026-12-04. The plan's three tools are tabs in one
**Editor** app; the game now draws players, creatures and gear as animated models made with them.

**Decisions with the project owner:**
- **One Editor app** with Stamp, Model and Animation tabs. The client's renderer moves into a
  library both apps link (ADR-0026).
- **The game uses the results:** players, creatures and gear parts become models, and avatars play
  clips.
- **Models and clips are binary** (`.bqmodel`, `.bqanim`, Git LFS), readable as JSON through
  `Editor --dump` (ADR-0027).
- **Stamps stay text layers**, switching to a `.bqstamp` body over 32,768 cells.
- **The ImGui screens are retired** after the 6B play test (milestone 9).

## What was built

| Area | Where | Notes |
|---|---|---|
| ClientCore | `src/clientcore` (static lib) | the renderer (split by pass: world, entities, models, UI), the ImGui SDL_GPU glue, the view camera (orbit, pan, fly), one-frame PNG capture. Client and Editor link it |
| Model format | `bq/model/Model` | BQMD: parent-first node tree, pivots, primitives (box, wedge, cylinder, sphere, plane), per-face colours or material slots, face textures, sockets, node sets, bounds; readers refuse bad files with a reason |
| Clip format and playback | `bq/model/Animation`, `Animator` | BQAN: tracks per node and channel, step / linear / ease / cubic keys, events, loop; sampling, quaternion blending, cross-fades, masked layers, events that fire once per pass; clips bind by node name |
| Drawing models | `bq/model/ModelDraw`, `shaders/model.*.hlsl` | unit primitives drawn instanced (a 3×4 matrix, six face colours and a texture rectangle each), face textures packed at runtime, the entity lighting and fog |
| Editing core | `bq/edit` | snapshot-undo documents for stamps, models and clips (128 steps), stamp picking and region transforms, a real-terrain stamp preview. No SDL or GPU: tested headless |
| The Editor | `src/tools/editor` | docking shell with a default layout, Files window, New / Open / Save / Save As / recent files, unsaved-change prompts, undo per tab, gizmo, `--dump`, `--import`, `--selftest`, `--screenshot` |
| Stamp Builder | Stamp tab | 8 modes, 5 brushes, every shape and ramp turn, layers with cut-away and solo, regions (copy, cut, paste, turn, mirror, fill), markers, dungeon rooms and doorways, live validation, terrain preview in four turns, **Test in game** (`--only-stamp`, `--dungeon`) |
| Model Builder | Model tab | outliner with drag re-parenting, primitives, pivot mode, Mirror X, per-face colours and textures, a 16 / 32 px pixel painter, sockets with gear previews, node sets, slot colours |
| Animation Editor | Animation tab | dope sheet and curve view, gizmo posing that keys at the playhead, K, easing per key, events row, copy / paste, frame snap, onion skins, a layered preview with a mask, nodes the model lacks |
| Starter content | `assets/models`, `assets/animations` | 36 models: the player, 8 enemy types, 2 NPCs, 4 dummies and every gear part. 13 clips: the humanoid set (idle, walk, run, jump, attack, shoot, cast, block, dodge, hit, death), the boss's slam and the dummies' wobble |
| Avatars in the game | `bq/model/AvatarAnim`, `client/ClientModels.cpp` | clip choice from speed, ground state, the state bits and cast events (no protocol change); attack and cast clips fitted to the server's timing; upper-body layers while moving; distance detail (20 / 10 / 5 Hz past 24 / 56 / 110 m); gear on sockets in material colours; first-person arms; hot reload in Dev |
| Item pictures | `bq/model/ModelIcon` | parts and gear slots show their models, drawn on the CPU (64 px) into the UI atlas; glyphs where there's no model |
| Data links | `creatures.json`, `parts.json`, `game.json`, abilities | creature `model` / `scale` / `clips`, part `model` / `socket`, `player_model`, ability `anim`; content loading refuses a missing or unreadable model |
| Cooker | `bq/game/AssetCooker` | models and clips are packed unchanged, and every one must read cleanly or the cook fails |
| Debug tools | `ClientApp.cpp` | the big overlay became a small **F1** stats strip; every readout, option and Dev command is in the **F3 Debug** window |
| ImGui screens retired | `ClientGameplay`, `ClientCombat`, `ClientDungeon`, `ClientSocial` | the Stage 3-6A screens and `--imgui-ui` deleted (~1,400 lines); the files keep the messages, input and world-space markers |

## Tests

| File | Covers |
|---|---|
| `test_model_format.cpp` | write → read byte-identical; every rejection; parent-first order; sockets; bounds; hierarchy evaluation against known matrices; every shipped model loads |
| `test_animation.cpp` | sampling at, between and past keys; every easing; loop and clamp; quaternion blending; cross-fades; masked layers; events once per pass (and when a frame skips them); binding by name; every shipped clip loads and binds |
| `test_edit_stamp.cpp` | brushes, shapes, turns; region copy / paste / turn / mirror (markers and orientations turn); undo and redo; every shipped stamp opens and saves back the same; the text / binary switch; saved stamps load through `StampLibrary` |
| `test_edit_model.cpp`, `test_edit_anim.cpp` | node add, re-parent, mirror, delete with undo; key editing and easing; clip JSON import; saved files read by the runtime readers |
| `test_model_draw.cpp` | draw lists, face textures, picking, decompose; the starter models and clips retarget onto every humanoid |
| `test_animator.cpp` | clip choice, wind-up scaling, layers and the death hold, distance detail, the real-asset library, content model references, model pictures |
| updated | `test_ui` (slot pictures and the glyph fallback), `test_collision` (the camera ray passes through flowers), `test_vfs` (the background file watcher), `test_cooker` (models and clips checked) |

**The Editor itself:** `Editor --selftest` (36 checks) saves and reloads a stamp, a big stamp, a
model and a clip, drives the Animation tab and the Stamp Builder, and meshes a terrain preview.
`run_tests.ps1` runs it.

Debug, Dev and Release: 220 test cases, 79,212 assertions, all passing, plus the Editor self-test;
zero warnings; `format.py --check` clean.

## The load check (milestone 8)

The Stage 6 gate again (`run_load_test.ps1 -Final`: 128 bots for 600 s with combat, dungeons,
social and a restart at 300 s), now with animated models. All server targets met (tick p99 11.6 /
9.2 ms, 6.0 / 4.9 KB/s down per player). The observer client drew 47 players on average with
p99 **2.83 ms** (target 16.7 ms) and no frame over budget; Stage 6 had 2.50 ms with boxes. Details
in [LOAD_TESTING.md](../LOAD_TESTING.md).

## Bugs found and fixed during the stage

- **`--open` in the Editor** loaded the file, then the tab bar switched back to the old tab.
- **Panels floated on top of each other** on the first run: there's now a default docked layout
  and View > Reset layout.
- **Models opened showing their backs** (they face -Z): the Model and Animation tabs open on a
  three-quarter front view.
- **A use-after-free in a new test** that only Debug caught.
- **First-person arms** were drawn behind the camera, then too big: the body is tipped forward
  about the shoulders.
- **The camera pulled in for wildflowers** (play test): it now ignores walk-through blocks, and
  plants close to the lens fade in third person.
- **A stutter twice a second in Dev** (play test): the hot-reload watchers scanned folders on the
  main thread (~60 ms, worse with M7's model watcher). They scan on a worker thread now.
- **`play_test.bat` failed to build** while a server from an earlier run locked `Server.exe`; it
  now says so. Its first version of that check reported a server that wasn't there.
- **The load test's observer** counted players as box instances ÷ 3, which reads near zero with
  models; it counts the players it draws.
- **A test client connected to the owner's running server** (rejected for a content mismatch);
  every test client since runs offline or on a throwaway port.

## Deviations from the plan

- **Undo is snapshot-based** (each step stores the document) rather than a command per edit:
  simpler and exact; 128 steps of these documents are small.
- **The Cooker packs models and clips unchanged** and checks them; content loading already checks
  the ones the data names.
- **Item pictures are drawn on the CPU** (the same flat-shaded rasterizer the UI tests use)
  instead of on the GPU: one-time, 64 px, no render-target plumbing.
- **The model pipeline sits beside the box pipeline** instead of replacing it: boxes remain the
  fallback for data without a model and with `--box-avatars`.
- **Extra:** `--hidden`, `--screenshot`, `--hide-ui`, `--debug-window`, `--auto-walk` (client),
  `-HiddenClient` (load test), the F1 / F3 split.

## Not verified by hand

Everything in [STAGE_7_PLAYTEST.md](STAGE_7_PLAYTEST.md): the Editor has been driven by its
self-test, screenshots and the tests, but nobody has clicked through it yet (gizmo drags,
re-parenting, painting, the dope sheet). In the game, the owner has walked around with the models;
close-ups of every creature and every clip in a live fight have not been checked one by one.

## Not in this stage

- Skinned meshes or imported art: models are primitives only.
- Sound and particle events (`sfx:` / `vfx:` tags are stored; nothing plays them yet). Both play now: sounds in [AUDIO.md](../AUDIO.md), particles in [VFX.md](../VFX.md).
- An in-game model viewer or a character creator.
- A full-screen world map, controller navigation of the UI, a real login (from 6B).
