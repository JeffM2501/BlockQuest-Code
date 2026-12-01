# Stage 3: Inventory, Resources, Gear Crafting & Block Textures

**Status:** complete on Windows. Linux still builds only Server, Bots and Tests, and is still
unverified locally. Date: 2026-11-30.

## Scope delivered

- **Block textures** ([TEXTURES.md](../TEXTURES.md), ADR-0012):
  - `textures` face keys on block definitions;
  - a runtime atlas packed from `assets/textures/blocks` (16 px tiles in 32 px slots with gutters,
    4 mips, checker fallback), using vendored `stb_image` 2.34;
  - a GPU lookup buffer instead of atlas UVs in meshes. The shader takes UVs from world position,
    so greedy faces tile and partial blocks crop;
  - `cross` render type for plants;
  - Dev hot reload of PNGs and block `textures` without a restart or remesh;
  - mappings for every terrain and stamp block.
- **Lua runtime** ([SCRIPTING.md](../SCRIPTING.md)): `ScriptHost` with one environment per script,
  1M-instruction and 64 MB limits, `bq.require` through the VFS, hot reload, and named hooks.
  `EventBus` dispatches `OnItemGathered` and `OnItemCrafted` (other names reserved). Server API:
  `bq.player`, `give`, `take`, `count`, `hasAffix`, `message`, `item`, `random`. Lua is now compiled
  as C++.
- **Items** ([ITEMS_AND_CRAFTING.md](../ITEMS_AND_CRAFTING.md), ADR-0014): 10 materials, 17
  parts, 10 gear templates for all 9 slots, 29 stackable items, 5 affixes, 17 recipes, a loot
  table; validation of every reference; inventory (36 + 9 slots); crafting (refine, part,
  assemble, upgrade, affix), atomic; the stat pipeline with Lua `modifyStats` hooks.
- **Gathering and world interaction** (ADR-0013):
  - node blocks with `gather` (copper, iron, coal, clay, oak and pine logs, flax, wildflowers,
    amethyst) that deplete and regrow, with tools and Lua `gatherTime`/`onGather` hooks;
  - `worldgen/features.json`: four placement kinds, deterministic, outside POIs;
  - loot chests at stamp markers (refill after 10 min); station markers place workbench, forge
    and runeforge in outposts and shrines;
  - props (workbench, forge, runeforge, campfire kit, lantern) with placement rules and an
    8-per-player limit;
  - decorative foliage, added before the play test: 17 `replaceable` cross plants (grasses,
    ferns, flowers, mushrooms, desert plants) per biome, also on partial-height ground (the mesher
    lowers them onto the surface). The crosshair aims through them and props replace them;
  - every edit goes out as a 17-byte `BlockUpdate`, not as chunk data.
- **Protocol v4:** `PlayerAction`/`ActionResult`, `InventoryState`/`InventoryDelta`,
  `PlayerStats`, `GatherProgress`, `BlockUpdate`, `EntityAppearance`, `ServerMessage`.
  `move_speed` and `jump_power` feed client prediction (`scaledParams`).
- **Client:** inventory window with paper doll and stats (I), crafting with five tabs and live
  preview (C), hotbar, crosshair, target outline and hints, ghost cell for props, gather progress,
  toasts; gear boxes on avatars in material colours (upgrades brighter); glowing players as point
  lights; `--spawn` requests a debug spawn when connected.
- **Server and tools:** `--starter-kit`, `--demo-gear`, `--no-hot-reload`; bots `--gather`
  (`NodeIndex`); load test `-Gather -DemoGear`.
- **Docs:** new TEXTURES, ITEMS_AND_CRAFTING, SCRIPTING, ADR-0012/0013/0014; updated
  NETWORK_PROTOCOL, SCHEMAS, WORLDGEN, WORLD_ENGINE, ARCHITECTURE, BUILD, LOAD_TESTING,
  DEPENDENCIES, README.

## Definition of Done: evidence

| DoD item | Evidence |
|---|---|
| Players gather materials in the world | `test_gather` (real server + 2 bots over ENet): copper by hand, iron only with a pickaxe, depletion to stone, `BlockUpdate` reaching both clients, regrow; cancellation when the node changes. Load test: 128 bots completed 555 gathers |
| Craft modular, tiered gear with distinct stats, visuals and scripted effects | `test_items`: worked stat maths, materials change stats, atomic crafting, affix limits, Lua `modifyStats` / `onGather` / `gatherTime` hooks. `test_gameplay_loopback`: refine → parts → assemble an iron sword, leather boots, affixes Swift and Glowing, all over the network |
| Equip it; stat and visual changes replicate to nearby players | `test_gameplay_loopback`: the crafter's damage and move speed change (server and client agree); the watcher receives the sword's appearance and the glow. Screenshot: bots in copper, iron and steel sets |
| Terrain and POIs textured from a runtime atlas | Screenshots on D3D12 (Stage 3 milestone 1) and Vulkan (outpost); `test_atlas` |
| A new PNG referenced from a block definition shows up in a running Dev client without a restart | Verified during milestone 1: adding a PNG and pointing `grass` `top` at it re-packed the atlas within 0.5 s, no restart, no remesh; reverting restored it |

**Load test** (`run_load_test.ps1 -Bots 128 -Seconds 120 -WithClient -Gather -DemoGear`, Release,
loopback, 100 s steady state after a 20 s warm-up; 128 bots gathering, everyone in full gear, plus
1 observer client):

| Target | Result | |
|---|---|---|
| Server holds 20 Hz | **20.00 Hz** | PASS |
| Tick average ≤ 10 ms | **4.18 ms** | PASS |
| Tick p99 ≤ 25 ms | **6.36 ms**, max 12.5 ms | PASS |
| Downstream per player ≤ 32 KB/s | **6.42 KB/s** (worst second 8.6) | PASS |
| Upstream per player ≤ 4 KB/s | **2.42 KB/s** (worst second 2.5) | PASS |
| Real client with the crowd in view | **68 players** drawn with gear: p99 **1.58 ms**, 0 frames over 16.7 ms | PASS |

Gathering under load: 1,126 started, 555 done, 13 cancelled, 554 refused. Refusals are expected:
bots don't know which nodes are depleted or need a pickaxe. 15,521 block updates were received,
1,310 edited chunks were sent as data to bots arriving later, and there were 0 movement
corrections.

**Benchmark** (Stage 1 route, Release, 45 s, 10 POIs):

| Driver | Textures only | Textures + foliage | Frames over 16.7 ms |
|---|---|---|---|
| D3D12 | 1.00 ms avg, p99 1.36 ms (1001 FPS) | 1.26 ms avg, p99 1.64 ms (794 FPS) | 0 |
| Vulkan | 1.04 ms avg, p99 1.46 ms (960 FPS) | 1.32 ms avg, p99 1.71 ms (757 FPS) | 0 |

Foliage costs about 0.26 ms per frame and raises GPU mesh memory from 174 to 219 MB at view
radius 12 (1.44 → 1.82 M triangles in the frame).

### Tests

**112 test cases, 61,079 assertions** pass in Debug, Dev and Release from a clean cache. New in Stage 3:

| Suite | What it shows |
|---|---|
| `test_atlas` | reproducible packing, gutters, mip cap, wrong-size skip, oversize failure, face-key precedence, lookup and checker fallback, real assets resolve |
| `test_script` | sandbox (no io/os, private globals), instruction and memory limits, error isolation, event order and payload changes, unknown events rejected, hooks and tooltips, hot reload replaces handlers |
| `test_items` | shipped data loads; bad data reported; gear and player stat maths; Lua hooks; inventory add/take/move/split/merge; equip rules; atomic crafting; affix limits |
| `test_item_messages` | every v4 message round-trips; appearance from an inventory; malformed packets rejected |
| `test_gameplay_loopback` | craft, equip, affix over ENet; stats and appearance replicate; bad requests change nothing; server and client inventories match |
| `test_mesher` (new case) | cross plants sink onto the partial block below them |
| `test_gather` | node and feature data; decorative foliage generated and never solid; deterministic generation with resources; feature counts never exceed their density attempts; gathering, regrow, tools, chests and props over ENet |

## Not verified by hand

The inventory and crafting windows were checked in screenshots (`--open-ui` against a
`--starter-kit --demo-gear` server): paper doll, stats, bag, recipes with missing inputs in red
and station hints. Clicking through the whole
loop (gather, craft at a placed workbench, equip) with mouse and keyboard has not been done by a
person yet; the same loop runs in the loopback tests through the real protocol.

## Play-test changes

- **Smoothed steps:** auto-step and ground snap move the character 0.25–0.5 m in one physics
  step, so walking down (or up) a partial block looked instant. Physics stays identical to the
  server's; the client puts the jump into a render-only height offset that eases out over
  ~0.2 s (camera and own body). Jumps, falls and flying are unaffected.
- **Third-person camera** (brought forward from Stage 4's "toggleable first-person"): pulled in
  when terrain is in the way and eased back out; your own avatar and gear are drawn. Targeting
  casts from the camera but only accepts blocks within the server's reach of the player's head,
  so what's outlined is what the server allows. Later reworked into the MMO-style camera below.
- **Couldn't place a workbench:** the starter kit put the stations in bag slots 12-14, outside the
  hotbar (1-9), and placement refused partial-height ground, which covers most of the plains.
  The kit now starts with the five placeables on hotbar 1-5. On partial or ramp terrain the prop
  takes the partial's place, standing on the full block beneath (the ghost outline shows where),
  and picking it up puts the ground back.
- **`--spawn-stations`** (Dev): a workbench, forge and runeforge appear 3 m ahead of each joining
  player once their ground has loaded. They are world blocks, not props.
- **Inventory slot menu:** dragging had no item preview, so the hotbar was hard to fill. Right-click
  now opens a menu: add to the first free hotbar slot, put in hotbar slot N (swaps; each entry
  names what's there), move a hotbar item back to the bag, select, equip/unequip, split stack.
  Each entry sends the existing Move/Equip actions. Drags also show the item's swatch now.
- **Free cursor:** with the mouse always captured, reaching the UI (debug overlay, inventory)
  meant releasing it first, which was finicky. The cursor is now always free and only hides while
  a mouse button is held in the world (relative mode, then put back where it was pressed). Presses
  over a window go to the window, so right-click menus still work. Keys reach the game unless a
  text field has focus, and ImGui keyboard navigation is off so Space can't press a focused
  button. Tab capture and `--no-capture` are gone.
- **MMO-style camera** (asked for "more like World of Warcraft"; only the control scheme, nothing
  of that game's content): third person by default, centred behind the head. Left-drag orbits the
  camera alone (`m_camYawOffset`; it swings back behind the character once you move), right-drag
  steers (the character snaps to the camera's direction and turns with the mouse), both buttons
  run forward. A/D turn, or strafe while steering. The wheel zooms smoothly from 1.5 to 15 m and
  into or out of first person. In third person the cursor aims (the outline and hint follow it);
  first person keeps the crosshair. A left click that barely moves places the selected prop.
  Benchmarks stay first person. The character's facing (`m_yaw`) is what the server gets, so
  other players see you turn only when you do, not when you orbit.
- **P / O and the overlay's POI / Spawn buttons broke the online client:** they moved `m_player`
  (which the predictor overwrites) and cleared `m_spawned`, which nothing set again online, so
  your body vanished and the overlay said "waiting for terrain" for good. Online they now just
  say teleporting is offline-only.
- **Station labels** (debug): with the F1 overlay on, workbenches, forges, runeforges, campfires
  and lanterns within 16 m show a floating label with the distance; stations are green when
  within the 4-block crafting reach, campfires and lanterns white. The
  existing twice-a-second station scan now covers 16 m and records positions as well.
- **Action bar instead of the hotbar** (ADR-0015, protocol v5): the bag's first row is no longer
  special. A 12-button bar (1–9, 0, -, =) holds actions (Interact, Pick Up, Inventory, Crafting,
  Fly, Camera; Stage 4 adds abilities) or shortcuts to placeables, which show the total count and
  arm placement (left click places, right click / Esc cancels, shift keeps it armed). Fill it from
  the Actions window (K) or by dragging placeables from the inventory; drag to swap, right-click to
  clear. The server validates every edit, sends the bar on join (`ActionBarState`) and saves it by
  character name under `cache/server/actionbars/`. New characters get Interact, Pick Up,
  Inventory, Crafting and their placeables. `test_action_bar.cpp` covers the model, the message
  and save/restore across reconnects and a server restart.
- `play_test.bat` in `code/` builds Dev and starts a loopback server (spawned stations, starter
  kit) and a client.

## Bugs found and fixed during the stage

- **Optimised-build crash in the script tests:** `luaL_error` long-jumped over C++ frames in sol2
  bindings. Fixed by compiling Lua as C++ and throwing `sol::error`.
- **Lua showed "2.0" for integers:** whole numbers are now passed to Lua as integers.
- **Texture gradients inside a branch** gave wrong mips on some faces; gradients are now taken
  outside the branch.
- **A validation message named the material, not the bad value** (`category`), which didn't help
  whoever was fixing the data. It now names the value.
- **`--spawn` was ignored when connected.** The client now sends it as a debug spawn.
- **Foliage slowed Debug world generation by ~20%** (24 features, each recomputing a full
  coordinate hash per column), enough to fail the Debug 16-bot loopback. Columns are now hashed
  once and features mix in their salt, with the density test before the biome lookup: Debug
  generation is back to its pre-foliage time.
- **Gameplay tests edited voxels before the server had generated the column** (only in slow
  Debug runs). They now wait for the column first.
- **Inventory window layout:** the inventory opened under the crafting window, and the bag grid
  was pushed out of view by the full-width stats panel. The windows now have separate default
  positions and the inventory uses two fixed child regions.
