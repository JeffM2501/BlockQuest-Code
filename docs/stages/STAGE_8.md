# Stage 8: Maintenance and content creation guides

**Definition of Done:** a new engineer, designer or artist can follow the guides without reading
the engine source to add a new block type + texture, a new creature + model + animation, a new
craftable item + recipe, and a new POI stamp end to end.

> **Done.** All seven milestones landed; the newcomer run in
> [STAGE_8_PLAYTEST.md](STAGE_8_PLAYTEST.md) is the hand check of the Definition of Done.

**Decisions with the project owner:**
- The per-system docs stay as reference for engine internals; the two guides are standalone and
  task-first, and each system doc links to the guide for how-to steps.
- The guides' worked examples ship in the game as real content (slate, wolf, wolf pelt, hide wrap,
  wolf den), and a test ties the examples in the guides to the shipped files.

## Milestones

| # | Milestone | State |
|---|---|---|
| 1 | Inventory of every data file, field, default, error and Lua entry point; guide skeletons | done |
| 2 | ENGINEERING_GUIDE | done |
| 3 | ART_GUIDE | done |
| 4 | Worked examples | done |
| 5 | Drift guards (`test_guides`, `check_docs.py`) | done |
| 6 | Trim the reference docs, index | done |
| 7 | Wrap-up | done |

## Milestone 1: inventory

The schema tables in [ENGINEERING_GUIDE.md](../ENGINEERING_GUIDE.md) and the reference tables in
[ART_GUIDE.md](../ART_GUIDE.md) were taken from the loaders, not the older docs:
`schema/Definitions.cpp` (game.json, blocks), `items/ItemData.cpp` (items, materials, parts, gear,
affixes, recipes, loot tables, vendors), `combat/CombatData.cpp` (classes, progression, statuses,
abilities, creatures, spawn tables), `worldgen/WorldGenData.cpp`, `schema/Stamp.cpp`,
`model/AvatarAnim.cpp`, and the `bq.*` bindings in `script/ScriptHost.cpp` and
`sim/GameServer{Items,Abilities,Dungeons}.cpp`.

**Found on the way** (fixed in later milestones):
- `ITEMS_AND_CRAFTING.md` still describes the retired Dear ImGui inventory and crafting windows.
- `STAMPS.md` calls itself the draft of the Art Guide's stamp chapter and says "the Stage 7
  builder will write" the binary body.
- `bq.version` returns `"stage3"`.
- Only the part, gear and material loaders read `stats`; a class's level-1 stats are `stats` too
  (not `base_stats`, which an early draft used).
- A non-humanoid creature that keeps the default `clips` gets the humanoid clips as stand-ins,
  which don't bind to its nodes: the guides tell authors to list only the creature's own folder.

## Milestone 2: the Engineering Guide

[ENGINEERING_GUIDE.md](../ENGINEERING_GUIDE.md) is written: orientation, build and test, the
content pipeline (load order, errors, what hot-reloads), the Lua reference (sandbox, all 30 `bq.*`
functions, 16 events, every hook with its `ctx` and `values`, three complete scripts), recipes for
blocks, creatures and spawns, loot, crafting, items and gear, abilities and classes, statuses,
vendors, dungeons and UI, engine extension points, troubleshooting, and the game.json and worldgen
appendix.

**The worked example is settled:** `slate` (block), `wolf` (creature, replacing the brutes the
`wolf` spawn table used as a stand-in), `wolf_drops` (loot), `wolf_pelt` → `wolf_leather` (an item
and a workbench recipe), a `wolf_leather` hide material, and a `hide_wrap` grip part the sword's
hilt slot accepts. The guide's example blocks for these are the target content: milestone 4 makes
the files from the guide. The examples that already ship (iron ore, Charge, Bleeding, the sword,
Riposte and Lifedrinker scripts) match their files.

**Found:**
- **Status scripts are never called.** `statuses.json` accepts a `script`, and the header comment
  promises `onApply`, `onTick`, `onExpire` and `modifyDamage`, but nothing calls them and no shipped
  status has one. The guide says so; wiring them up would be engine work. (Wired up after Stage 8:
  `onApply`, `onTick`, `onDamageDealt`, `onDamageTaken` and `onExpire`; ENGINEERING_GUIDE 4.4.)
- Statuses use two stat names that `game.json` doesn't list, `damage_done` and `damage_taken`; the
  guide's stat list now has them.

## Milestone 3: the Art Guide

[ART_GUIDE.md](../ART_GUIDE.md) is written: setup (the assets repository and LFS, the Editor and
the game side by side, the Editor's layout, camera, files and undo), block textures (rules, face
mapping), POI stamps (the ten-step Stamp Builder workflow, every setting and marker, how the game
places stamps, dungeon rooms), models (the workflow, conventions, slots, sockets, node sets,
humanoid names, linking from data), animations (the workflow, easing, every clip name with when
it plays and its stand-in, events, where clips are found), and push checklists. Each section
ends with the steps for its part of the wolf den example; the wolf's node plan and clip list are
the spec milestone 4 builds.

**Screenshots** of the three tabs are in `docs/images/` (taken with `Editor --hidden
--screenshot` against a throwaway cache, so they show the default layout; re-saved through .NET's
PNG encoder, about 510 KB for all three).

**Changed:** the Stamp tab draws the Selected block panel after the Stamp panel, so on a fresh
layout the Stamp settings are the front tab of that dock.

**Found:** an existing saved Editor layout (`cache/editor/imgui.ini`) leaves the new Selected
block panel floating over Files until View > Reset layout.

## Milestone 4: the worked examples

The guide's example content ships in `assets/`, and every marked example in both guides matches
its file:

| Example | Files |
|---|---|
| Block and texture | `slate` (id 63) in `data/blocks/core.json`; `textures/blocks/slate_top.png` (new), `slate.png` (already in the art pack) |
| Creature, model, animation | `models/wolf.bqmodel` (20 nodes, `head` and `neck` sockets, `upper_body` and `lower_body` sets); `animations/wolf/` `idle`, `walk`, `run`, `attack` (`hit` at 0.35 s), `hit`, `death`; `wolf` in `creatures.json`; `wolf_drops` loot; the `wolf` spawn table now spawns 2–3 wolves instead of one brute stand-in |
| Craftable item and recipe | `wolf_pelt` and `wolf_leather` items; the `wolf_leather` workbench recipe (2 pelts → 1 leather); a `wolf_leather` hide material; the `hide_wrap` grip part with `models/parts/hide_wrap.bqmodel`; the sword's hilt slot accepts it |
| POI stamp | `stamps/wolf_den/wolf_den.stamp.json`: 13 × 7 × 13, a slate and stone mound with a 3 × 2 entrance, one `mob_spawn` (`wolf`), a chest, bone piles; forest, weight 2 |

**How they were made.** The data entries are the guides' example blocks. The textures and the
stamp were written as files (a small PNG writer and the stamp's text layers), because the GUI
can't be clicked from here. The wolf, the hide wrap and the six clips were added to the bootstrap
scripts (`make_starter_models.py`, `make_starter_clips.py`) and converted by `Editor --import`,
the same path the Stage 7 starter set took; the clip script learned a `scale` channel for the
idle clip's breathing. All of them were checked in the Editor (`--open ... --screenshot`, clips at
chosen `--time`s) and in game on a throwaway server (port 27120, `--no-save`): wolves wait in the
den, come out when a player passes the entrance, and attack with the lunge clip.

**Checks:** 221 tests pass in Dev (`test_items` now counts 13 materials), the Editor self-test
passes, and the cook passes: 64 blocks, 38 models and 19 clips checked, 15 cooked stamps.

**Guide fixes from building the examples:**
- `textures/blocks/slate.png` already existed, unused, from the art pack. Painting over it lost
  the original (restored from Git), so the slate block uses it for the sides, the new top is
  painted in its palette, and the guide says to check the folder before painting.
- The wolf's node table now lists every node: a node has one shape, so the snout, nose, belly and
  tail tip are child nodes. It also says to build the tail hanging, because clips rotate nodes
  relative to the rest pose.
- **Test in game is offline**, so it shows a stamp but not its markers (no creatures, no chests).
  Both guides now give the way to see them: `Client --no-connect --spawn-stamp ID` logs the
  nearest real placement, then join a server run with `--allow-debug-spawn` using `--spawn x,z`.
  (`--spawn-stamp` can't do this alone when connected: the client connects before it knows the
  server's seed.)
- **Creatures need line of sight to notice a player.** In a closed den the wolves only notice
  you through the entrance. The creature table and the den steps say so.
- **One `mob_spawn` marker spawns the whole table.** The den first had two, which made 4–6
  wolves; it now has one, and the guide explains this.

**Found:** a `mob_spawn` tag that names no spawn table was skipped silently. Milestone 5 made it a
load error.

## Milestone 5: drift guards

**`src/tests/test_guides.cpp`** (5 test cases; 226 in all) reads the two guides from `code/docs`
and fails when they and the game drift apart:
- **Examples:** every block marked `<!-- example: assets:/PATH#ID -->` (16 of them) must equal
  the shipped entry: JSON compared as values by `id` (or `name`), Lua by its whole text. Examples
  inside list items may be indented. A marker must be followed directly by its code block, or the
  test fails; the syntax written as inline code in prose is skipped.
- **The Lua API, both ways:** a real `GameServer` is constructed (never started) and every key
  of its `bq` table, and of `bq.events`, must be in the 4.2 table; every name in that table must
  exist.
- **Events:** the 4.3 table lists exactly `gameEventNames()`.
- **Markers, clips, sockets, folders:** the Art Guide's marker table names all seven marker types
  and nothing else; its clip table names exactly the clip roles; its socket list is the humanoid
  model's sockets; every folder under `assets/data` is mentioned in the Engineering Guide.
- **The worked example fits together:** the slate block and its textures; the wolf's model, its
  six clips (each binds with no missing nodes, and the attack has a `hit` event), loot and spawn
  table; pelt → leather → a hide material → the hide wrap the sword's hilt takes; the den in
  forests with a wolf spawn.

Each check was tried against a deliberately broken guide (a changed example value, a deleted
`bq` row, a renamed event, clip, marker and socket) and failed with a message naming the
difference. The folder check is the loosest: it passes as long as the folder's name appears
anywhere in the guide.

**`scripts/check_docs.py`** checks every relative link and `#anchor` in `code/README.md` and
`code/docs/**/*.md` (71 files), using GitHub's heading rules and skipping code. `run_tests.ps1`
runs it after the tests and the Editor self-test. It found no broken links, and catches a broken
file or anchor in a test file.

**Engine:** content loading now refuses a stamp whose `mob_spawn` tag names no spawn table
(`stamp wolf_den: mob_spawn tag 'wolves' names no spawn table (assets:/data/spawns)`), instead
of the overworld spawning nothing. Every shipped stamp passes. The Engineering Guide's creature
mistakes table lists the error; its extension-points section says which tables `test_guides`
guards and how to mark a new example.

**Checks:** Dev builds with no warnings; 226 tests, the Editor self-test and `check_docs.py`
pass; the format check is clean.

## Milestone 6: the reference docs and the index

Each reference page now says at the top which guide section owns the how-to, and keeps the
internals. What moved out, and what changed:

| Page | Trimmed (now in a guide) | Also fixed |
|---|---|---|
| SCRIPTING | the function, event and hook tables and the examples (Engineering Guide 4) | now about the host: environments, limits, loading order, hot reload (a change under `lib/` reloads everything), dispatch order |
| CLASSES_AND_ABILITIES | the field lists for progression, classes, abilities, statuses and creatures; the hook table; "Adding things" (5.2, 5.6, 5.7, 4.4) | characters are saved in the game database, not `characters/<name>.json`; a new section on how a cast is validated (`castBlocker`), checked against the code |
| ITEMS_AND_CRAFTING | "Adding content" (5.3–5.5); the section table now points at the full field tables | the retired Dear ImGui inventory and crafting windows replaced by the game UI (keys I, C, K checked in the client); shipped-content notes gain the wolf chain |
| AI_AND_NAVIGATION, DUNGEONS | the creature and dungeon field tables (5.2, 5.7) | the dungeon room authoring line links the Art Guide |
| SCHEMAS | the game.json and block field tables (8.1, 5.1) | the items line covers vendors and links both places |
| TEXTURES | "Art guide (draft)" (Art Guide 2) | |
| STAMPS | — (it was already reference) | no longer calls itself the Art Guide's draft; "the Stage 7 builder will write" binary bodies → the builder writes them over 32,768 cells; `--spawn-stamp`, `--spawn-poi` and P / O are marked offline; the wolf den is listed |
| MODELS_AND_ANIMATION | — | the wolf and its clips in the starter tables; the bootstrap scripts' `--only` |
| TOOLS_EDITOR | — | the stale "Draft" note replaced by a pointer to the Art Guide's workflows |
| COMBAT | — | "Client feedback (ImGui prototype)" → drawn by the game UI |

Nothing the guides link to was removed: their links into the reference pages (DUNGEONS,
AI_AND_NAVIGATION, STAMPS) still lead to that material.

**`docs/README.md`** puts the two guides first, with the worked example and the drift guards,
then the reference pages in five groups (foundations, world, network, gameplay systems, content
formats and tools), then the ADRs and stage logs. **`code/README.md`** points newcomers at the two
guides before the index.

**Left as is:** `bq.version` still returns `"stage3"`. Nothing reads it, and changing a value
scripts can see isn't worth it at the end of the roadmap; the guide lists it as a string.

`check_docs.py`: 71 files, no broken links.

## Milestone 7: wrap-up

**Play test:** [STAGE_8_PLAYTEST.md](STAGE_8_PLAYTEST.md) is the newcomer run. Someone new to the
project adds a block, a creature, an item with its recipe, and a stamp with only the two guides
open, then plays the shipped wolf chain and breaks the drift guards on purpose. Each time they
had to look elsewhere goes in its guide-gaps table.

**Fixes found while wrapping up:**
- `LOAD_TESTING.md` had a carriage return where `scripts\run_load_test.ps1` should have been: a
  script had turned `\r` into a control character (from the Stage 7 log commit). A scan of the
  docs, scripts, sources and asset data found no other. `check_docs.py` now reports a carriage
  return in the middle of a line, with its file and line.
- **The load-test summary counted the end of the run.** It averaged every second after the
  warm-up with at least one player. In a 120 s run, the bots' last second (4 players left)
  landed in the window: 82 KB/s up "per player", which pushed the average to 4.20 KB/s and failed
  the 4 KB/s target. Without that second the average was 3.41 KB/s. `ServerApp::writeSummary`
  now leaves out seconds with fewer than half the peak players; `LOAD_TESTING.md` says so. Nothing
  in Stage 8 changed the traffic; earlier runs just didn't catch that second.

**Checks:**

| Check | Result |
|---|---|
| Debug, Dev and Release builds (warnings are errors) | no warnings |
| `scripts\run_tests.ps1` in each | 226 tests pass, the Editor self-test passes, `check_docs.py` clean |
| Cook (Release) | passes: 64 blocks, 38 models, 19 clips, 15 stamps; content hash `36e8c5e84cc34aae` |
| Format check | 0 of 279 files need formatting |
| `check_docs.py` | 72 files, no problems |
| Load test: 128 bots, 120 s, `-Combat -WithClient -HiddenClient -Port 27120`, Release | **PASS**: tick avg 5.88 ms, p99 9.19 ms; down 11.08 KB/s, up 3.41 KB/s per player; observer p99 frame 1.90 ms; 128 of 128 bots connected |

## Definition of Done: evidence

| Content | Guide sections | Shipped example | Tested by |
|---|---|---|---|
| Block type + texture | Engineering 5.1, Art 2 | `slate` (id 63), `slate.png` + `slate_top.png` | `test_guides` (example matches, textures exist); seen in game |
| Creature + model + animation | Engineering 5.2–5.3, Art 4–5 | `wolf`: `models/wolf.bqmodel`, six clips in `animations/wolf/`, `wolf_drops`, the `wolf` spawn table | `test_guides` (clips bind, the attack has a `hit` event); wolves spawned, ran and attacked on a throwaway server |
| Craftable item + recipe | Engineering 5.4–5.5 | `wolf_pelt` → `wolf_leather` → `hide_wrap`, which the sword's hilt takes | `test_guides`, `test_items`; the craft is play-test F4 |
| POI stamp | Art 3 | `stamps/wolf_den` in forests: one `mob_spawn` (`wolf`) and a `loot_chest` | `test_guides`; the cook; the load-time `mob_spawn` check; placed and visited in game |

Every marked example in the guides (16) matches its shipped file, and the guides' Lua, event,
marker, clip-role, socket and data-folder lists match the engine both ways (`test_guides`). Not
checked by hand in this stage: a pelt dropping and the hide wrap craft in a running game. The
data tests cover them, and the play test's section F walks them.
