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

Three tiers (Stage 14, [STAGE_14.md](stages/STAGE_14.md); the Rogue comes in its milestone 3):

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
