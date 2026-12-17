# Factions and reputation

Stage 11 ([stages/STAGE_11.md](stages/STAGE_11.md)). Every creature belongs to a faction. A
faction says how its members treat players and which other factions they fight. This page covers
the factions and the hostility rule they drive (milestone 1), each character's reputation with
them (milestone 2), what reputation unlocks (milestone 3), the guards who keep the peace
(milestone 4) and the priests who heal (milestone 5).

## The data

`assets/data/factions/factions.json` (`bq/combat/Factions`):

```json
{ "factions": [
  { "id": "townsfolk", "name": "Townsfolk", "players": "neutral", "enemies": ["wild_beasts", "bandits", "undead"],
    "description": "The people of the towns and villages..." },
  { "id": "wild_beasts", "name": "Wild Beasts", "players": "hostile", "description": "..." } ] }
```

| Field | Default | Meaning |
|---|---|---|
| `id` | required | what creatures name; unique |
| `name` | the id | shown to players |
| `description` | `""` | shown to players |
| `players` | `neutral` | `hostile`: its members fight players and players can attack them; `neutral`: neither |
| `enemies` | `[]` | factions its members fight. Symmetric: listing B in A makes A an enemy of B too. A faction can't be its own enemy |
| `reputation` | `true` | players have a standing with it ([Reputation](#reputation)); `false` for monsters |
| `kill_reputation` | `{}` | `{faction: change}`: killing a member changes the player's standing with those factions (each -10000..10000, not 0; they must have reputation) |
| `guild` | none | Stage 12: makes it a world guild ([World guilds](#world-guilds)): `{"halls": [stamp ids], "where": "..."}` |

A creature names its faction with `"faction"` in `creatures.json`; the content check refuses a
name that isn't in the file. Stage 11: an npc can also name an organization it works for with
`"org"` (a faction with reputation), whose quests any of its members gives and takes
([QUESTS.md](QUESTS.md#organizations)). A creature with no faction behaves as before factions: it fights
players unless it is an `npc`.

**Shipped:**

| Faction | Players | Members |
|---|---|---|
| `townsfolk` | neutral; enemies of the three below; reputation | every npc: merchants, trainers, priests, innkeepers, Caravan Masters, guards, villagers, farmers, livestock |
| `wild_beasts` | hostile; a kill: Townsfolk +2, Bounty Hunters +1 | wolves |
| `bandits` | hostile; a kill: Townsfolk +5, Bounty Hunters +3 | bandits, bandit archers, brutes |
| `undead` | hostile; a kill: Townsfolk +5, Mages Guild +2, Temple +3 | skeletons, bone mages, grave acolytes, the Bone Warden |
| `training` | hostile | training dummies (attackable; they never start a fight) |
| `temple` | neutral; reputation; a world guild | none: the organization (`org`) of Temple Priests and Shrine Keepers |
| `mages_guild` | neutral; reputation; a world guild | none: the organization of Master Enchanters |
| `artificers_guild`, `bounty_hunters_guild` | neutral; reputation; world guilds | none: the organizations of the Artificer and the Bounty Hunter |
| `thieves_guild` | neutral; reputation | none yet: it waits for the rogue class |

## The hostility rule

`GameServer::hostile(a, b)` decides every hit, AoE, projectile, soft lock, heal and Lua entity
query ([SOCIAL.md](SOCIAL.md#duels), under "The hostility rule"):

1. An `npc` is nobody's enemy (never hurt), unless it's a [guard](#guards).
2. Two players: only while dueling each other.
3. A guard and a player: only while the player's standing with the guard's faction is at a tier
   with no `service` (Hostile).
4. A player and any other creature: the creature's faction's `players` attitude.
5. Two creatures (guards included): the faction matrix (`FactionDatabase::enemies`).

A **passive** creature (Stage 11, `"passive": true`: the pilgrim of an escort) is not an npc, so
these rules let its faction's enemies hurt it; it never picks a fight or fights back itself
([QUESTS.md](QUESTS.md#escort-and-defend)).

The client colours a target's name green when it leaves players alone (an npc, a faction neutral
to players, or a guard while you aren't Hostile to its faction) and orange when it fights them.

## Reputation

Milestone 2 (`sim/GameServerReputation.cpp`). Every character has a **standing** with each faction
that has `reputation`, starting at 0. `factions.json` `standing` sets its range and tiers:

```json
"standing": { "min": -3000, "max": 3000, "tiers": [
  { "id": "hostile", "name": "Hostile", "from": -3000, "service": false },
  { "id": "neutral", "name": "Neutral", "from": -1000 },
  { "id": "friendly", "name": "Friendly", "from": 500, "discount": 0.05 },
  { "id": "honored", "name": "Honored", "from": 1500, "discount": 0.10 },
  { "id": "exalted", "name": "Exalted", "from": 2500, "discount": 0.15 } ] }
```

`min` is below 0 and `max` above it. The first tier starts at `min`; each starts higher than the
one before; ids are unique. `discount` (0..0.5, default 0) and `service` (default `true`) are for
[what reputation unlocks](#what-reputation-unlocks). Without `standing` these are the defaults.

**What changes it:**
- **Kills:** a creature's faction's `kill_reputation`, for everyone who shares the kill (the
  players who get its XP).
- **Quests:** `rewards.reputation` (`{"townsfolk": 150}`), shown in the reward line ("+150
  Townsfolk"). The starter quests from the town guard and the bandit's orders give Townsfolk
  standing.
- **Dev:** `SetReputation` (124; dev commands): ints `{standing}`, strs `{faction}` or `{""}` for
  every faction. The F3 Dev panel has a button per tier.

A standing is clamped to the range. Moving into another tier says "You are now Friendly with
Townsfolk"; a quest reward also says how much changed. `OnReputationChanged` fires with
`{player, faction, standing, delta}`.

**What it does:** see [what reputation unlocks](#what-reputation-unlocks) and [guards](#guards).

**On the wire and in the save:**
- **`RepState`** (77, protocol v18): every non-zero standing at join (`full`), then the changed
  ones, at most once a tick. The client keeps them in `m_game.reputation`, the test bot in
  `BotClient::standing()`; tiers come from the same `factions.json`.
- **Saved** in `character_reputation` (account, faction, standing; schema v7). Factions the data
  dropped, or that no longer track reputation, are forgotten when the character loads; standings
  are clamped to the range.

**The Reputation tab** of the character window: each faction with reputation, its tier (Hostile
red, Neutral grey, Friendly green, Honored blue, Exalted gold), a bar across the tier with the
standing and where the next tier starts, and the faction's description. `Client --ui-screenshot`
writes `reputation.png`.

## What reputation unlocks

Milestone 3. An npc's standing is the player's standing with its creature's faction (a vendor may
name another with `faction`); factions without reputation unlock nothing.

- **Prices:** a vendor's prices drop by its tier's `discount` (5 / 10 / 15 % from Friendly up),
  rounded up and never below 1. `VendorStock` carries the prices after the discount and the
  percent, which the Buy tab shows ("Your standing: 5% off"). Selling and repairs are not affected.
- **Locked wares:** a vendor entry with `"requires": "friendly"` can't be bought below that tier
  with the vendor's faction ("Requires Friendly with Townsfolk"); the Buy tab shows it in red with
  Buy greyed out. The shipped trainers lock their rarer recipe scrolls behind Friendly: the
  Master Smith's Gravesteel Ingot with Townsfolk, and the Master Enchanter's Prospector's and
  Woodsman's add-ins with the Mages Guild (Stage 12: the guilds' own vendors, the Master
  Enchanter and the Shrine Keeper, name their guild as `faction`).
- **Quests:** `"requires_standing": {"faction": "townsfolk", "tier": "friendly"}` keeps a quest
  off the dialog (and its "!" off the npc) until the player reaches the tier; `QuestAccept` refuses
  it the same way. The town guard's **The Guard's Trust** (level 3: six bandits) needs Friendly
  with Townsfolk.
- **Service:** at a tier with `"service": false` (Hostile) an npc of that faction won't talk,
  trade, bank, bind or carry the player: "They won't deal with you: you are Hostile with
  Townsfolk".

Loading refuses a vendor `faction` that isn't a faction, a `requires` tier that isn't a tier or
on a vendor whose faction has no reputation, and a `requires_standing` naming a faction without
reputation or an unknown tier.

## Guards

Milestone 4. A creature with `"guard": true` (it must be an `npc`) talks and gives quests like any
npc, but fights: it uses its own combat fields (`ai`, `damage`, `aggro_radius`, `leash_radius`,
...), and by [the hostility rule](#the-hostility-rule) its enemies are its faction's enemies and
players Hostile to its faction. The shipped `town_guard` (Townsfolk, level 20, 1000 health, 45
damage, aggro 16 m, leash 30 m) fights wolves, bandits and the undead.

- **Posts:** a town part's `npc_anchor` naming a guard (guard towers, barracks, wall gates and
  towers) is a guard post: a spawner, so a guard that falls comes back after its
  `respawn_seconds` (120). After a fight, or when it gives up a chase past its leash, it walks back
  to the post and heals.
- **Patrols:** a town type's `folk` `guards` / `guard_creatures` ([TOWNS.md](TOWNS.md)) walk the
  roads like pedestrians, day and night (city 6, walled and desert towns 3, mountain holds and snow
  villages 2). One that gives up a chase heals and walks on; one that falls is replaced at a road
  point after its `respawn_seconds`.
- **What they fight:** a guard looks round twice a second for the nearest enemy within its aggro
  radius that it can see: a Hostile player first, then a monster. A monster it hits fights back
  (and the rest of its camp comes too). Its swings land only on enemies, so a guard fighting a
  wolf beside you never hits you.
- **Credit:** a guard's kills pay nobody. A player who also fought the monster gets its XP, loot
  and standing as usual.

## Priests

Milestone 5. A creature with `"heals": true` (an `npc`; the shipped `priest_npc`, who also binds)
offers **Heal** in its dialog. It restores full health and mana and lifts every harmful status,
free, once per `game.json` `"priests": { "cooldown_seconds": 60 }` per player (0..3600; kept in
memory, not saved). Nothing to mend ("You're in good health") uses no cooldown. While waiting the
button reads "Heal (23s)", counting down from the `healReadyIn` the server sends with the dialog,
and the dialog stays open after a heal with the new wait. Like every service, it's refused to
players Hostile with the priest's faction.

- **Wire:** `QuestOffer` gains `heals` and, with it, `u16 healReadyIn` (seconds); action
  `PriestHeal` (125: the priest's entity) (v18).

## World guilds

Stage 12 milestone 11 (`game/WorldGuilds.cpp`, `ui/GuildsUi.cpp`). The Temple, the Mages Guild,
the Bounty Hunters Guild and the Artificers Guild are world guilds: factions with a `guild`
entry. Players don't join or own one; their standing is their place in it.

```json
{ "id": "temple", "name": "The Temple", "description": "...",
  "guild": { "halls": ["temple_small", "temple_large", "hold_temple", "shrine"],
    "where": "A temple in every town and village, ..." } }
```

| Field | Meaning |
|---|---|
| `halls` | the town parts and POIs its staff stand in, by stamp id (0..16, each once); loading refuses one that isn't a stamp |
| `where` | 1..400 characters for players: where its halls are |

A guild needs `reputation`. The rest isn't written in the guild entry; it's worked out from the
data that already makes it true:

- **Its people:** every creature whose `org` it is.
- **Work:** quests it gives or takes as an `org`, or that its people give, by name, and how many
  bounty contracts are handed in to it.
- **What each tier opens:** wares locked behind a tier at vendors whose standing is the guild's
  (`faction`, or their creature's), the discount of each tier at those vendors, and quests with
  `requires_standing` on it. A tier with `service: false` shows what you lose there: its people
  won't deal with you.

The character window's **World Guilds** tab lists each with your standing (as on the Reputation
tab), where its halls are, its people, its work and the tiers, bright once reached (a penalty
only while you're down there). A guild nothing opens for yet says so. Shipped: the Temple's tiers bring
the Shrine Keeper's discounts and the Mages Guild's the Master Enchanter's (Friendly also opens
its two recipe scrolls); the Artificers Guild's the Artificer's discounts, the more it pays for
what you sell (Stage 13), and its Friendly and Honored wares; the Bounty Hunters have no vendor
yet, so theirs open nothing.

The guildmaster talks about them: "Tell me about the world guilds." leads to a line about each,
and back. `guilds.png` shows the tab.

## Tests

`test_factions.cpp`: parsing, the symmetric matrix, attitudes, every refusal; the shipped
factions, the matrix's symmetry, and every shipped creature in a faction that fights players
exactly when it isn't an npc. Milestone 2: tiers and their refusals, `kill_reputation`, the
reward text, `RepState`, `character_reputation`; over ENet a wolf kill paying standing, the dev
action and its refusals, the tier message, clamping, a restart, and every faction at once.
Milestone 3: discounts, service and `reaches` per tier, the shipped locks and their refusals; over
ENet the discounted prices, a Hostile vendor refusing to talk and trade, and The Guard's Trust
hidden, refused, then offered and accepted at Friendly. Milestone 4: over ENet a guard killing a
wolf (nobody earning standing), leaving a Neutral player alone, attacking once the player is
Hostile, and walking back to its post when the player gets away. `test_townsfolk.cpp` counts each
town's patrolling guards. Milestone 5: the `QuestOffer` heal fields; over ENet the dialog's Heal,
"good health" using no cooldown, a wolf bite healed, the wait (sent with the dialog and refused),
and refusals for a non-priest and a Hostile player. Milestone 7: organization quests (see
[QUESTS.md](QUESTS.md#tests)). Stage 12 milestone 11 (`test_community.cpp`): the `guild` entry and
its refusals, `guilds()`, the shipped four and their halls, each one's people, work and bounties,
the Hostile penalty, and the guildmaster's nodes; over ENet (the dialogue test) the guild talk
there and back.
