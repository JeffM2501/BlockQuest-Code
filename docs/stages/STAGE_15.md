# Stage 15: Content

**Definition of Done:** there is something to do between level 10 and 30, alone and together.
- **Dungeons:** four, from level 6 to 24, each with a boss. A **Heroic** mode scales them for
  groups at level 30.
- **Overworld:** named **rare creatures** wander the biomes. **World bosses** rise on a
  schedule, are announced to the server, scale for up to 20 players and reward everyone who
  fought.
- **Groups:** a party can choose **group loot**: a designated looter fills a loot box, members
  vote, and the server rolls among the voters. A **raid** of up to 20 joins parties for bosses.
  **Ready checks** and **target markers** help them work together.
- **Travel and pastimes:** a **mount** bought at a town's stables carries you faster. **Fishing**
  feeds cooking and has its own skill.
- **Achievements** record kills, finds and firsts, with titles to wear.

Everything survives a server restart.

> **Done** (2026-12-21). The plan was approved on 2026-12-20, with the proposed defaults and the
> open questions' proposed answers. Play test: [STAGE_15_PLAYTEST.md](STAGE_15_PLAYTEST.md).

Source: `working _docs/mmorpg-features-plan.md` (in the workspace, outside this repo):
- **§5.1** PvE endgame, world bosses and group loot.
- **§5.2** Mounts, boats and fishing.
- Stage 14 left content to this stage. Online Readiness is **Stage 16**.

## What's there now

- **Dungeons** ([DUNGEONS.md](../DUNGEONS.md)): one, **the Sunken Crypt** (level 6, up to 5
  players), assembled from room stamps per run, with the Bone Warden boss. Entrances are
  overworld stamps (`crypt_entrance`) with a `dungeon_entry` marker; `--dungeon-portal crypt` puts
  one at spawn for tests.
- **Bosses:** the Bone Warden (a scripted encounter) and the Barrow King (level 20). He is a
  biome quest chain's foe, not respawning, and drops the set seals.
- **Creatures to 30:** Stage 14 added nine level 21-30 wanderers far out and deep down.
  Nothing has a long-respawn "rare" role.
- **Loot:** lootable corpses and chests with a loot window (protocol v22, another agent's
  work). The killer's party may loot a corpse, first come first served.
- **Parties:** up to 5 (`kMaxPartySize`). No raids, ready checks or markers.
- **Horses:** a `horse` model and a town horse creature (`npc`, it wanders by stables). No
  mounts.
- **Water:** flowing water, swimming and breath ([WATER.md](../WATER.md)). Nothing to catch.
- **Skills:** mining, woodcutting, foraging, smithing, carpentry, tailoring, enchanting, cooking
  and alchemy ([SKILLS.md](../SKILLS.md)).
- **Saves:** schema v17, protocol v22.

## Proposed defaults (change in the data files)

**Dungeons** (`assets/data/dungeons/`):

| Dungeon | Level | Where its entrances are | Boss |
|---|---|---|---|
| The Sunken Crypt | 6 | everywhere (today's) | the Bone Warden |
| Bandit Stronghold | 12 | grassland and forest | the Bandit Lord (calls guards, throws bombs) |
| Frozen Barrow | 18 | snow and mountains | the Frost Wight (freezes the floor, adds that shatter) |
| Dwarven Depths | 24 | mountains and hills (a mine head; milestone 1) | the Forge Golem (a molten floor, phases at 66 and 33%) |

- **Built like the Crypt:** a dungeon is a room pool, a layout and a boss script. Each needs its
  room stamps: an entrance, 3 corridors, 3 combat rooms, a treasure room and a boss arena.
- **Heroic:** any dungeon at 30, chosen in the waiting room by a party whose members are all 30.
  Creatures are raised to level 30 and get +50% health. The boss adds one mechanic (the boss
  script's `heroic` flag). Rewards drop at 30: seals, gravesteel, and one item made only in
  Heroic per boss.
- **Lockout:** none for normal runs. Heroic rewards are once a day per character per dungeon,
  saved.

**Rare creatures:**
- **What they are:** a creature with `rare: true`, a place list (biomes, distance, depth) and a
  respawn of 1-3 hours (`respawn_min`, `respawn_max`). At most one of each is alive.
- **How they show:** a gold name and a "rare" marker on the minimap when seen.
- **Loot:** its own table with one unique item (a weapon or trinket with a fixed affix) at 1 in 5.
- **Eight to start**, two per band (8-12, 13-18, 19-24, 25-30), reusing models.

**World bosses:**
- **Two:** the **Elder Dragon** (mountains) and the **Ancient Golem** (desert). They need new
  models from the art agent; until then, scaled stand-ins.
- **When:** each rises every 4-6 hours (`schedule` in `world_bosses.json`) at one of its places.
  The server announces it 5 minutes before and when it rises, with where.
- **Scaling:** its health scales with the players who hit it in its first minute, 1 to 20.
  `health × (0.4 + 0.6 × fighters / 10)`, capped at 20 fighters.
- **Credit:** everyone who dealt damage, healed a fighter or took a hit from it, and is within
  60 m when it dies. Each gets their own loot roll, by mail if their bag is full, and the kill
  counts for achievements.
- **Leash:** it won't leave its arena. If everyone leaves for 2 minutes, it heals and the timer
  starts again.

**Groups:**
- **Loot modes** (the party leader picks; the party window shows it):
  - **Free for all:** today's corpse looting.
  - **Personal:** each member gets their own roll on every kill they took part in, shown only to
    them.
  - **Group** (the default for new parties): only the designated looter (the leader, or a member
    they choose) loots. Items of `uncommon` or better go to the **group loot box**. Gold is split
    evenly at once.
- **The group loot box:** a window that opens for every member in range (60 m) with the items.
  - Each member votes **Need**, **Greed** or **Pass** on each, within 60 s.
  - When all have voted or the time is up, the server rolls 1-100 among Need voters, else among
    Greed voters. The winner gets it, or by mail if their bag is full.
  - Rolls are posted to party chat. Opening it, voting and rolling **don't make you stand up**
    (sitting, resting and meditating continue).
- **Raids:** a leader turns their party into a raid of up to 4 parties (20 players). Each party
  keeps its own members, chat and markers. Raid chat and the raid window show everyone. World
  bosses count a raid as one group for credit and loot mode.
- **Ready check:** the leader starts one; each member answers Ready or Not within 30 s, and the
  answers show in the party window.
- **Target markers:** the leader or an assistant puts one of six markers (skull, cross, star,
  moon, square, diamond) over a creature, seen by the party or raid.

**Mounts:**
- **Owning:** a mount is an item (a "Bridle": `mount` category) used from the bag or the bar.
- **Summoning:** 2 s, out of combat. Mounted, you move at +60% (a Riding Horse) or +100% (a
  Warhorse). You can't attack, cast, gather or climb. Being hit, attacking, swimming or entering
  a dungeon dismounts you.
- **Drawing:** the rider sits on a horse model, with a new riding clip from the art agent.
  Other players see you mounted.
- **Where from:**
  - **Stables** in towns (a new town part with a Stablemaster): a Riding Horse for 800 gold, a
    Warhorse at level 20 for 4 000 (a gold sink, `mounts` in `/economy`).
  - A rare drop: one dungeon boss's Heroic.
  - A Friendly-standing reward from one faction.
- **Boats:** not in this stage (see open questions).

**Fishing:**
- **A new skill:** `fishing`, 1-100 like the others.
- **The rod:** a new gear template, `fishing_rod`, crafted at the workbench, held as a weapon.
- **Casting:** cast at water within 12 m. After 4-15 s a bite: press the use key within 1 s to
  hook it. Then a short reel: hold to pull and release when the line strains, 3-8 s.
- **Fish:** each biome's water and depth has a table (`assets/data/fishing/*.json`): fish by
  skill level, plus junk and rare finds (a bottle with a rumour, a seal at 25+). Fish are
  ingredients for new cooking recipes that give buffs.
- **XP:** fishing skill XP per catch; nothing for adventure levels.

**Achievements:**
- **Data:** `assets/data/achievements.json`: id, name, text, category, points, an optional
  title, and a counter (an event and a target).
- **Kinds:**
  - Kill a boss or a rare.
  - Complete a dungeon (normal and Heroic).
  - Discover N places or every town.
  - Finish N quests.
  - Reach a skill level.
  - Catch N fish or a rare fish.
  - Reach level 30.
  - A world boss kill.
- **Rewards:** points and titles. A title shows under your name, chosen in the Character window.
- **About 60 to start.**
- **The window:** a new Achievements tab with categories, progress bars and completed dates.
  The server announces an achievement to your party.

**Versions:**
- **Protocol v23:** Heroic (milestone 4). **v24:** loot modes and the box (milestone 6). **v25:**
  raids, ready checks and markers (milestone 7). **v26:** mounts (milestone 9). **v27:** fishing
  (milestone 10). **v28:** achievements and titles (milestone 11). Later milestones take the next
  versions.
- **Schema:**
  - **v18:** `heroic_lockouts` (character, dungeon, day). Milestone 4 came first, so it took v18.
  - **v19:** the Master Server's player accounts (another agent's work), so achievements took
    **v20:** `character_achievements` (id, progress, completed at) and `characters.title`.
  - Rare and world boss timers are in memory: a restart rolls them again.

## Milestones

| # | Milestone | Status |
|---|---|---|
| 1 | Dungeons in the world: the checks that tie a dungeon to its boss, creatures' levels, rewards and entrances; its level on the world map and in the countdown; waiting rooms for every dungeon in play tests; tests that every dungeon assembles and can be cleared | done |
| 2 | Bandit Stronghold (12): rooms, creatures, the Bandit Lord's script, rewards | done |
| 3 | Frozen Barrow (18) and Dwarven Depths (24): rooms, creatures, the Frost Wight and Forge Golem, rewards | done |
| 4 | Heroic mode: the waiting room's choice, scaling, the bosses' extra mechanic, Heroic rewards and daily lockouts (schema v18, protocol v23) | done |
| 5 | Rare creatures: the `rare` role, timers, places and the minimap marker; eight rares and their unique items | done |
| 6 | Group loot: loot modes, the designated looter, the group loot box with Need, Greed and Pass, rolls, mail when full, not standing up (protocol v24) | done |
| 7 | Raids, ready checks and target markers: the raid window and chat, up to 20 | done |
| 8 | World bosses: schedules, announcements, scaling, credit and loot; the Elder Dragon and Ancient Golem with stand-in models | done |
| 9 | Mounts: the Bridle items, summoning, speed, dismount rules, drawing the rider; stables and the Stablemaster in towns | done |
| 10 | Fishing: the skill, the rod, casting, the bite and reel, fish tables per biome, new cooking recipes | done |
| 11 | Achievements and titles: data, counters on the server's events, the window, announcements (schema v20) | done |
| 12 | Lua and the Editor: boss and world boss hooks, `bq.achievement`, loot box events; Editor tabs or panels for dungeons, rares and achievements; the self-test checks them | done |
| 13 | Balance and scale: the dungeons and bosses fought by bot groups at their levels; the load test with a world boss and 128 bots | done |
| 14 | Play test and wrap-up (`STAGE_15_PLAYTEST.md`, docs) | done |

Each milestone ends with its tests passing, the docs updated, the Editor self-test and the full
suite green, and a commit when the project owner asks.

## Milestone 1: Dungeons in the world

The rules are in [DUNGEONS.md](../DUNGEONS.md#dungeon-data-assetsdatadungeonsidjson).

**Already there:**
- **Entrances by biome:** an entrance stamp's `placement.biomes` and `weight` choose where it
  stands, like any other place.
- **The map:** the world map and minimap mark every dungeon portal.
- So the new dungeons need only their entrance stamps.

**Changed from the plan:**
- **The Dwarven Depths' entrance** is a mine head on the surface of mountains and hills, not a
  cave 24 m down. Overworld places are only placed on the surface; one underground would need its
  own placement code, for one entrance.
- **A dungeon's level** doesn't set its creatures' levels. A creature has one level everywhere, so
  each dungeon has its own creatures at its level (as the Crypt has), and the load checks hold
  them to it.

**Code:**
- **`dungeonContentError`** (`GameContent.cpp`): when the game loads, it checks each dungeon's
  boss, rewards, script, creature levels and overworld entrances, and that every `dungeon_entry`
  zone names a dungeon. The bands are `kDungeonMobBelow` 2, `kDungeonMobAbove` 3 and
  `kDungeonBossAbove` 5.
- **The level shown:** the world map labels portals with the dungeon's name and level, and the
  waiting room's countdown names the level.
- **`--dungeon-portal`:** takes a list (`crypt,stronghold`) or `all`. Each dungeon gets a stone
  waiting room near spawn, 8 m apart going west. `play_test.bat` uses `all`.

**Found:** the Crypt already fits the bands: creatures at 6 and 7, the Bone Warden at 10.

**Not in it:**
- **The stamp check failure:** milestone 13 of Stage 14 found `crypt_entrance` failing the Editor's
  stamp check. Its three lava cells touch the stamp's edge, so they would spill in game. That's
  the asset commit "lava", left for its owner.

**Tests:**
- **`test_dungeon_layout`:**
  - The content checks: the shipped data passes. A crypt changed one key at a time is refused for
    an unknown boss, a boss that isn't one, a boss or creatures off its level, an unknown reward,
    no boss room with its boss, and no entrance. An entrance whose dungeon is gone is refused too.
  - The layout and reachability tests run for every dungeon.
- **`test_dungeon_loopback`, over ENet (port 27360):** with `--dungeon-portal all`, a player walks
  into each waiting room, finds the boss, kills it (a Dev kill), sees "cleared!", and leaves by the
  boss room's exit.

## Milestone 2: The Bandit Stronghold

The rules are in [DUNGEONS.md](../DUNGEONS.md#the-bandit-stronghold-stage-15).

**Data (assets):**
- **The dungeon:** `dungeons/stronghold.json`, level 12, 7-9 rooms, one treasure room.
- **Rooms:** nine room stamps, `stamps/dungeon/stronghold_*`, from the Crypt's shapes in cobblestone,
  dark planks and logs. Reusing the shapes keeps doors, stairs and paths known to work. The art
  agent restyles them (see Art).
- **The entrance:** `stamps/stronghold_entrance`, the crypt entrance's shape as a gatehouse, in plains,
  forest and hills. It has no lava, so it doesn't have the crypt entrance's spill problem.
- **Creatures:** Cutthroat 11, Crossbowman 12, Firebrand 12, Brute 13, and Varrick the Bandit Lord
  15 (a boss), on the level 11-14 curve.
- **Abilities:** Crossbow Bolt, Fire Flask (burns), Lord's Sweep and Powder Keg (both daze).
- **Spawn and loot tables, and two blocks:** `stronghold_chest` and `stronghold_chest_open` (ids
  99 and 100), so its chests roll their own table.
- **Scripts:** `bosses/bandit_lord.lua` (phases at 66% and 33%) and `dungeons/stronghold.lua`.

**Code:** none. The tests were changed:
- The content check test reads the other shipped dungeons, so their entrances still name a dungeon.
- The every-dungeon test starts each walk just south of its waiting room, so it doesn't cross another.

**Not in it:**
- **A unique reward:** the boss drops steel, runes and gems. The Crypt's Warden's Core makes a part;
  the Stronghold has nothing of its own yet.
- **Bombs as objects:** Powder Keg is a ground circle, like Bone Storm. A thrown keg with a fuse
  would need projectiles that land and wait.

**Tests:**
- **`test_dungeon_layout`:** the Stronghold's data, nine rooms, the boss, and its entrance placed in
  generated worlds; every dungeon's layout tests now include it.
- **`test_dungeon_loopback`:**
  - The every-dungeon test enters and clears it (port 27360).
  - Varrick, over ENet (port 27361): his pull line, "Guards! To me!" with two cutthroats and two
    crossbowmen, then the enrage and powder, and the kill's rewards.

## Milestone 3: The Frozen Barrow and the Dwarven Depths

The rules are in [DUNGEONS.md](../DUNGEONS.md#the-frozen-barrow-stage-15).

**Data (assets), for each:**
- **The dungeon:** `dungeons/barrow.json` (level 18) and `dungeons/depths.json` (level 24).
- **Rooms and entrance:** nine rooms from the Crypt's shapes, and an entrance from the crypt
  entrance's shape, in their own materials (slate; basalt and granite).
- **Creatures:** four each, on the level curve. Plus the boss, and the Barrow's Ice Shard.
- **Abilities:** Rime Arrow, Rime Burst, Wight's Cleave, Shatter, Frozen Floor, Heavy Bolt, Magma
  Flask, Forge Slam and Molten Floor.
- **Tables:** spawn and loot tables, and chest blocks 101-104.
- **Scripts:** the boss's and the dungeon's.
- **Factions:** the Depths' dwarves, sentinels and Golem are all `bandits`, so they don't fight
  each other.

**Code:** none.

**Changed from the plan:** the Frost Wight is level 21 (the plan's table named no level). A
level 18 dungeon's boss may be 18-23.

**Not in it:**
- **Looks:** the Depths' dwarves are scaled-down humans, and the Golem and Sentinels are stone
  orks. Real models are for the art agent.
- **Unique rewards,** as for the Stronghold.

**Tests:**
- **`test_dungeon_layout`:** both dungeons' data, nine rooms, the bosses, and their entrances
  placed in generated worlds.
- **`test_dungeon_loopback`:**
  - The every-dungeon test enters and clears them both (port 27360).
  - The Frost Wight (port 27362): shards, a killed shard shattering where it fell, the enrage,
    Frozen Floor, and the kill.
  - The Forge Golem (port 27363): Molten Floor from two thirds, the enrage, sentinels and two
    pools a player, and the kill.
  - Both keep the level 1 test player at full health, so the boss keeps a target.
- **`test_stamps`:** every overworld place still appears within 1 km of spawn, except the Barrow's
  entrance. Snow and mountains start 1.4 km out in that world, so it is checked within 2 km.

## Milestone 4: Heroic

The rules are in [DUNGEONS.md](../DUNGEONS.md#heroic).

**Code:**
- **Choosing it:** action `PortalMode` and `PortalGroup`'s flags (protocol v23). The waiting
  room's Heroic button, for a group of level 30s, chosen by a party's leader.
- **Groups:** a Heroic group takes only 30s.
- **Creatures:** an instance's creatures are raised to 30 with more health (`spawnCreatureAt`).
- **Boss hooks:** they get `ctx.heroic`.
- **Rewards:** `heroic_rewards` once a day per character per dungeon, saved in `heroic_lockouts`
  (schema v18).
- **Affixes:** an affix with `heroic` is never rolled.

**Data (assets):**
- **Rewards:** each dungeon's `heroic_rewards`, eight loot tables.
- **Runes:** four Heroic runes and their affixes.
- **Bosses:** the four boss scripts' Heroic mechanic.

**Changed from the plan:**
- **Versions:** Heroic is schema v18 and protocol v23. The plan had v19, with achievements at v18;
  now achievements take v19, and group loot takes the next protocol version.
- **Normal rewards:** a Heroic clear gives them every time, and the Heroic tables once a day.
- **The Heroic item:** each boss's is a rune (its own affix) and drops every time, within the
  daily lockout.

**Tests:**
- **`test_dungeon_loopback`, Heroic (port 27364):**
  - Refused outside a waiting room, and below level 30.
  - A normal run's creatures stay at their own levels.
  - At 30, every creature is 30, and the Wight's health is scaled.
  - Frozen Floor comes in phase 2.
  - The clear gives the rune.
  - A second Heroic clear the same day gives the normal rewards only.
- **`test_dungeon_layout`:** every dungeon's Heroic tables, its rune's affix marked `heroic`, and
  `heroic_lockouts` saved and loaded.

## Milestone 5: Rare creatures

The rules are in [COMBAT.md](../COMBAT.md#rare-creatures).

**Code:**
- **Data:** a creature's `rare` object (`RareDef`), and `rareContentError`.
- **Server:** rares come through the wandering-mob spawner (`readyRareAt`). A kill starts the
  timer and may put the unique in the corpse (`onRareKilled`).
- **Gear:** `GearRoll::affix` gives a piece its affix first. Affixes marked `unique` are never
  rolled.
- **Client:** a gold name with "Rare", always shown, and a gold crown on the minimap.

**Data (assets):** eight rares, each with its spoils table and unique affix.

**Changed from the plan:**
- **The data:** `rare` is one object (places, timer, unique), not `rare: true` beside other keys.
- **The unique** is rolled gear carrying a fixed affix, dropped 1 time in 5. Its table entry isn't
  a loot table row, because loot tables hold only stackable items.
- **First appearance:** after a restart a rare first waits a quarter to all of `respawn_min`, so a
  restart doesn't put all eight out at once.
- **The minimap crown** shows while the rare is in view. It isn't remembered after.
- **Protocol:** unchanged. The client reads `rare` from its own creature data.

**Tests (`test_wandering`):**
- **Data:** eight rares, two per band; each unique rolls with its affix first; 300 rolled pieces
  get no unique or Heroic affix; the checks refuse a bad biome, an affix that isn't unique, and a
  slot the affix doesn't allow.
- **Live (port 27365):** Old Greyjaw appears in a forest or plains spot, and only one of it.
  Killing it starts its timer (1-3 hours, scaled), and its unique is looted from the corpse.
- **A flaky test fixed (`test_dungeon_loopback`):** the boss tests' level 1 player could die in one
  tick to an enraged boss. The Forge Golem test then failed about 2 runs in 5. The player now gets
  a million health while those tests wait.

## Milestone 6: Group loot

The rules are in [SOCIAL.md](../SOCIAL.md#loot-modes).

**Code:**
- **Protocol v24:** the loot mode and looter in `PartyState`, `GroupLootState` (91), and actions
  `PartyLootMode` (186) and `LootVote` (187).
- **Server (`GameServerGroupLoot.cpp`):**
  - `partyLoot` runs after a kill's loot roll: Personal pools (`Creature::personal`), or Group's
    gold split and loot box.
  - Votes, the 60 s timeout, rolls in party chat, and `giveOrMail`.
  - `corpsePool` gives each player the pool they loot.
- **Client:** the group loot window (`grouploot.json`), and the party frame's Loot button,
  `(looter)` mark and **Make looter** menu item.

**Changed from the plan:**
- **"Uncommon or better":** items have no rarity tiers. The box takes gear, runes, recipe scrolls
  and stacks worth 25 gold or more each.
- **The box opens at the kill,** not when the looter opens the corpse. The common items stay in
  the corpse for the looter.
- **Personal mode:** every member near the kill (60 m) gets a pool, not only those who hit it. The
  lootable glow shows to everyone; only your own pool opens.
- **Not saved:** a restored party loots as a Group again. Saving it would need a schema version.
- **Not standing up:** there's no sitting, resting or meditating yet. Voting changes no state, so it
  holds. Whatever adds them later must keep voting from ending them.

**Tests (`test_group_loot`):**
- **Protocol:** the party's loot mode and looter, and the box, round trip; a bad vote is refused.
- **Live (port 27366):** Group is the default and only the leader changes it; Old Greyjaw's gold is
  split; its unique goes to the box; only the looter loots the corpse; Need beats Greed and the
  box closes once all have voted; a late vote is refused; with no votes, the box times out to the
  looter, by mail when their bag is full; another member can be the looter; in Personal mode each
  member loots their own pool.

## Milestone 7: Raids, ready checks and target markers

The rules are in [SOCIAL.md](../SOCIAL.md#raids).

**Code:**
- **Protocol v25:** `RaidState`, `ReadyCheckState` and `MarkerState` (92-94), the `Raid` chat
  channel, a raid flag on `PartyInvite`, and actions 188-196.
- **Server (`GameServerRaid.cpp`):** raids over parties (`Party::raid`), ready checks and markers
  by group, all sent from `tickRaids`. A party that breaks up leaves its raid
  (`removePartyFromRaid`).
- **Client:** the raid window (`raid.json`), the ready check window (`readycheck.json`), the
  party frame's Ready? button and answers, markers over creatures, the target frame's marker
  menu, raid chat and the slash commands.

**Changed from the plan:**
- **Protocol v25,** not v24: milestone 6 shipped v24.
- **Raid invites go to party leaders.** A lone player joins through a party in the raid.
- **Markers:** both the raid's and each party's. "Each party keeps its own markers" and "seen by
  the party or raid" are both kept that way.
- **Stand-in glyphs** for star and square until the marker icons come.
- **World bosses counting a raid as one group** waits for milestone 8.
- **Not saved:** raids end with a restart.

**Tests (`test_raids`):**
- **Protocol:** the raid state, ready checks, markers, raid invites and raid chat round trip; a
  seventh marker is refused.
- **Live (port 27367):** only party leaders form raids and join them, and only a party leader can
  be invited; raid chat reaches both parties while party chat stays in one; the raid leader
  names an assistant; the assistant's ready check, its answers and its summary; raid and party
  markers, moving one, and a dead creature losing its own; a party leaving, and a party breaking
  up, disband a two-party raid.

## Milestone 8: World bosses

The rules are in [COMBAT.md](../COMBAT.md#world-bosses).

**Code:**
- **Data:** a `world_boss` object on a creature (`WorldBossDef`), checked with the rares. The
  Elder Dragon and the Ancient Golem, their abilities (`dragon_flame`, `golem_quake`) and loot
  tables.
- **Server (`GameServerWorldBoss.cpp`):** places, the schedule and announcements, scaling by the
  first minute's fighters, credit from `applyHit`, a roll each at the kill (`giveOrMail`), the
  empty-arena reset, and the boss frame for players nearby. `OnWorldBossKilled` for each credited
  player.
- **Server flags:** `--no-world-bosses` and `--world-boss-scale`.
- **Client:** none. Announcements are system chat and the dungeon boss frame shows them.

**Changed from the plan:**
- **No `world_bosses.json`:** the schedule lives on the creature (`world_boss`), like `rare`.
- **No protocol change:** the boss frame reuses `EncounterState`.
- **An empty arena restarts the fight,** not the rise timer. It stays up, at full health, until
  someone kills it.
- **Stand-ins:** the dragon is the wolf model, red and four times the size; the golem is the
  Forge Golem's look at 3.2 times.
- **Achievements** count the kill through `OnWorldBossKilled` in milestone 11.

**Tests (`test_world_bosses`):**
- **Data:** two world bosses, each a boss with a loot table and the 4-6 hour schedule; the checks
  catch a missing biome and a missing loot table.
- **Live (port 27368):** the warning and the rise; the boss frame in its arena; two fighters scale
  its health to 0.52; a healer is credited but not a fighter; the kill gives three rolls, a full
  bag's by mail; its timer restarts; the frame goes; and a second rise resets at full health when
  everyone leaves.

## Milestone 9: Mounts

The rules are in [ITEMS_AND_CRAFTING.md](../ITEMS_AND_CRAFTING.md#mounts).

**Code:**
- **Data:** the `mount` item category and a Bridle's `mount` block (`MountItemDef`); a status's
  `mount` look (`MountLook`); four Bridles, their riding statuses, the Stablemaster, the stables,
  the Frost Wight's Heroic drop and the Artificer's Friendly reward.
- **Protocol v26:** `EntityAppearance.mount`.
- **Server (`GameServerMount.cpp`):** summoning through the consumable cast, getting off (a
  Bridle, a blow, an attack or cast, water, another realm, death), no climbing or gathering, the
  `mounts` gold sink and the level to buy.
- **Client:** the mount drawn under the rider and the rider seated; no climbing in prediction;
  Bridles on the action bar, Ride in the bag's menu, and their tooltips.

**Changed from the plan:**
- **Riding is a status,** so its speed is a `move_speed` percent and it shows with your buffs.
- **Attacking gets you off** and the attack goes ahead, rather than being refused.
- **The stables** are a stand-in (the horse ranch with the Stablemaster at its gate) in walled
  towns, cities and desert towns. Mountain holds and snow villages have none.
- **The prices against gold at 10 and 20** aren't checked: nothing measures a character's gold by
  level yet. Milestone 13's balance runs can. The prices stay 800 and 4 000.
- **A sitting clip** stands in for the riding clip; the rider's legs don't move.

**Tests (`test_mounts`):**
- **Data:** four Bridles and their speeds, the Warhorse's level, the Stablemaster's prices, the
  stables' anchor, the Heroic drop, the Artificer's reward, and the v26 round trip.
- **Live (port 27369):** the Warhorse is refused at level 1; a Riding Horse costs 800, sunk as
  `mounts`; summoning takes 2 s, then +60% speed and both players see the mount; no gathering;
  using it again gets off; an attack gets you off and you can't summon in combat; a blow knocks
  another rider off.

## Milestone 10: Fishing

The rules are in [SKILLS.md](../SKILLS.md#fishing).

**Code:**
- **Data:** the `fishing` skill; the `fishing_rod` template (`"tool": "rod"`) and its
  `fishing_pole` part; eleven fish, two kinds of junk, four catch tables
  (`assets/data/fishing/fishing.json`, read by `FishingDatabase`); six fish dishes, their buffs and
  ten campfire recipes.
- **Protocol v27:** `FishingState` and the actions `FishCast`, `FishHook`, `FishReel`, `FishStop`.
- **Server (`GameServerFishing.cpp`):** the cast (water within reach, the biome and depth's
  table), the bite and hook window, the reel (strain and progress), landing the catch for Fishing
  XP, bottles with a rumour, and the line coming in on moving, a blow, riding or the rod put away.
  `OnFishCaught` for scripts.
- **Client (`ClientFishing.cpp`):** E casts at the water under the crosshair, hooks a bite, and
  held reels; the gather bar shows the wait, the bite and the reel; the bobber and the line are
  drawn as boxes.

**Changed from the plan:**
- **Levels 1-50,** like every skill (`max_level`), not 1-100.
- **The reel** has no fixed 3-8 s: it's 3 s of pulling, longer with the easing off a strong fish
  needs, and 12 s at most.
- **The rod** is assembled at the workbench like other gear: a pole and a bowstring for the line.
- **No vendor sells fish** or rods yet; milestone 13's balance pass can price them.
- **Placeholders:** the pole is a copy of the staff shaft's model, and the fish and rod share the `fish` icon.
  There is no cast or reel clip.

**Tests (`test_fishing`):**
- **Data:** the skill and rod, a table with a beginner's fish and a bottle for every biome and
  depth, the seals at 25, the dishes and their buffs, bad tables refused, the v27 round trip.
- **Live (port 27370):** no rod refused, not water refused, too soon scares it off, a missed bite
  gets away, a catch lands and gives Fishing XP, pulling too hard snaps the line, and moving or
  `FishStop` brings the line in.

## Milestone 11: Achievements and titles

The rules are in [ACHIEVEMENTS.md](../ACHIEVEMENTS.md).

**Code:**
- **Data:** `assets/data/achievements/achievements.json`, read by `AchievementDatabase`: seven
  categories and 70 achievements, 21 with titles. At load, what each names is checked against the
  creatures, dungeons, quests, items and skills.
- **Server (`GameServerAchievements.cpp`):**
  - The systems report what happens: kills (for everyone sharing them), dungeon clears (normal and
    Heroic), world boss credit, quests, catches, gathering and crafting.
  - Level, skill, towns and explored map are checked once a second.
  - Completing one tells the player and their party, and emits `OnAchievementEarned`.
  - `SetTitle` wears an earned title.
- **Protocol v28:** `AchievementState` (101), `SetTitle` (201), and the title in `EntityAppearance`.
- **Schema v20:** `character_achievements` and `characters.title`.
- **Client:**
  - An Achievements tab in the Character window, with points, title buttons, categories, progress
    bars and completed dates.
  - Players' titles under their names.

**Changed from the plan:**
- **The file** is a folder, `assets/data/achievements/*.json`, like the other data, not one
  `achievements.json` at the data root.
- **Counters** aren't written as an event and a target. Each achievement has a `kind` (what is
  counted, or which stat is watched), `of` (which ones) and `n`. The server reports to it directly,
  because several events carry no player (a dungeon cleared, a boss defeated).
- **"Every town"** is "visit N towns", because the world has no end.
- **Points stay private** (shown in the window only), which settles the open question.
- **Placeholders:** there are no achievement icons yet.

**Tests (`test_achievements`):**
- **Data:**
  - The data loads with about 60 achievements, some in every category, at least 10 titles, and one for each dungeon
    (normal and Heroic), each boss, rare and world boss, and level 30.
  - Matching, bad data refused, and the content checks.
  - The v28 messages round-trip.
  - Schema v20 saves and upgrades.
- **Live (port 27371):**
  - A kill completes First Blood for both party members, each hearing of the other's.
  - Counts go on (Monster Slayer at 1 of 100), and a rare counts for its own and for "any rare".
  - An unearned title is refused. Levels complete level 5, 10 and 20, whose title is then worn and
    seen by the party member, and taken off again.

## Milestone 12: Lua and the Editor

**Code:**
- **Boss hooks** ([ENGINEERING_GUIDE.md](../ENGINEERING_GUIDE.md#44-hook-modules)): a creature's
  `onPhase` (with `from`) runs when `bq.setPhase` changes its phase; a hook that sets it again is
  cut off four deep. `onReset` runs when a dungeon boss's encounter resets or a world boss is driven
  off. `onRise` and `onScale` (with `fighters`) run for world bosses.
- **Events:** `OnWorldBossRisen`, `OnWorldBossReset`, `OnLootBoxOpened` and `OnLootRolled`.
- **`bq.achievement`:** `give`, `add`, `get`, `points` and `title`, and a `script` kind that only
  `add` counts ([ACHIEVEMENTS.md](../ACHIEVEMENTS.md#scripting)).
- **Editor** ([TOOLS_EDITOR.md](../TOOLS_EDITOR.md)):
  - A new **Achievements** tab (`AchievementTool`, `edit::AchievementDocument`): categories, the
    list, the achievement (with `of` offered per kind) and its problems.
  - The **Tables** tab runs the game's dungeon and rare / world boss checks on dungeons and
    creatures files, and an **Encounters** panel lists them.

**Changed from the plan:**
- **Dungeons and rares** got checks and a summary in the Tables tab, which already edits those
  files, rather than tabs of their own.
- **No new protocol or schema version:** everything here is on the server and in the Editor.

**Tests:**
- **`test_achievement_scripts` (port 27372):**
  - `onPhase` gets the old phase, doesn't run when nothing changes, and is cut off when it keeps
    setting the phase.
  - `bq.achievement`: `add` counts a test-only `script` achievement up to `n` and completes it with
    its title, and `give` completes once. `get`, `points` and `title` read the results. `add`
    refuses other kinds, and typos are errors.
- **`test_world_bosses`:** scripts hear the Elder Dragon rise twice and reset once.
- **`test_group_loot`:** scripts hear the box open and each item's Need roll won by Mate.
- **The Editor self-test:**
  - The Achievements tab opens `achievements.json`, saves and reopens it, and reads it back with
    the game's reader. It refuses bad edits, and undo takes them back.
  - The Tables tab lists the Stronghold's dungeon and every rare and world boss, and refuses a
    boss that isn't one and a rare in an unknown biome.

## Milestone 13: Balance and scale

**Encounters** ([DUNGEONS.md#balance](../DUNGEONS.md#balance)):
- **`test_encounters.cpp`:** groups of bots at each encounter's level fight every dungeon boss,
  normal and Heroic, and both world bosses at 10 and 20 fighters. Per five: a tank, a healer and
  three damage dealers, with talents and the level's gear; past five, a raid of parties. They play
  to a plan (the tank opens, the rest watch threat, step out of telegraphs, take the adds, heal).
  Each encounter is fought five times; the medians are checked against bands and written to
  `cache/logs/balance_stage15.md`.
- **Shared code:** the balance test's simulation helpers moved to `src/tests/BalanceSim.h`.
- **Tuning:** boss health went up 1.8 to 4 times (groups had killed them in 20-40 s); the world
  bosses hit harder. Each dungeon boss calls two adds in phase 2 and two at the other pillars in
  phase 3, where it called four and four. Varrick's Heroic kegs come every 10 s. The skeleton
  archer's arrow no longer bleeds. Every encounter now wins four or five runs of five, in 1-2.5
  minutes for dungeon bosses and 3-6 for world bosses, with at most two deaths.

**Fixed on the way:** a portal group's launch moved only every other member into the instance (it
walked the member list while moving players took them off it). Groups of five now go in together.

**The load test** ([LOAD_TESTING.md#world-boss](../LOAD_TESTING.md#world-boss)):
- `run_load_test.ps1 -WorldBoss` (the server's `--world-boss-load`): the Elder Dragon rises 25 m
  from spawn 30 s in, with a tenth of its health, and 60 s after each kill; no arena creatures and
  no wandering mobs, so the bots near spawn fight it. Characters are level 30.
- The server summary's new `world boss` line: rises, kills, fighters, and the tick while it is up.
  The CSV gets `world_bosses_up` and `world_boss_fighters`.
- **Result (Release, 128 bots, 300 s): PASS.** Three rises, two kills (58 and 53 players
  credited), up to 54 fighters; the tick while it was up averaged 6.1 ms (p99 9.4).

**Prices:**
- **Fish:** the Innkeeper sells River Perch and Speckled Trout, and already bought fish at its
  food rate. **The rod isn't sold:** vendors stock only stack items, and the rod is gear built
  from parts.
- **Mounts:** nothing measures a character's gold by level in play. From the data, quests alone
  pay about 1 800 gold by level 10 and 3 700 by 20, before loot, dungeon gold and sales: the
  Riding Horse (800) is in reach at 10 and the Warhorse (4 000) is a real sink at 20. The prices
  stay.

**Changed from the plan:**
- The world boss in the load test has a tenth of its health: the load bots have no gear or
  talents and couldn't kill a full one, and a kill is what tests credit and rolls for 50+ players.
- About 55 of the 128 bots fight it; the rest wander further than the bots' 60 m.

**Tests:**
- `test_encounters` (port 27373): a group of five clears the Crypt's boss at level 6, in 30-240 s
  with at most two deaths. The full sweep (port 27374) is skipped in the normal run.
- `test_dungeon_loopback`: the Warden's and Varrick's phase 2 adds, the Wight's shards and its
  Heroic health follow the new data.

## Milestone 14: wrap-up

**Play test:** [STAGE_15_PLAYTEST.md](STAGE_15_PLAYTEST.md) checks the Definition of Done by hand.
It covers:
- **Dungeons:** the four, their bosses' phases and rewards, and Heroic with its lockout.
- **Overworld:** a rare's look, kill and unique; a world boss's rise, scaling, reset, kill and
  title.
- **Groups:** group loot, raids, ready checks and target markers, with two to four clients.
- **Travel and pastimes:** mounts from the Stablemaster, and fishing to the cook pot.
- **Achievements**, **saves** and **the Editor's** Achievements tab and Encounters panel.

**Found while wrapping up:**
- **A world boss couldn't be reached in a play test.** It rises 300-3000 m out, an hour or more
  after the start, and a connected client can't teleport. The Dev panel's spawn button for a world
  boss now raises it 15 m ahead as the real world boss (announced, scaled, credited), that spot
  its only place until a restart; refused while it's up (`test_world_bosses`, port 27375).
- **Mounts needed a walk to a town.** `--dev-stables` puts a Stablemaster past the Broker, and
  `play_test.bat` passes it.
- **No rod at spawn.** `--demo-gear` (`play_test.bat gear`) also puts a fishing rod in the bag.

**Wire and save versions:**
- **Protocol:** v28. The stage took v23 to v28 (Heroic, group loot, raids, mounts, fishing,
  achievements).
- **Schema:** v20 (v18 Heroic lockouts, v20 achievements and titles; v19 is another agent's Master
  Server accounts).

**The open questions keep the proposed answers**, which the data can change:
- **Boats:** not in this stage.
- **Heroic lockout:** rewards once a day per dungeon (UTC days).
- **World boss timing:** every 4-6 hours, at one of a few places.
- **Mount prices:** 800 and 4 000 gold (milestone 13's estimate from quest gold: in reach at 10;
  a real sink at 20).
- **Group loot** is the default for new parties.
- **Achievement points** are private: only the Achievements tab shows them.
- **Scope:** all fourteen milestones were done.

## Notes for Stage 16

**Stage 16: Online Readiness.** Left from this stage:
- **Art:** listed under [Art for the art agent](#art-for-the-art-agent). The world bosses, mounts
  and fishing use stand-ins: the dragon is a red wolf four times the size, riders sit with the
  sitting clip, and star and square markers use stand-in glyphs.
- **The rod isn't sold:** vendors stock only stack items. Selling gear would need a vendor entry
  that builds a piece from parts.
- **Gold by level isn't measured** in play; the mount prices rest on quest gold from the data.
- **Bots aren't players:** the encounter bands are a floor. Interrupts, kiting and cooldown use
  aren't in the bots' plan, and results vary from run to run (each encounter is fought five
  times).
- **World boss load test:** the boss has a tenth of its health there, and about 55 of the 128
  bots reach it.
- **Raids and rare and world boss timers aren't saved:** a restart ends raids and rolls the timers
  again.
- **The stamp check** still fails (`test_edit_stamp`, `crypt_entrance`), and `test_roads`' long
  parallel run, both from before this stage.

## Art for the art agent

- **Dungeon room stamps:** the Stronghold (palisades, tents, a keep), the Barrow (ice, burial
  mounds) and the Depths (dwarven halls, forges, lava). Milestones 2-3 build working rooms from
  existing blocks first.
- **Bosses:** the Bandit Lord, Frost Wight and Forge Golem looks; the Elder Dragon and the
  Ancient Golem models with clips (they're the largest models yet).
- **Mounts:** a riding clip for the humanoid, horse saddles and colours (a Warhorse look).
- **Fishing:** the rod model, a bobber, fish icons, and a cast and reel clip.
- **Towns:** a stables part.
- **Icons** for markers, achievements, the Need, Greed and Pass buttons, and the rares' items.

## Open questions

- **Boats** (§5.2): today's water is rivers and lakes, so a boat would cross little. Proposed:
  not in this stage.
- **Heroic lockout:** rewards once a day per dungeon (proposed), once a week, or none.
- **World boss timing:** every 4-6 hours, or fixed times of day so players can plan to be there.
- **Mount prices:** 800 and 4 000 gold. Milestone 9 checks them against the gold a character
  has at 10 and 20 (`/economy`).
- **Group loot as the default** for new parties (done that way in milestone 6), or free for all as today.
- **Achievement points:** shown on `/who` and the profile, or private. Private for now: only the
  Achievements tab shows them (milestone 11).
- **Scope:** fourteen milestones. Fishing (10) or achievements (11) could move to a later stage
  if this is too much.
