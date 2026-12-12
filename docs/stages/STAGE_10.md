# Stage 10: Exploration and progression

**Definition of Done:** a player can open a full-screen world map that shows only what they have
explored, with towns, portals, quest targets, party members and their own pins on it. They can
bind at an inn or temple, respawn there after death, recall there with a long-cooldown spell, and
pay a Caravan Master to travel to any town they have visited. Gathering and crafting raise
skills (levels 1-50) that gate nodes and recipes and make the player faster and better at them.
Nodes are shared for a short time after the first pull, so nobody steals them. Recipes beyond
the basics are learned from trainers or scrolls, and some recipes take optional add-ins that
change the result. Everything survives a server restart.

> **Done** (code and tests). All twelve milestones landed; the hand check of the Definition of
> Done is [STAGE_10_PLAYTEST.md](STAGE_10_PLAYTEST.md), not yet played.

Source: `working _docs/mmorpg-features-plan.md` (in the workspace, outside this repo) §3.3, §3.4.

**Decisions with the project owner:**
- Skills run from level 1 to 50.
- Characters know the basic recipes (planks, ingots, bandages, simple parts and the like). Higher
  tiers are bought from the town trainers or dropped as recipe scrolls. Existing characters get
  the basic set.
- Every gather node becomes a timed shared node: the first pull starts its lifetime, everyone
  may harvest it once while it lasts, then it despawns and regrows.
- Fast travel is a **Caravan Master** NPC in each town (a talk window), not a waystone block.
  Visiting a town (coming near its centre) unlocks it as a destination.

**Proposed defaults (change in `game.json` or the data files):**
- Bind at an Innkeeper (inn) or a Temple Priest (temples). A character that never bound respawns
  at world spawn, as today.
- Recall: built-in ability, 10 s cast, 30 min cooldown, broken by damage or movement. Its
  cooldown is saved, so logging out doesn't reset it.
- Caravan fee: a base plus gold per 100 m, from `game.json` `travel`.
- Fog of war: one bit per 64 × 64 m map cell, revealed within 96 m of the player, saved per
  character.
- Fishing is left for Stage 13 (mounts and fishing); the skill is not added now.

## Milestones

| # | Milestone | State |
|---|---|---|
| 1 | Bind points: schema v6 `bind_*`, Innkeeper and Temple Priest bind, respawn at the bind point | done |
| 2 | Recall: built-in ability (cast, cooldown saved, interrupts), teleport to the bind point | done |
| 3 | Exploration on the server: fog-of-war cells, discovered towns and portals, saved; `MapState` | done |
| 4 | World map window: terrain from the generator, fog, markers (towns, portals, quests, party), pins | done |
| 5 | Caravan Masters: an NPC per town, unlocked by visiting, gold fee by distance, travel window | done |
| 6 | Skills: `data/skills/`, `character_skills`, XP from gathering and crafting, level-ups | done |
| 7 | Skill gating and perks: `skill` / `min_level` on nodes and recipes; speed, bonus yield, masterwork | done |
| 8 | Timed shared harvest nodes: lifetime from the first pull, one harvest per player, then regrow | done |
| 9 | Known recipes: basic set, recipe scrolls, trainers sell recipes, crafting refuses unknown ones | done |
| 10 | Recipe add-ins: optional `add_in_slots`, variant bonuses, consumed on craft | done |
| 11 | Skills tab and crafting window updates: levels, XP bars, requirements, XP gain, add-in slots | done |
| 12 | Playtest and wrap-up (`STAGE_10_PLAYTEST.md`, docs) | done (play test to run) |

## Milestone 1: bind points

> **Done.** How it works: [WORLD_MAP_AND_TRAVEL.md](../WORLD_MAP_AND_TRAVEL.md#bind-points).

- **Data:** creature `binds` (needs `npc`). `priest_npc` binds; the new `innkeeper_npc` binds and
  is the `innkeeper` merchant (food and bandages), who replaces the general store in the `inn`
  stamp (markets still have one). Dev vendors add a Temple Priest at (-15.5, 4.5); it isn't a
  merchant, so tests that count three vendors are unchanged.
- **Server:** `Bind` (27) stores the player's position and the town's name (`townNameAt`, the
  town square around the npc; the npc's name elsewhere) and saves at once. `respawnPlayer` uses it
  in the overworld; dungeons keep their entrance.
- **Dialog:** a binder always opens the quest dialog, with **Bind here** and where you're bound.
  An offer with no quests used to mean "close the dialog"; the client and the test bot now close
  only when it also has no shop and no bind.
- **Wire and save:** protocol v17 (`QuestOffer.bind`, `boundTo`; the `Bind` action) and schema v6
  (`characters.has_bind`, `bind_x/y/z`, `bind_name`).
- **Tests:** `test_bind.cpp` (2 cases; port 27295, persistent with a restart).

## Milestone 2: recall

> **Done.** How it works: [WORLD_MAP_AND_TRAVEL.md](../WORLD_MAP_AND_TRAVEL.md#recall).

- **Data:** two new ability fields, `effect` (`"recall"`, `self` abilities only) and
  `breaks_on_damage`. `recall` in `basics.json`: 10 s cast, 1800 s cooldown, no global cooldown.
- **Server:** everyone knows it (`kBasics`). It can't be cast in a dungeon. On completion
  it teleports to the bind point (the world spawn if unbound). `applyHit` interrupts a cast that
  breaks on damage.
- **Saved cooldown:** `characters.recall_ready_at` (schema v6, wall-clock), restored into the
  player's cooldowns on join; the client gets it in `CharacterState.cooldowns`. No protocol change.
- **Action bar:** abilities with an `effect` stay off the default bar. Adding Recall shifted every
  default slot after the basics and broke `test_action_bar` and `test_combat_loopback`.
- **Tests:** a third case in `test_bind.cpp` (port 27296, persistent with a restart).

## Milestone 3: exploration on the server

> **Done.** How it works: [WORLD_MAP_AND_TRAVEL.md](../WORLD_MAP_AND_TRAVEL.md#exploration).

- **Shared model:** `bq/world/Exploration` (cells of 64 m revealed within 96 m, visited towns by
  town region, the save forms). `net/MapMessages` has `MapState` (73) and `MapView`, the client's
  copy.
- **Server** (`sim/GameServerMap.cpp`, `tickExploration` after the bank): reveals every 0.5 s,
  visits towns within 64 m of their centre with a "Discovered" message, sends the full map at join
  and deltas after; binding marks the bind point to send.
- **Portals:** not stored. The client places them from the seed and the map shows those in
  explored cells (milestone 4).
- **Save:** `characters.explored` (BLOB) and `towns_visited` (schema v6).
- **Tests:** `test_map.cpp` (2 cases; port 27297, persistent with a restart).
- **Found on the way:** `Statement::bind` with an empty blob bound NULL (SQLite does that for a
  null data pointer), so a character with no explored cells failed the `NOT NULL` column and took
  the whole save batch with it. It now binds a zero-length blob, and `test_map` saves an empty one.
- **Model:** `innkeeper_npc` has its own model (a copy of the merchant's for now), because every
  creature needs one named after it (`test_model_format`).

**Found on the way:** in a Debug build the new Stage 9 network tests (`test_bank`, and
`test_durability` by the same pattern) gave up waiting for the first join after 10 s; the older
network tests allow 20 s, and these now do too.

## Milestone 4: the world map window

> **Done.** How it works: [WORLD_MAP_AND_TRAVEL.md](../WORLD_MAP_AND_TRAVEL.md#the-world-map).

- **Keys:** M opens the world map (and a click on the minimap); Shift+M shows or hides the
  minimap, which M did before. Esc closes the map.
- **Tiles:** `bq/ui/WorldMapTiles` paints one 16 × 16 tile per explored 64 m cell from the seed
  with the world preview's code and composes them under fog. The client paints them within a
  frame budget, nearest first.
- **Window** (`screens/worldmap.json`, `client/ui/WorldMapUi.cpp`): 880 × 560, drag to pan, wheel
  to zoom (2-16 m a pixel), towns, dungeon portals, the bind point, quest places and NPCs, party
  members, the player, and pins (right-click; saved per character in `ui_layout.json`).
- **Not done:** pins stay on this computer (not in the character's save), and quest places a
  multi-place Visit objective already counted are still marked (the client isn't told which).
- **Tests:** a new case in `test_map.cpp` (tiles and composing); a `worldmap.png` UI screenshot
  sample.

## Milestone 5: Caravan Masters

> **Done.** How it works: [WORLD_MAP_AND_TRAVEL.md](../WORLD_MAP_AND_TRAVEL.md#caravans).

- **Where they stand:** the server puts a `caravan_master` on every town's arrival point when a
  player comes near, not a stamp anchor. Town types lay out their parts with different scripts,
  so an anchor in one part wouldn't reach every town; the arrival point is in every town and is
  where travellers land.
- **Data:** creature flag `caravan` (needs `npc`); `game.json` `travel` (`master`, `base_fee` 5,
  `fee_per_100m` 1, `max_fee` 250), checked when content loads. `caravan_master` has its own
  model, a copy of the merchant's for now.
- **Wire (still v17):** `QuestOffer.caravan`; `CaravanState` (74); actions `CaravanOpen`,
  `CaravanTravel`, `CaravanClose` (120-122).
- **Server** (`sim/GameServerTravel.cpp`): the list of visited towns with fares, the trip
  (refused for unvisited towns, this town, in combat, without the gold), the window closing at
  7 m.
- **Client:** **Travel** in the NPC dialog, the travel window (`screens/travel.json`,
  `client/ui/TravelUi.cpp`: town, distance, fare, Go), Esc closes it. A `travel.png` UI
  screenshot sample.
- **Tests:** `test_travel.cpp` (2 cases; port 27298).

## Milestone 6: skills

> **Done.** How it works: [SKILLS.md](../SKILLS.md).

- **Data:** `data/skills/skills.json`: nine skills (Mining, Woodcutting, Foraging, Smithing,
  Carpentry, Tailoring, Enchanting, Cooking, Alchemy), levels 1-50, 50 XP to level 2 and 10 %
  more each level. Every gather node and recipe now names its skill and XP; parts train their
  material's skill, upgrades Smithing and runes Enchanting.
- **Shared:** `bq/skills/Skills` (`SkillDatabase`, `SkillSet`), `net/SkillMessages` (`SkillState`,
  75, still protocol v17).
- **Server** (`sim/GameServerSkills.cpp`): XP when a harvest finishes and after each refine,
  part, upgrade and rune; a chat line on a level-up; `OnSkillXp` for scripts.
- **Save:** `character_skills` in schema v6. A database an earlier Stage 10 build already took to
  v6 gets the table when it opens.
- **Client:** the skills arrive in `m_game.skills`; a level-up shows a toast. The Skills tab is
  milestone 11.
- **Tests:** `test_skills.cpp` (2 cases; port 27299, persistent with a restart).

## Milestone 7: skill gating and perks

> **Done.** How it works: [SKILLS.md](../SKILLS.md#requirements).

- **Data:** `min_level` on gather nodes and recipes; `tier_levels`, `upgrade.levels`,
  `xp_falloff` and `perks` in `skills.json`. The shipped levels are low (iron Mining 2, steel
  Smithing 3, gravesteel 4, tier 5 parts 8) so the play-test quest chain still flows.
- **Server:** gathering, refining, parts and upgrades refuse below the level ("Needs Smithing
  4"); XP falls off from 5 levels over; harvests are faster, harvests, recipes and parts may
  give one more, and assembled gear may come out a masterwork (+1).
- **Dev:** `SetSkill` (action 123, dev commands; the client's Skills 1 / 10 / 50 buttons) and
  the server's `--no-skill-gates`.
- **Tests:** two more cases in `test_skills.cpp` (port 27300; `GameServerConfig::perkRoll` makes
  the perks certain).

## Milestone 8: timed shared harvest nodes

> **Done.** How it works: [SKILLS.md](../SKILLS.md#shared-nodes).

- **Config:** `game.json` `gathering.shared_seconds` (60) and `gather.shared_seconds` per node.
- **Server:** the first harvest no longer uses a node up. It starts a world timer (node to depleted
  block) and a per-realm list of who harvested it; a second harvest by the same account is
  refused; when the timer fires the node is used up and its regrow timer starts.
- **Save:** the timer is in `world_timers`, saved even though no block changed. The harvested
  list is not saved.
- **Tests:** `test_shared_nodes.cpp` (port 27301, persistent with two restarts); `test_gather.cpp`
  now waits for the copper to run out. `BotClient::lastGather()` tells a test why a harvest ended.

## Milestone 9: known recipes

> **Done.** How it works: [SKILLS.md](../SKILLS.md#known-recipes).

- **Data:** recipes are `basic` unless they say `"basic": false`: gravesteel ingots, the
  Prospector's and Woodsman's runes, mana potions and stamina tonics. Five recipe scrolls
  (`teaches`) in `items.json`, sold by the Master Smith, the Master Enchanter and General Goods;
  the gravesteel one also drops from crypt chests.
- **Server:** refining an unknown recipe is refused; using a scroll teaches its recipe;
  `OnRecipeLearned`.
- **Save and wire:** `character_recipes` (schema v6), `RecipeState` (76, protocol v17).
- **Client:** scrolls learn on double click or "Learn"; their tooltip says whether you know the
  recipe; the crafting window hides unknown recipes.
- **Tests:** two more cases in `test_skills.cpp` (port 27302, persistent with a restart).

## Milestone 10: recipe add-ins

> **Done.** How it works: [ITEMS_AND_CRAFTING.md](../ITEMS_AND_CRAFTING.md#add-ins).

- **Data:** recipes take `add_ins` (item, count, variant) and `add_in_slots`; consumables list
  `variants` (a name and bonuses). Shipped on healing potions (Potent, Clarifying), cooked meat
  (Herbed) and stamina tonics (Sweetened).
- **Crafting:** `refine` takes the chosen add-ins, consumes them with the inputs and makes the
  first output a variant stack (`clarifying+potent`). `Refine` carries them as strs after the
  recipe id; no protocol change.
- **Consumables:** using a variant applies its bonuses (`ItemDatabase::consumable`) and takes
  that stack; names put the variant first; tooltips show the total.
- **Client:** add-in toggles on recipe cards in the crafting window.
- **Tests:** two more cases in `test_skills.cpp` (port 27303).

## Milestone 11: Skills tab and crafting window

> **Done.** What it shows: [SKILLS.md](../SKILLS.md#in-the-game).

- **Skills tab** in the character window (tabs Character / Skills; Shift+P opens it): levels, XP
  bars, the next level's unlocks, recipes learned.
- **Crafting window:** skill requirements (green or red, Craft greyed out), XP a craft gives after
  the falloff, unlearned recipes listed greyed, add-ins chosen out of the slots; materials and
  upgrades show the level they need. The window now also rebuilds when skills, recipes or add-in
  choices change (milestone 10's toggles did not redraw until something else changed).
- **Screenshots:** `skills.png`, `crafting_parts.png`, `crafting_addins.png` with sample skills.

## Milestone 12: wrap-up

**Play test:** [STAGE_10_PLAYTEST.md](STAGE_10_PLAYTEST.md) checks the Definition of Done by hand:
binding and respawning, recall (its interrupts, the saved cooldown, no recall from a dungeon),
the world map and its fog, pins and markers, caravans between visited towns, skills and their
gates and perks (with the Dev panel's Skills 1 / 10 / 50), shared nodes with two players,
recipe scrolls, add-ins, the Skills tab and crafting window, a restart, and an old save
upgrading from schema v5. It uses a new character name, so skills, bind and map start empty.

**Wire and save versions:** protocol v17 and schema v6 cover everything new in this stage, since
neither was released in between. Old saves migrate; old clients are refused with
`VersionMismatch`.

**`play_test.bat`:** its notes mention the Temple Priest and the new keys. The server flags are
unchanged: `--dev-vendors` already places the priest, and skill gates are on by default
(`--no-skill-gates` turns them off).

**For the quest content:** the playtest quest that makes gravesteel now needs the gravesteel
scroll (Master Smith or crypt chests), since gravesteel became a learned recipe in milestone 9.

## Notes from planning

- **Builds on:** `characters` (schema v5 → v6), `respawnPlayer` / `realmSpawn`, the town planner's
  `TownPlan` (name, centre, `spawnX/Z`, parts), `npc_anchor` markers in town stamps (vendors spawn
  as vendors, NPC creatures as standing NPCs), `WorldPreview` (terrain colours from the seed, no
  world needed), `GatherDef` and the realm's regrow timers, `RecipeDef` and `refine`.
- **Anchors to add:** an Innkeeper in `inn` (it holds the general store today), the existing
  `priest_npc` anchors in `temple_small`, `temple_large` and `hold_temple`. The Caravan Master
  was planned as an anchor too; milestone 5 has the server place it on each town's arrival point.
- **Keys:** M toggled the minimap. Milestone 4 gave M to the world map and moved the minimap to
  Shift+M.
- **Wire and save versions:** protocol v17 and schema v6 cover everything new in this stage, as
  v16 and v5 did for Stage 9.
