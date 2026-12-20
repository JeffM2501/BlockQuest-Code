# Classes and abilities

Data in `assets/data/{classes,abilities,statuses,creatures}/*.json` (any file may hold any
section), loaded into `CombatDatabase` (`bq/combat/CombatData`) and cross-validated at load: bad
data stops the server and client from starting, with the file and reason. Optional Lua scripts
in `assets/scripts/abilities/` add behaviour (ADR-0017).

**Adding or changing** an ability, class, specialization, status or creature, with every field,
its default and the load error a mistake gives, is in the Engineering Guide:
[5.6 Abilities and classes](ENGINEERING_GUIDE.md#56-abilities-and-classes),
[5.7 Other systems](ENGINEERING_GUIDE.md#57-other-systems) (statuses),
[5.2 Creatures and AI](ENGINEERING_GUIDE.md#52-creatures-and-ai) and the ability hooks in
[4.4](ENGINEERING_GUIDE.md#44-hook-modules). The damage formula is in [COMBAT.md](COMBAT.md).

## Tree

Three tiers (Stage 14, [STAGE_14.md](stages/STAGE_14.md)):

| Starter (tier 1, pick on first join) | Path, House or School (tier 2, level 10) | Specialization (tier 3, level 20) |
|---|---|---|
| Fighter (stamina) | Path of Might | Mercenary, Knight |
| | Path of Discipline | Paladin\*, Monk |
| | Path of Nature | Ranger\* |
| Mage (mana) | School of Fire | Pyromancer |
| | School of Frost | Frostweaver |
| | School of Arcana | Arcanist |
| | Path of Might | Spellsword |
| | Path of Discipline | Arcane Archer |
| Healer (mana) | House of Light | Cleric, Divine Paladin\* |
| | House of Nature | Druid, Wild Paladin\* |
| | Elementalists | Shaman |
| Rogue (stamina) | Thieves Guild | Thief, Assassin |
| | Defenders of the Wilds | Ranger\* |
| | Path of Discipline | Archer |

\* Shared kits: the three Paladins add `paladin_core` (with 0.25 `dot_resist`, which shortens
[damage over time](COMBAT.md#damage-over-time)), the two Rangers `ranger_core`. Every line is
complete ([The Fighter](#the-fighter), [The Mage](#the-mage), [The Healer](#the-healer),
[The Rogue](#the-rogue)).

Level cap 30. XP comes from kills (creature `xp`); levels heal you. Each class grants abilities at
set levels; every character also knows the weapon basics **Strike** (melee; fists work),
**Shoot** (bow) and **Bolt** (staff), and **Recall** (home to the bind point;
[WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#recall)). The basics have no bar buttons of their
own: the **Auto Attack** action (the bar's first button; right click an enemy) repeats the one for
what you hold at your current target. Left click only selects.

Each tier's stats and abilities add to the one above it, with its kit's. The Character window (P)
offers the next choice when it opens ("Choose your path", then "Choose a specialization"); without
Dev commands each is made once. A character saved with a specialization that's no longer offered
(Stage 13's Guardian, Berserker, Duelist, Warden and the others) keeps its class and level, loses
that line's abilities (and their bar buttons), and chooses again.

Class, specialization, level, XP and the action bar are saved with the character in the game
database ([PERSISTENCE.md](PERSISTENCE.md); ADR-0018 for what a character holds, ADR-0022
for the database). Dev servers (`--dev-commands`) allow
changing class and specialization, setting the level and resetting; `--start-level N` sets new
characters' level.

## The Fighter

Stage 14 milestone 4. Stamina; sword and shield, or fists, or a bow for the Ranger. Abilities in
`assets/data/abilities/fighter.json`, the shared cores' in `kits.json`:

| Level | Line | Ability | What it does |
|---|---|---|---|
| 1 | Fighter | Cleave | a wide melee sweep |
| 2 | | Shield Bash | stuns the enemy in front briefly |
| 3 | | Hamstring | Hamstrung: half speed for 4 s |
| 4 | | Charge | rush 8 m and daze what you reach |
| 6 | | War Cry | 20% more damage for 8 s |
| 8 | | Endurance | 30 more stamina, cheaper sprinting for 20 s |
| 10 | Path of Might | Sunder | Sundered: 10% less armour for 10 s, stacking 3 times |
| 14 | | Execute | three times as hard below 30% health (`scripts/abilities/execute.lua`) |
| 20, 24 | Mercenary | Whirlwind, Rage | a moving spin; more damage, less armour |
| 20, 24 | Knight | Taunt, Shield Wall | forces an enemy onto you; half damage for 6 s |
| 10 | Path of Discipline | Riposte | parry for 1.5 s, striking back |
| 14 | | Lunge | dart forward, leaving a bleed |
| 20, 24 | Monk | Flurry, Inner Calm | three blows in 1.5 s (stand still); 20% less damage and a heal over 10 s |
| 20, 24 | Paladin (core) | Lay on Hands, Consecration | a great heal within 6 m, once a minute; holy damage within 4 m |
| 28 | Paladin (Fighter) | Judgement | a heavy blow that stuns |
| 10 | Path of Nature | Barkskin | 30% more armour for 12 s |
| 14 | | Wild Mending | a heal every 2 s for 12 s |
| 20, 24 | Ranger (core) | Aimed Shot, Hunter's Mark | a 1.5 s bow shot at 1.6× coefficient; the target takes 15% more from everyone for 15 s |
| 28 | Ranger (Fighter) | Pinning Shot | a bow shot that roots for 2 s |

**Shared cores:** a shared specialization's two core abilities come from its kit at 20 and 24;
its base class adds a third at 28. Lay on Hands, Consecration and Hunter's Mark cost no stamina or
mana, so they fit every class that shares them; Aimed Shot costs stamina (Fighters and Rogues). The
Healer's Paladins add theirs at 28 too ([The Healer](#the-healer)).

**Talent trees** (`talents.json`): Path of Might has Brawn, Iron and Fury (milestone 2). Path of
Discipline has Blade (crit, Lunge, attack speed), Poise (sprinting, Riposte, stamina, the Monk's
Flurry and Inner Calm) and Oath (health, armour, healing, the Paladin's Lay on Hands and
Judgement). Path of Nature has Oak (armour, health, Barkskin, Wild Mending), Hunt (crit, the
Ranger's Aimed Shot and Hunter's Mark, Shoot) and Trail (climbing, sprinting, Hamstring, stamina).

## The Mage

Stage 14 milestone 5. Mana; spells, a blade for the Path of Might, a bow for the Path of
Discipline. Abilities in `assets/data/abilities/mage.json`:

| Level | Line | Abilities |
|---|---|---|
| 1-8 | Mage | Arcane Bolt 1, Blink 2, **Frost Bolt** 3 (chills), Flame Burst 4, Mana Shield 6, **Meditate** 8 (2.5× mana regeneration for 8 s) |
| 10, 14 | School of Fire | Ignite, Meteor |
| 20, 24 | Pyromancer | **Fire Storm** (a 3 s channelled ground storm that burns), **Combustion** (40% more spell power for 10 s) |
| 10, 14 | School of Frost | Frost Nova, Ice Lance |
| 20, 24 | Frostweaver | **Blizzard** (a 3 s channelled ground storm that chills), **Ice Block** (invulnerable and rooted for 4 s) |
| 10, 14 | School of Arcana | Arcane Barrage, Spell Echo |
| 20, 24 | Arcanist | **Arcane Blast** (2 s cast, 2.2× coefficient), **Arcane Power** (25% more spell power, 10% more damage for 12 s) |
| 10, 14 | Path of Might | **Spellstrike** (magic melee arc), **Arcane Armour** (+15 armour and ward for 30 s) |
| 20, 24 | Spellsword | **Flame Blade** (20% more damage for 10 s), **Blade Nova** (magic damage and a chill within 4 m) |
| 10, 14 | Path of Discipline | **Arcane Shot** (a magic arrow), **Frost Arrow** (chills); both need a bow |
| 20, 24 | Arcane Archer | **Starfall Arrows** (a ground volley after 1 s), **Seeker Arrow** (1 s draw, 2× coefficient); both need a bow |

**The second school:** each School's talent tree has a branch for each other school, tagged
`exclusive: "second_school"`, so points in one lock the other. A branch teaches two **lesser
spells** at rows 1 and 3, weaker than that school's own:

| School | Lesser spells |
|---|---|
| Fire | Scorch (a small burning bolt), Fire Ward (absorbs damage for 10 s) |
| Frost | Frost Snap (a targeted chill), Frost Armour (20% more armour, +10 ward for 30 s) |
| Arcana | Arcane Spark (a quick bolt, no cast time), Mana Surge (2× mana regeneration for 10 s) |

Its other rows add spell power and mana, and strengthen the two spells.

**Talent trees** (`talents.json`): Fire has Flame, Cinder and Hearth; Frost has Ice, Rime and
Stillness; Arcana has Force, Flow and Weave; Path of Might has Edge, Mail and Flame; Path of
Discipline has Aim, Frost and Quiver. Each row 4 or 5 strengthens a specialization's ability.

## The Healer

Stage 14 milestone 6. Mana; heals, wards and a little holy, nature or storm damage. Abilities in
`assets/data/abilities/healer.json`:

| Level | Line | Abilities |
|---|---|---|
| 1-8 | Healer | Smite and Heal 1, Renew 2, **Flash Heal** 3 (instant, small), Purify 4, Second Wind 6, **Sanctuary** 8 (you and allies within 8 m take 15% less damage for 8 s) |
| 10, 14 | House of Light | Holy Shield, Prayer of Healing |
| 20, 24 | Cleric | **Greater Heal** (2.5 s cast, a very large heal), **Divine Hymn** (3 s channel healing allies within 10 m each second) |
| 20, 24, 28 | Divine Paladin | the Paladin core (Lay on Hands, Consecration), then Spirit Ward at 28 |
| 10, 14, 16 | House of Nature | Entangle, Rejuvenate, Sure Grip |
| 20, 24 | Druid | **Wild Growth** (a heal over 10 s on allies within 10 m), **Regrowth** (a heal, then 9 s more) |
| 20, 24, 28 | Wild Paladin | the Paladin core, then Retribution at 28 |
| 10, 14 | Elementalists | **Healing Rain** (3 s channel at a point, healing allies under it), **Lightning Bolt** |
| 20, 24 | Shaman | **Earth Shield** (an absorb and +10 armour on an ally for 15 s), **Thunderstorm** (magic damage and a daze within 6 m) |

**Talent trees** (`talents.json`): House of Light has Grace, Ward and Choir; House of Nature has
Bloom, Thorn and Wander; Elementalists have Water, Stone and Storm. Each row 4 or 5 strengthens a
specialization's ability.

## The Rogue

Stage 14 milestones 3 and 7. Stamina, like the Fighter; fights with fists, daggers or bows. Its
base abilities (`assets/data/abilities/rogue.json`):

| Level | Ability | What it does |
|---|---|---|
| 1 | Stab | a quick melee thrust (3 s) |
| 2 | Backstab | a melee strike, 2.5 times as hard from behind (within 60° of straight behind; `scripts/abilities/backstab.lua`). Creatures face what they fight, so it pays while someone else holds its attention |
| 3 | Poison Blade | a melee nick that applies Poisoned (magic damage each second, stacks 5 times) |
| 4 | Hide | [hidden](#hidden) until broken; ready again 10 s after it ends |
| 6 | Evade | Evading: nothing hits you for 1.5 s (off the global cooldown) |
| 8 | Smoke Bomb | dazes everything within 5 m, which loses track of you (`bq.dropThreat`): Hide then |

**Daggers** (`gear.json` `dagger`, `weapon: "dagger"`): a one-hand weapon of a Dagger Blade
(metal) and a hilt or hide wrap. An iron dagger does about half a sword's damage but swings a
third faster, with a little crit. Daggers count as melee weapons: Strike and every ability that
needs `melee` work with one. The blade's model is a stand-in until the art agent's.

**The Paths and specializations** (milestone 7, also in `rogue.json`; bow abilities need a bow):

| Level | Line | Abilities |
|---|---|---|
| 10, 14 | Thieves Guild | **Garrote** (a melee cut that bleeds), **Cheap Shot** (a melee blow that stuns for 1.5 s) |
| 20, 24 | Thief | **Fan of Knives** (damage to everything within 5 m), **Shadowstep** (an 8 m dash that strikes where it lands) |
| 20, 24 | Assassin | **Eviscerate** (the Rogue's hardest melee blow), **Vanish** (Evading and [hidden](#hidden) at once; once a minute, off the global cooldown) |
| 10, 14 | Defenders of the Wilds | **Snare Trap** (pins everything within 3 m of where you aim for 2 s), **Thorn Arrow** (an arrow that bleeds) |
| 20, 24, 28 | Ranger | the Ranger core (Aimed Shot, Hunter's Mark), then **Venom Arrow** at 28 (an arrow that poisons) |
| 10, 14 | Path of Discipline | **Quick Shot** (a light arrow, ready every 3 s), **Crippling Shot** (an arrow that hamstrings) |
| 20, 24 | Archer | **Rain of Arrows** (3 s channel at a point, hitting everything within 5 m each second), **Steady Aim** (+15% crit and 10% more damage for 12 s; the `steady_aim` status) |

**Talent trees** (`talents.json`): Thieves Guild has Knife, Dirty Tricks and Shadow; Defenders of
the Wilds have Thicket, Thorn and Trail; Path of Discipline has Draw, Quiver and Skirmish. Five
talents a branch; each row 4 or 5 that names a specialization's ability says which one.

### Hidden

A status with `hidden: true` (Hide's `hidden`):
- **Movement:** 70% speed (`percent.move_speed` -0.3).
- **Creatures** notice a hidden player only within 3 m, or 5 m in front of an `alert` creature
  (guards and wolves), against their usual `aggro_radius` (12-18 m). One already chasing you
  loses you when you're further than that.
- **Players** outside your party don't receive you in snapshots beyond 8 m
  (`ReplicationConfig::hiddenRadius`): you vanish from their screen. Nearer, and to your party
  at any distance, you're drawn faint (about 40%), yourself included.
- **Ends** when you attack or cast (anything but Hide), when a blow lands on you (a dodge doesn't
  count), and when you deal with the world: gathering, using a block, placing or picking up a
  prop, talking, binding, trade and duel requests, and opening a vendor, bank, caravan, healer,
  vault, market, bazaar or consignment window. It lasts at most 10 minutes.
- **Cooldown:** an ability that hides you restarts its cooldown when the status ends.

## Talents

Stage 14 milestone 2. From level 10 (`progression.talent_from`) every level
(`talent_every`) gives a **talent point**: 21 at level 30. Points are spent in the tree of the
character's tier 2 class (its Path, House or School), in `assets/data/classes/talents.json`.

- **A tree** has 1-6 branches. Each branch has talents in rows 1-5, each with 1-3 ranks; a rank
  costs a point.
- **Rows:** row r of a branch opens once (r - 1) × 2 points (`talent_row_points`) are in that
  branch. The load refuses a branch whose rows below can't hold that many ranks.
- **Exclusive branches:** branches sharing an `exclusive` tag lock each other once one has a
  point. A Mage's second school (milestone 5) works this way.
- **What a rank does:**
  - `stats` add to the character's.
  - `ability` with `cost`, `cooldown` and `power` changes one ability (-0.15 = 15% less a rank;
    cost and cooldown apply when it's cast, power to its damage or healing).
  - `grants` teaches an ability at the first rank.
- **The Talents tab** (Character window, P) shows the tree, the points, and Learn on each talent
  (greyed, with the reason as a tooltip, when it can't be learned). The server and the window
  share `CombatDatabase::talentBlocker`.
- **Saving:** talents are saved (`characters.talents`, schema v17). At login, a set that no longer
  fits (the tree changed, too many points for the level) is emptied: the points come back. A Dev
  change of tier 2, a new class or a Dev level drop does the same.
- **Shipped trees:** the Fighter's three Paths, the Mage's two Paths, the Healer's three Houses
  and the Rogue's three Paths have three branches of five talents; the Mage's three Schools add
  two second-school branches ([The Fighter](#the-fighter), [The Mage](#the-mage),
  [The Healer](#the-healer), [The Rogue](#the-rogue)).

**Resets at the Guildmaster:** "I'd like to rethink my training" (the dialogue's `respec` action)
opens the Talents tab with three resets while you stay within 8 m (Dev servers: anywhere):

| Reset | Cost (game.json `classes`) |
|---|---|
| Talents | `respec_talents` 5 gold × level |
| Talents and the tier 3 choice (back to your path) | `respec_spec` 20 gold × level |
| Path, specialization and talents | `respec_all` 40 gold × level |

Each reset within a day (`respec_window`, seconds) of the first doubles the next. The gold goes to
the ledger as `respec` ([SOCIAL.md](SOCIAL.md#gold-in-and-out)). The window sends the cost it
showed, and the server refuses if it changed ("It costs 200 gold now").

### Keystones

Stage 14 milestone 11. A talent with a `script` is a **keystone**: besides its `stats`, a Lua hook
module does what data can't ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#44-hook-modules)). The
script must be under `assets:/scripts/` and end in `.lua` (load error otherwise).

- **Hooks:** `modifyStats(ctx, stats)` after the gear, affix and set hooks (then the stat limits
  apply again); `onDamageDealt` and `onDamageTaken(ctx, values)` beside the status hooks, with
  `values.amount` to change; `tooltip(ctx)` for the Talents tab. `ctx` has `player`, `talent`,
  `rank`, and for damage `other`, `type` and `over_time`.
- **Who runs them:** the server, for each talent learned with a script (refreshed when talents
  change). The client loads the same modules only for their tooltips; the Talents tab writes
  "Keystone:" before the description.

| Keystone | Tree, branch | Script |
|---|---|---|
| Might Unbound | Fighter, Path of Might, Brawn | below 35% health, 20% more damage |
| Heart of Flame | Mage, School of Fire, Flame | 15% more magic damage to a burning target |
| Saintly | Healer, House of Light, Grace | a blow that would leave you below 30% health first heals you for a quarter, once a minute |
| Cutthroat | Rogue, Thieves Guild, Knife | 25% more physical damage to a target below 30% health |

Tests: `test_classes.cpp` (the script's load errors; over ENet, port 27356, Saintly's heal and its
minute, and Cutthroat's bonus only below 30%, against a player without them); the Editor's
self-test loads each keystone and set bonus script and checks its hooks.

## How an ability goes off

The server validates every cast (ADR-0017, `GameServer::castBlocker`): the caster is alive, not
stunned, not silenced (for magic, heals and mana costs) and not already casting; the ability and
global cooldowns are over; the caster holds the weapon it needs and has the resource; then the
script's `canCast` may refuse with a reason. Targets are picked on the server, where range and
line of sight apply. A cast with
a `cast_time` or `channel` is interrupted by moving more than 0.4 m, stuns and (for magic)
silences; `self_aoe` channels allow moving. The cost is paid when it goes off (channels: up
front). Hits are resolved per `kind` (`melee_arc`, `projectile`, `ground_aoe`, `self`,
`targeted`, `dash`, `self_aoe`), rewound for lag as described in [COMBAT.md](COMBAT.md). The
`anim` clip casters play is chosen and fitted as in
[MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md#clips).

Shipped ability scripts: Charge and Retribution (`canCast`), Riposte and Spirit Ward (`onCast`),
Ice Lance (`modifyDamage`), Taunt and Purify (`onHit`).
