# Classes and abilities (Stage 4)

Data in `assets/data/{classes,abilities,statuses,creatures}/*.json` (any file may hold any
section), loaded into `CombatDatabase` (`bq/combat/CombatData`) and cross-validated at load: bad
data stops the server and client from starting, with the file and reason. Optional Lua scripts
in `assets/scripts/abilities/` add behaviour (ADR-0017).

## Tree

| Starter (tier 1, pick on first join) | Specializations (tier 2, choose at level 10) |
|---|---|
| Fighter (stamina) | Guardian, Berserker, Duelist |
| Mage (mana) | Pyromancer, Frostweaver, Arcanist |
| Healer (mana) | Cleric, Druid, Warden |

Level cap 20. XP comes from kills (creature `xp`); levels heal you. Each class grants abilities at
set levels; every character also knows the weapon basics **Strike** (melee; fists work),
**Shoot** (bow) and **Bolt** (staff). Left click in the world uses the basic attack for what you
hold.

Characters are saved by name in `cache/server/characters/<name>.json` (class, specialization,
level, XP, action bar; ADR-0018). Dev servers (`--dev-commands`) allow changing class and
specialization, setting the level and resetting; `--start-level N` sets new characters' level.

## `progression`

`level_cap`, `spec_level`, `global_cooldown` (s), `xp_to_next` (one entry per level below the cap).

## `classes`

`id`, `name`, `description`, `tier`, `parent` (tier 2+), `unlock_level`, `resource`
(`stamina`/`mana`), `color`, `stats` (at level 1) and `per_level` (added per level above 1),
`abilities: [{level, ability}]`. A specialization's stats and abilities add to its parent's.

## `abilities`

| Field | |
|---|---|
| `kind` | `melee_arc`, `projectile`, `ground_aoe`, `self`, `targeted`, `dash`, `self_aoe` |
| `icon` | RPG Awesome name for the action bar and the Actions window (Stage 6B; see ITEMS_AND_CRAFTING.md); drawn in the ability's `color` |
| `targets` | `enemy` (default), `ally` (any player; falls back to yourself), `self` |
| `resource`, `cost` | paid when it goes off (channels: up front) |
| `cooldown`, `global_cooldown` | the 1 s global cooldown applies unless `false` |
| `cast_time` / `channel` + `tick_interval` | moving > 0.4 m, stuns and (for magic) silences interrupt; `self_aoe` channels allow moving |
| `range`, `arc`, `radius`, `delay`, `speed`, `gravity`, `dash_distance` | geometry per kind |
| `power`, `coeff`, `damage_type`, `heals`, `threat` | see COMBAT.md |
| `statuses`, `self_statuses` | applied to what it hits / to the caster on cast |
| `weapon` | `melee`, `bow`, `staff`, `shield` or empty |
| `script` | Lua hooks below |
| `anim` | Stage 7: the clip casters play (a name in their clip folders); default `attack`, `shoot` or `cast` by kind (MODELS_AND_ANIMATION.md) |

## `statuses`

`duration`, `harmful`, `flat` / `percent` stat modifiers, `tick_interval` + `tick_power` +
`tick_coeff` + `tick_type` / `tick_heals`, `stacking` + `max_stacks`, `stun`, `root`, `silence`,
`taunt`, `invulnerable`, `absorb` + `absorb_coeff`, `reflect`, `color`, `description`.

## `creatures`

`dummy`, `hits_back`, `health`, `armor`, `ward`, `level`, `damage`, `attack_range`, `attack_arc`,
`windup`, `attack_interval`, `move_speed`, `aggro_radius`, `leash_radius`, `reset_after`, `xp`,
`respawn_seconds`, `loot`, `size`, `color`. Stage 7: `model` (how clients draw it: `assets/models/<id>.bqmodel`;
empty draws boxes of `size`), `scale` (> 0, default 1) and `clips` (animation folders searched in
order; default the model's own folder, then `humanoid`). See MODELS_AND_ANIMATION.md.

## Lua (server)

Ability hooks, on the module the `script` returns:

| Hook | Called | Can |
|---|---|---|
| `canCast(ctx)` | before anything is spent | return `{ "reason" }` to refuse |
| `onCast(ctx, values)` | when it goes off (`values.x/y/z` = aim point) | anything via the API |
| `modifyDamage(ctx, values)` | per target, before the hit | change `values.power`, `values.coeff` |
| `onHit(ctx, values)` | per target, after (`values.amount`) | anything via the API |

`ctx = { player, ability, target }`. Combat API: `bq.entity(id)`, `bq.damage(src, dst, amount
[, "magic"])`, `bq.heal(src, dst, amount)`, `bq.applyStatus(dst, id [, caster])`,
`bq.removeStatus(dst, id)`, `bq.hasStatus(id, status)`, `bq.purge(id [, harmful])`,
`bq.entitiesInRadius(id, r, "enemy"|"ally"|"any")`, `bq.knockback(creature, from, strength)`.
Events: `OnCreatureKilled`, `OnClassLevelUp`, `OnPlayerDied`, `OnAbilityCast`. Scripts hot-reload
on Dev servers like the rest.

Shipped scripts: Charge and Retribution (`canCast`), Riposte and Spirit Ward (`onCast`), Ice Lance
(`modifyDamage`), Taunt and Purify (`onHit`).

## Adding things

- **An ability:** add it to an `abilities` file, grant it from a class at a level. Most need no
  code; add a `script` for special rules.
- **A specialization:** a `classes` entry with `tier: 2`, `parent`, `unlock_level` >= `spec_level`.
- **A third tier:** a class with `tier: 3` and a tier 2 parent; the data model allows it (the
  client's Character window only offers tier 2 choices so far).
