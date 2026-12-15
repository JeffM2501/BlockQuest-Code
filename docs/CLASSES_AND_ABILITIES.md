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

| Starter (tier 1, pick on first join) | Specializations (tier 2, choose at level 10) |
|---|---|
| Fighter (stamina) | Guardian, Berserker, Duelist |
| Mage (mana) | Pyromancer, Frostweaver, Arcanist |
| Healer (mana) | Cleric, Druid, Warden |

Level cap 20. XP comes from kills (creature `xp`); levels heal you. Each class grants abilities at
set levels; every character also knows the weapon basics **Strike** (melee; fists work),
**Shoot** (bow) and **Bolt** (staff), and **Recall** (home to the bind point;
[WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#recall)). The basics have no bar buttons of their
own: the **Auto Attack** action (the bar's first button; right click an enemy) repeats the one for
what you hold at your current target. Left click only selects.

A specialization's stats and abilities add to its parent's. The data model allows a third tier (a
class with `tier: 3` and a tier 2 parent), but the client's Character window only offers tier 2
choices so far.

Class, specialization, level, XP and the action bar are saved with the character in the game
database ([PERSISTENCE.md](PERSISTENCE.md); ADR-0018 for what a character holds, ADR-0022
for the database). Dev servers (`--dev-commands`) allow
changing class and specialization, setting the level and resetting; `--start-level N` sets new
characters' level.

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
