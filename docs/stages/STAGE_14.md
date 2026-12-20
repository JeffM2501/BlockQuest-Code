# Stage 14: Classes

**Definition of Done:** a character's build is theirs to shape. Four base classes are chosen at
level 1: Fighter, Mage, Healer and the new **Rogue**, who fights with daggers and bows and can
slip out of sight. At level 10 each picks a **Path, House, Guild or School**, and at level 20 a
**specialisation** within it. The level cap is 30. Ranger and Paladin can be reached from more
than one base class: each shares one core kit, with abilities of its own per base class. A Mage
masters one school and can learn a second school's lesser spells. From level 10, every level
gives a **talent point**, spent in a small tree per Path. A Guildmaster resets talents and
choices for gold. Paladins and talents can **shorten damage over time**. **Gear sets** give
bonuses for 2 and 4 pieces worn. Existing characters keep what they earned. Everything survives
a server restart.

> **Done** (2026-12-20). The plan was approved on 2026-12-18. Play test:
> [STAGE_14_PLAYTEST.md](STAGE_14_PLAYTEST.md).

Source: `working _docs/mmorpg-features-plan.md` (in the workspace, outside this repo) §4.5 (class
and build depth). The plan's Classes and Content stage is split: this is classes, talents, stats
and gear sets. Mounts, fishing, more dungeons, world bosses and group loot (§5.1, §5.2) become
**Stage 15**; Online Readiness becomes **Stage 16**.

**Decisions with the project owner** (2026-12-18):
- **Three tiers:** a base class at level 1, a Path, House, Guild or School at level 10, a
  specialisation at level 20; the level cap rises to 30.
- **Nothing old needs keeping:** today's specialisations and abilities can be changed or removed
  (see [Replacing today's specialisations](#replacing-todays-specialisations)).
- **Shared specialisations** (Ranger, the Paladins): one shared core kit, plus 1-2 abilities and
  stats that differ by base class.
- **Mage schools:** one main school, with its full kit; a second school's lesser spells are
  learned through talents.
- **Split:** this stage is classes; content is Stage 15.

## What's there now

- **Classes** ([CLASSES_AND_ABILITIES.md](../CLASSES_AND_ABILITIES.md)): three tier 1 classes
  (Fighter: stamina; Mage and Healer: mana) and nine tier 2 specialisations chosen at level 10:
  Guardian, Berserker, Duelist; Pyromancer, Frostweaver, Arcanist; Cleric, Druid, Warden. Each
  specialisation grants two or three abilities at levels 10-14, and adds its stats to its
  parent's. Abilities are granted at set levels, with no choices.
- **Data:** `assets/data/classes/classes.json`, `abilities/{basics,fighter,mage,healer,creatures}.json`,
  `statuses/statuses.json`, loaded into `CombatDatabase` and checked at load. The data model
  allows a `tier: 3` class, but the Character window only offers tier 2.
- **Levels:** cap 20 (`progression.level_cap`, `xp_to_next` has 19 steps), specialisation at
  `spec_level` 10. Wandering creatures run from level 1 to 20; the one dungeon (the Sunken Crypt)
  is level 6.
- **Stats:** a fixed set of named stats (`max_health`, `damage`, `armor`, `spell_power`,
  `healing_power`, `crit_chance`, `block_power`, `ward`, regen and costs). There are no
  attributes: no Strength, no Constitution.
- **Statuses:** damage over time is a status with `tick_interval` and `tick_power` (bleeding,
  burning); its duration is the status's own, the same for everyone.
- **Gear:** sword, axe, bow, staff, shield, helm, chest, legs, boots, ring and amulet templates,
  in materials, with rolled affixes. No daggers, no sets.
- **Saves:** `characters.class` and `characters.spec` (schema v16). Protocol v20.
  `ChooseClass` (once; Dev servers may change it) and `ChooseSpec` (at level 10).
- **NPCs:** a `guildmaster_npc` with talk lines stands in the adventurers' guild.

## The tree

Tier 2 is chosen at level 10, tier 3 at level 20.

| Base (level 1) | Tier 2 (level 10) | Tier 3 (level 20) |
|---|---|---|
| Fighter | Path of Might | Mercenary, Knight |
| | Path of Discipline | Paladin\*, Monk |
| | Path of Nature | Ranger\* |
| Mage | School of Fire | Pyromancer |
| | School of Frost | Frostweaver |
| | School of Arcana | Arcanist |
| | Path of Might | Spellsword |
| | Path of Discipline | Arcane Archer |
| Healer | House of Light | Cleric, Divine Paladin\* |
| | House of Nature (Defenders of the Wilds) | Druid, Wild Paladin\* |
| | Elementalists | Shaman |
| Rogue | Thieves Guild | Thief, Assassin |
| | Defenders of the Wilds | Ranger\* |
| | Path of Discipline | Archer |

\* Shared: Ranger (Fighter, Rogue) and the Paladins (Fighter's Paladin, the Healer's Divine and
Wild Paladins) each have one core kit.

- **A Path's id is per base class** (`fighter_might`, `mage_might`), so its kit and talents fit
  that class; they share a name and a colour.
- **19 specialisations.** Each grants two abilities (at 20 and 24) and a passive stat bonus. A
  shared one's two core abilities are the same; its passive and a third ability (at 28) come from
  the base class.
- **Every tier 2 entry** grants two abilities, at 10 and 14, and owns a talent tree.

### Replacing today's specialisations

The project owner doesn't need today's classes kept, so the tree is designed fresh:
- **Today's nine specialisations go** (Guardian, Berserker, Duelist, Pyromancer, Frostweaver,
  Arcanist, Cleric, Druid, Warden), with their data. Their abilities are reused where they fit
  the new tree (Taunt and Shield Wall for the Knight, Whirlwind and Rage for the Mercenary,
  Meteor and Ice Lance for the Schools, Entangle and Rejuvenate for the Druid), retuned or
  renamed as the kits need. Anything that doesn't fit is dropped.
- **The base classes are reworked too:** Fighter, Mage and Healer keep their roles and resources,
  but their abilities 1-9 change as the tree needs (each Path builds on them).
- **Existing characters** keep their base class, level, XP, items and gold. A saved
  specialisation is cleared; a character at level 10 or more chooses a tier 2 again (and a tier 3
  at 20), and their action bar loses abilities they no longer have. No free reset is needed:
  nothing was chosen in the new tree.

## Proposed defaults (change in `game.json` or the data files)

**Levels:**
- **Level cap 30.** `xp_to_next` grows past 20 by about 9% a level (1 620 at 19 → about 3 800 at
  29). Specialisation levels: `spec_level` 10 (tier 2), `spec2_level` 20 (tier 3).
- **Creatures to level 30:** new tougher variants in remote biomes and deep caves (milestone 10),
  so 20-30 can be reached before Stage 15's dungeons and bosses.

**Talents:**
- **One point a level from 10:** 21 points at 30 (`progression.talent_from` 10, `talent_every` 1).
- **A tree per tier 2 entry:** three branches of five talents, each with 1-3 ranks. A branch's
  next row opens after 2 points in it (3 at first; see milestone 5). Talents add stats, change an ability (cost, cooldown,
  range, a status's duration or stacks) or add a keystone (a script hook).
- **A Mage's second school:** each School's tree has an extra branch per other school (Fire's
  tree has a Frost branch and an Arcana branch). Points there grant two or three of that school's
  lesser spells, weaker than the main school's. Only one second school: points in one lock the
  other.
- **Reset** at the Guildmaster: talents only, 5 gold × level; talents and the tier 3 choice, 20
  gold × level; everything from tier 2, 40 gold × level. The cost doubles for each reset within a
  day (`game.json` `classes.respec`), back to normal after a day. Gold goes to the ledger as
  `respec` (Stage 13's `/economy`).

**The Rogue:**
- **Stamina**, like the Fighter. Daggers (new weapon template, `weapon: "dagger"`, one hand; two
  hit faster than a sword for less) and bows.
- **Abilities 1-8:** Stab (fast melee), Backstab (much more from behind), Poison Blade (a stacking
  poison DoT), Hide (stealth), Smoke Bomb (daze those near you, drop their target), Evade.
- **Hidden:** a status. Moving is slowed to 70%. Creatures notice a hidden player only within 3 m
  (5 m in front, for creatures with `alert`), against 12-20 m normally. Players outside the
  hidden player's party don't receive them in snapshots beyond 8 m (at 8 m and nearer they are
  drawn faint). Attacking, being hit, casting or interacting ends it. 10 s cooldown after it ends.

**Damage over time:**
- **A new stat, `dot_resist`** (0 to 0.6), shortens a harmful status that ticks damage by that
  fraction (a 6 s bleed lasts 4.2 s at 0.3). It doesn't change the damage per tick, and doesn't
  touch stuns or roots.
- **Where it comes from:** Paladins (all three) 0.25 passive; talents; a new affix "of Fortitude"
  on armour. The plan's "high Constitution" becomes this stat: the game has no attributes.

**Gear sets:**
- A **set affix**: a set's pieces carry its affix ("of the Vigilant"), rolled by gear with a set's
  slots. 2 pieces give one bonus, 4 another. Four sets, one per base class, from level 20
  creatures and commissions (the Artificer).
- Sets are named in `assets/data/items/sets.json` (`id`, `name`, `affix`, `bonuses: {2, 4}`); the
  bonus is stats or a script, like an affix.

**Versions:** protocol v21 (choices, talents, hidden, sets). Schema v17 (milestone 2):
`characters.talents` (JSON). The tier 3 choice needs no column: `characters.spec` holds the
deepest choice, and the tiers above it follow from the data.

## Milestones

| # | Milestone | Status |
|---|---|---|
| 1 | The three-tier tree: tier 2 at 10 and tier 3 at 20, level cap 30, shared kits (`kit`), today's specialisations removed (saved ones cleared at login), protocol v21, the Character window's choices | done |
| 2 | Talents: points, trees per tier 2 entry (data and the server), the Talents window, the Guildmaster's resets for gold | done |
| 3 | The Rogue: the class, daggers (template, model from the art agent), its abilities 1-8, Hide (the hidden status, creature notice, snapshots, drawing faint) | done |
| 4 | Fighter: the reworked base kit, its three Paths and their talent trees (Path of Might's came with milestone 2), and Mercenary, Knight, Paladin (with the shared Paladin core), Monk and Ranger (with the shared Ranger core) | done |
| 5 | Mage: the reworked base kit, the three Schools and the five talent trees, the second school through talents, Path of Might and Path of Discipline, and the five specialisations | done |
| 6 | Healer: the reworked base kit, its three Houses and Elementalists and their talent trees, and Cleric, Divine and Wild Paladin, Druid and Shaman | done |
| 7 | The Rogue's Paths and their talent trees: Thieves Guild (Thief, Assassin), Defenders of the Wilds (Ranger) and Path of Discipline (Archer) | done |
| 8 | Damage over time: the `dot_resist` stat, the Paladins' passive, talents, the "of Fortitude" affix; the Character window shows it | done |
| 9 | Gear sets: `sets.json`, the set affixes, 2- and 4-piece bonuses in the stat pipeline, the tooltip, four sets in loot and commissions | done |
| 10 | Levels 21-30: the XP curve, tougher creatures in remote biomes and deep caves, their loot | done |
| 11 | Lua and the Editor: talent keystones and set bonuses as scripts; a Classes tab (classes, kits, talents, sets); the self-test checks them | done |
| 12 | Balance and scale: a test that duels each specialisation against a dummy at 10, 20 and 30 and reports damage, healing and threat; bots of all four classes; the load test with hidden players | done |
| 13 | Playtest and wrap-up (`STAGE_14_PLAYTEST.md`, docs) | done |

Each milestone ends with its tests passing, the docs updated, the Editor self-test and the full
suite green, and a commit when the project owner asks.

## Milestone 1: The three-tier tree

**Data** (`assets/data/classes/classes.json`):
- **Progression:** `level_cap` 30, `spec2_level` 20, and ten more `xp_to_next` steps (1 770 to 3
  840).
- **Tier 2 and tier 3:** eleven tier 2 entries and fifteen tier 3 specializations for the
  Fighter, Mage and Healer, as in [the tree](#the-tree) (the Rogue's come in milestones 3 and 7).
- **Shared kits:** `kits` holds `ranger_core` and `paladin_core`, with stats only so far.
- **Abilities kept where they fit:**
  - Riposte and Lunge for the Fighter's Path of Discipline.
  - Whirlwind and Rage for the Mercenary.
  - Taunt and Shield Wall for the Knight.
  - Each School keeps its old specialization's two spells.
  - Holy Shield and Prayer of Healing for the House of Light.
  - Entangle, Rejuvenate and Sure Grip for the House of Nature.
  - Spirit Ward and Retribution for the Divine Paladin.
- **Climbing stats:** sprint and climb discounts moved with them (Path of Discipline, House of
  Nature).
- **Still empty:** the other entries have stats but no abilities until milestones 4-7.

**Code:**
- **`CombatDatabase`:**
  - `spec2Level`, `ClassDef::kit` and `kits()`.
  - `lineage(starter, spec)` (the chosen line from tier 2 down) and
    `nextChoiceTier(starter, spec, level)`.
  - `classStats` and `knownAbilities` add the whole line and its kits.
  - Checks: tiers 1-3, tier 3's unlock level, unknown kits, kits on tier 1, kit ids clashing with
    classes, and kit abilities. `spec2_level` is checked only when there is a tier 3, so small
    test data needs none.
- **The server:**
  - `ChooseSpec` takes a tier 2 under the class, or a tier 3 under the chosen tier 2. It refuses
    "Choose its path first", or a second choice without Dev commands.
  - The can-specialize flag and the level-up message follow `nextChoiceTier`.
  - A saved specialisation off the class's line is cleared at login, with a log line, and bar
    buttons for abilities the character no longer has are emptied (`dropUnknownBarAbilities`,
    shared with the Dev class reset).
- **Protocol v21:** `CharacterState.spec` is the deepest choice. No schema change.
- **The Character window:**
  - Shows the line ("Fighter - level 22 - Path of Might - Knight").
  - Offers "Choose your path" or "Choose a specialization".
  - "Coming up" includes kits and both choice levels.
  - The class picker names each class's paths.

**Tests:** `test_classes` (new):
- Three tiers, kits and the checks, on small data.
- The shipped tree, as planned.
- A Stage 13 Guardian save at level 12 (ENet, port 27347): it loads with no specialization and
  the choice open. Taunt has left its abilities and bar, and Cleave stays. Without Dev commands
  the path is chosen once, and the tier 3 not before 20.

**Updated tests:** the combat loopback chooses Path of Might at 10 and Mercenary at 20 (refusing a
tier 3 first, one too early and one under another path), and Whirlwind and the save follow. The
climbing data test reads the new entries.

## Milestone 2: Talents

**Data:**
- **`progression` settings:** `talent_from` 10, `talent_every` 1, `talent_row_points` 3 (2 since
  milestone 5).
- **`talent_trees`:** in `assets/data/classes/talents.json`, one per tier 2 class. A talent has a
  row, 1-3 ranks, stats per rank, changes to one ability's cost, cooldown and power per rank, and
  an ability it grants; branches with the same `exclusive` tag lock each other.
- **Path of Might's tree:** Brawn (damage, Cleave, Charge), Iron (armour, blocks, health, Shield
  Bash) and Fury (stamina, Cleave's cost, War Cry, the Mercenary's Whirlwind and Rage), five
  talents each. The other trees come with milestones 4-7, as the plan's rows now say.
- **The Guildmaster:** gains "I'd like to rethink my training" (the new dialogue action
  `respec`).
- **`game.json` `classes`:** the reset costs and their window. The shipped data uses the
  defaults: 5, 20 and 40 gold × level, doubling within a day.

**Code:**
- **`CombatDatabase`:**
  - Trees and their checks.
  - `talentBlocker`, shared by the server and the window: unknown, not your tree, top rank, no
    points, the row, exclusive branches.
  - `validTalents`, `talentStats`, `talentGrants` and `talentMod`.
- **The server:**
  - `TalentLearn`.
  - `TalentReset`, at the Guildmaster within 8 m (or anywhere on a Dev server). It checks the
    cost the window showed, takes the gold as `respec`, and doubles the cost within the window.
  - Talent stats are added to the character's, granted abilities to what it knows, and ability
    changes to every cast: the cost check and payment, the cooldown, and power in `hitWith`.
  - Changing tier 2, a new class or a level drop re-checks the talents.
- **Schema v17:** `characters.talents` (JSON with the reset count and window).
- **Protocol v21:**
  - `CharacterState` gains the talents, the resets and a can-respec flag.
  - New actions 179-180.
  - Action names are checked on decode, so new kinds must be named in `nameOf`.
- **The Talents tab** in the Character window (`ui/TalentsUi.cpp`): branches, ranks and Learn,
  with the reason as a tooltip; the resets and their costs at a Guildmaster. The Guildmaster's
  answer opens it.

**Found:** the first loader iterated `items()` of a temporary JSON object, which was already
destroyed, so every saved talent was lost. It now keeps the object.

**Tests:** `test_classes`:
- Points, rows, ranks, exclusive branches, effects, stale sets and bad data, on small data.
- The shipped settings, Path of Might's tree, reset costs, `game.json` checks and the wire.
- Over ENet (port 27348), a level 20 Fighter saved with talents:
  - The talents load.
  - Learning: the row rule and the top rank.
  - Resets need the Guildmaster; his dialogue offers them.
  - 100 gold takes Thick Skin's 9 armour; the next reset costs 200, and a full reset 3 200.
  - The path is chosen again.
  - Walking away ends the offer.
  - After a restart, the talent, the path, the three resets and the gold are as they were.

## Milestone 3: The Rogue

**Data:**
- **The class:** `rogue` (stamina; 30 health, 25 stamina, 5% crit) with Stab 1, Backstab 2,
  Poison Blade 3, Hide 4, Evade 6 and Smoke Bomb 8 (`abilities/rogue.json`).
- **Scripts:** `backstab.lua` (2.5× within 60° of behind) and `smoke_bomb.lua` (`bq.dropThreat`).
- **Statuses:** `hidden` (the new `hidden` flag, 70% speed, up to 10 minutes), `evading`
  (invulnerable 1.5 s) and `poisoned` (stacks 5).
- **Daggers:** the `dagger` template (`weapon: "dagger"`) and the `dagger_blade` part, with a stand-in
  model from `scripts/make_starter_models.py` (`--only parts/dagger_blade`) until the art agent's.
- **Creatures:** town guards and the four wolves are `alert`.

**Code:**
- **Rules:**
  - `dagger` is a weapon kind, and a dagger counts as `melee`.
  - `StatusDef::hidden` and `StatusSet::hidden()`; `CreatureDef::alert`.
- **Creatures** notice hidden players within 3 m, or 5 m in front if alert.
- **Hide ends** (`breakHidden`) on a landed blow either way, on a cast that doesn't hide, and on
  dealing with the world. Its cooldown restarts when it ends (`statusesEnded`).
- **Lua:** `bq.entity` gains `yaw` and `hidden`; new `bq.dropThreat`.
- **Replication:**
  - `ReplicatedEntity` gains `hidden` and `party`, and `ClientView` the viewer's party: hidden
    players outside it are dropped beyond 8 m.
  - A spawned entity's statuses follow its spawn. Before, statuses arrived only on a change, so a
    buff on a foe you walked up to wasn't shown.
- **The client:**
  - Hidden players (and yourself) draw at about 40% through the existing see-through model pass.
  - It forgets an entity's statuses when it despawns.

**Not in it:**
- **Dual wielding:** two daggers would need an off-hand weapon slot rule; not done.
- **Bots:** they still pick from three classes; milestone 12 adds the Rogue (done).
- **The look:** the Rogue's starter look and the real dagger model are the art agent's.

**Tests:**
- **`test_classes`:**
  - The class and its abilities, the statuses, alert creatures, bad data, and dagger stats
    against a sword.
  - The view filter: hidden at 20 m, at 8 m, for the party, after leaving it.
- **`test_combat_loopback`, over ENet (port 27349):**
  - Hide slows you.
  - A stranger loses you at 20 m and sees you, faint, at 6 m; your party keeps you.
  - A brute at 8 m doesn't notice you; at 2 m it does, and its blow ends Hide.
  - Hide's cooldown restarts; Smoke Bomb dazes.
  - Backstab hits 2.5× from behind a dummy whose attention Ori holds.
  - Poison Blade poisons.
- **`test_items`:** counts the new gear template.

## Milestone 4: The Fighter

**Data** (the whole list is in [CLASSES_AND_ABILITIES.md](../CLASSES_AND_ABILITIES.md#the-fighter)):
- **The base kit:** Cleave 1, Shield Bash 2, **Hamstring** 3 (new), Charge 4, War Cry 6,
  Endurance 8.
- **The Paths:**
  - Might: Sunder 10, Execute 14 (`execute.lua`).
  - Discipline keeps Riposte and Lunge.
  - Nature: Barkskin 10, Wild Mending 14.
- **The specializations:**
  - Mercenary and Knight keep milestone 1's abilities.
  - Monk: Flurry 20 (a channelled melee arc), Inner Calm 24.
  - Paladin: the Fighter's Judgement at 28.
  - Ranger: the Fighter's Pinning Shot at 28.
- **The shared cores** (`abilities/kits.json`):
  - `paladin_core`: Lay on Hands 20, Consecration 24.
  - `ranger_core`: Aimed Shot 20, Hunter's Mark 24.
  - All but Aimed Shot cost no resource, so they fit every class sharing them.
- **Statuses:** `hamstrung`, `sundered` (stacks 3), `inner_calm`, `barkskin`, `wild_mending`,
  `pinned` and `marked` (15% more damage taken).
- **Talent trees:**
  - Path of Discipline: Blade, Poise and Oath.
  - Path of Nature: Oak, Hunt and Trail.
  - Five talents a branch. The specializations' abilities are in the last rows, as in Might's Fury.

**Code:** none. Everything is data and one script.

**Not in it:**
- **The Divine Paladin:** it now has the core's two abilities as well as its own two at 20 and 24.
  Milestone 6 reworks it (done: its own is Spirit Ward, at 28).
- **The Rogue's Ranger:** its own ability at 28 comes with milestone 7.
- **Effects and icons:** the new abilities reuse the default effects and existing icons.

**Tests:**
- **`test_classes`:**
  - Ability levels: base kit 1-8; each Path 10 and 14; each specialization 20 and 24, plus 28
    for the shared ones.
  - Each Path has three branches of five, one talent per row.
  - Every talent that changes an ability names one a Fighter can have.
  - The shared cores reach the Healer's Paladins, but Judgement doesn't.
- **`test_combat_loopback`, over ENet (port 27350):**
  - Sunder sunders, and Execute hits three times as hard below 30%.
  - A Ranger's Hunter's Mark makes Strike land 15% harder.
  - A Paladin's Lay on Hands heals itself, and Judgement stuns.
  - A Monk's Flurry lands three blows.

## Milestone 5: The Mage

**Data** (the whole list is in [CLASSES_AND_ABILITIES.md](../CLASSES_AND_ABILITIES.md#the-mage)):
- **The base kit:** Arcane Bolt 1, Blink 2, **Frost Bolt** 3, Flame Burst 4, Mana Shield 6,
  **Meditate** 8.
- **The Schools** keep milestone 1's spells. Their specializations get two each at 20 and 24:
  - Pyromancer: Fire Storm, Combustion.
  - Frostweaver: Blizzard, Ice Block.
  - Arcanist: Arcane Blast, Arcane Power.
- **The Paths:**
  - Might: Spellstrike and Arcane Armour; the Spellsword adds Flame Blade and Blade Nova.
  - Discipline: Arcane Shot and Frost Arrow (bows); the Arcane Archer adds Starfall Arrows and
    Seeker Arrow.
- **Lesser spells:** Scorch and Fire Ward, Frost Snap and Frost Armour, Arcane Spark and Mana
  Surge.
- **Statuses:** `meditating`, `combustion`, `ice_block` (invulnerable and rooted), `arcane_power`,
  `arcane_armor`, `flame_blade`, `fire_ward`, `frost_armor`, `mana_surge`.
- **Talent trees:**
  - Each School has three branches of its own, plus a branch for each other school
    (`exclusive: "second_school"`). That branch teaches its two lesser spells at rows 1 and 3.
  - The two Paths have three branches each.

**Found and fixed: rows 4 and 5 couldn't be reached.**
- A row opened after 3 points a row in its branch, but the shipped branches hold 7 ranks in rows
  1-3, so row 4 (9 points) and row 5 (12) were out of reach in every tree.
- `talent_row_points` is now 2 (the default too). The branches' rows 1-4 hold 9 or 10 ranks, so
  row 5 (8 points) opens.
- The load now refuses a row that the rows below can't reach, naming it.

**Code:** the reachable-rows check in `CombatDatabase::validate`, and the default.

**Not in it:** the new spells reuse the default effects and existing icons.

**Tests:**
- **`test_classes`:**
  - Ability levels for every Mage line.
  - Every School's tree has its two second-school branches, each granting two lesser spells.
    Fire's grants Frost's and Arcana's spells, never Fire's own.
  - The lock and the row rule between the second-school branches.
  - Talents name only abilities a Mage can have.
  - The lesser spells are weaker than the Schools' own.
  - Unreachable rows are refused (bad data).
  - The milestone 2 network test now expects 2 points a row.
- **`test_combat_loopback`, over ENet (port 27351):**
  - A Pyromancer learns Fire's Frost talent and can cast Frost Snap, which chills; Arcana's
    branch is then refused.
  - Combustion adds 40% spell power.
  - Fire Storm ticks three times and burns.
  - After a Dev change to Frostweaver, the Fire talents (and Frost Snap) are gone, and Ice Block
    makes the Mage invulnerable and rooted.

## Milestone 6: The Healer

**Data** (the whole list is in [CLASSES_AND_ABILITIES.md](../CLASSES_AND_ABILITIES.md#the-healer)):
- **The base kit:** Smite and Heal 1, Renew 2, **Flash Heal** 3, Purify 4, Second Wind 6,
  **Sanctuary** 8.
- **The Houses:**
  - Light and Nature keep milestone 1's abilities (Nature's Sure Grip stays at 16, for climbing).
  - Elementalists: Healing Rain 10 (a channelled heal on the ground) and Lightning Bolt 14.
- **The specializations:**
  - Cleric: Greater Heal, Divine Hymn.
  - Druid: Wild Growth, Regrowth.
  - Shaman: Earth Shield, Thunderstorm.
- **The Paladins:** the shared core at 20 and 24, then the Healer's own at 28: Spirit Ward for the
  Divine Paladin and Retribution for the Wild Paladin. Before, the Divine Paladin had both at 20
  and 24 on top of the core.
- **Statuses:** `sanctuary`, `wild_growth`, `regrowing`, `earth_shield`.
- **Talent trees:** House of Light (Grace, Ward, Choir), House of Nature (Bloom, Thorn, Wander)
  and Elementalists (Water, Stone, Storm), five talents a branch.

**Code:** none.

**Not in it:** the new spells reuse the default effects and existing icons.

**Tests:**
- **`test_classes`:**
  - Ability levels for every Healer line, the Paladins' 28s included.
  - Talents name only abilities a Healer can have.
  - Every tier 2 and tier 3 class of the Fighter, Mage and Healer now grants abilities.
- **`test_combat_loopback`, over ENet (port 27352):**
  - A Cleric's Greater Heal heals for more than 60, and Divine Hymn ticks three times.
  - A Druid's Wild Growth applies.
  - A Shaman's Healing Rain heals three times at its feet, Earth Shield applies, and Thunderstorm
    dazes.

## Milestone 7: The Rogue's Paths

**Data** (the whole list is in [CLASSES_AND_ABILITIES.md](../CLASSES_AND_ABILITIES.md#the-rogue),
all in `abilities/rogue.json`):
- **The Paths:**
  - Thieves Guild (`rogue_thieves`): Garrote 10 (bleeds), Cheap Shot 14 (stuns).
  - Defenders of the Wilds (`rogue_wilds`): Snare Trap 10 (pins where you aim), Thorn Arrow 14
    (bleeds).
  - Path of Discipline (`rogue_discipline`): Quick Shot 10, Crippling Shot 14 (hamstrings).
- **The specializations:**
  - Thief: Fan of Knives 20, Shadowstep 24 (a dash).
  - Assassin: Eviscerate 20, Vanish 24 (Evading and hidden at once).
  - Ranger (`rogue_ranger`): the shared `ranger_core` at 20 and 24, then Venom Arrow at 28 (poisons).
  - Archer: Rain of Arrows 20 (a channel at a point), Steady Aim 24.
- **Statuses:** `steady_aim` (+15% crit, 10% more damage). The rest reuse `bleeding`, `stunned`,
  `pinned`, `hamstrung`, `poisoned`, `evading` and `hidden`.
- **Talent trees:** Thieves Guild (Knife, Dirty Tricks, Shadow), Defenders of the Wilds (Thicket,
  Thorn, Trail) and Path of Discipline (Draw, Quiver, Skirmish), five talents a branch.

**Code:** none.

**Not in it:**
- **`dot_resist`** wasn't a stat yet, so the Thicket branch's Antidote gave ward. Milestone 8
  made it `dot_resist`.
- **Effects and icons:** the new abilities reuse the default effects and existing icons.

**Tests:**
- **`test_classes`:**
  - The three Paths, their ability levels (10 and 14), and 20 and 24 for each specialization
    (plus 28 for the Ranger).
  - Each tree has three branches of five, one talent per row.
  - Talents name only abilities a Rogue can have.
  - The Rogue's Ranger shares the core with the Fighter's, and each has only its own 28.
  - Every tier 2 and tier 3 class of all four base classes grants abilities.
- **`test_combat_loopback`, over ENet (port 27353):**
  - A Thief's Garrote bleeds, Cheap Shot stuns, and Fan of Knives hits.
  - An Assassin's Eviscerate lands, and Vanish leaves it hidden and evading.
  - An Archer's bow abilities are refused without a bow. With one, Crippling Shot hamstrings, Steady
    Aim applies, and Rain of Arrows hits three times.
  - The Rogue's Ranger has the core but not Pinning Shot. Snare Trap pins, and Venom Arrow poisons.

## Milestone 8: Damage over time

The rules are in [COMBAT.md](../COMBAT.md#damage-over-time).

**Code:**
- **The stat:** `dot_resist`, 0 for every player (`player_stats`), counted up to 0.6
  (`kMaxDotResist`).
- **Statuses:** `ticksDamage` says whether a status ticks damage. `StatusSet::apply` takes a
  `durationScale` for the duration it starts, refreshes or stacks with.
  `GameServer::applyStatus` passes `dotDurationScale` of the bearer's stats for those statuses.
- **Gear names:** an affix named "of ..." goes after the gear's name (`gearName`).
- **The gear roller:** the Guard focus counts `dot_resist`.
- **The Character window:** lists it as "DoT resist" (`statLabel`).

**Data:**
- **The Paladin core:** 0.25.
- **Talents:** Hardy (Path of Might) gains 0.05 a rank, Bulwark (House of Light) 0.1, and Antidote
  (Defenders of the Wilds) is 0.1 a rank in place of milestone 7's ward.
- **The affix:** `fortitude`, "of Fortitude", +0.1 on the off hand, helm, chest, legs and boots.

**Not in it:**
- **Creatures** have no `dot_resist` of their own. The stat works on them if a status gives it.
- **Gear sets** (milestone 9) didn't give it yet. Milestone 9's Vigilant set gives 0.1 for four pieces.

**Tests:**
- **`test_combat`:** which statuses tick damage (heals, stuns, roots and slows don't), the scale
  and its cap, and the scaled duration on apply, refresh and stack, with ticks unchanged.
- **`test_classes`:**
  - Every player has the stat at 0, and the Paladin core 0.25 for all three Paladins.
  - The three talents.
  - The affix: armour only, Guard, named "Stalwart Helm of Fortitude", and its stat.
- **`test_combat_loopback`, over ENet (port 27354):**
  - A Fighter has none. As a Paladin it has 0.25, on the server and in its own client's stats.
  - In a duel, a Rogue's Poison Blade (8 s) lasts 6 s on it.

## Milestone 9: Gear sets

The rules are in [ITEMS_AND_CRAFTING.md](../ITEMS_AND_CRAFTING.md#gear-sets).

**Code:**
- **Data:** a `sets` section (`SetDef`: `affix`, `seal`, `level`, `bonuses` keyed by pieces worn,
  each `flat`, `percent` and an optional `script`). `ItemDatabase::set`, `sets` and `setOfAffix`.
  Load errors: an unknown or shared affix, one without `slots`, an unknown seal, a bad level, no
  bonuses, a bad piece count, and a rune that names a set affix.
- **The stat pipeline:** `setPieces` counts the worn, unbroken pieces of each set; `playerStats`
  adds every reached bonus's flat stats before percentages and its percent with the affixes', then
  runs bonus scripts' `modifyStats` after the gear and affix hooks.
- **The roller:** `GearRoll::set` puts the set's affix first (an error for a slot the set lacks);
  ordinary rolls never pick a set affix. `applyAffix` refuses one.
- **The Artificer:** `Commission` takes an optional fifth int, the set's index. From the set's
  level it takes the seal in place of the voucher. Its window gains a Set row (None and the four,
  each with the seals you hold); a set greys out the slots it has no piece for.
- **The tooltip:** a set piece lists its set, the pieces you wear and each bonus, marked
  "(active)" when reached.
- **No protocol bump:** the set rides as an extra int, and the client works out the bonuses from
  its own data.

**Data** (`assets/data/items/sets.json`):
- **Four sets,** one per base class: Vigilant, Magus, Devout and Shadow (the table in
  ITEMS_AND_CRAFTING.md), each with its affix and a seal.
- **Seals** drop from the Barrow King (level 20), one in 14 per roll for each.
- **The Artificer's window** (`assets/ui/screens/artificer.json`) gains the Set row.

**Not in it:**
- **Gear drops:** loot only carries stacks, so creatures drop seals and the Artificer makes the
  pieces.
- **More level 20 creatures:** the Barrow King was the only one. Milestone 10's creatures drop
  seals too.
- **Scripted bonuses:** the hook is there, but no shipped set uses one; milestone 11 adds them.
- **Icons:** the seals reuse existing icons (eye-shield, crystal-ball, ankh, hood).

**Tests:**
- **`test_items`:**
  - On small data: parsing and sorted bonuses, every load error, pieces worn (broken ones don't
    count), the 2 and 4 piece bonuses with flat before percent, runes refused, the roller with
    and without a set, and its refusals.
  - The shipped sets: four or more Artificer slots each, known stats, seals, the Barrow King's
    loot, names, and four Vigilant pieces' stats.
- **`test_factions`, over ENet (port 27355):** the level, seal, slot and set refusals; a Vigilant
  helm and boots for two seals, an ordinary ring still for a voucher; wearing both gives 6 armour
  on the server and in the client's stats.

## Milestone 10: Levels 21-30

The rules are in [AI_AND_NAVIGATION.md](../AI_AND_NAVIGATION.md#wandering-mobs).

**Already there:** milestone 1 set the cap to 30 and the XP steps (1 770 to 3 840).

**Code:**
- **Biome mobs:** `min_distance` (metres from the world's centre) and, in cave lists,
  `min_depth` (metres under the surface). Load errors for negatives and for `min_depth` on the
  surface.
- **The pick:** `pickBiomeMob` leaves out the entries the spot doesn't reach and picks by weight
  among the rest. The spawner measures the spot's distance and, in caves, its depth.

**Data:**
- **Nine creatures** (`creatures.json`), cloned from the nearest existing ones and on their
  curve: Rime Stalker (21) and Glacier Ogre (25) in the snow, Storm Archer (22) and Storm Reaver
  (24) in the mountains, Tomb Guardian (23) and Dune Sorcerer (26) in the desert, from 600 m and
  1 000 m out; Deep Troll (27), Deep Wight (28) and Bone Colossus (30) in every biome's caves,
  from 24, 32 and 44 m deep.
- **Storm Arrow** (`abilities/creatures.json`): 34 damage, so the archer keeps up (bandit
  arrows do 9 at any level).
- **Loot:** `remote_drops` and `deep_drops`, gold, gravesteel, gems and the four seals.

**Not in it:**
- **New models:** they reuse the wolf, humanoid, skeleton and ork models with new colours and
  sizes. New looks are for the art agent.
- **Level 29:** no creature is level 29; the Bone Colossus (30) is the toughest.
- **Dungeons and bosses past 20** are Stage 15's.
- **Balance:** the numbers follow the curve; milestone 12 duels them against each class.

**Tests:**
- **`test_wandering`:**
  - The new keys and their errors, and the pick with and without remote and deep entries.
  - The shipped cap and XP steps; the nine creatures' levels, loot with seals, places (600 m
    or 24 m deep at least), and that they outclass the level 18 Mountain Reaver.
  - Nothing above level 20 near the start or in shallow caves, and every cave list has the deep
    ones.
  - The spawn tests now check each wanderer fits its spot's distance and depth.

## Milestone 11: Lua and the Editor

The rules are in [CLASSES_AND_ABILITIES.md](../CLASSES_AND_ABILITIES.md#keystones) and
[TOOLS_EDITOR.md](../TOOLS_EDITOR.md#classes-tab).

**Code:**
- **Keystones:** a talent's `script`; the server keeps each player's learned keystones and runs
  their `modifyStats` after the set hooks and `onDamageDealt` / `onDamageTaken` after the status
  hooks. The stat limits (move, jump, gather) are now `clampPlayerStats`, applied again after the
  keystones.
- **Set bonus scripts:** `onDamageDealt` as gear's (their `modifyStats` came in milestone 9);
  `activeSetBonuses` lists the bonuses worn.
- **The client** loads set bonus and keystone scripts for tooltips; the Talents tab shows a
  keystone's.
- **The Editor's Classes tab** (`ClassesDocument`, `ClassesTool`).

**Data:** four keystones (Might Unbound, Heart of Flame, Saintly, Cutthroat, all row 5) and the
Vigilant and Devout 4-piece scripts (`assets/scripts/talents/`, `assets/scripts/sets/`).

**Not in it:**
- **A keystone for every tree:** four ship, one a class. Milestone 12 measured without them
  mattering much (they're conditional); more are for later.
- **Editing Lua in the Editor:** the tab names scripts and checks they're there; they're edited
  as files.

**Tests:**
- **`test_classes`:** the script's load errors; over ENet (port 27356), Saintly heals a quarter
  once a minute and Cutthroat adds a quarter below 30%, measured against a 30-power blow, and a
  player without them gets neither.
- **`test_items`:** the two set scripts, only at four pieces.
- **Editor self-test:** classes, talents and sets open with no problems, save and reopen the same
  through the game's readers; bad rows, scripts, set bonuses and affixes are refused and undo;
  every keystone and set bonus script loads with its hooks.

## Milestone 12: Balance and scale

The rules are in [CLASSES_AND_ABILITIES.md](../CLASSES_AND_ABILITIES.md#balance) and
[LOAD_TESTING.md](../LOAD_TESTING.md).

**The balance test (`test_balance.cpp`):**
- **What it runs:** every specialisation's bot against a training dummy at 10 (its tier 2), 20 and
  30, over ENet. The server's clock runs flat out, so all 19 take about 25 s.
- **Its report:** damage, threat and healing a second, and the bands each role must sit in.
- **When it runs:** the full sweep is skipped in the normal run (`--no-skip` to run it); a quick
  Cleric version always runs.
- **The first report's outliers:** the Fighter's specialisations at about 0.56 × the median at 20,
  and the Pyromancer at about 1.7 × at 30. Eight numbers changed (the table in
  CLASSES_AND_ABILITIES.md), and every specialisation is now in its band.

**Bots:**
- **Classes:** they take all four, a quarter each.
- **Hiding:** every 20 s a Rogue hides, holds its attacks for 4 s, then strikes. It waits for the
  global cooldown, and a refused hide is tried again 2 s later.
- **Counts:** the bot summary counts the hides, and the server CSV has `hidden_players`.

**Load test (`run_load_test.ps1 -Combat`):**
- **Start level:** characters start at level 10 (`--start-level 10`, now accepted by Release
  servers with the arena on).
- **New characters:** the server leaves out the Stage 4 bot files (`--no-legacy-import`). Before
  this, every new data folder took them in, so load-test bots logged in as the same old Fighters,
  Mages and Healers and never chose a class.
- **`GameServer::threatOn`** reads a creature's threat on a player (for the balance test).

**128 bots, 90 s, `-Combat`, Release (dev machine):**

| Target | Result |
|---|---|
| tick average | 9.03 ms (≤ 10) |
| tick p99 | 21.23 ms (≤ 25), max 40.8 |
| downstream per player | 16.6 KB/s (≤ 32) |
| upstream per player | 3.1 KB/s (≤ 4) |
| classes | 32 of each, level 10 |
| hides | 137 went off; 10 players hidden in an average second, 22 at most |

**Not in it:**
- **Group balance:** tanks holding threat against several players, healers healing others, and
  AoE against crowds. The test is one player against one dummy.
- **Gear:** every bot fights with a plain weapon.
- **PvP:** duels between classes. The dummy measures output, not who wins.

**Tests:**
- **`test_balance`:**
  - The quick Cleric sweep (damage, threat and healing, all growing from 10 to 20).
  - The full sweep (skipped).
  - Four combat bots take four classes, the Rogue hides and comes out to fight (ports 27357-27359).

## Milestone 13: wrap-up

**Play test:** [STAGE_14_PLAYTEST.md](STAGE_14_PLAYTEST.md) checks the Definition of Done by hand
with new characters. It covers:
- **Classes:** the class picker, the Rogue's kit, and Hide against players and creatures.
- **Choices:** paths and talents at 10, specialisations at 20 and the cap at 30.
- **Shared kits:** the Ranger from the Fighter and the Rogue, and the Divine Paladin.
- **Talents:** a Mage's second school, and resets at the Guildmaster.
- **Combat:** DoT resist, gear sets from the Artificer, the level 21-30 creatures and keystones.
- **Saves** and **the Editor's Classes tab.**

**Wire and save versions:**
- **Protocol:** v21 covers the stage, as planned. It is now v22, from another agent's lootable
  corpses.
- **Schema:** v17 (`characters.talents`), as planned.
- **Old saves:** a Stage 13 save loads, with its specialisation cleared and the path choice open
  (`test_classes`).

**Found while wrapping up:**
- **No way to level 30 quickly.** The Dev panel stopped at **Level 20**. It now has **Level 30**.
- **No class's weapon or seals at spawn.** The Rogue needs a dagger, the Archer a bow and the Mage
  a staff. Set pieces need seals from level 20 creatures, one in 14 per roll.
  - `--demo-gear` (`play_test.bat gear`) now also puts a dagger, a bow and a staff in the bag,
    and four of each set's seal.

**`play_test.bat`:** its notes name Level 30, the gear kit's additions and this play test.

**The open questions keep the proposed answers**, which the data can change:
- **Defenders of the Wilds** is both the Healer's House of Nature and the Rogue's Guild.
- **Talent points:** one a level from 10.
- **Hidden in PvP:** players outside the party see a hidden player within 8 m.
- **Resets:** 5 / 20 / 40 gold × level, doubling within a day.

## Notes for Stage 15

**Stage 15: Content** (mounts, fishing, more dungeons, world bosses and group loot); Online
Readiness is Stage 16. Left from this stage:
- **Art:** listed under [Art for the art agent](#art-for-the-art-agent): the dagger model, the
  Rogue's look, effects for Hide, Backstab and Smoke Bomb, ability and talent icons, the level
  21-30 creatures' looks and the seals' icons.
- **Keystones:** four trees have one (milestone 11); the others' row 5 is stats.
- **Dual wielding:** two daggers need an off-hand weapon rule (milestone 3).
- **Group balance:** tanks against several players, healing others and AoE against crowds aren't
  measured; `test_balance` is one player against one dummy (milestone 12).
- **Content past 20:** the level 21-30 creatures are wanderers only. Dungeons and bosses for them
  are Stage 15's.
- **A stamp check fails:** since the asset commit "lava", `crypt_entrance.stamp.json` uses marker
  types the Editor's stamp check refuses (`test_edit_stamp`, "every shipped stamp opens"). It
  isn't this stage's: the stamp's owner should fix the data or the check.

## Art for the art agent

- A dagger model (each material), and the Rogue's starter look.
- Ability effects reuse today's VFX where they fit (tinted); new ones only for Hide (a fade),
  Backstab and Smoke Bomb.
- Icons for the new abilities and talents.
- Looks for the level 21-30 creatures (milestone 10), which reuse today's models; and icons for
  the four set seals (milestone 9).

## Open questions

- **Names:** the Rogue's and the new abilities' names above are placeholders, to change in the
  data. Should "Defenders of the Wilds" be the Healer's House of Nature (as the features plan
  has it) as well as the Rogue's Guild? Proposed yes, the same order of rangers and druids.
- **Talent points:** one a level from 10 (21 at 30). One every two levels (11) makes each point
  weigh more but the trees smaller.
- **Hidden in PvP:** players outside the party don't see a hidden player beyond 8 m. Tighter (no
  snapshots at all) stops a modified client seeing them; looser is easier to read.
- **Respec costs:** 5 / 20 / 40 gold × level, doubling within a day. At level 30, a full reset is
  1 200 gold.
