# BlockQuest Engineering & Gameplay Guide

This guide is for engineers and designers who add gameplay content: blocks, creatures, items,
recipes, abilities, classes, statuses, dungeons and scripts. It is meant to be enough on its own.
Every recipe lists the files to touch, every field, a working example and how to test it. Engine
internals are in the reference docs ([README.md](README.md)), and you don't need them to add
content. The art side (textures, stamps, models, animations) is in [ART_GUIDE.md](ART_GUIDE.md).

**One example runs through the guide.** A **wolf den** in the forest is guarded by **wolves**.
Wolves drop **wolf pelts**, which refine into **wolf leather**, which makes a **hide wrap** grip
for swords. The den is built partly from a new **slate** block. Every file in the example ships in
the game. Blocks marked `<!-- example: ... -->` are copies of shipped files, and `test_guides`
fails if they drift apart.

## Contents

1. [Orientation](#1-orientation)
2. [Build, run and test](#2-build-run-and-test)
3. [The content pipeline](#3-the-content-pipeline)
4. [Lua scripting reference](#4-lua-scripting-reference)
5. [Recipes](#5-recipes)
6. [Engine extension points](#6-engine-extension-points)
7. [Troubleshooting](#7-troubleshooting)
8. [Appendix: game.json and worldgen](#8-appendix-gamejson-and-worldgen)

## 1. Orientation

### The three folders

| Folder | In | Holds |
|---|---|---|
| `code/` | Git | source, `premake5.lua`, scripts, docs, vendored libraries |
| `assets/` | Git + LFS | everything the game loads: `data/` (JSON), `scripts/` (Lua), `stamps/`, `textures/`, `models/`, `animations/`, `ui/` |
| `cache/` | nothing | build output, compiled shaders, cooked packs, logs; safe to delete |

Content work happens almost entirely in `assets/`. A new block, creature, item or ability is a
JSON edit and sometimes a Lua script, with no C++ and no rebuild.

### The programs

| Target | What it is |
|---|---|
| `Shared` | the game rules, used by everything: world, physics, items, combat, AI, scripting, the content loader |
| `Server` | the dedicated server. It owns all gameplay |
| `Client` | the game. It draws, predicts your own movement and sends intents |
| `ClientCore` | the renderer the Client and the Editor share |
| `Editor` | the authoring tools: stamps, models, animations ([ART_GUIDE.md](ART_GUIDE.md)) |
| `Cooker` | packs `assets/` into `cache/packs/game.bqpak` for Release |
| `Bots` | simulated players for load tests |
| `Tests` | the doctest suite, including tests that load all the shipped data |

### Who decides what

- **The server decides everything that matters.** That covers damage, loot, crafting, gathering,
  AI and scripts. A client sends what the player wants to do, such as "cast fireball here" or
  "craft this", and the server checks it and applies it.
- **The rules live in `Shared`**, so the client's previews (stat tooltips, greyed-out recipes) use
  the same code as the server.
- **Gameplay Lua runs on the server only.** The client runs a separate Lua host for tooltip lines.

### Dev and Release

- **Dev and Debug builds** read `assets/` as loose files and hot-reload scripts, UI, textures,
  models and clips while the game runs.
- **Release** reads the cooked `game.bqpak`.
- Every path in the data is a VFS path, such as `assets:/scripts/gear/sword.lua` or a bare id
  like `stone_bricks`, never a disk path.

### The content hash

At startup the client and the server both hash every file in `assets/data` and `assets/stamps`.
A client whose hash differs from the server's is refused with a content mismatch. After changing
data, restart both the server and the client. Scripts, textures, models, clips and UI files are
not in the hash.

## 2. Build, run and test

Full detail is in [BUILD.md](BUILD.md). The short version, from `code/`:

| Do | Command |
|---|---|
| First time | `scripts\setup.ps1` |
| Build and play locally | `play_test.bat` builds Dev, then starts a local server and a client. `play_test.bat gear` also equips a full set of gear |
| Play with sign-in | `play_test_online.bat`: a local Master Server, a game server and a client on the sign-in screen; `play_test_online.bat client 2` adds a player ([STAGE_16_PLAYTEST.md](stages/STAGE_16_PLAYTEST.md)) |
| Run the tests | `scripts\run_tests.ps1` (also runs the Editor self-test and `scripts/check_docs.py`, which checks every link in the docs) |
| Build one config | `scripts\build.ps1 -Config Dev` (Debug, Dev, Release) |
| Check the Release pack | `scripts\cook.ps1`. It fails on bad data, models or clips |
| Load test | `scripts\run_load_test.ps1 -Bots 128 -Seconds 120` ([LOAD_TESTING.md](LOAD_TESTING.md)) |

`play_test.bat`'s server runs with Dev commands on. In the client, **F3** opens the Debug window,
whose **Dev commands** section sets your level, returns you to spawn and spawns any creature in
front of you (Stage 15: a world boss's button raises it 15 m ahead as the real world boss). The server is also started with these flags:
- `--starter-kit`: materials, stations and runes;
- `--spawn-stations`: stations at spawn;
- `--no-skill-gates`: gather and craft anything at skill level 1 (the panel's Skills buttons set levels too);
- `--combat-arena`: dummies and creatures near spawn;
- `--dungeon-portal all`: a waiting room for every dungeon;
- `--dev-vendors`: merchants;
- `--dev-broker` (Stage 13): a Broker past them;
- `--dev-stables` (Stage 15): a Stablemaster past the Broker.

## 3. The content pipeline

### What loads, in order

`bq/game/GameContent.cpp` loads everything at startup, the same way on the server, the client,
the Cooker and the tests:

1. `data/game.json` ([8.1](#81-gamejson))
2. `data/blocks/*.json`, the block registry
3. `data/items`, `data/loot`, `data/vendors`: one item database. **Any file in these folders may
   hold any of the sections** (`items`, `materials`, `parts`, `gear`, `affixes`, `recipes`,
   `loot_tables`, `vendors`, `sets`). The folders only keep things tidy.
4. `data/classes`, `data/abilities`, `data/statuses`, `data/creatures`, `data/spawns`: one combat
   database, with the same rule (`progression`, `classes`, `abilities`, `statuses`, `creatures`,
   `spawn_tables`).
5. `data/worldgen/world.json`, `biomes.json`, `features.json` ([8.2](#82-worldgen))
6. `stamps/**`, then `data/dungeons`, then `data/towns` (town types and their Lua layout scripts),
   then `data/appearance/layers.json` (character looks; optional), then `data/quests`
   (quests; none is fine), then `data/market/npc_market.json` (the NPC market's basket; optional) and
   `data/names/blocked.txt` (words no new name may have: [MODERATION.md](MODERATION.md#names))
7. Cross-checks: every reference between files must resolve, vendors must name an `npc`
   creature, and every `model` the data names must load
8. The content hash

### When data is wrong

**The first error stops the server, the client, the Cooker and `Tests`.** The message names the
file or the definition and the reason:

```
assets:/data/creatures/creatures.json: creature wolf: health > 0, level >= 1, windup >= 0.1 s and attack_interval >= windup required
creature wolf: unknown loot table 'wolf_drop'
recipe 'wolf_leather': unknown input 'wolf_pelts'
creature wolf: model 'wolf' not found (assets:/models/wolf.bqmodel)
```

Each recipe below lists the errors you're most likely to see. The fastest check after any data
change is `scripts\run_tests.ps1`. Its "shipped data" tests load everything exactly as the game
does.

### What reloads while the game runs (Dev)

| Change | Live? |
|---|---|
| Lua scripts (`assets/scripts`) | yes. The server reloads a changed file within a second; that file's old state is dropped |
| UI screens and theme (`assets/ui`) | yes |
| Block textures, and a block's `textures` mapping | yes |
| Models and clips | yes |
| Everything else in `assets/data`, and stamps | **no**: restart the server and the client (it's part of the content hash) |

## 4. Lua scripting reference

### 4.1 Where scripts live and how they run

| Path | Runs on | For |
|---|---|---|
| `assets/scripts/*.lua` | server, at start, in name order | event handlers (`bq.events.on`) |
| `assets/scripts/abilities`, `affixes`, `bosses`, `creatures`, `dungeons`, `gear` | server, when data names them | hook modules (a `script` field) |
| `assets/scripts/client/` | client | UI-only hooks |
| `assets/scripts/lib/` | wherever `bq.require` loads them | shared modules |

**The sandbox:**
- **Each file has its own globals.** Only the `bq` table is shared.
- **Libraries:** `string`, `table`, `math`, `utf8`, `coroutine` and the base library (without
  `dofile` and `loadfile`). There's no `io`, `os`, `package`, `debug` or `require`; use
  `bq.require("scripts/lib/x")`.
- **Limits:** 1,000,000 instructions per call and 64 MB for the whole state. A runaway handler is
  stopped with an error in the log, and the server keeps running.
- **Errors** are caught per call and logged with the file and line.
- **State:** a reload throws away a file's globals, so keep anything durable in the game (items,
  statuses, the world), not in script variables. Boss scripts keep per-fight state in a table keyed
  by creature id, which is fine because a reload only resets fights in progress.

### 4.2 Server functions (`bq.*`)

Ids are entity ids, the same numbers events and hooks pass you.

| Function | Returns | Notes |
|---|---|---|
| `bq.log(text)` | — | server log, `[script]` channel |
| `bq.version` | string | |
| `bq.random()` / `bq.random(n)` | `[0, 1)` / integer `1..n` | seeded from the world seed |
| `bq.events.on(name, fn)` | — | unknown event names are an error |
| `bq.require(path)` | the module's value | VFS paths under `scripts/` only; cached |
| `bq.player(id)` | `{id, name, x, y, z, stats}` or `nil` | |
| `bq.give(id, item, n [, variant])` | count that didn't fit | errors for unknown items |
| `bq.take(id, item, n)` | `true` if exactly `n` were removed | |
| `bq.count(id, item)` | number | |
| `bq.hasAffix(id, affix)` | equipped pieces with it | |
| `bq.wearing(id)` | pieces of gear put on | |
| `bq.message(id, text)` | — | a toast for that player |
| `bq.item(id)` | `{id, name, category, max_stack}` or `nil` | |
| `bq.entity(id)` | `{id, player, alive, health, max_health, level, x, y, z, yaw, hidden}` or `nil` | players and creatures; `yaw` in radians (facing `sin yaw, -cos yaw` in x, z); creatures also have `creature` (its data id), `summoner` and `target` (0 = none) |
| `bq.damage(src, dst, amount [, "physical"\|"magic"])` | amount dealt | 0..100000; can't be blocked |
| `bq.heal(src, dst, amount)` | amount healed | 0..100000 |
| `bq.applyStatus(dst, status [, caster])` | `true` if applied | unknown status is an error |
| `bq.removeStatus(dst, status)` | `true` if removed | |
| `bq.purge(id [, harmful = true])` | statuses removed | |
| `bq.hasStatus(id, status)` | boolean | |
| `bq.entitiesInRadius(id, radius [, "enemy"\|"ally"\|"any"])` | `{ids}` | relative to `id`; radius ≤ 30; same realm |
| `bq.knockback(id, from, strength)` | — | creatures only; strength ≤ 12 |
| `bq.dropThreat(creature, from)` | — | the creature forgets `from`: its threat, and its target if that was `from` (Stage 14: Smoke Bomb) |
| `bq.now()` | server seconds | |
| `bq.getPhase(creature)` / `bq.setPhase(creature, n)` | phase 1..16 | the boss frame shows it; a change runs the creature's `onPhase` hook (one that sets the phase again is cut off four deep) |
| `bq.say(creature, text)` | — | a yell to its realm (in the overworld, to players within 60 m), ≤ 160 characters |
| `bq.spawnCreature(id, x, y, z [, summoner])` | entity id | an add in the summoner's realm and room; ≤ 400 creatures per realm |
| `bq.summons(creature)` | `{ids}` | its living adds |
| `bq.markers(entity, prefix)` | `{ {x, y, z, tag} }` | dungeon markers of its instance whose tag starts with `prefix` |
| `bq.playersNear(entity, radius)` | `{ids}` | living players in its realm, radius ≤ 80 |
| `bq.setNoAggroZone(tag, enabled [, instance])` | zones toggled | turns the no-aggro zones with that tag on or off in the overworld, or in that instance's realm |
| `bq.isNoAggroZoneEnabled(tag [, instance])` | boolean, or `nil` | `nil` when no zone has that tag |
| `bq.telegraph(caster, ability, x, y, z)` | `true` | a `ground_aoe` lands there after its delay; ≤ 60 m, 64 pending per realm |
| `bq.moveTo(creature, x, y, z)` | `true` if it will walk there | moves its home, so it walks there when not fighting; ≤ 60 m away; not npcs, wanderers or dummies ([QUESTS.md](QUESTS.md#escort-and-defend)) |
| `bq.attack(creature, target)` | `true` if it now fights the target | only a target it's hostile to; it keeps to it until one dies or it leashes; not passive creatures or dummies |
| `bq.despawn(creature)` | `true` if it will leave | at the end of the tick: no loot, XP or `OnCreatureKilled`; not players. Overworld spawns also leave once their summoner is gone and they're out of a fight |
| `bq.groundY(x, z)` | `y, wet` | where to stand at (x, z) in the overworld, and whether water covers it |
| `bq.places(x, z, radius [, kind])` | `{ {kind, town, x, y, z, distance} }` | POIs and town parts (kind: the stamp id) and towns (`town = true`) within radius ≤ 1000 m, nearest first, at most 32 |
| `bq.placesByTag(x, z, radius, tag)` | `{ {kind, type, town, tags, unique, x, y, z, distance} }` | placed POIs within radius ≤ 1000 m whose stamp carries `tag`, nearest first; an empty tag gives `{}` |
| `bq.stampsWithTag([tag])` | `{ {id, type, tags, unique, min_distance, min_distance_from_tags} }` | loaded stamps carrying `tag`, or every loaded stamp when it's omitted or empty |
| `bq.quests.give(player, quest)` | `true` or `false, why` | puts it in the log, skipping `level` and `requires`; not if it's there, done (unless repeatable) or the log is full |
| `bq.quests.complete(player, quest)` | `true` or `false, why` | hands it in now, wherever they are and whatever the objectives: rewards given, nothing taken |
| `bq.quests.abandon(player, quest)` | `true` if it was in the log | its progress is forgotten |
| `bq.quests.fail(player, quest [, why])` | `true` if it was in the log | out of the log, undone: "Quest failed: Name (why)" and `OnQuestFailed` |
| `bq.quests.status(player, quest)` | `"none"`, `"active"`, `"ready"` or `"done"` | ready: the objectives are met |
| `bq.quests.progress(player, quest)` | `{count, ...}` per objective, or `nil` | collect: what the bag holds |
| `bq.quests.setProgress(player, quest, objective, n)` | `true` if it changed | objective 1-based, any kind but collect; clamped to its count |
| `bq.quests.advance(player, key [, n])` | `true` if theirs moved | adds `n` (default 1) to every `{"script": key}` objective in their log, and nearby party members' where it has `"party": true` |
| `bq.mail.send(to, subject, body [, {from, gold, items}])` | `true` or `false, why` | a system letter to an entity id or character name, online or not: no postage, can't be returned; `items` = `{ {item, count, variant} }`, ≤ 6 ([SOCIAL.md](SOCIAL.md#scripting)) |
| `bq.company.of(player)` | `{id, name, tag, motd, gold, hall, leader, rank, members}` or `nil` | by entity id or name; `members` = `{ {name, rank, player} }` |
| `bq.company.find(name or tag)` | the same, without `rank`, or `nil` | |
| `bq.company.log(company, text)` | `true` if it exists | a line in its log, 1..120 bytes |
| `bq.market.reference(item [, variant])` | gold per unit, or `nil` | the Merchant Guild's reference price; `nil` outside its basket ([SOCIAL.md](SOCIAL.md#scripting-the-market)) |
| `bq.market.sales(item [, variant])` | `{ {count, price, at, channel}, ... }` | the newest sales (≤ 20), oldest first; gear by its template id |
| `bq.market.post(seller, item, count, price [, {variant, days}])` | listing id, or `nil, why` | a Broker listing by a named NPC seller (1..32 bytes): no fee, its takings sink, unsold it just goes; `days` 1..30 (default `market.npc.list_days`); at most 200 up per seller |
| `bq.market.cancel(listing)` | `true` if it went | an NPC's listing only |
| `bq.market.listings([seller])` | `{ {id, seller, channel, item, variant, count, price, expires}, ... }` | NPC sellers' listings (that seller's, or all) |
| `bq.quests.info(quest)` | `{id, name, level, repeatable, objectives = { {kind, target, count, text} } }` or `nil` | |
| `bq.achievement.give(player, id)` | `true` if completed now | any kind: points, title and messages as if earned; `false` if done already or no such player ([ACHIEVEMENTS.md](ACHIEVEMENTS.md#scripting)) |
| `bq.achievement.add(player, id [, n])` | the progress after | only `script` achievements (the server counts the rest); `n` 1..1000000 (default 1); reaching its `n` completes it |
| `bq.achievement.get(player, id)` | `{progress, n, done, completed}` or `nil` | `completed` in unix seconds (0: not yet); `nil` for no such player |
| `bq.achievement.points(player)` | points | of everything they've completed |
| `bq.achievement.title(player)` | the title worn | `""` for none |

### 4.3 Events (`bq.events.on`)

Events are notifications, dispatched after each simulation step in the order they happened.
To change an outcome, use a hook (4.4). `OnChat` is the one exception.

| Event | Payload | When |
|---|---|---|
| `OnItemGathered` | `player, item, count, node, x, y, z` | per drop, after a gather |
| `OnItemCrafted` | `player, item, recipe, station, kind` (`refine`, `part`, `assemble`, `upgrade`, `affix`) | after each craft |
| `OnClassLevelUp` | `player, class, level` | per level gained |
| `OnItemEquipped` | `player, gear` | a player puts on a piece of gear |
| `OnPlayerBound` | `player, npc, place` | an innkeeper or priest (`npc`, a creature id) sets where a player wakes |
| `OnDummyHit` | `player, creature` | a player's blow, shot or spell does damage to a training dummy (not damage over time) |
| `OnCreatureKilled` | `player` (0 = nobody), `creature, x, y, z` | a creature dies |
| `OnPlayerDied` | `player, killer, cause` (`""`, or `"drowned"`) | a player dies |
| `OnAbilityCast` | `player` or `creature`, `ability, target` | an ability goes off |
| `OnDungeonEntered` | `player, dungeon, instance` | a player arrives in an instance |
| `OnRoomCleared` | `dungeon, instance, room` | a room's last creature dies |
| `OnBossPulled` | `dungeon, instance, boss` | the boss encounter starts |
| `OnBossDefeated` | `dungeon, instance, boss` | the boss dies |
| `OnWorldBossKilled` | `player, boss` | a world boss dies: once for each credited player ([COMBAT.md](COMBAT.md#world-bosses)) |
| `OnFishCaught` | `player, item` (`""` for a bottle), `rare` (0/1), `table` | a fish (or junk, or a bottle) is landed ([SKILLS.md](SKILLS.md#fishing)) |
| `OnAchievementEarned` | `player, achievement, points` | a player completes an achievement ([ACHIEVEMENTS.md](ACHIEVEMENTS.md)) |
| `OnWorldBossRisen` | `boss` (entity), `creature, x, y, z` | a world boss rises ([COMBAT.md](COMBAT.md#world-bosses)) |
| `OnWorldBossReset` | `boss, creature` | a world boss with no one left in its arena starts over at full health |
| `OnLootBoxOpened` | `box, party, creature, items` | a party's loot box opens for votes ([SOCIAL.md](SOCIAL.md#the-group-loot-box)) |
| `OnLootRolled` | `box, party, item, winner` (entity, 0 if offline), `winner_name, vote` (`need`, `greed` or `pass`), `roll` | an item in a loot box is decided |
| `OnDungeonCleared` | `dungeon, instance` | after the boss |
| `OnNpcInteracted` | `player, npc` | a player talks to an NPC (its quests or its shop) |
| `OnTrade` | `a, b, gold_a, gold_b, items_a, items_b` | a trade completes |
| `OnDuelEnd` | `winner` ("" = none), `reason, a, b` | a duel ends |
| `OnQuestAccepted` | `player, quest` | a player takes a quest |
| `OnQuestCompleted` | `player, quest` | a quest is handed in, or completes by itself |
| `OnSkillXp` | `player, skill, xp, level` | a harvest or craft gave skill XP (`level` after it; [SKILLS.md](SKILLS.md)) |
| `OnRecipeLearned` | `player, recipe` | a recipe scroll taught a recipe ([SKILLS.md](SKILLS.md#known-recipes)) |
| `OnReputationChanged` | `player, faction, standing, delta` | a kill, quest or dev command changed a standing ([FACTIONS.md](FACTIONS.md#reputation)) |
| `OnDialogueAction` | `player, npc, creature, dialogue, node, key` | a player picked a dialogue answer with a `{"script": key}` action ([DIALOGUE.md](DIALOGUE.md)) |
| `OnRumorHeard` | `player, rumor` | a player overheard a rumor ([DIALOGUE.md](DIALOGUE.md#rumors)) |
| `OnQuestFailed` | `player, quest, why` | a timed quest ran out of time (`why` = `"out of time"`), or `bq.quests.fail`; it has left the log ([QUESTS.md](QUESTS.md#time-limits)) |
| `OnMailReceived` | `player` (0 = offline), `to, from, subject, gold, items, returned, mail` | a letter arrives: sent, returned or from `bq.mail.send` ([SOCIAL.md](SOCIAL.md#scripting)) |
| `OnCompanyChanged` | `company, name, tag, change, member, by` | `chartered`, `joined`, `left`, `removed`, `disbanded`, `promoted`, `demoted`, `leader`, `motd`, `hall_leased`, `hall_released` or `hall_lapsed` |
| `OnFriendOnline` | `player, friend, name` | `player` is told that `friend` (`name`) came online |
| `OnMarketSale` | `listing, channel, item, variant, count, gear, price, cut, seller, buyer, buyer_name` | a sale at a Broker, stall or Consigner (`channel` `broker`, `stall`, `consign`), or the Merchant Guild buying (`buyer` 0); `cut` is what sank (an NPC seller's whole price); gear: `item` is its template, `gear` true ([SOCIAL.md](SOCIAL.md#scripting-the-market)) |
| `OnListingExpired` | `listing, channel, item, variant, count, gear, seller` | a listing ran out unsold (a player's goes back by mail, an NPC's just goes) |
| `OnTriggerEnter` | `tag, entity, kind, stamp, x, y, z, instance` | a living player or mob entered a stamp `trigger` zone (`kind`: `"player"` or `"mob"`) |
| `OnTriggerExit` | `tag, entity, kind, stamp, x, y, z, instance` | a player or mob left (or died/despawned inside) a stamp `trigger` zone (`kind`: `"player"` or `"mob"`) |
| `OnChat` | `player, channel, text, drop` | **at once**, before sending: set `text` or `drop = true` |
| `OnPOIDiscovered` | — | reserved, never fired |

```lua
-- assets/scripts/first_kill.lua: an event handler
bq.events.on("OnCreatureKilled", function(e)
  if e.player ~= 0 and e.creature == "wolf" then
    bq.message(e.player, "A wolf falls. Its pelt might be worth something.")
  end
end)
```

### 4.4 Hook modules

A hook module is a script that **returns a table of functions**. The data names it with
`"script": "assets:/scripts/..."`. The server calls a hook when it exists and ignores the
missing ones. `ctx` describes the situation. `values` holds the numbers a hook may change.

| Module (named by) | Hook | When | `ctx` | `values` / return |
|---|---|---|---|---|
| gear (`gear.script`), affix (`affixes.script`) | `modifyStats(ctx, stats)` | the wearer's stats are recomputed | `gear, upgrade` | change `stats.<name>` |
| set bonus (`sets.bonuses.<n>.script`, Stage 14) | `modifyStats(ctx, stats)`, `tooltip` | the bonus is worn, after the gear and affix hooks | `set, pieces, bonus` | change `stats.<name>` |
| | `onDamageDealt(ctx, values)` | the wearer deals direct damage, as gear does | `player, target, ability` | `values.amount` (read) |
| talent keystone (`talent_trees...talents.script`, Stage 14) | `modifyStats(ctx, stats)` | the player's stats are recomputed, after the set hooks | `player, talent, rank` | change `stats.<name>` |
| | `onDamageDealt(ctx, values)`, `onDamageTaken(ctx, values)` | as for statuses, after them | `+ other, type, over_time` | `values.amount` |
| | `tooltip(ctx)` | the Talents tab | `rank` | return a string or a list |
| | `gatherTime(ctx, values)` | a gather starts | `player, item, node, tool` | `values.seconds` |
| | `onGather(ctx, values)` | per drop, before it's given | same | `values.count` |
| | `onDamageDealt(ctx, values)` | the wearer deals direct damage | `player, target, ability` | `values.amount` (read) |
| | `tooltip(ctx)` | the client shows a tooltip | | return a string or a list |
| ability (`abilities.script`) | `canCast(ctx)` | before anything is spent | `player, ability` | return `{ "reason" }` to refuse |
| | `onCast(ctx, values)` | it goes off | `player, ability, target` | `values.x/y/z` aim point |
| | `modifyDamage(ctx, values)` | per target, before the hit | same | `values.power`, `values.coeff` |
| | `onHit(ctx, values)` | per target, after the hit | same | `values.amount` |
| creature (`creatures.script`) | `onAggro(ctx)` | it starts fighting | `creature, id, phase, health` (0..1), `heroic` (in a dungeon), `target` | |
| | `onTick(ctx)` | every 0.5 s while alive | same | |
| | `onDamaged(ctx)` | it takes damage | `+ source, amount` | |
| | `onDeath(ctx)` | it dies | `+ killer` | |
| | `onPhase(ctx)` | `bq.setPhase` changes its phase | `+ from` (`phase` is the new one) | |
| | `onReset(ctx)` | a dungeon boss's encounter resets, or a world boss is driven off | same | |
| | `onRise(ctx)` | a world boss rises | same | |
| | `onScale(ctx)` | a world boss's health follows its fighters | `+ fighters` | |
| | `chooseAbility(ctx)` | it could cast | `+ target` | `{ "ability_id" }`, `{ "none" }`, or nothing for the weighted pick |
| dungeon (`dungeons.script`) | `onBossPulled`, `onEncounterReset`, `onRoomCleared`, `onCleared` | encounter moments | `dungeon, instance` | |
| status (`statuses.script`) | `onApply(ctx)` | it's applied, or refreshed / stacked | `bearer, caster, status, stacks, remaining, refreshed` (0 or 1) | |
| | `onTick(ctx, values)` | each tick, before it lands | `+ heals` (0 or 1) | `values.amount` (0 cancels the tick) |
| | `onDamageDealt(ctx, values)` | the bearer deals damage | `+ other` (the target), `type`, `over_time` (0 or 1) | `values.amount` |
| | `onDamageTaken(ctx, values)` | the bearer takes damage (after armour, blocking and critical hits; before absorb shields) | `+ other` (the source, 0 = none), `type`, `over_time` | `values.amount` |
| | `onExpire(ctx)` | it ends | `+ reason`: `expired`, `broken` (a shield used up), `removed` (`bq.removeStatus`, `bq.purge`, a reset or a duel's end) or `died` | |

Players are passed as `player` and creatures as `creature`; both are entity ids. **Status
hooks** name whoever has the status `bearer` and whoever applied it `caster` (0 for none), and
work the same on players and creatures. A tick runs `onTick`, then lands as damage, so it also
runs `onDamageTaken` with `over_time` 1. Damage hooks change the blow after armour and critical
hits and before absorb shields; an amount below 0 counts as 0. `onExpire` runs at the end of the
tick, so the status is already gone. Statuses on someone who leaves the game or despawns end
without `onExpire`. A hook that applies a status runs that status's `onApply` too, nested at
most 4 deep (deeper ones are skipped with a warning). `src/tests/test_status_scripts.cpp` runs every status hook on a
server, with a status that exists only in the test.

### 4.5 Three complete examples

**A gear hook** that changes stats and adds a tooltip line:

<!-- example: assets:/scripts/gear/sword.lua -->
```lua
-- Sword: well-balanced blades swing faster once upgraded.
-- Hooks are called by the server (and the client's stat preview) for equipped gear.
return {
  modifyStats = function(ctx, stats)
    if ctx.upgrade >= 3 then
      stats.attack_speed = (stats.attack_speed or 0) + 0.1
    end
  end,
  tooltip = function(ctx)
    return { "Balanced: +0.1 attack speed at +3 or higher" }
  end,
}
```

**An ability hook** that reacts when the ability goes off:

<!-- example: assets:/scripts/abilities/riposte.lua -->
```lua
-- Riposte: parrying also steadies you. When you start a riposte below half health, it heals you
-- for 10% of your maximum health. onCast(ctx, values): ctx = { player, ability, target }.
return {
  onCast = function(ctx, values)
    local me = bq.entity(ctx.player)
    if me and me.health < me.max_health * 0.5 then
      bq.heal(ctx.player, ctx.player, me.max_health * 0.1)
    end
  end,
}
```

**An affix that heals from damage dealt**, using a rune (5.5) to put it on gear:

<!-- example: assets:/scripts/affixes/lifedrinker.lua -->
```lua
-- Lifedrinker (dropped by the Bone Warden): heals the wearer for 8% of the damage they deal.
-- onDamageDealt(ctx, values): ctx = { player, target, ability }, values = { amount }.
return {
  onDamageDealt = function(ctx, values)
    if values.amount > 0 then
      bq.heal(ctx.player, ctx.player, values.amount * 0.08)
    end
  end,
  tooltip = function(ctx)
    return { "Heals you for 8% of the damage you deal" }
  end,
}
```

For a boss with phases, adds and telegraphed attacks, read
`assets/scripts/bosses/bone_warden.lua` (67 lines, commented) beside [DUNGEONS.md](DUNGEONS.md).

## 5. Recipes

**Rules for every data file:**
- **Ids** are lowercase `snake_case` and unique within their kind.
  - Items, parts and gear share one id space.
  - Ids of creatures, abilities, statuses, classes, gear, parts and materials must also not collide
    on their 32-bit hash. The loader says "rename one" when they do.
- **Colours** are `"#RRGGBB"` or `"#RRGGBBAA"`.
- **Stat maps** (`stats`, `flat`, `percent`, `bonus`, `per_level`) are `{ "stat_name": number }`,
  using the stat names in [8.1](#81-gamejson).
- **A field you leave out takes its default.** The tables give each default. Unknown keys are
  ignored, so check spelling against the tables: a misspelt key quietly keeps its default.

### 5.1 Block types

**Goal:** a new block you can use in stamps, worldgen and recipes. **Example:** `slate`.

**Steps:**
1. Add the block to `assets/data/blocks/core.json`, or to a new file in `data/blocks/`. Give it the
   next free `id` (the highest id in use, plus one).
2. Add its textures in `assets/textures/blocks/` ([ART_GUIDE.md](ART_GUIDE.md#2-block-textures)).
3. Use it: in a stamp (the Stamp Builder lists every block), as a biome's `surface` or a feature
   ([8.2](#82-worldgen)), as a recipe `station`, or as a gather node.
4. Restart the server and the client, and run `scripts\run_tests.ps1`.

<!-- example: assets:/data/blocks/core.json#slate -->
```json
{ "id": 63, "name": "slate", "climbable": true, "debug_color": "#4E555E", "tint_noise": 0.05,
  "textures": { "top": "slate_top", "sides": "slate", "bottom": "slate" } }
```

**Fields** (`{ "blocks": [ ... ] }`):

| Field | Type | Default | Notes / errors |
|---|---|---|---|
| `id` | integer, required | | the material id stored in every voxel: **never renumber a shipped block**, because saved worlds and stamps use it. Must be below 4095 ("id must be below 4095") and unique |
| `name` | string, required | | unique; what stamps, recipes, drops and other data refer to |
| `solid` | bool | `true` | collides with players and creatures |
| `allow_partial` | bool | `true` | may be a 25 / 50 / 75 % block (terrain, stamps) |
| `allow_ramp` | bool | `true` | may be a ramp or corner |
| `render` | `cube`, `post`, `cross`, `liquid`, `model`, `none` | `cube` (`none` for id 0) | `post`: a thin post (`post_size`); `cross`: two crossed quads (plants); `liquid`: water ([WATER.md](WATER.md)): never `solid`, no ramps, drawn translucent; `model`: a model instead of faces ([Model blocks](#model-blocks)) |
| `post_size` | `[width, height]` m | `[0.2, 0.7]` | `post` blocks |
| `model` | model id | | `model` blocks, required ("a model block needs \"model\""); not allowed on other blocks |
| `connect` | `{model, group = the block's name, solid = true}` | none | `model` blocks: `connect.model` is drawn toward each joined side; without `model` the block only joins the group (a gate) ([Model blocks](#model-blocks)) |
| `toggle` | `{to, revert_seconds = 0, hint}` | none | E swaps the block for `to` (another block), keeping its facing; with `revert_seconds` (0..3600) it swaps back by itself ([Gates](#gates)). Not with `loot` or `gather` |
| `debug_color` | colour | magenta | drawn where there's no texture; also the map colour |
| `tint_noise` | 0..0.5 | 0.08 | per-voxel brightness variation |
| `textures` | object | none | face → texture id ([ART_GUIDE.md](ART_GUIDE.md#2-block-textures)) |
| `light` | `{color [r,g,b], radius 0..32, intensity, flicker 0..1}` | `[1, 0.8, 0.5]`, 8, 1, 0 | makes the block a point light |
| `particles` | `{effect, offset [x,y,z]}` or string | `[0, 0.5, 0]` | looping particle effect (`assets/vfx/*.json`) at cell floor centre + `offset` |
| `replaceable` | bool | `false` | decoration: raycasts pass through, props replace it; must not be `solid` |
| `climbable` | bool | `false` | players can climb its sides for stamina ([CLIMBING.md](CLIMBING.md)); must be `solid` |
| `flow_range` | 0..3 | `3` | `liquid` blocks: how many cells flowing liquid spreads horizontally from its feed (water 3, lava 2) |
| `contact_damage` | ≥ 0 | `0` | exact environmental damage per second dealt to players and mobs touching the block |
| `gather` | object | none | a gatherable node (below) |
| `loot` | `{table, opened, refill_seconds = 600}` | none | a chest: E rolls `table` (a loot table id) and the block becomes `opened` |

**A gatherable node** adds `gather`. Iron ore needs a pick, gives 1–2 ore, turns to stone for
five minutes, and shows pieces of ore sticking out of it until then:

<!-- example: assets:/data/blocks/core.json#iron_ore -->
```json
{ "id": 25, "name": "iron_ore", "climbable": true, "debug_color": "#9A8F86", "tint_noise": 0.08, "allow_partial": false, "allow_ramp": false,
  "textures": { "all": "iron_ore" },
  "gather": { "skill": "mining", "xp": 14, "min_level": 2, "drops": [ { "item": "iron_ore", "min": 1, "max": 2 } ], "seconds": 3.5, "tool": "pick", "tool_required": true, "model": "nodes/iron_ore",
              "depleted": "stone", "regrow_seconds": 300 } }
```

| `gather` field | Type | Default | Notes |
|---|---|---|---|
| `drops` | `[{item, min = 1, max = min, chance = 1}]`, required | | `min ≤ max ≤ 64`, `0 < chance ≤ 1`; items must exist |
| `seconds` | 0..60 | 1.5 | base time at `gather_speed` 1 |
| `depleted` | block name | `"air"` | what the node becomes |
| `regrow_seconds` | ≥ 0 | 120 | 0 = never grows back (counted from when the node is used up) |
| `shared_seconds` | ≤ 3600 | `game.json` `gathering.shared_seconds` | how long the node stays after its first harvest, once per player ([SKILLS.md](SKILLS.md#shared-nodes)); 0 = used up at the first harvest |
| `tool` | `"pick"`, `"axe"` | `""` | halves the time |
| `tool_required` | bool | `false` | without the tool it can't be gathered |
| `model` | model id | `""` | drawn on the node's open faces until it is gathered ([Node models](#node-models)) |
| `skill` | skill id | `""` | the skill each harvest trains ([SKILLS.md](SKILLS.md)); must exist in `skills.json` |
| `xp` | 0..100000 | 0 | skill XP per harvest |
| `min_level` | 1..99 | 1 | the skill level it needs ([SKILLS.md](SKILLS.md#requirements)) |

#### Node models

`gather.model` names a model (`assets:/models/<id>.bqmodel`) that the client draws on every face
of the block that is open to the air: coal, copper and iron ore show lumps of ore sticking out.
When the node is gathered it becomes its `depleted` block, which has no model, so the pieces go
with it, and they come back when it regrows.
- **Authoring:** the model stands on a top face: origin at the centre of the face, +Y out of the
  block, everything within ±0.5 m in X and Z. Sink pieces part way below y = 0. The client turns
  it onto each open face and gives each face its own quarter turn, so a vein doesn't repeat.
- **The ore models** come from `tools/nodemodels/make_node_models.py` (boxes in fixed colours,
  imported with `Editor --import`); edit `ORES` there and run it again, or open one in the Editor.
- **Only full cubes** get one; a shaped (partial or ramp) node draws none.
- **Lighting:** the model shader has no sky occlusion, so the client darkens each face's pieces by
  the sky light in front of that face and adds nearby point lights itself.
- **Range:** within 48 m of the camera, nearest first, after the avatars, leaving 1,024 model
  instances for later draws.
- The id must name a model: a missing one fails the content load (`block coal_ore gather: ...`).
- **Harvesting jiggle:** while you gather a full-cube node it bulges and wobbles with a hit every
  0.5 s, and its pieces move with it (`ClientApp::setNodeJiggle`; this happens with or without a
  model). See [WORLD_ENGINE.md](WORLD_ENGINE.md) on how the shader finds the block.

#### Model blocks

A block with `"render": "model"` is drawn as a model instead of a cube: fences, benches, barrels,
anything that should sit in the block grid but not look like a block. It is placed like any other
block (stamps, worldgen, `place_block` props) and saved in the voxel, so nothing else changes. The
ranch fences are `fence`:

<!-- example: assets:/data/blocks/core.json#fence -->
```json
{ "id": 84, "name": "fence", "debug_color": "#8A6A44", "render": "model", "model": "props/fence_post",
  "connect": { "model": "props/fence_rail", "group": "fence" } }
```

- **Authoring:** the model stands on the cell's floor: origin at the middle of the floor, +Y up,
  facing -Z (north), everything within ±0.5 m in X and Z. The fence models come from
  `scripts/make_starter_models.py` (`fence_post`, `fence_rail`); run it with
  `--only props/fence_post,props/fence_rail`, or open them in the Editor.
- **Facing:** the voxel's orientation turns the model a quarter turn clockwise (seen from above)
  per step, north, east, south, west. In the Stamp Builder, R turns it (an arrow marks the front),
  and the Selected block panel sets it; a stamp turned by worldgen turns its model blocks too.
- **Joining:** with `connect`, `connect.model` is drawn once toward each side (N, E, S, W) whose
  neighbour is a model block with a `connect` of the same `group`, or, unless `"solid": false`, a
  full solid cube (a wall, a log post). It is authored pointing north from the middle (z from 0
  to -0.5), and turned to each side. Give a gate the fence's group so the rails reach it.
- **Collision:** a `solid` model block is a whole cell (walkers only step 0.5 m, so a 1 m fence
  keeps ranch animals in); `"solid": false` makes it walk-through decoration. It
  never hides its neighbours' faces and doesn't shade them.
- **Lighting and range:** as node models (above): darkened by the sky light in its cell, lit by
  nearby point lights, drawn within 96 m of the camera, sharing the model instance budget.
- Missing model files fail the content load (`block fence: model ...`). The mesher lists model
  blocks with the node models (`MeshNode::modelBlock`), so editing one in the world redraws it.

#### Gates

A gate is two blocks that `toggle` into each other: `gate` (solid) and `gate_open` (not solid).
E on either swaps it; the closed one names `revert_seconds`, so a gate left open closes again,
and the ranch animals don't wander off:

<!-- example: assets:/data/blocks/core.json#gate -->
```json
{ "id": 85, "name": "gate", "debug_color": "#9A7A50", "render": "model", "model": "props/gate", "connect": { "group": "fence" },
  "toggle": { "to": "gate_open", "revert_seconds": 8, "hint": "open the gate" } }
```

- **The server** does the swap (`UseBlock`, like a chest), replicates it as a block edit and sets
  the revert timer; opening again cancels an older one. A block becomes solid (closing, by E or
  by itself) only when nobody stands in the cell: E says "Someone is in the way", and the timer
  tries again every half second. Regrowing nodes wait the same way.
- **The client** shows `E: <hint>` (or `E: use <name>`) when you look at it.
- **The models** (`props/gate`, `props/gate_open`) span the cell west to east; open, the gate has
  swung on its west hinge to point north, past its own cell. Face a gate so it swings inward.
- `connect` with only a `group` lets the fence rails reach the gate without drawing rails from it.

**Stations and props:** a crafting station is a plain block (`workbench`, `forge`, `runeforge`).
A recipe names it in `station`. To let players carry and place one, add an item with
`"category": "prop", "place_block": "<block>"` (5.5).

**How to test it:**
- `play_test.bat`, then `--only-stamp <a stamp that uses it>` ([ART_GUIDE.md](ART_GUIDE.md#3-poi-stamps)).
- **F3 → Connection and assets** counts the atlas tiles.
- Textures hot-reload; the block itself needs a restart.

**Common mistakes:**

| Mistake | Error or symptom |
|---|---|
| reusing an id | `slate: duplicate id` |
| a name another block has | `slate: duplicate name` |
| `"solid": true` with `"replaceable": true` | `replaceable blocks must not be solid` |
| `"climbable": true` on a non-solid block | `climbable blocks must be solid` |
| a texture key that doesn't exist (`"side"`) | `unknown textures key 'side' (all, sides, top, bottom, north, south, east, west, slope)` |
| a texture file that doesn't exist | no error: the face shows the magenta/black checker, and the client log warns |
| a stamp shape the block doesn't allow | the stamp fails to load, naming the voxel |

### 5.2 Creatures and AI

**Goal:** a creature that spawns in the world, fights, animates and drops loot. **Example:**
`wolf`.

**Steps:**
1. **Model and clips:** make `models/wolf.bqmodel` and `animations/wolf/*.bqanim` in the Editor
   ([ART_GUIDE.md](ART_GUIDE.md#4-models)).
2. **The creature:** add it to `assets/data/creatures/creatures.json`.
3. **Its loot table:** add one to `assets/data/loot/` (5.3).
4. **Where it spawns:** a spawn table in `assets/data/spawns/`, named by a stamp's `mob_spawn`
   marker. Dungeons spawn from their room stamps.
5. **Optionally**, abilities (5.6) and a creature `script` (4.4).
6. Restart, run the tests, then spawn it with **F3 → Dev commands**.

<!-- example: assets:/data/creatures/creatures.json#wolf -->
```json
{ "id": "wolf", "model": "wolf", "clips": ["wolf"], "name": "Wolf", "faction": "wild_beasts", "level": 2,
  "health": 90, "armor": 5, "damage": 9,
  "attack_range": 1.8, "attack_arc": 90, "windup": 0.45, "attack_interval": 1.6,
  "move_speed": 5.0, "aggro_radius": 14, "alert": true, "leash_radius": 32,
  "xp": 40, "respawn_seconds": 30, "loot": "wolf_drops",
  "size": [0.6, 0.9, 1.2], "color": "#7B7F86" }
```

**Why `"clips": ["wolf"]`:** without it, the wolf would look in `animations/wolf/` and then in
`animations/humanoid/`. Humanoid clips such as `jump` don't fit a wolf's nodes. Listing only its
own folder makes a missing clip use the wolf's own stand-in instead ([ART_GUIDE.md](ART_GUIDE.md#5-animations)).

**Fields** (`{ "creatures": [ ... ] }`):

| Field | Type | Default | Notes |
|---|---|---|---|
| `id` | string, required | | |
| `name` | string | id | shown on the nameplate |
| `level` | ≥ 1 | 1 | |
| `health` | > 0 | 100 | |
| `armor`, `ward` | number | 0 | physical / magic mitigation |
| `damage` | number | 5 | per basic attack, physical |
| `attack_range` | m | 2.2 | |
| `attack_arc` | degrees | 100 | |
| `windup` | ≥ 0.1 s | 0.6 | the telegraph before the hit lands; the `attack` clip is fitted to it |
| `attack_interval` | ≥ `windup` s | 2.0 | |
| `move_speed` | m/s | 3.5 (0 for dummies and npcs) | 0 = never moves |
| `aggro_radius`, `leash_radius` | m | 12, 30 | notices players within aggro **that it can see** (blocks in between hide them, so creatures in a closed den notice you through its entrance); gives up past leash from home |
| `xp` | integer | 0 | XP for the killer's class |
| `respawn_seconds` | s | 20 | |
| `loot` | loot table id | `""` | rolled on death |
| `ai` | `melee`, `ranged`, `caster`, `support` | `melee` | below |
| `abilities` | `[{id, weight = 1, min_range = 0, below_health = 1}]` | `[]` | cast through the player ability pipeline |
| `preferred_range`, `flee_range` | m | 12, 4 | `ranged` / `caster` |
| `spell_power`, `healing_power` | number | 0 | |
| `patrol_radius` | m | 0 | wander around home when idle |
| `elite`, `boss` | bool | `false` | nameplate and boss frame |
| `script` | path | `""` | creature hooks ([4.4](#44-hook-modules)) |
| `size` | `[x, y, z]` m | `[0.8, 1.9, 0.8]` | the hitbox, and the box drawn when there's no model |
| `color` | colour | `#8A6A4A` | the fallback box colour |
| `model` | model id | `""` | `assets:/models/<id>.bqmodel`; must load |
| `scale` | > 0 | 1 | multiplies the model |
| `clips` | `[folder, ...]` | the model's folder, then `humanoid` | folders in `assets:/animations/`; the first folder with a clip name wins |
| `dummy`, `reset_after`, `hits_back` | bool, s, bool | `false`, 8, `false` | training dummies |
| `npc` | bool | `false` | townsfolk: no AI, can't be hurt (vendors) |
| `heals` | bool | `false` | a priest: its dialog offers Heal (needs `npc`; Stage 11; [FACTIONS.md](FACTIONS.md#priests)) |
| `alert` | bool | `false` | Stage 14: notices a [hidden](CLASSES_AND_ABILITIES.md#hidden) player 5 m in front (else 3 m) |
| `guard` | bool | `false` | an `npc` that fights its faction's enemies and players Hostile to its faction (Stage 11; [FACTIONS.md](FACTIONS.md#guards)) |
| `passive` | bool | `false` | never picks a fight or fights back, but its faction's enemies can attack it: escorted and defended creatures (not an `npc` or dummy; Stage 11; [QUESTS.md](QUESTS.md#escort-and-defend)) |
| `faction` | faction id | `""` | who it fights (Stage 11, [FACTIONS.md](FACTIONS.md)); none: players, unless `npc` |
| `binds` | bool | `false` | players bind their respawn point here (needs `npc`; [WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#bind-points)) |
| `org` | faction id | `""` | the organization an `npc` works for: it gives and takes the org's quests (Stage 11; [QUESTS.md](QUESTS.md#organizations)) |
| `artificer` | bool | `false` | Stage 11: an Artificer: the dialog offers Commission, rolled gear for a voucher (needs `npc`; [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#rolled-gear)) |
| `caravan` | bool | `false` | a Caravan Master: the dialog offers Travel (needs `npc`; `game.json` `travel.master` must name one; [WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#caravans)) |

**AI kinds:**

| `ai` | Behaviour |
|---|---|
| `melee` | runs in and swings |
| `ranged` | keeps about `preferred_range` away and backs off inside `flee_range` |
| `caster` | like ranged, casting its abilities |
| `support` | heals or buffs hurt allies (`below_health` checks the ally) |

Creatures that spawn from the same POI form one aggro group: pull one and its packmates come too.
Paths, leashing and threat are covered in [AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md).

**Spawn tables** (`{ "spawn_tables": [ ... ] }`). A stamp's `mob_spawn` marker names one by its
tag. The outpost and the wolf den use this one:

<!-- example: assets:/data/spawns/spawns.json#wolf -->
```json
{ "id": "wolf", "count": [2, 3], "spread": 3.0,
  "entries": [ { "creature": "wolf" } ] }
```

| Field | Type | Default | Notes |
|---|---|---|---|
| `id` | string, required | | the marker tag |
| `entries` | `[{creature, weight = 1}]`, required | | creatures must exist |
| `count` | n or `[min, max]`, 1..12 | 1 | creatures per marker |
| `spread` | m | 2 | around the marker |
| `respawn_seconds` | s | the creature's own | |

**How to test it:**
- **F3 → Dev commands → Spawn in front of you** lists every creature.
- **F3 → View → Creature nav paths** draws where creatures walk (the server needs `--debug-paths`,
  which `play_test.bat` sets).
- To fight a creature where it really spawns: `Client --no-connect --spawn-stamp wolf_den` logs
  the nearest den's position; then join a server run with `--allow-debug-spawn` using
  `--spawn x,z` about 20 m from it. (`--only-stamp` and `--spawn-stamp` are offline only, so they
  show the den without its wolves.)

**Common mistakes:**

| Mistake | Error or symptom |
|---|---|
| `windup` longer than `attack_interval` | `creature wolf: health > 0, level >= 1, windup >= 0.1 s and attack_interval >= windup required` |
| a loot table id that doesn't exist | `creature wolf: unknown loot table 'wolf_drop'` |
| a model file that isn't there | `creature wolf: model 'wolf' not found (assets:/models/wolf.bqmodel)` |
| a spawn entry naming a creature that doesn't exist | `spawn table wolf: unknown creature 'wolves'` |
| a stamp's `mob_spawn` tag with no spawn table | `stamp wolf_den: mob_spawn tag 'wolves' names no spawn table (assets:/data/spawns)` |
| a non-humanoid with the default `clips` | it slides around in its rest pose, because the humanoid clips don't bind |
| `size` much bigger than the model | players hit it where nothing is drawn |

### 5.3 Loot tables

`{ "loot_tables": [ ... ] }` in `assets/data/loot/`. Creatures use them through `loot`, chests
through the chest block's `loot.table`, and dungeons through `rewards`.

<!-- example: assets:/data/loot/creatures.json#wolf_drops -->
```json
{ "id": "wolf_drops", "rolls_min": 1, "rolls_max": 2, "gold": [1, 4],
  "entries": [
    { "item": "wolf_pelt", "min": 1, "max": 2, "weight": 6 },
    { "item": "raw_meat",  "min": 1, "max": 2, "weight": 4 },
    { "item": "hide",      "min": 1, "max": 1, "weight": 3 },
    { "item": "bone_dust", "min": 1, "max": 1, "weight": 1 }
  ] }
```

| Field | Type | Default | Notes |
|---|---|---|---|
| `id` | string, required | | |
| `rolls_min`, `rolls_max` | 0..16 | 1, `rolls_min` | how many entries are picked |
| `entries` | `[{item, variant, min = 1, max = min, weight = 1}]`, required | | picked by weight; `variant` (a material id) makes `item` a part of that material |
| `gold` | `[min, max]` | none | |

**Error:** `loot table wolf_drops: unknown item 'wolf_pelts'`.

### 5.4 Crafting recipes and stations

**There are five crafting actions.** Only refining is data: a recipe turns inputs into outputs.
The other four are fixed rules that work for every part, gear template and material in the data:

| Action | Station | Rule |
|---|---|---|
| Refine | the recipe's `station` (or none) | inputs → outputs |
| Craft part | `workbench` | part + material → `part:material`, costs `part.cost` × the material's item |
| Assemble | `workbench` | gear template + one part per required slot → a new gear piece |
| Upgrade | `forge` | +1 level (max 5), costs `2 + level` × the first part's material item |
| Affix | `runeforge` | consumes a rune; ≤ 2 affixes, no duplicates, respects the affix's `slots` |

A station must be within 4 blocks of the player. Any block can be a station: name it in a
recipe's `station` and both the server and the client's crafting screen treat it as one (a
campfire cooks, an alchemy table brews). Recipes are always known: there are no recipe
unlocks. The crafting screen (**C**) greys out what you can't make.

**Example:** two wolf pelts make one wolf leather at a workbench.

<!-- example: assets:/data/items/recipes.json#wolf_leather -->
```json
{ "id": "wolf_leather", "name": "Wolf Leather", "skill": "tailoring", "xp": 14, "station": "workbench",
  "inputs": [ { "item": "wolf_pelt", "count": 2 } ], "outputs": [ { "item": "wolf_leather", "count": 1 } ] }
```

| Field | Type | Default | Notes |
|---|---|---|---|
| `id` | string, required | | |
| `name` | string | id | |
| `station` | block name | `""` (by hand) | |
| `inputs`, `outputs` | `[{item, count = 1}]`, required | | items must exist (not parts or gear) |
| `skill` | skill id | `""` | the skill each craft trains ([SKILLS.md](SKILLS.md)); must exist in `skills.json` |
| `xp` | 0..100000 | 0 | skill XP per craft |
| `min_level` | 1..99 | 1 | the skill level it needs ([SKILLS.md](SKILLS.md#requirements)) |
| `basic` | bool | `true` | every character knows it; `false`: learned from a recipe scroll ([SKILLS.md](SKILLS.md#known-recipes)) |
| `add_ins`, `add_in_slots` | | none | optional extra items that make the first output a variant ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#add-ins)) |

**Errors:** `recipe 'wolf_leather': unknown input 'wolf_pelts'`, `unknown station block
'work_bench'`, `needs inputs and outputs`.

**Testing:** `play_test.bat` gives you the starter kit and puts stations at spawn. Open **C**, and
watch for `OnItemCrafted` in the server log if a script listens.

### 5.5 Items and gear

**How the sections fit together:**

```
item (a stack)  ──supplies──▶  material  ──makes──▶  part:material  ──fills a slot of──▶  gear
rune (an item)  ──applies──▶   affix (on gear)
prop (an item)  ──places──▶    block (a station, campfire, lantern)
```

**Example, the craftable chain:**
1. Wolves drop `wolf_pelt`.
2. The `wolf_leather` recipe (5.4) refines pelts into the `wolf_leather` item.
3. The `wolf_leather` material, category `hide`, makes any part that accepts hide.
4. The new `hide_wrap` part is a leather grip with its own model. The sword's `hilt` slot accepts
   it as well as the wooden `hilt`.

<!-- example: assets:/data/items/items.json#wolf_pelt -->
```json
{ "id": "wolf_pelt", "icon": "pawprint", "name": "Wolf Pelt", "category": "material", "tags": ["hide"], "color": "#7B7F86" }
```

<!-- example: assets:/data/items/items.json#wolf_leather -->
```json
{ "id": "wolf_leather", "icon": "hood", "name": "Wolf Leather", "category": "refined", "color": "#5E5A55" }
```

<!-- example: assets:/data/items/materials.json#wolf_leather -->
```json
{ "id": "wolf_leather", "name": "Wolf Leather", "category": "hide", "tier": 2, "multiplier": 1.2, "color": "#5E5A55", "item": "wolf_leather",
  "bonus": { "attack_speed": 0.05 } }
```

<!-- example: assets:/data/items/parts.json#hide_wrap -->
```json
{ "id": "hide_wrap", "model": "parts/hide_wrap", "icon": "plain-dagger", "name": "Hide Wrap", "categories": ["hide"], "cost": 2,
  "stats": { "attack_speed": 0.15 },
  "visuals": [ { "attach": "hand_r", "offset": [0, 0, 0], "size": [0.08, 0.24, 0.08] } ] }
```

Then add `"hide_wrap"` to the sword's `hilt` slot: `{ "name": "hilt", "accepts": ["hilt",
"hide_wrap"] }`. **Never remove a slot or rename one in a shipped gear template.** Saved gear
refers to its slots by name. Adding parts to `accepts` is safe.

**`items`** (stackable):

| Field | Type | Default | Notes |
|---|---|---|---|
| `id`, `name` | string | name = id | |
| `category` | `material`, `refined`, `rune`, `prop`, `misc`, `consumable` | `misc` | |
| `max_stack` | 1..999 | 64 | |
| `color` | colour | | the slot colour |
| `icon` | RPG Awesome name | `""` | without `ra-`; the list is `assets/ui/icons.json`; `test_ui` fails on a name the font lacks |
| `value` | gold | by category | vendors' price base |
| `tags` | words (lowercase, `_`) | | Stage 13: trade kinds a merchant's `prefers` can name (`herb`, `food`, `potion`, `metal`; [SOCIAL.md](SOCIAL.md#merchants)) |
| `affix` | affix id | | runes |
| `place_block` | block name | | props |
| `variants` | object | | consumables (Stage 10): what recipe add-ins make of it ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#add-ins)) |
| `teaches` | recipe id | | recipe scrolls (Stage 10): using it teaches that recipe, which must have `"basic": false` ([SKILLS.md](SKILLS.md#known-recipes)) |
| `consumable` | object | | consumables (required for them, refused for the rest); fields in [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#consumables) |

**`materials`**:

| Field | Type | Default | Notes |
|---|---|---|---|
| `id`, `name` | string | name = id | |
| `category` | `metal`, `wood`, `hide`, `cloth`, `gem`, `relic` | required | parts list the categories they accept |
| `tier` | 1..5 | 1 | |
| `multiplier` | > 0 | 1 | × part stats |
| `color` | colour | | parts made of it are drawn in it |
| `bonus` | stat map | | added per part |
| `item` | item id | `""` | the stack that supplies one unit |

**`parts`**:

| Field | Type | Default | Notes |
|---|---|---|---|
| `id`, `name` | string | name = id | |
| `categories` | material categories, ≥ 1 | required | |
| `cost` | ≥ 1 | 1 | material units |
| `stats` | stat map | | × material multiplier |
| `icon` | RPG Awesome name | | |
| `model` | model id | `""` | drawn on `socket` in the material's colour ([ART_GUIDE.md](ART_GUIDE.md#4-models)) |
| `socket` | socket name | the first `visuals` attach point, else `hand_r` | |
| `visuals` | `[{attach, size, offset, shade}]` | | fallback boxes when there's no model |

**`gear`**:

| Field | Type | Default | Notes |
|---|---|---|---|
| `id`, `name` | string | name = id | |
| `slot` | `weapon`, `offhand`, `helm`, `chest`, `legs`, `boots`, `ring`, `amulet` | required | |
| `parts` | `[{name, accepts: [part ids], optional = false}]`, ≥ 1 | required | |
| `stats` | stat map | | |
| `tool` | `pick`, `axe` | `""` | gathering tool kind |
| `weapon` | `melee`, `dagger`, `bow`, `staff`, `shield` | | abilities can require a kind; a dagger counts as `melee` too |
| `script` | path | | gear hooks ([4.4](#44-hook-modules)) |
| `icon` | RPG Awesome name | | |

**`affixes`**: `id`, `name`, `flat` and `percent` stat maps, `glow` colour (the wearer lights up
with `light_radius`), `script`, and `slots` (the gear slots it may go on). Pair each affix with a
rune item: `{"category": "rune", "affix": "<id>"}`, unless it is a set's.

**`sets`** (Stage 14; [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#gear-sets)): `id`, `name`,
`affix` (an affix with `slots`, in no other set and on no rune), `seal` (an item; the Artificer
takes it for a piece), `level` (default 20) and `bonuses`, an object keyed by pieces worn (1-9):
`{"2": {"flat": {...}, "percent": {...}, "script": "..."}}`.

**The stat formula:**

```
gear   = (gear.stats + Σ parts (part.stats × material.multiplier + material.bonus)) × (1 + 0.08 × upgrade)
         + Σ affix.flat
player = (game.json player_stats + class stats + Σ gear + Σ set.flat) × (1 + Σ affix.percent + Σ set.percent)
         then the modifyStats hooks of equipped gear and affixes, then of the set bonuses worn
```

**How to test it:**
- `play_test.bat gear` equips a full set.
- The inventory (**I**) shows base and final stats.
- The crafting screen's Assemble tab previews stats live.
- A part's model hot-reloads on everyone's gear.

**Common mistakes:**

| Mistake | Error or symptom |
|---|---|
| an item, part or gear id used twice | `part 'hide_wrap': duplicate id` |
| a gear slot accepting an unknown part | `gear 'sword' slot 'hilt': unknown part 'hidewrap'` |
| a material whose `item` doesn't exist | `material 'wolf_leather': unknown item 'wolf_leathr'` |
| a part with no categories | `part hide_wrap: needs at least one material category` |
| a part model that isn't there | `part hide_wrap: model 'parts/hide_wrap' not found (...)` |

### 5.6 Abilities and classes

**An ability** is data in `assets/data/abilities/*.json` with an optional script. The server
checks range, line of sight, resource, cooldown, the global cooldown, `weapon` and the script's
`canCast` before anything is spent. Creatures cast through the same pipeline.

```
raw       = power + coeff × (damage | spell_power | healing_power)
crit      = roll < crit_chance  ->  raw × 1.5
mitigated = raw × damage_done × (1 - resist / (resist + 50 + 10 × attacker level)) × damage_taken
            resist = armor (physical) or ward (magic); heals skip mitigation
blocked   = mitigated × (1 - block_power)   physical, defender blocking and facing the attacker
shields   = absorb statuses soak what's left before health
```

Example, the fighter's Charge: a dash that dazes what it hits, with a `canCast` script that
refuses when no enemy is near:

<!-- example: assets:/data/abilities/fighter.json#charge -->
```json
{ "id": "charge", "icon": "player-dodge", "name": "Charge", "kind": "dash", "resource": "stamina", "cost": 20, "cooldown": 14,
  "dash_distance": 8, "range": 10, "power": 6, "coeff": 0.5, "statuses": ["dazed"], "script": "assets:/scripts/abilities/charge.lua",
  "color": "#D07030", "description": "Rush forward and slam into the enemies you reach, dazing them." }
```

| Field | Type | Default | Notes |
|---|---|---|---|
| `id`, `name`, `description`, `icon` | string | | `icon` for the action bar |
| `kind` | `melee_arc`, `projectile`, `ground_aoe`, `self`, `targeted`, `dash`, `self_aoe` | required | |
| `targets` | `enemy`, `ally`, `self` | `self` for `self`, else `enemy` | |
| `resource` | `stamina`, `mana`, `none` | `none` | |
| `cost`, `cooldown` | ≥ 0 | 0 | |
| `global_cooldown` | bool | `true` | |
| `cast_time` | s | 0 | 0 = instant; the `cast` clip is fitted to it |
| `channel`, `tick_interval` | s | 0, 0.5 (≥ 0.2) | channelled hits |
| `range` | 0..60 m | 3 | |
| `arc` | degrees | 90 | `melee_arc` |
| `radius` | m | 0 | required for area kinds |
| `delay` | s | 0 | `ground_aoe` telegraph |
| `speed`, `gravity` | 5..120 m/s, m/s² | 30, 0 | `projectile` |
| `dash_distance` | 0..15 m | 0 | `dash` |
| `power`, `coeff` | number | 0 | the formula above |
| `damage_type` | `physical`, `magic` | `physical` | |
| `heals` | bool | `false` | |
| `threat` | number | 1 | aggro weight |
| `statuses`, `self_statuses` | status ids | | applied to targets / the caster |
| `weapon` | `melee`, `dagger`, `bow`, `staff`, `shield` | any | the equipped weapon kind it needs (`melee`: fists, a melee weapon or a dagger) |
| `script` | path | | ability hooks ([4.4](#44-hook-modules)) |
| `color` | colour | | |
| `anim` | clip name | `attack`, `shoot` or `cast` by kind | ([ART_GUIDE.md](ART_GUIDE.md#5-animations)) |
| `effect` | `recall` | | a built-in effect when the cast completes; `self` abilities only ([WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#recall)) |
| `breaks_on_damage` | bool | `false` | taking damage interrupts the cast (moving always does) |

**Errors:** `unknown kind`, `an area ability needs a radius`, `projectile speed must be 5..120
m/s`, `cost, cooldown and cast times must be >= 0 and range 0..60 m`, `unknown status`,
`effect must be "recall", on a self ability`.

**Classes** (`assets/data/classes/classes.json`) form a tree of three tiers (Stage 14). Tier 1
classes (Fighter, Mage, Healer) branch into tier 2 Paths, Houses, Guilds and Schools at
`spec_level`, and each of those into tier 3 specializations at `spec2_level`. A class grants
abilities at levels, and its stats add to the tiers above it. A character's saved `spec` is its
deepest choice; one that no longer descends from its class is cleared at login, and the
character chooses again.

**Shared kits** (`kits` in the same file, Stage 14): a kit has an `id`, `name`, `description`,
`stats`, `per_level` and `abilities`, like a class without a place in the tree. A tier 2 or 3
class naming it with `kit` adds the kit's stats and abilities to its own, so Rangers and Paladins
under different base classes share a core. Errors: `unknown kit`, `a tier 1 class has no kit`,
`a class has the same id`, a kit's `unknown ability`.

| Field | Type | Default | Notes |
|---|---|---|---|
| `progression.level_cap` | 2..100 | 20 | 30 in the shipped data |
| `progression.spec_level` | 2..cap | 10 | tier 2 unlocks here |
| `progression.spec2_level` | above `spec_level`, up to the cap | 20 | tier 3 unlocks here (checked only when there is a tier 3) |
| `progression.global_cooldown` | s | 1 | |
| `progression.xp_to_next` | `cap - 1` positive numbers | required with classes | XP to leave each level |
| `id`, `name`, `description` | string | | |
| `tier` | 1, 2, 3 | 1 | |
| `parent` | class id | | tier 2+: one tier lower |
| `unlock_level` | ≥ `spec_level` for tier 2, ≥ `spec2_level` for tier 3 | 1 | |
| `kit` | kit id | | tier 2+: a shared kit it adds |
| `progression.talent_from`, `talent_every`, `talent_row_points` | 1..cap, 1..10, 0..10 | 10, 1, 2 | talents ([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#talents)) |

**Talent trees** (`talent_trees` in any classes file; the shipped ones are in
`assets/data/classes/talents.json`): `{class, branches: [{id, name, exclusive, talents: [...]}]}`,
one tree per tier 2 class, 1-6 branches of 1-12 talents. A talent: `id` (unique, not an ability's
id), `name`, `description`, `row` 1..5, `ranks` 1..3, `stats` (per rank), `ability` with `cost`,
`cooldown` and `power` (per rank, -0.9..2; they need the ability), `grants` (an ability). Errors
name the tree or talent: `talent trees belong to tier 2 classes`, `one tree per class`,
`row must be 1..5`, `unknown ability`, `cost, cooldown and power need an ability`, and
`row 4 needs 6 points in branch b, but its rows below hold 5` (every row must be reachable: the
ranks of the rows below it add up to (row - 1) × `talent_row_points`).
| `resource` | `stamina`, `mana`, `none` | `stamina` | |
| `color` | colour | | |
| `stats`, `per_level` | stat maps | | stats at level 1, and added per level above 1 |
| `abilities` | `[{level = 1, ability}]` | | granted at that level |

**Testing:**
- Use the F3 Dev commands **+1 level**, **Level 10**, **Level 20** and **Level 30**.
- `play_test.bat`'s combat arena puts dummies near spawn. The sparring dummy hits back.

### 5.7 Other systems

**Statuses** (`assets/data/statuses`, `{ "statuses": [ ... ] }`), applied by abilities, scripts or
other statuses:

| Field | Default | Notes |
|---|---|---|
| `id`, `name`, `description` | | |
| `harmful` | `true` | purges and the UI use it |
| `duration` | 5 | 0..600 s |
| `flat`, `percent` | | stat maps while active (per stack); `damage_done` and `damage_taken` scale damage |
| `tick_interval`, `tick_power`, `tick_coeff`, `tick_type`, `tick_heals` | 0, 0, 0, `magic`, `false` | damage or healing over time; interval 0 or ≥ 0.25 s |
| `stacking`, `max_stacks` | `refresh`, 1 | `refresh`, `stack` or `per_caster`; 1..20 stacks |
| `stun`, `root`, `silence`, `taunt`, `invulnerable` | `false` | |
| `hidden` | `false` | Stage 14: stealth ([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#hidden)); `status X: hidden must not be harmful` |
| `absorb`, `absorb_coeff` | 0 | a shield, plus × the caster's spell or healing power |
| `reflect` | 0 | 0..2 of the direct damage taken, sent back |
| `color` | | |
| `script` | | a hook module: `onApply`, `onTick`, `onDamageDealt`, `onDamageTaken`, `onExpire` ([4.4](#44-hook-modules)) |

<!-- example: assets:/data/statuses/statuses.json#bleeding -->
```json
{ "id": "bleeding", "name": "Bleeding", "duration": 6, "tick_interval": 1, "tick_power": 3, "tick_coeff": 0.25, "tick_type": "physical",
  "stacking": "stack", "max_stacks": 3, "color": "#A01818", "description": "Losing health every second (stacks 3 times)." }
```

**The NPC market's basket** (`assets/data/market/npc_market.json`, Stage 13,
[SOCIAL.md](SOCIAL.md#the-npc-market)): `{ "basket": [{item, variant, lot = 1, daily_volume}] }`.
`item` a stack item, or a part with `variant` its material; it must have a value. `lot` 1..1000,
`daily_volume` 1..100000 and at least `lot`; no item twice. Terms: `game.json` `market.npc`.

**Vendors** (`assets/data/vendors`, `{ "vendors": [ ... ] }`):
- `id`, `name`.
- `creature`: an `npc` creature, required.
- `sells`: `[{item, variant, count = 1, price = 0, stock = -1, requires}]`, at most 48. `requires`
  (Stage 11): a standing tier with the vendor's faction needed to buy it
  ([FACTIONS.md](FACTIONS.md#what-reputation-unlocks)).
  Stage 16: `{gear, parts: {slot: "part:material"}, price, stock, requires}` instead sells a finished
  piece, by the rules of quest reward gear; price 0 is its value x `markup`.
- `faction` (Stage 11): whose standing sets its discount and locks; default its creature's.
- `buys`: item categories, from `material`, `refined`, `rune`, `prop`, `misc`, `part`, `gear`.
- `sell_rate` (0..1), `markup` (> 0), `restock_seconds`.
- `prefers` (Stage 13): trade kinds it pays `prefer_rate` (0..1, default `sell_rate`) for, even
  outside `buys`: a category, `weapon`, `armour`, `tool`, `jewellery`, a material category
  (`metal`, `wood`, `hide`, `cloth`, `gem`, `relic`), `affixed` (gear with affixes) or an item tag; at most 16
  ([SOCIAL.md](SOCIAL.md#merchants)).
- `resale` (Stage 13, the pawn shop): `{markup = 2, after = 3600, lasts = 86400, max = 24}`:
  what players sell it goes back on sale at value × `markup`, `after` seconds later, for `lasts`
  seconds, at most `max` (1-32) at once; `sells` plus `max` is at most 48.
- `bulk` (Stage 13, the wholesaler): `{sell_rate = the vendor's, per = 20, step = 0.1, most = 0.3}`:
  it pays `sell_rate` rising evenly to `bulk.sell_rate` (up to 1) for a full stack, and takes
  `step` (0-0.5) off for each `per` (1-1000) units bought at once past the first, at most `most`
  (0-0.9). `markup × (1 - most) × 0.5` must stay above every rate it pays.
- `standing_pays` (Stage 13, the Artificer): `true` adds the player's standing discount with its
  faction to every rate it pays. The faction must keep a standing, and its best rate plus the
  largest tier discount must be at most 1 and below `markup × (1 - that discount)`.
- `repairs`: `true` lets it repair gear (Stage 9).
- `bank`: `true` makes it a banker (Stage 9). Talking to it opens the player's bank, so it must
  sell and buy nothing.
- `broker`: `true` makes it a Broker (Stage 13). Talking to it opens the market
  ([SOCIAL.md](SOCIAL.md#the-market)), so it sells, buys and prefers nothing and isn't a banker.
- `bazaar`: `true` makes it a Bazaar Steward, and `stall`: `true` a stall merchant (Stage 13
  milestone 7; [SOCIAL.md](SOCIAL.md#bazaar-stalls)). Either sells, buys and prefers nothing and
  is nothing else. A stall merchant's `npc_anchor` is a stall: the merchant stands there only
  while the stall is rented.
- `consign`: `true` makes it a Consigner (Stage 13 milestone 9;
  [SOCIAL.md](SOCIAL.md#consignment)): it sells, buys and prefers nothing, and is nothing else.
  It sells for the town whose Bazaar it stands in.

To place a merchant, put an `npc_anchor` marker in a stamp with the vendor's id as its tag.
`--dev-vendors` puts every merchant at spawn. Prices and trading are covered in
[SOCIAL.md](SOCIAL.md).

**Dungeons** (`assets/data/dungeons/<id>.json`):

| Field | Notes |
|---|---|
| `id`, `name`, `level`, `max_players` | |
| `rooms` `{min, max}`, `treasure_rooms` | rooms in a layout, the entrance, boss and treasure included |
| `pool` | room stamp ids per role |
| `wall_block`, `chest_block`, `barrier_block` | the blocks used for walls, chests and the boss seal |
| `boss` | the creature whose death clears it |
| `rewards` | loot tables every player rolls when the boss dies |
| `script` | dungeon hooks ([4.4](#44-hook-modules)) |

- **Rooms** are stamps of type `dungeon_room` ([ART_GUIDE.md](ART_GUIDE.md#3-poi-stamps)). Entrance rooms define a `dungeon_exit` zone; boss rooms can define a `dungeon_exit` zone tagged `"cleared"`.
- **The entrance** is an overworld stamp with a `dungeon_entry` zone tagged with the dungeon id.
- **Testing:** `--dungeon-portal crypt` puts a stone waiting room near spawn. The client's `--dungeon <room>`
  walks a layout offline.
- **Layouts and encounters:** [DUNGEONS.md](DUNGEONS.md).

**Towns** (`assets/data/towns/types/<id>.town.json`, `assets/data/towns/scripts/*.lua`): a town
type names its biomes, radius, walls and required districts, and a Lua layout script that places
`town_part` stamps around roads and plazas. The script runs sandboxed and seeded, so client and
server build the same town. Parts are stamps of type `town_part` with a `district`. Use the
Editor's Town tab to edit types and see layouts; `--spawn-town <type>` starts beside one. See
[TOWNS.md](TOWNS.md).

**Water** is a block with `"render": "liquid"` (5.1). Lakes and streams come from the
`water` settings in `world.json` and the biomes' `lake_weight` and `stream_weight` (8.2). In
stamps, water is placed like any block; keep it walled in, or the Problems panel warns that it
will spill. Flow, swimming and breath are in [WATER.md](WATER.md).

**Character looks** (`assets/data/appearance/layers.json`): body types, layered face textures,
and 3D modular hair/outfits for players, NPCs, and mobs. The file is optional; with none, models
keep their own textures.
- `target_faces` names the model faces that 2D layers paint on: an id (`head_front`), the model
  `node` and its `face` (0–5: +X −X +Y −Y +Z −Z).
- `species.<id>` (e.g. `humanoid`, `ork`, `skeleton`) has:
  - `body_types`: array of `{id, name, model, fit, tags}` defining any number of base body models
    for that species, an ordered `fit` fallback list for wearable/equipment model lookup, and
    arbitrary `tags` (e.g. `["facial_hair"]`) for compatibility rules;
  - colour palettes (`skin_palette`, `hair_palette`, `eye_palette`, `accent_palette`,
    `primary_palette`, `secondary_palette`, `#RRGGBB`);
  - face/head part lists (`base_skin`, `complexion`, `marking`, `eyes`, `brows`, `mouth`,
    `facial_hair`, `hair`, `accessory`) and 3D modular outfit lists (`headgear`, `top`, `hands`,
    `waist`, `legs`, `feet`, `back`, `main_hand`, `off_hand`).
- A part is `{id, name, tint, faces, model, models, socket, ...}`. `tint` is `skin`, `hair`,
  `eye`, `accent`, `primary`, `secondary` or none. `faces` maps a target face to a texture under
  `assets/textures/models/` without `.png` (`layers/hair/bangs_front`), or to
  `{base, tintable, tint}` when part keeps its own colour and part takes the tint.
- For 3D wearables (and crafted parts in `parts.json`), `models` is an optional map of
  body-type/fit-key overrides resolved in order: `<species>:<body_type>` → `<body_type>` →
  `bodyType.fit[]` → `bodyType.tags[]` → default `model`. Parts may also set `body_types`
  (allowlist), `requires_tags`, or `exclude_tags` to restrict compatibility.
- Layers are composited bottom to top in the list order above (the look has two accessory
  slots); tinted textures take the chosen colour. A part or face may set `blend` (`multiply`,
  `additive`; default drawn over). The server checks a look against this file before it keeps
  it. In Dev the client reloads the file when it changes. See
  [ART_GUIDE.md](ART_GUIDE.md#mobs-with-multiple-body-types--modular-equipment) for the full
  authoring workflow.

**Skills** (`assets/data/skills/skills.json`, Stage 10): the gathering and crafting skills, the
XP curve (levels 1-50), which skill a part's material category trains, and what upgrades and runes
give. Gather nodes and recipes name their own `skill` and `xp`. The full reference is
[SKILLS.md](SKILLS.md).

**Fishing** (`assets/data/fishing/*.json`, Stage 15): the timings of a cast, a bite and the reel,
and the catch tables by biome and water depth. See [SKILLS.md](SKILLS.md#fishing).

**Achievements** (`assets/data/achievements/*.json`, Stage 15): categories and achievements, each
counting kills, dungeons, quests, catches, gathering or crafting, or watching a level, skill or
travel stat; some give a title. See [ACHIEVEMENTS.md](ACHIEVEMENTS.md).

**Factions** (`assets/data/factions/factions.json`, Stage 11): each faction's attitude to players
and the factions it fights; creatures name theirs. The full reference is
[FACTIONS.md](FACTIONS.md).

**Hints** (`assets/data/hints/*.json`, `{ "hints": [ ... ] }`, Stage 17): short tips for new players, each
tied to a quest or to something that happens ([HINTS.md](HINTS.md)).

**Dialogue** (`assets/data/dialogue/*.json`, `{ "dialogues": [ ... ] }`, Stage 11): what npcs say
and the player's answers, with conditions and actions. The full reference is
[DIALOGUE.md](DIALOGUE.md). **Rumors** (`assets/data/rumors/*.json`): lines overheard in town,
with leads to quests ([DIALOGUE.md](DIALOGUE.md#rumors)).

**Quests** (`assets/data/quests/*.json`, `{ "quests": [ ... ] }`): each quest is attached to an
NPC, a mob, a block or an item, which offers it. The full reference is
[QUESTS.md](QUESTS.md).

| Field | Default | Notes |
|---|---|---|
| `id`, `name` | | |
| `giver` | | exactly one of `{"npc": id}` (talk to it), `{"creature": id}` (offered when you kill it), `{"block": id}` (use it with E), `{"item": id}` (read it from the bag) |
| `turn_in` | none | `{"npc": id}` or `{"block": id}`; none = completes as soon as the objectives are met |
| `text`, `progress_text`, `complete_text` | | what the giver says on offering, before it's done, and on handing in |
| `objectives` | | each one of `kill` (creature), `gather` (item), `craft` (item, part or gear), `collect` (item, taken at hand-in), `talk` (npc), `use` (block), `visit` (a POI or town part stamp, or a town type; a count up to 50 needs that many different places), `script` (any key; a script calls `bq.quests.advance`); `count` 1..999; optional `text`; `party` (party members within 40 m share it; default on for kill, visit, talk and use) |
| `rewards` | | `xp`, `gold`, `reputation` (`{faction: standing}`, Stage 11; [FACTIONS.md](FACTIONS.md#reputation)), `items` (`[{item, variant, count}]`), `gear` (`[{gear, parts: {slot: "part:material"}, affixes, upgrade}]`: finished pieces, checked like a workbench build; [QUESTS.md](QUESTS.md#gear-rewards)) |
| `level` | 1 | lowest level it's offered at |
| `requires` | | quests that must be done first |
| `repeatable` | `false` | |
| `requires_standing` | | `{"faction": id, "tier": id}`: offered only at that standing tier or above (Stage 11; [FACTIONS.md](FACTIONS.md#what-reputation-unlocks)) |

<!-- example: assets:/data/quests/starter.json#wolves_at_the_gate -->
```json
{ "id": "wolves_at_the_gate", "name": "Wolves at the Gate",
  "giver": { "npc": "town_guard" },
  "turn_in": { "npc": "town_guard" },
  "text": "Wolves have been taking the farmers' sheep. Thin the pack out in the wilds, and bring me a couple of pelts so the council believes me.",
  "progress_text": "Still hearing them howl at night. Back out there with you.",
  "complete_text": "Good work. The farmers will sleep easier, and so will I.",
  "objectives": [
    { "kill": "wolf", "count": 4 },
    { "collect": "wolf_pelt", "count": 2 }
  ],
  "rewards": { "reputation": { "townsfolk": 150 }, "xp": 150, "gold": 25, "items": [ { "item": "leather", "count": 2 } ] } }
```

**UI screens** (`assets/ui/screens/*.json`, `assets/ui/theme.json`) are JSON layouts that C++
binds to game state. They hot-reload in Dev. See [GAME_UI.md](GAME_UI.md).

**Trigger zones** (`zones[]` in a `.stamp.json`, `"type": "trigger"`): 3D voxel volumes attached to
any stamp (overworld POIs, town parts, or dungeon rooms) that notify server Lua scripts when a
living player or mob enters or leaves. Every `trigger` zone requires a non-empty `tag` (its hook
identifier); both `parseStampMeta` and the Editor's validation reject empty tags.

- Registered per realm automatically when an overworld POI/town part activates (`activatePoiSpawners`)
  or a dungeon instance is populated (`populateInstance`). Zones rotate and translate with the stamp.
- Checked each server tick against living `Combatant` entities in the same realm:
  - Entering fires `OnTriggerEnter` once per visit (staying inside does not repeat it).
  - Leaving, dying, despawning, or changing realms fires `OnTriggerExit` once (using the entity's last
    recorded position inside the zone if it is no longer present).
  - Realms with no trigger zones skip the check entirely.
- Payload fields: `tag` (string), `entity` (entity id), `kind` (`"player"` or `"mob"`), `stamp`
  (stamp id), `x`, `y`, `z` (world position), and `instance` (realm id: `0` = overworld, `> 0` =
  dungeon instance).

```lua
-- assets/scripts/ambush_gate.lua: hook a stamp trigger zone named "ambush_gate"
bq.events.on("OnTriggerEnter", function(e)
  if e.tag ~= "ambush_gate" then return end
  if e.kind == "player" then
    bq.message(e.entity, "You step across the threshold of " .. e.stamp .. ".")
  elseif e.kind == "mob" then
    -- e.entity is a mob; handle creature entry differently if needed
  end
end)

bq.events.on("OnTriggerExit", function(e)
  if e.tag ~= "ambush_gate" then return end
  if e.kind == "player" then
    bq.message(e.entity, "You leave the ambush gate.")
  end
end)
```

For placing `trigger` zones in the Stamp Builder, see [ART_GUIDE.md](ART_GUIDE.md#zones). For the
JSON format, see [STAMPS.md](STAMPS.md#zones).

**Not built yet: world events.** Nothing fires timed world events today. A design would emit a new
event from the server tick through the event bus (`OnPOIDiscovered` is reserved for that kind of
hook), and use `bq.spawnCreature` and `bq.say` from a handler. See [6](#6-engine-extension-points).

## 6. Engine extension points

When data and Lua aren't enough, these are the places to change C++. Every change needs a test in
`src/tests` (doctest). The loopback tests run a real server and bots in one process.

| To add | Change | Also |
|---|---|---|
| a data field | the loader (`items/ItemData.cpp`, `combat/CombatData.cpp`, `schema/Definitions.cpp`), its validation, and the `*Def` struct | the field table in this guide; a shipped-data test |
| a Lua function | `bq.set_function` in `sim/GameServer{Items,Abilities,Dungeons,Quests}.cpp` | the table in [4.2](#42-server-functions-bq); `test_guides` checks it's listed |
| an event | `sim/EventBus.h` (`GameEvent`) and its name in `EventBus.cpp`; emit it where it happens | the table in [4.3](#43-events-bqeventson); `test_guides` checks it's listed |
| a hook | `callHook` / `creatureHook` at the call site | the table in [4.4](#44-hook-modules) |
| a network message | `net/GameMessages.h`, then bump `kProtocolVersion` in `net/Protocol.h` | [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md) |
| a saved field | `persist/CharacterStore.cpp`, plus a migration in `migrate()` (it raises the database `user_version`) | [PERSISTENCE.md](PERSISTENCE.md) |
| a clip role | `model/AvatarAnim.cpp` (`ClipRole`, `chooseBase`) | the clip table in [ART_GUIDE.md](ART_GUIDE.md#5-animations); `test_guides` checks it's listed |
| a stamp marker type | `schema/Stamp.cpp` (`StampMarkerType`) and the server code that acts on it | the marker table in [ART_GUIDE.md](ART_GUIDE.md#3-poi-stamps); `test_guides` checks it's listed |

Build with `scripts\build.ps1`. Warnings are errors. `python scripts/format.py` formats C++.

**The guides are tested.** `src/tests/test_guides.cpp` fails when the guides and the game drift
apart: every block marked `<!-- example: assets:/PATH#ID -->` must equal the shipped entry (JSON
by id, Lua by its whole text), the `bq.*` and event tables must list exactly what the server has,
and the marker, clip and socket lists must match the code. When it fails, fix whichever side is
wrong. Mark a new example the same way when it is copied from a shipped file.

## 7. Troubleshooting

| Symptom | Cause and fix |
|---|---|
| The server or client exits at start with `<file>: ...` | bad data: the message names the definition and the rule. Run `scripts\run_tests.ps1` to see it quickly |
| "Content mismatch" when connecting | the client's `assets/data` or `assets/stamps` differ from the server's. Restart both after data changes; pull the same assets commit |
| A script error in the server log (`[script] file:line: ...`) | the call was skipped and the game carried on. Fix the file; it reloads |
| "instruction limit" in the log | a loop that doesn't end. The call was stopped |
| A creature or gear part draws as a box | it has no `model`, or the client was started with `--box-avatars` |
| A creature stands in its rest pose while moving | its `clips` folders don't have clips for its nodes (5.2) |
| A face shows a magenta/black checker | its texture id doesn't exist (the client log warns) |
| `scripts\cook.ps1` fails | it checks the same data plus every model and clip: the message names the file |
| Changes don't appear | data and stamps need a restart; scripts, textures, models, clips and UI reload in Dev builds only |

## 8. Appendix: game.json and worldgen

### 8.1 game.json

| Field | Default | Notes |
|---|---|---|
| `name` | `BlockQuest` | |
| `protocol_version` | 1 | |
| `default_port` | 27015 | |
| `max_players` | 128 | |
| `tick_rate` | 20 | Hz |
| `world_seed` | 0 | |
| `player_model` | `humanoid` | `assets:/models/<id>.bqmodel` |
| `breath_seconds` | 10 | 1–255: air under water before drowning starts ([WATER.md](WATER.md#breath-and-drowning)) |
| `start` | | `place` `origin` (or `town`: new characters start in the inn of the nearest walled town; the shipped file says `town`), `reach` 8192 (0–32768 m from the origin) ([TOWNS.md](TOWNS.md#where-new-characters-start)) |
| `stamina` | | `sprint_per_second` 6, `climb_per_second` 12, `hang_per_second` 6 (0–1000), `recover_fraction` 0.2 (0–1) ([CLIMBING.md](CLIMBING.md#stamina-costs)) |
| `wandering_mobs` | | `per_player` 6, `spawn_min` 28, `spawn_max` 64, `despawn` 112, `interval` 6, `town_margin` 48, `roam` 12, `cave_depth` 8 ([AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md#wandering-mobs)) |
| `day` | | `minutes` 24 (real minutes per game day, 1–1440), `start_hour` 8 (0–24, the hour a fresh server starts at) ([TOWNS.md](TOWNS.md#day-and-night)) |
| `bank` | | `tab_prices` [500, 2500]: gold for the 3rd and 4th bank tab (at most two prices; every character starts with two tabs) ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#bank)) |
| `gathering` | | `shared_seconds` 60 (0..3600): how long a gather node stays after its first harvest, for everyone to harvest once ([SKILLS.md](SKILLS.md#shared-nodes)) |
| `shifts` | | `day_start` 6, `night_start` 18, `tavern_until` 22 (hours 0–24), `handover_limit_seconds` 90 (5–600): day and night staff at service posts, townsfolk routines ([TOWNS.md](TOWNS.md#shifts-and-routines)) |
| `rumors` | | `cooldown_seconds` 180 (0–3600), `range` 8 (1–32 m): how often and how near a player overhears a rumor ([DIALOGUE.md](DIALOGUE.md#rumors)) |
| `priests` | | `cooldown_seconds` 60 (0–3600): how often a priest heals each player ([FACTIONS.md](FACTIONS.md#priests)) |
| `artificer` | | `voucher` `artificer_voucher`: the item an Artificer takes for one piece of rolled gear ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#rolled-gear)) |
| `market` | | Stage 13: `fee_per_day` 0.01 (0–0.2 of the price a day), `fee_min` 1 (0–1000 gold), `cut` 0.05 (0–0.5), `days` [1, 3, 7] (1–8 durations, 1–30 days each), `default_days` 3 (one of `days`), `max_listings` 20 (1–200 per character), `max_price` 10000000 (1–1000000000 gold); milestone 7, Bazaar stalls: `stall_rent` 40 (0–100000 gold a day), `stall_max_days` 7 (1–30 days paid ahead), `stall_slots` 12 (1–24 goods), `stall_cut` 0.02 (0–0.5); milestone 9, consignment: `consign_cut` 0.15 (0–0.5), `consign_days` 7 (1–30), `consign_max` 10 (1–50 things per character per town); milestone 13, limits ([SOCIAL.md](SOCIAL.md#market-limits)): `search_burst` 5 (1–100) and `search_every` 1 (0–60 s), `list_burst` 10 (1–200) and `list_every` 2 (0–600 s); milestone 10, `npc` (the NPC market, [SOCIAL.md](SOCIAL.md#the-npc-market)): `enabled` true, `interval` 600 (10–86400 s), `daily_gold` 5000 (0–10000000), `list_days` 3 (1–30), `max_lots` 3 (1–20), `seller` "Merchant Guild" (1–32 letters), `sell_min` 0.9 and `sell_max` 1.3 (0.1–10, in order), `buy_max` 0.8 (0 to below `sell_min`), `ref_start` 1.5, `ref_min` 0.5, `ref_max` 3 (0.1–100, min ≤ start ≤ max), `ref_sales` 20 (1–100) ([SOCIAL.md](SOCIAL.md#the-market)) |
| `classes` | | Stage 14: `respec_talents` 5, `respec_spec` 20, `respec_all` 40 (gold × level, 0–100000) and `respec_window` 86400 (0–2592000 s; each reset in it doubles the next) at a Guildmaster ([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#talents)) |
| `companies` | | `charter_cost` 100 (0–1000000 gold), `max_members` 100 (2–500), `hall_down` 500 and `hall_rent` 100 (0–1000000 gold), `rent_days` 7 (1–90; [SOCIAL.md](SOCIAL.md#company-halls)), `vault_tabs` 2 (1–4; [SOCIAL.md](SOCIAL.md#the-company-vault)), `ranks`: what `officer`, `member` and `initiate` may do (`invite`, `kick`, `promote`, `motd`, `notes`, `hall`, `withdraw_gold`, `withdraw_items`; -1 = no limit); the leader may do everything ([SOCIAL.md](SOCIAL.md#ranks-and-permissions)) |
| `bounties` | | `rotation_minutes` 24 (1–10080; real minutes per rotation, one game day), `min` 3, `max` 5 (1–12): how many contracts each bounty board posts each rotation ([QUESTS.md](QUESTS.md#bounty-contracts)) |
| `travel` | | `master` `caravan_master` (the npc creature with `caravan` put at every town's arrival point), `base_fee` 5, `fee_per_100m` 1 (per started 100 m), `max_fee` 250 (≥ `base_fee`; each at most 1000000) ([WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#caravans)) |
| `durability` | | `enabled` true, `death_loss` 10 (0–100, taken from each equipped piece per death), `repair_rate` 0.25 (0–10) ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#durability)) |
| `player_stats` | below | base stats before gear and class |
| `network` | | `aoi_radius`, `snapshot_budget_bytes`, `stream_radius_max`, `sim_radius`, `stream_budget_bytes`, `audit_interval_seconds`, `spawn_radius` |
| `load_test` | | `tick_avg_ms`, `tick_p99_ms`, `tick_max_ms` (the slowest tick of a run, joining included), `down_kbps`, `up_kbps`, `client_frame_p99_ms` |

**Stat names** (base values): `move_speed` 1, `jump_power` 1, `gather_speed` 1, `light_radius` 0,
`max_health` 100, `damage` 1, `armor` 0, `attack_speed` 1, `max_stamina` 100, `max_mana` 100,
`stamina_regen` 12, `mana_regen` 3, `spell_power` 0, `healing_power` 0, `crit_chance` 0.05,
`block_power` 0.4, `ward` 0, `sprint_cost` 1, `climb_cost` 1, `dot_resist` 0 (Stage 14; it counts up to
0.6, [COMBAT.md](COMBAT.md#damage-over-time)). Statuses also use `damage_done` and
`damage_taken` (fractions: 0.2 = 20 % more). Final values are clamped: `move_speed` 0.2–3,
`jump_power` 0.5–2, `gather_speed` 0.1–10, `sprint_cost` and `climb_cost` 0.1–3.

### 8.2 Worldgen

- **`data/worldgen/world.json`:** `sea_level`, `climate_scale`, `biome_blend`, `biome_buffer`, `roll_scale`,
  `detail_scale`, `ridge_scale`, `partial_max_slope`, `ramp_max_slope`, `stone`,
  `poi_region_size`, `poi_density`, `caves {enabled, scale, threshold, min_depth, floor_y, region, edge_taper, min_volume,
  entrance_max_depth, max_entrances, min_height, spawn_clearance}`, and
  `water {enabled, block, lake_bed, stream_bed, lake_region, lake_chance, lake_radius, lake_depth,
  lake_max_relief, rim_width, stream_region, stream_chance, spring_min_height, stream_max_length,
  stream_width, bank_width}` ([WATER.md](WATER.md#world-generation)), and
  `roads {enabled, block, biome_blocks, half_width, band, max_grade, town_links, town_reach, poi_types,
  poi_reach, bridge_min_width, max_bridge, clearance, deck, rail, pier}` ([WORLDGEN.md](WORLDGEN.md#roads)).
- **`data/worldgen/biomes.json`**, per biome: `name`, `climate`, `base_height`, `roll_amp`,
  `detail_amp`, `ridge_amp`, `surface`, `subsurface`, `subsurface_depth`, `tree_density`,
  `tree_log`, `tree_leaves`, `lake_weight`, `stream_weight`, `neighbors`, `stream_width`,
  `stream_depth`, `stream_max_length`, `foliage_density`, `resource_density`, `feature_density`,
  `stamp_density`, `stamp_weights` ([WORLDGEN.md](WORLDGEN.md#biome-rules)). The biome names are
  what stamps' `placement.biomes` use.
- **`data/worldgen/features.json`:** `loot_chest_block`, and per feature `name`, `block`,
  `placement` (`ground`, ...), `on`, `biomes`, `density`, `depth`.

More detail is in [WORLDGEN.md](WORLDGEN.md). `scripts\world_preview.ps1` draws a map of where
biomes and POIs land.
