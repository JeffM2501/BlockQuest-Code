# ADR-0017: Abilities are data over a few C++ kinds, with Lua hooks

**Status:** accepted (Stage 4, 2026-12-01)

**Context.** Twelve classes need dozens of abilities now and many more later, written by
designers. Some abilities are plain ("hit everything in a cone for X"), a few need rules
("double damage to frozen targets", "only with an enemy nearby"). Running every ability as Lua
would cost a script call per hit for 128 players; hard-coding them would put content in C++.

**Decision.**
- Seven **ability kinds** in C++ (`melee_arc`, `projectile`, `ground_aoe`, `self`, `targeted`,
  `dash`, `self_aoe`) cover targeting, geometry, casting and channelling. Everything else is
  data: cost, cooldown, cast time, range, power/coefficient, damage type, statuses applied.
- **Statuses** are data too (modifiers, ticks, control, shields, reflect), so most buffs and
  debuffs need no code.
- An ability may name a **Lua module** with `canCast`, `onCast`, `modifyDamage` and `onHit` hooks
  and the sandboxed combat API (`bq.damage`, `bq.heal`, `bq.applyStatus`, `bq.purge`,
  `bq.entitiesInRadius`, ...). Hooks only run for abilities that have them.
- Classes are data: tier, parent, unlock level, stats per level, abilities per level.
- Ids go on the wire as 32-bit hashes (like items, ADR-0014); content loading rejects collisions.

**Consequences.**
- A new ability is a JSON entry (plus, rarely, a short script); balance changes need no build.
- New targeting shapes still need a C++ kind (e.g. chain lightning, a cone projectile).
- Stage 5 bosses can reuse the same kinds and hooks for creature abilities.
