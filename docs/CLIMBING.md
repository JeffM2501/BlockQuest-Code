# Climbing and movement stamina

Players can climb rough walls for as long as their stamina lasts. Sprinting costs stamina too.
Gear, spells and class features change how much stamina there is, how fast it comes back, and
what climbing and sprinting cost.

Code:
- `bq/physics/CharacterController` (movement on the wall);
- `bq/physics/VoxelCollision` (`climbableWall`, `climbDirection`);
- `bq/combat/Combat` (`payMoveStamina`);
- `GameServer::tickMoveStamina` (`GameServerCombat.cpp`).

Tests: `test_climbing.cpp`.

## Climbable blocks

A block can be climbed when its definition says `"climbable": true`. Only solid blocks can be
climbable; anything else is a load error.

The shipped set is the rough, natural surfaces:

| Climbable | Not climbable |
|---|---|
| stone, slate, sandstone, the ores, dirt, grass, clay, cobblestone, mossy cobblestone, logs (`log`, `pine_log`), thatch | sand, gravel, snow, leaves, planks, stone and crypt bricks, crypt stone, stripped logs, props and plants |

So a builder can make a wall that can't be climbed by building it from planks or bricks.

## Controls

| Action | Keys |
|---|---|
| Grab a wall | hold **Space** while facing a climbable wall you're touching (within 0.15 m, looking within 60° of it), on the ground or in the air |
| Climb up / down | **W** / **S** |
| Move sideways | **A** / **D** |
| Hang | hold Space, no direction |
| Pull up over the top | keep climbing up: when the wall's top is within 1.1 m of your feet and there's room, you're pulled up and 0.4 m forward onto it |
| Let go | release Space, or press **Left Ctrl** |

You also let go when:
- you move past the edge of the climbable part of the wall;
- you climb down onto the ground;
- you become **exhausted** (below). You then fall.

There's no fall damage in the game, so a fall costs time, not health.

After any climb ends, Space has to be released before it jumps or grabs a wall again. So
holding Space while pulling up over a ledge doesn't hop off the top, and climbing down to the
ground doesn't grab the wall again straight away. After letting go there's also a 10-step
(1/6 s) wait before the next grab.

Grabbing replaces the jump: pressing Space at a climbable wall climbs instead of jumping. A step
of 1 m or less is pulled up onto at once.

## Movement on the wall

On a wall there's no gravity, and auto-step and ground snap are off. Speeds (`CharacterParams`):

| Field | Default |
|---|---|
| `climbUpSpeed` | 2.0 m/s |
| `climbDownSpeed` | 2.5 m/s |
| `climbSideSpeed` | 1.5 m/s |
| `mantleHeight` | 1.1 m (pull up over a top this high above the feet) |
| `mantleReach` | 0.4 m (and this far forward onto it) |

Climbing is in the shared character controller, so client prediction and the server move exactly
alike. `CharacterState` holds:
- `climbing` and `climbDir` (the wall's side: 0 = +X, 1 = −X, 2 = +Z, 3 = −Z);
- `climbCooldown`;
- `climbMoving`;
- `jumpLock`.

Creatures never climb, because their input never sets `canClimb`.

## Stamina costs

`game.json` `"stamina"` (all optional):

| Key | Default | Meaning |
|---|---|---|
| `sprint_per_second` | 6 | sprinting while moving faster than 0.5 m/s (never while flying) |
| `climb_per_second` | 12 | moving on a wall |
| `hang_per_second` | 6 | holding still on a wall |
| `recover_fraction` | 0.2 | exhausted until stamina is back to this share of the max |

Each cost is multiplied by a stat:
- `sprint_cost` for sprinting;
- `climb_cost` for climbing and hanging.

Both default to 1 and are clamped to 0.1..3. While paying, stamina regeneration (`stamina_regen`)
is held back, so the net loss is the cost alone. A full 100-point pool lasts about 8 s of
climbing, 17 s of hanging and 17 s of sprinting. Flying fast is free: it costs no stamina, and
being exhausted doesn't slow it.

**Exhaustion.** When stamina reaches 0 from sprinting or climbing, the player is **exhausted**:
- they can't sprint (on foot or swimming) or grab a wall;
- a climb lets go at once.

It lasts until stamina is back to `recover_fraction` of the max (20 %), or until death. The
server keeps the flag (`Combatant::exhausted`) and sends it as the `kStateExhausted` state bit.
The server sets `MoveLimits::canSprint` and `canClimb` from it, and the client mirrors them from
its snapshot, like `canDodge`. On the HUD the stamina bar pulses red while exhausted.

Dodging (25 stamina) and blocking (8 per blocked hit) cost what they always have, and don't
exhaust.

## Changing stamina: gear, spells, classes

Any stat source can change `max_stamina`, `stamina_regen`, `sprint_cost` and `climb_cost`:
- `game.json` `player_stats` (the base);
- class `stats` (added flat);
- affixes and statuses (`flat`, or `percent`: −0.25 = 25 % less).

The shipped content:

| Source | Effect |
|---|---|
| **Enduring** affix (chest, legs, amulet) | +25 `max_stamina` |
| **Tireless** affix (boots, ring, amulet) | +25 % `stamina_regen` |
| **Climber's** affix (boots, ring) | −25 % `climb_cost` |
| **Fleet** affix (boots, legs) | −25 % `sprint_cost` |
| **Second Wind** (healer, level 6; ally or self) | +100 % `stamina_regen` for 10 s |
| **Sure Grip** (druid, level 14; ally or self) | −50 % `climb_cost` for 60 s |
| **Endurance** (fighter, level 8; self) | +30 `max_stamina`, −30 % `sprint_cost` for 20 s |
| **Duelist** class | `sprint_cost` −0.2 |
| **Warden** class | `climb_cost` −0.25 |
| **Druid** class | `climb_cost` −0.15 |

## Network (protocol v11)

No message grew. New bits:

| Bit | In | Meaning |
|---|---|---|
| `kEntityClimbing` (flags 1 << 3) | entity updates, `selfFlags` | on a wall; other players' bodies turn to face it and play `climb` |
| `kEntityClimbDirMask` (flags bits 4–5) | same | the wall's side (`climbDir`) |
| `kEntityJumpLock` (flags 1 << 6) | same | `jumpLock`, so a replay starts from the server's state |
| `kStateExhausted` (state 1 << 7) | entity updates, `SelfVitals::state` | exhausted |

`Predictor::reconcile` restores `climbing`, `climbDir` and `jumpLock` from `selfFlags`.

## Animation

`ClipRole::Climb` plays the `climb` clip (`assets/animations/humanoid/climb.bqanim`). It's a
reach-and-pull loop written by `scripts/make_starter_clips.py`.
- Its speed follows how fast the climber moves (1 at 2 m/s); hanging still holds the pose.
- `chooseBase` ranks it after dead and dodging.
- A model without the clip shows its `jump` stand-in.

## Bots

Load-test bots hold Space when they're stuck. At a climbable wall they climb it and pull up over
the top. That's fine for load tests: bots don't stay stuck on walls.
