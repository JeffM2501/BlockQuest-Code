# Combat (Stage 4)

Everything here is **server-authoritative**. Clients send inputs (move, block, dodge) and cast
requests; the server decides every hit and tells clients what happened. The rules are in Shared
(`bq/combat`) so the server, the client's HUD and the tests use the same code.

## Combatants

Every player and creature has a `Combatant` in the server's EnTT registry (`bq/sim/CombatState.h`):
vitals, final stats, statuses, a hit box, a 1.2 s position history (lag compensation) and its
cast. Creatures also have a `Creature` brain.

| Stat | Effect |
|---|---|
| `max_health`, `max_stamina`, `max_mana` | pools (current health keeps its fraction when the max changes) |
| `stamina_regen` (12/s), `mana_regen` (3/s, ×3 out of combat) | regen; out of combat health regenerates 5%/s |
| `sprint_cost`, `climb_cost` (1) | multiply the stamina sprinting and climbing cost ([CLIMBING.md](CLIMBING.md)) |
| `damage` | scales physical abilities (`coeff`) |
| `spell_power`, `healing_power` | scale magic damage and heals |
| `armor` / `ward` | physical / magic mitigation |
| `crit_chance` | ×1.5 damage or healing |
| `block_power` | fraction of a blocked physical hit removed (0.4 base, max 0.9) |
| `dot_resist` (0) | shortens [damage over time](#damage-over-time) by that fraction (counts up to 0.6) |
| `attack_speed` | divides weapon basic-attack cooldowns |
| `damage_done`, `damage_taken` | multipliers from statuses (`+0.2` = 20% more) |

Base values are in `game.json` `player_stats`; classes add theirs per level, then gear, then
statuses (flat per stack, then percent).

"In combat" means you dealt or took damage in the last 5 s.

## Damage

```
raw       = power + coeff × (damage | spell_power | healing_power)
crit      = roll < crit_chance  ->  raw × 1.5          (seeded server RNG)
mitigated = raw × damage_done × (1 - resist / (resist + 50 + 10 × attacker level)) × damage_taken
            resist = armor (physical) or ward (magic); heals skip mitigation
blocked   = mitigated × (1 - block_power)   physical only, defender blocking and facing the attacker (120° arc)
shields   = absorb statuses soak what's left before health
```

Dodging (or an `invulnerable` status) makes a hit miss ("Dodged"). Reflect statuses
(Riposte, Retribution) send a share of direct damage back as magic damage.

Players can't hurt players, except in an opt-in duel with each other (Stage 6A, SOCIAL.md); NPCs
(merchants) are nobody's enemy, and creatures fight by faction ([FACTIONS.md](FACTIONS.md)).
`GameServer::hostile` decides, everywhere. Heals only land on allies.

## Block, dodge, stamina

| | |
|---|---|
| **Block** (hold Q) | 120° frontal arc, cuts physical damage by `block_power`, 8 stamina per blocked hit, walk at half speed, no sprint |
| **Dodge** (Left Alt + direction; backwards with none) | 4.5 m dash over 0.25 s, invulnerable while dashing, 25 stamina, 0.67 s cooldown, ground only |
| **Sprint** | 6 stamina a second (× `sprint_cost`), regeneration paused |
| **Climb** (hold Space at a rough wall) | 12 a second moving, 6 hanging (× `climb_cost`); see [CLIMBING.md](CLIMBING.md) |

Running stamina to 0 by sprinting or climbing **exhausts** the player: no sprinting or grabbing walls
(a climb lets go) until stamina is back to 20 %.

Block and dodge are input buttons simulated in the shared character controller
(`applyCommand`), so client prediction matches the server exactly. The dodge's timers travel in
the snapshot's own-player section so a reconciling client replays the same dash. Dead, stunned or
rooted players can't move (`MoveLimits`); the server also refuses a dodge without stamina.

## Hit detection (ADR-0016)

- **Melee** (`melee_arc`): targets inside the arc (range + half their width) at the time the
  attacker was seeing them: the client sends the snapshot tick it rendered, the server rewinds
  each target's position history (at most 250 ms), then checks line of sight.
- **Projectiles**: simulated on the server at the current time, 4 sub-steps a tick, against solid
  terrain and hit boxes. Spawn and end go to nearby clients, which fly them locally. Arrows have
  gravity (the server aims a little high so they land where you pointed). A projectile with a
  `radius` splashes.
- **Ground AoE**: centre where the aim ray meets the ground, lands after `delay` (telegraphed).
- **Soft lock**: the client sends the entity under the cursor; the server uses it if, rewound,
  it's within range, inside an 8° (+ its size) cone of the aim ray, and in line of sight.
- Line of sight and projectiles only stop at blocks with collision: grass and flowers don't.

## Statuses

Data in `assets/data/statuses/` (see CLASSES_AND_ABILITIES.md for fields): stat modifiers,
damage/healing over time, stun, root, silence, taunt, invulnerable, absorb shields, reflect.
Stacking: `refresh`, `stack` (up to `max_stacks`) or `per_caster`. Ticks scale with the caster's
power at application. `StatusUpdate` goes to the owner and anyone who can see the entity when
the set changes.

### Damage over time

Stage 14 milestone 8. A status **ticks damage** when it's harmful, has a `tick_interval`, and has
a `tick_power` or `tick_coeff` without `tick_heals` (Bleeding, Poisoned, Burning). The bearer's
`dot_resist` shortens it by that fraction when it's applied, refreshed or stacked
(`ticksDamage`, `dotDurationScale`, `StatusSet::apply`'s `durationScale`): 8 s of poison last 6 s
at 0.25. It counts up to 0.6 (`kMaxDotResist`); below 0 is 0. The damage per tick and the time
between ticks don't change, and heals over time, stuns, roots and slows are untouched.

Where it comes from: the Paladin core (all three Paladins) 0.25; the talents Hardy (Path of Might,
0.05 a rank), Bulwark (House of Light, 0.1 a rank) and Antidote (Defenders of the Wilds, 0.1 a
rank); and the **of Fortitude** affix on armour, 0.1
([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md)). The Character window lists it as "DoT resist".

## Death and respawn

At 0 health a player dies: no item loss, can't move or cast, respawns at spawn after 15 s or with
the Respawn button. Creatures drop loot (their `loot` table) for whoever dealt the killing blow
(else the most damage), give XP to everyone who fought them within 60 m, linger 3 s and despawn;
their spawner brings them back after `respawn_seconds`.

### Leaving during a fight

Leaving is no escape (Stage 17 milestone 3). Whoever leaves in combat (5 s since the last hit given or
taken: the state the client shows) stays in the world for 10 s (`GameServerConfig::leaveSeconds`). It is
the same however they left: the menu, `/logout`, closing the game, a crash or a lost connection (once
the server notices that).
- **It stands there** and can be hit and killed. It doesn't block, cast, gather or fish; a trade closes
  and a duel is lost.
- **Coming back in time** picks the character up as it is: its place (in a dungeon too), health,
  statuses, cooldowns, and who is after it. Friends and party see no coming and going.
- **After 10 s** it is saved and gone. If it died, it is saved alive where Respawn would have put it. (So is
  anyone who leaves while dead.)
- **At once:** a moderator's kick or ban, and a server shutdown (which saves it as it is).

Code: `startLeaving`, `tickLeaving` and `finishLeaving` in `GameServer.cpp`; `onJoin` picks it up again.

**Drowning** ([WATER.md](WATER.md#breath-and-drowning)): with no breath left, a player takes 10 % of
max health a second as exact damage (no armour, crits or blocks) from the environment. A death this
way says "You drowned", and `OnPlayerDied` carries `cause = "drowned"` (`""` otherwise).

## Creatures

Stage 5 replaced the straight-line chase with nav-grid paths, group aggro, leashing on no progress,
and ranged, caster and support roles that cast abilities through the player pipeline: see
[AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md). Bosses and dungeons are in [DUNGEONS.md](DUNGEONS.md).

| | |
|---|---|
| **Training dummies** | never die (health floors at 1), full again 8 s after the last hit; plain, armored, warded, and a sparring dummy that swings back every 3 s |
| **Brutes** | aggro at 12 m, path to you, telegraph a swing for 0.6 s (red ring), leash 30 m from home (then walk back, immune, healed) |
| **Bandits / archers** (camps), **skeletons / archers** (ruins, the crypt), **bone mages**, **grave acolytes** (healers), **the Bone Warden** (boss) | Stage 5 |

Targets: a taunt wins, then highest threat (damage × ability threat), then the nearest player.

`--combat-arena` (Dev) puts 4 dummies and 2 brute spawners a little east of spawn;
`--arena-creatures N` adds a ring of N more for load tests; `--dev-commands` enables the
SpawnCreature / SetLevel / ResetClass / ReturnToSpawn actions (Character window, P).

## Rare creatures

Stage 15 milestone 5. Named creatures that wander their biomes alone, rarely. The data is a
creature with a `rare` object (`assets/data/creatures/creatures.json`):

```json
"rare": { "biomes": ["mountains"], "min_distance": 400, "respawn_min": 3600, "respawn_max": 10800,
  "unique": { "affix": "unburied", "slot": "offhand", "focus": ["guard"], "chance": 0.2 } }
```

**Where and when** (`GameServerWander.cpp`, with the [wandering mobs](AI_AND_NAVIGATION.md#wandering-mobs)):
- **Places:** `biomes`, the distance from the world's centre (`min_distance`, `max_distance`; 0 = no
  limit), and `cave` with `min_depth` for the caves under those biomes.
- **Appearing:** when a wandering group would spawn at a spot that fits a ready rare, the rare
  comes instead, alone, 15% of the time (`GameServerConfig::rareChance`).
- **At most one of each** is out. One that wanders off with nobody near may come back at once.
- **The timer:** a kill makes it wait `respawn_min` to `respawn_max` seconds (1 to 3 hours). After
  the first start each rare waits a quarter to all of `respawn_min`. The timers are saved (Stage 16)
  and go on while the server is down; a rare that was out may come back at once.

**How they show:** a gold name with "Rare" by the level, always on its nameplate, and a gold crown
on the [minimap](GAME_UI.md#the-minimap) while it's in view. The client knows from its own copy of
the creature data, so the protocol is unchanged.

**Loot:** its own table (`<id>_spoils`), and 1 time in 5 its **unique**: gear rolled at its level
for the slot and focuses, carrying its affix first. A unique affix has `"unique": true`, so rolled
gear never gets it. The piece lies in the corpse with the rest of the loot.

**The checks** (`rareContentError`): its biomes exist; it isn't an npc, boss or dummy; its unique
affix is a `unique` affix allowed in a gear slot it names, with one or two known focuses.

| Rare | Level | Where | Unique |
|---|---|---|---|
| Old Greyjaw (wolf) | 9 | forest, plains | Greyjaw's ring: +2% crit, +5% move speed |
| Gutrot the Hoarder (gobo) | 11 | hills | Gutrot's amulet: +25 health, +2 armour |
| Sarnak the Sun-Touched (skeleton) | 15 | desert | Sun-Touched weapon: +5 spell power, +15% mana regen |
| Hrimfang (wolf) | 17 | snow | Hrimfang's weapon: +3 damage, +5% attack speed |
| Sir Mordrane the Unburied (skeleton) | 21 | mountains, 400 m out | Unburied offhand: +4 armour, +8% DoT resist |
| Vesk Stormcaller (human) | 23 | mountains, 600 m out | Stormcaller's amulet: +6 spell power, +2% crit |
| Grumhold Stonebelly (ork) | 27 | caves under any biome, 24 m down | Stonebelly's ring: +40 health, +3 armour |
| The Pale Matron (skeleton) | 29 | desert, 1000 m out | Pale Matron's amulet: +7 healing power, +25 mana |

Each is its base creature (dire wolf, gobo, sun priest, frost wolf, barrow knight, storm archer,
deep troll, dune sorcerer) at its level: three times the health, a quarter more damage, four times
the XP, and 1.2 times the size.

## World bosses

Stage 15 milestone 8. Huge creatures that rise on a schedule at one of a few places, for everyone
nearby to fight together (`GameServerWorldBoss.cpp`). The data is a boss creature with a
`world_boss` object (`assets/data/creatures/creatures.json`):

```json
"world_boss": { "biome": "mountains", "min_distance": 300, "max_distance": 3000, "places": 3,
  "arena": 45, "respawn_min": 14400, "respawn_max": 21600, "warning": 300 }
```

- **Places:** when the server starts, each finds up to `places` spots in its `biome`, between
  `min_distance` and `max_distance` from the world's centre (0 = 4 km), away from towns and
  400 m apart. The same world gets the same places. With none, it never rises (a warning in the
  log).
- **The schedule:** after the first server start it rises a quarter to all of `respawn_min` later;
  after a kill, `respawn_min` to `respawn_max` seconds (4 to 6 hours). Each time at one of its
  places. The time and place are saved (Stage 16) and the clock runs on while the server is down. One
  that was due meanwhile rises `warning` seconds after the start, announced as usual; one that was
  up is there again at once, healed.
- **Announcements:** to everyone online, `warning` seconds (5 minutes) before it rises, when it
  rises, when it falls, and when it drives off a group. Each says where.
- **Scaling:** it rises with the health of one fighter. The players who hit it in the first
  minute of the fight set its health: `health × (0.4 + 0.6 × fighters / 10)`, 1 to 20 fighters.
  Damage it has taken stays the same fraction.
- **Credit:** a player who hits it, heals someone already credited, or is hit by it. When it
  dies, every credited player within 60 m, and the rest of their party or raid within 60 m (a raid
  is one group), gets **their own roll** on its loot table: gold, and items to the bag, or by mail
  when the bag is full. Nothing is left in the corpse. `OnWorldBossKilled {player, boss}` fires for
  each.
- **The arena:** its `leash_radius` keeps it within `arena` metres of its place. When no living
  player is in the arena for 2 minutes during a fight, it heals, forgets its attackers and the
  fight starts over (its scaling too).
- **The boss frame:** the dungeon boss frame (`EncounterState`) shows for players within the
  arena plus 40 m. The protocol is unchanged.
- **The checks** (`rareContentError`): its biome exists; it's a boss and not rare, an npc or a
  dummy; it has a loot table; its leash fits in its arena.
- **Config:** the real server has them (`--no-world-bosses` turns them off; tests leave them off
  with `GameServerConfig::worldBosses`). `worldBossTimerScale` (`--world-boss-scale`) scales the
  timers, the warning and the 2 minutes, for tests and play tests.
- **Dev:** with Dev commands, the Debug window's spawn button for a world boss raises it 15 m
  ahead as the real world boss (announced, scaled and credited), that spot its only place until
  a restart; refused while it's up (Stage 15 milestone 14).

Health is at ten fighters (the scaling above: 46% for one, 160% for twenty). Bot raids of 10 and 20
take them in 4-8 minutes (Stage 15 milestone 13, [DUNGEONS.md#balance](DUNGEONS.md#balance)).

| World boss | Level | Health | Damage | Where | Its blow | Loot |
|---|---|---|---|---|---|---|
| The Elder Dragon (wolf stand-in, red, 4×) | 30 | 160 000 | 180 | mountains, 300-3000 m | Dragonfire: a 6 m circle of fire 1.6 s after it marks it, burning | `elder_dragon_hoard`: gems, steel, rare runes, seals |
| The Ancient Golem (forge golem stand-in, 3.2×) | 30 | 150 000 | 160 | desert, 300-3000 m | Earthshaker: a 7 m circle 1.8 s after, dazing | `ancient_golem_spoils`: gems, gravesteel, rare runes, seals |

## Client feedback

Drawn by the game UI since Stage 6B ([GAME_UI.md](GAME_UI.md)); Dear ImGui is only for Dev debug
windows.


Player frame (health, stamina, mana, level, XP), target frame (the current target, framed; else
what's under the cursor: health, cast, statuses, your DPS on dummies), target ring, head marker and
framed nameplate for the current target (Tab cycles, left click selects, right click an enemy
selects it and starts Auto Attack, Esc clears), a thin yellow ring
on what's under the cursor (creatures and townsfolk at full health show a nameplate only when
under the cursor or targeted; players always do), cast/channel bar, cooldown curtains on bar buttons,
status icons, floating numbers (yours and heals; crits bigger, damage to you red), red hit
flash, telegraph rings, projectiles as glowing boxes, death overlay. Stage 7: players and
creatures are animated models; swings, casts, hits, blocks, dodges and deaths play their clips
from the state bits and cast events (MODELS_AND_ANIMATION.md, "In the game").
