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

Three tiers (Stage 14, [STAGE_14.md](stages/STAGE_14.md); the Rogue's Paths come in its milestone 7):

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
| Rogue (stamina) | (milestone 7) | |

\* Shared kits: the three Paladins add `paladin_core`, the Ranger `ranger_core` (more Rangers come
with the Rogue). Many of the new entries have no abilities of their own yet: milestones 4-7 add
them.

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

## The Rogue

Stage 14 milestone 3. Stamina, like the Fighter; fights with fists, daggers or bows. Its
abilities (`assets/data/abilities/rogue.json`):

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
- **Rows:** row r of a branch opens once (r - 1) × 3 points (`talent_row_points`) are in that
  branch.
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
- **Shipped trees:** Path of Might (the Fighter) has Brawn, Iron and Fury, five talents each. The
  other trees come with their classes' milestones.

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
