# Stage 4: Combat, Classes & Abilities

**Definition of Done:** players pick a starter class, progress into a specialization, use
Lua-scripted abilities, and fight test targets and enemies with responsive feedback and
server-authoritative damage.

Decisions with the project owner: three specializations per starter class, chosen at level 10
(cap 20); action aim with a soft lock; training dummies plus simple brutes (real AI is Stage 5);
a JSON character file until SQLite (Stage 6).

## What was built

| Area | Where | Notes |
|---|---|---|
| Combat rules | `bq/combat/Combat`, `CombatData` | damage formula, mitigation, crits, blocks, heals; vitals and regen; status sets (stacking, ticks, shields, control, reflect); position history; geometry |
| Combat data | `assets/data/{classes,abilities,statuses,creatures}` | 12 classes, 33 abilities, 19 statuses, 5 creatures, XP curve; validated at load |
| Server combatants | `bq/sim/GameServerCombat`, `CombatState.h` | EnTT registry of players and creatures; hit pipeline; threat; death, loot, XP; respawn; dummies and brutes; arena |
| Abilities | `bq/sim/GameServerAbilities` | cast validation, cast times, channels, interrupts; melee arcs with lag compensation; projectiles; ground AoE; dash; soft lock; Lua hooks and combat API (ADR-0016, ADR-0017) |
| Characters | `bq/sim/GameServerCharacter` | class, specialization, level, XP, known abilities, class stats; character file with the action bar (ADR-0018) |
| Movement | `bq/sim/PlayerSim`, `Prediction` | block (half speed) and dodge (4.5 m, invulnerable) in the shared controller, predicted exactly; dead / stunned / rooted can't move |
| Protocol v6 | `bq/net/CombatMessages`, `GameMessages` | entity health and state, creatures, own vitals and dodge state, 7 combat messages, 6 actions |
| Client | `src/client/CombatUI.cpp` and others | casting from the bar and left click, soft lock, player / target frames, cast bar, cooldowns, floating numbers, hit flashes, telegraphs, statuses, death, class picker, Character window (P), abilities in the Actions window (K), creatures and projectiles drawn |
| Gear | `assets/data/items` | bow and staff (weapon kinds `bow` / `staff`), shield marked `shield` |
| Bots and load | `BotClient --combat`, `run_load_test.ps1 -Combat` | bots pick a class and fight; arena ring of 40 creatures |
| Lua | `assets/scripts/abilities/` | Charge, Taunt, Riposte, Ice Lance, Purify, Spirit Ward, Retribution |

## Tests

| File | Covers |
|---|---|
| `test_combat.cpp` | formulas, arcs and block arc, ray/box geometry, vitals, statuses (stacks, ticks, shields, stun/root/silence, modifiers, taunt, heals), history and rewind, data parsing and validation errors |
| `test_prediction.cpp` (extended) | dodge and block over a lossy, jittery link: 4 dodges, 0 corrections; dodge distance, cooldown, stamina, block speed, immobile |
| `test_combat_loopback.cpp` | brutes replicate as creatures, telegraph and hit, blocking softens hits, death and respawn, Dev commands gated; classes, Strike / Cleave / cooldowns, unknown and weapon-gated abilities refused, Arcane Bolt cast time + soft-locked projectile, healing an ally, Renew level gate and self-cast, XP from a kill, Dev level, specialization, Whirlwind channel ticks, dummies don't die, character restored after reconnecting |
| `test_action_bar.cpp` (updated) | ability entries; the new default bar |
| `test_item_messages.cpp` (updated) | message type 29 is now known, 30 isn't |

Debug, Dev and Release: 127 test cases, 60,610 assertions, all passing; zero warnings in our code.

## Load test (Release, 128 combat bots, 90 s, `-Combat`)

| Metric | Result | Target |
|---|---|---|
| tick avg / p99 / max | 5.61 / 15.77 / 42.5 ms | 10 / 25 ms |
| down / up per player | 9.20 / 3.24 KB/s | 32 / 4 KB/s |
| combat | 4,856 casts (456 refused), 3,330 hits dealt, 181 taken, 3 deaths | |

PASS. Upstream rose from ~2.4 KB/s (casts are reliable messages) but stays under 4.

## Bugs found and fixed during the stage

- **Line of sight stopped at flowers:** the voxel raycast counts every rendered, non-replaceable
  block, including gatherable plants. Combat raycasts now use `solidOnly`, which only stops at
  blocks with collision.
- **Stationary bots turned toward a waypoint every frame**, so a test bot couldn't face what it
  was blocking. Stationary bots now keep the yaw they're given.
- **Release servers ignored `--combat-arena`:** it was inside the Dev-only flags, so the first load
  test had no creatures. The arena flags are accepted by every build now.
- **The client cast in front of nothing in third person:** the aim direction is now shared by
  block targeting and casting (`aimDirection`).

## Play test (project owner, 2026-12-01)

Ran the play-test case (STAGE_4_PLAYTEST.md) in the real client: attacked the dummies, was killed
by a brute and killed one; the red telegraph read well. Feedback: it wasn't clear which mob was
targeted. Changed in response:

- **Current target** separate from hover: click a mob, press **Tab** (enemies in front within
  40 m, nearest first, cycling), or hit something with nothing selected; **Esc** clears; it drops
  when the mob despawns or is 60 m away.
- It gets a pulsing ground ring (red enemy, green ally), a bobbing marker above its nameplate, a
  red / green framed nameplate drawn above all others, and a framed target frame. Hover (under the
  cursor) gets a thin yellow ring and nameplate frame; the target frame shows hover only when
  nothing is targeted, labelled as such.
- Abilities use the mob under the cursor first, else the current target if it's in range: the
  client then aims the request at it, so the server's soft-lock cone accepts it (range and line of
  sight are still checked).

The project owner then re-tested targeting and ran the rest of the play-test case: sections D-G
(specialization and the Lua Charge ability, Mage and Healer including healing a second client,
the second client's view, and persistence across a server restart) all passed. **Every section of
the play-test case has now passed by hand; Stage 4 is done.**

## Known limits

Avatars have no animation (Stage 7), so swings and casts show only as cast bars, numbers and
flashes.

## Not in this stage

Duels and parties (Stage 6), creature abilities and pathfinding (Stage 5), animation (Stage 7),
saving inventories (Stage 6). Tier 3 classes are allowed by the data model but not offered in the
UI.
