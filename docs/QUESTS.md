# Quests

A quest is attached to one thing in the world, which offers it:

| Giver | How the player gets the quest |
|---|---|
| an **NPC** (`{"npc": id}`, a creature with `npc: true`) | press E on it: its dialog lists what it has for you |
| a **mob** (`{"creature": id}`, any creature that isn't an npc) | kill it: the dialog opens for whoever got the kill |
| a **block** (`{"block": id}`) | press E on it |
| an **item** (`{"item": id}`, a stackable item) | read it from the bag: right-click > Read, or double-click |
| an **organization** (`{"org": id}`, Stage 11) | press E on any NPC that works for it ([Organizations](#organizations)) |

A quest is handed in at an NPC, an organization or a block (`turn_in`), or, with no `turn_in`, it completes by
itself as soon as its objectives are met. The server owns every player's quest log and saves it
with the character. The client draws the dialog, the log (J), the tracker and the marks over
NPCs from the same quest files.

Code: `bq/quest/Quests` (definitions and the log's rules, shared), `bq/sim/GameServerQuests.cpp`
(the server), `bq/net/QuestMessages` (the wire), `client/ui/QuestUi.cpp` (the screens).

## The file format

`assets/data/quests/*.json`, each `{ "quests": [ ... ] }`. All files are loaded in path order and
checked against the creatures, items and blocks; a bad reference stops the game from loading,
with the quest's id in the message. No quest files is fine. The Editor's **Quests** tab edits
them with pickers for every giver and target, a preview of the dialog and the same checks
([TOOLS_EDITOR.md](TOOLS_EDITOR.md#quests-tab)).

| Field | Default | Notes |
|---|---|---|
| `id`, `name` | | `id` is unique across all files |
| `giver` | | exactly one of `npc`, `org`, `creature`, `block`, `item` (table above) |
| `turn_in` | none | `{"npc": id}`, `{"org": id}` or `{"block": id}`. None: the quest completes by itself |
| `text` | | what the giver says when offering it |
| `progress_text` | a stock line | said by the turn-in NPC or block before the quest is done |
| `complete_text` | `text` | said when handing it in |
| `objectives` | | see below. A quest with no objectives needs a `turn_in` (a delivery) |
| `rewards` | | `xp`, `gold`, `items`: `[{item, variant, count}]` (stackable items or parts), `gear`: finished pieces ([below](#gear-rewards)), `reputation` (Stage 11, [FACTIONS.md](FACTIONS.md#reputation)), `choose_one`: options the player picks one of ([below](#rewards-to-choose)) |
| `level` | 1 | lowest level it is offered at (1..100) |
| `requires` | | quest ids that must be done first |
| `repeatable` | `false` | a repeatable quest is offered again once handed in |
| `time_limit_seconds` | none | Stage 11: 1..86400; it fails when time runs out ([below](#time-limits)) |
| `bounty` | `false` | Stage 11: a bounty contract, posted on a board and done once a rotation ([below](#bounty-contracts)) |

Each objective has exactly one kind key, a `count` (1..999, default 1), an optional `text`
for the log (otherwise "Kill Wolf", "Bring Wolf Pelt", ...), `party` ([below](#party-progress)) and
`at`: a stamp (`barracks`) or an npc, where the maps mark the step. `at` changes nothing about what counts:

| Kind | Target | Counts when |
|---|---|---|
| `kill` | a creature (not an npc) | it dies and you share the kill: the killer, anyone who fought it, and (with `party`) party members within 40 m of them, all within 60 m of it (as for XP) |
| `gather` | an item | you gather that item (each one counts) |
| `craft` | an item, part or gear | you refine, make or assemble it |
| `collect` | an item | you **have** that many in your bag; they are taken when you hand the quest in |
| `talk` | an npc | you press E on one |
| `use` | a block | you press E on one |
| `visit` | a place: a POI or town part stamp (`crypt_entrance`, `ranch_sheep`), or a town type (`walled_town`) | you stand inside its footprint (any height), or inside the town's square; checked twice a second. A `count` above 1 (up to 50) needs that many **different** places of the kind: each placement counts once |
| `script` | any key you choose (`enter_crypt`) | a script calls `bq.quests.advance(player, key [, n])` ([Scripting](#scripting)) |

Progress only counts while the quest is in your log, and stops at the count. `collect` is the one
kind that is not stored: it is whatever the bag holds now. A `visit` counts at once if you are
already standing in the place when you accept it. With a count above 1 the log names it "Find 3
different shrines". Dungeon rooms can't be visited (they're inside
instances): visit the entrance, and use a `script` objective for going in, as the shipped example
does. The log's default text is "Find the crypt entrance" for a visit, and the key made readable
("Enter crypt") for a script objective; give them a `text`.

```json
{ "id": "a_letter_for_the_smith", "name": "A Letter for the Smith",
  "giver": { "item": "weathered_letter" },
  "turn_in": { "npc": "smith_npc" },
  "text": "The seal is broken. ...",
  "objectives": [ { "collect": "weathered_letter", "count": 1, "text": "Deliver the letter to the Master Smith" } ],
  "rewards": { "xp": 80, "gold": 15, "items": [ { "item": "iron_ingot", "count": 3 } ] } }
```

### First Steps

Stage 17 milestone 6: the first hour. Eight chapters in the starting town
([TOWNS.md](TOWNS.md#where-new-characters-start)), from level 1 to 4. Whoever takes one gives the next.
Each has a [hint](HINTS.md).

| Chapter | From, to | To do |
|---|---|---|
| A Stranger in Town | Innkeeper, Town Guard | talk to a guard at the barracks. Rewards a choice of sword, dagger, staff or bow |
| Something in Your Hands | Town Guard | put on any piece of gear |
| Straw Men | Town Guard | hit a dummy in the barracks 6 times. Rewards an axe |
| Wood for the Carpenter | Town Guard, Master Carpenter | cut 3 logs, of any tree |
| First Cut | Master Carpenter | make planks. Rewards raw meat |
| Something Hot | Master Carpenter, Innkeeper | cook anything at a fire |
| A Place to Come Back To | Innkeeper, Temple Priest | be bound by a priest |
| Beyond the Gate | Temple Priest, Town Guard | kill 2 wolves |

The steps with no objective kind of their own are script steps, in
`assets/scripts/quests/first_steps.lua`; any quest may use its keys: `equip_gear`, `hit_dummy`,
`gather_logs`, `craft_planks`, `cook_food`, and `bind_<npc>`. Only towns with an inn can be started in,
and all of those have everyone the chain needs. The guards' older quests don't wait for it.

### The other shipped quests

These, also in `assets/data/quests/starter.json`, use one of each giver:

| Quest | Giver | Turn in | Objectives |
|---|---|---|---|
| Wolves at the Gate | Town Guard (npc) | Town Guard | kill 4 wolves, bring 2 wolf pelts |
| The Bandit's Orders | a Bandit (kill one, level 2+) | Town Guard | talk to a Town Guard |
| Rest for the Restless | a bone pile (block) | by itself | kill 5 skeletons |
| A Letter for the Smith | a Weathered Letter (item; found in chests) | Master Smith | bring the letter |
| Into the Crypt (level 2, after Wolves at the Gate) | Town Guard | Town Guard | visit a crypt entrance; go down into the crypt (a script step). Rewards a Glowing Iron Sword +1 |
| The Pilgrim's Road (level 3; Stage 11) | the Temple (org) | the Temple | escort a pilgrim to the nearest shrine, past two wolf ambushes ([escort](#escort-and-defend)) |
| Vigil at the Shrine (level 5, after The Pilgrim's Road) | the Temple | the Temple | at a shrine, keep the pilgrim alive through three waves of skeletons ([defend](#escort-and-defend)) |

### Party progress

An objective with `"party": true` also counts for party members within 40 m of whoever made the
progress, in the same realm, if they're on the quest: one player talks to the guard, reaches the
crypt or rings the bell, and the party near them gets it. Without it, only that player's own
deeds count. Each kind has a default, so most quests never write it:

| Kind | `party` default | Why |
|---|---|---|
| `kill`, `visit`, `talk`, `use` | `true` | things a group does together |
| `gather`, `craft`, `script` | `false` | one player could do everyone's share; a script step can opt in |
| `collect` | never | each player's own bag counts; `"party": true` is refused |

A kill with `"party": false` still counts for everyone who fought the creature, just not for party
members who didn't. A shared `visit` also wakes the check for a member who isn't on the quest:
whoever stands in the place counts for the party near them. Sharing adds to each member's own
count; it never takes from anyone.

### Organizations

Stage 11. An organization is a faction that town NPCs work for: a creature's `"org"` (an `npc`,
naming a faction players have a standing with) says which. A quest given by `{"org": "temple"}` is
offered by every NPC whose `org` is `temple`, and one handed in at `{"org": "temple"}` can be
handed in to any of them, so a quest taken from one town's priest can go back to another town's
shrine keeper. With [shifts](TOWNS.md#shifts-and-routines) that means whoever is on duty: off-duty
staff refuse to talk. An NPC's dialog lists its own quests and its organization's; the marks over
NPCs count both. The log says "Hand it in to a member of the Temple".

The content check refuses an `org` giver or turn-in that no npc works for, and a creature `org`
that isn't a faction with reputation. Shipped: the Temple (Temple Priests and Shrine Keepers) and
the Mages Guild (Master Enchanters), with one quest each: Ashes to Ashes (skeletons and bone dust
for the Temple) and The Guild's Errand (bone mages for the Mages Guild).

### Gear rewards

`rewards.gear` is a list of finished pieces, one each, built by the same rules as a workbench
(assembling), a runeforge (affixes) and upgrading:

```json
"rewards": { "xp": 180, "gold": 20,
  "gear": [ { "gear": "sword",
              "parts": { "blade": "blade:iron", "hilt": "hilt:oak", "guard": "guard:iron" },
              "affixes": [ "glowing" ], "upgrade": 1 } ] }
```

| Field | Default | Notes |
|---|---|---|
| `gear` | | a gear template (`data/items/gear.json`) |
| `parts` | | the template's slot name → `"part:material"`. Every slot that isn't `optional` is needed; the slot must accept the part, and the part the material's category |
| `affixes` | none | at most 2, no repeats, each allowed on the template's equipment slot |
| `upgrade` | 0 | 0..5 |

A mistake stops the game from loading with the quest's id and what's wrong ("reward sword: Blade
can't be made of Oak"). The parts are put in the template's slot order on loading, so the first
part's material names the piece. The dialog, the log and the "Quest complete" message call it what
the bag does: "Glowing Iron Sword +1". Handing in needs a free bag slot for each piece, after the
reward items; the server numbers each piece (its uid) only when it is given.

### Rewards to choose

Stage 11. `rewards.choose_one` lists 2..6 options; the player picks one when handing the quest
in, on top of the other rewards. Each option is one item stack (`{"item": id, "count": n}`) or one
finished piece of gear (as in `gear` above):

```json
"rewards": { "xp": 320, "gold": 35,
  "choose_one": [ { "item": "minor_healing_potion", "count": 5 },
                  { "item": "minor_mana_potion", "count": 5 },
                  { "item": "rune_steady", "count": 1 } ] }
```

The quest needs a `turn_in` (the pick is made there). The dialog lists the options under "Choose
one"; Complete waits for a pick. Elsewhere the rewards read "..., one of: 5 x Minor Healing
Potion / 5 x Minor Mana Potion / 1 x Rune of Steadiness".

### Time limits

Stage 11. A quest with `time_limit_seconds` must be finished (handed in, or its objectives met if
it has no `turn_in`) within that many seconds of accepting it. The clock runs while the player is
online and is saved with the log; logging out stops it. When it runs out the quest leaves the
log, it isn't done, the player reads "Quest failed: The Last Watch (out of time)" and
`OnQuestFailed` (`player, quest`) fires. It can be taken again at once. The dialog shows "Time
limit: 15:00" when offering it; the log, its list and the tracker count down.

### Chains

Stage 11. A quest file may list `chains`: quests told in chapters, shown as one storyline.

```json
"chains": [ { "id": "the_guards_watch", "name": "The Guard's Watch",
              "quests": [ "wolves_at_the_gate", "into_the_crypt", "the_last_watch" ] } ]
```

| Field | Notes |
|---|---|
| `id` | 1..64 characters, unique |
| `name` | default: made from the id |
| `quests` | 2..20 quest ids, in order. Each chapter after the first must `require` the one before; a quest is a chapter of one chain at most and can't be `repeatable` |

A chain adds no rules of its own: `requires` already orders the chapters. The dialog and the log
show "Chapter 3 of 3: The Guard's Watch" under the quest's name, and the log lists the chains
you've started ("The Guard's Watch: chapter 2 of 3", or "complete").

### Escort and defend

Stage 11. An escort or a defence is a `script` objective that a Lua event runs: the quest file
has no new fields. `assets/scripts/lib/quest_events.lua` does the work, and a quest script starts
it for a player:

- **Escort** (`events.escort{...}`): a creature appears beside the player and walks to a place
  in legs of up to 20 m, waiting while the player is more than 20 m behind. Ambushes spring when
  a set share of the way is behind it; it stands still until they're dead. On arrival the step
  advances (`bq.quests.advance`) and it leaves a few seconds later.
- **Defend** (`events.defend{...}`): a creature stands at a spot while waves come at it from
  about 22 m away, each a set time after the one before is beaten. With every wave beaten the
  step advances.
- **Failing:** the creature dies, or the player stays away (escort: more than 80 m for 45 s;
  defend: 50 m for 30 s). The quest leaves the log, undone, with "Quest failed: The Pilgrim's
  Road (the pilgrim was killed)" and `OnQuestFailed`, and can be taken again. Abandoning the
  quest or leaving the game ends the event and removes its creatures.

The creature escorted or defended (the "ward") is **passive** (`"passive": true` in its creature
data): never an npc, it never picks a fight or fights back, players can't hurt it, but its
faction's enemies can, and the attackers the event spawns go for it rather than the player. Its
hook module is `assets/scripts/creatures/quest_ward.lua`, which hands each tick to the library.

The shipped pair, The Pilgrim's Way (`assets/scripts/quests/temple.lua`):

| Quest | Starts | Event |
|---|---|---|
| The Pilgrim's Road | on accepting it, from a priest or a shrine keeper | escort the Pilgrim to the nearest shrine 60..700 m away; 2 wolves at 30 % of the way, 3 at 65 % |
| Vigil at the Shrine | on accepting it within 40 m of a shrine, or by talking to a shrine keeper | three waves: 2 skeletons, 2 skeletons, 2 skeletons and a skeleton archer, 8 / 12 / 12 s apart |

An event lives in the library's memory, so a server restart or a reload of the library forgets
it: its creatures leave, the quest stays in the log, and talking to the Temple (a priest or a
shrine keeper for the road, a shrine keeper for the vigil) starts it again. The same goes after
a failure, once the quest is taken again.

**Writing one:** a quest with a `{"script": key}` objective, and a script that calls the library
when the quest is accepted (`OnQuestAccepted`) and when the player talks to the giver
(`OnNpcInteracted`) while `events.running(player, quest)` is false:

```lua
local events = bq.require("scripts/lib/quest_events")
bq.events.on("OnQuestAccepted", function(e)
  if e.quest ~= "my_escort" then return end
  local to = bq.places(bq.entity(e.player).x, bq.entity(e.player).z, 500, "outpost")[1]
  if to then
    events.escort{ player = e.player, quest = "my_escort", key = "my_escort_key", creature = "pilgrim",
      to = { x = to.x, y = to.y, z = to.z },
      ambushes = { { at = 0.5, creatures = { "bandit", "bandit" } } },
      lines = { start = "Lead on.", ambush = "Bandits!", arrive = "Thank you!", killed = "the traveller was killed" } }
  end
end)
```

| Field | Escort | Defend |
|---|---|---|
| `player`, `quest`, `key` | the player, the quest, the objective's script key | same |
| `creature` | a `passive` creature with the ward's hooks | same |
| `to` / `at` | `to = {x, y, z}`: where it walks | `at = {x, y, z}`: where it stands (default: beside the player) |
| `ambushes` / `waves` | `{ {at = 0..1, creatures = {...}} }` | `{ {after = seconds, creatures = {...}} }`; `radius` (default 22) is how far off they appear |
| `lines` | `start`, `wait`, `ambush`, `arrive` said aloud; `killed`, `left` the reasons it fails | `start`, `wave` (`"%d of %d"`), `done` said aloud; `killed`, `left` |

Both return `true`, or `false, why` (already under way, no room to spawn). `events.running(player,
quest)` and `events.ward(player, quest)` (its entity id) tell what is under way. The engine
functions they use (`bq.moveTo`, `bq.attack`, `bq.despawn`, `bq.groundY`, `bq.places`) are in
[ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#42-server-functions-bq); creatures a script spawns
in the overworld leave by themselves once whoever summoned them is gone and they're out of a
fight.

### Bounty contracts

Stage 11. A quest with `"bounty": true` is a **contract**: it must be given by a block (a bounty
board) and can't `require` other quests; it is repeatable. Instead of offering every contract it
gives, a board **posts** a few each **rotation**:

- **A rotation** is `game.json` `bounties.rotation_minutes` of real time (24, one game day),
  counted on the wall clock, so a server restart doesn't change it.
- **What a board posts:** `min`..`max` (3..5) of its contracts. They are sorted by level and split
  into that many bands, and one is picked from each band, so a board has something for low and
  high levels alike. The pick comes from the world seed, the rotation and the board's position:
  every player sees the same contracts at that board, and boards in other towns differ.
- **Once a rotation:** a contract handed in can't be taken again until a later rotation posts it.
  The quest log keeps the rotation each contract was last done in (saved, so it holds over a
  restart). A contract taken earlier can be handed in after the rotation changes.
- **Refusals:** "That contract isn't posted here now", "You've done that contract. New ones are
  posted every day". A board with nothing left for the player says "Nothing on the board for
  you now. New contracts are posted every day". A dialogue can't `accept_quest` a contract.

The dialog marks a contract on offer ("Bounty contract: you can do each contract once a day…").
`bounty_board.png` shows a board ([GAME_UI.md](GAME_UI.md)).

**Shipped:** the `bounty_board` block stands in every adventurers' guild hall (`guild_adventurers`,
and the mountain holds' `hold_guildhall`), beside a post for a **Bounty Hunter** (an npc of the
Bounty Hunters Guild, with day and night staff like every post). `assets/data/quests/bounties.json`
has ten contracts from level 1 to 7: wolves, wolf pelts, bandits, brutes, bandit archers,
skeletons, bone dust, skeleton archers, bone mages and grave acolytes. Each is handed in to any
Bounty Hunter and pays gold, Bounty Hunters Guild standing (some also Townsfolk, the Temple or the
Mages Guild) and an **Artificer's Voucher**, which an Artificer turns into a piece of gear
([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#rolled-gear)).

### Biome chains

Stage 11. Each biome has a chain of four quests (`assets/data/quests/biomes.json`), from the
starting levels to the cap, given and handed in by a quest-giver who stands in that biome's
towns. Each chapter requires the one before; all pay Townsfolk standing, some also Bounty Hunters
Guild or Temple standing; the last asks you to kill a named foe and offers a choice of three
rewards (gear for the level, the mountains' with a voucher too).

| Biome | Chain | Giver (where) | Levels | Foe (where it waits) |
|---|---|---|---|---|
| plains | The Reeve's Troubles | Village Reeve (`stall_wardens`, walled towns and cities) | 1-4 | Rask the Ringleader (a bandit camp) |
| forest | The Forester's Call | Forester (`stall_wardens`) | 4-7 | The Grey Mother (a wolf den) |
| hills | The Hill Warden's Watch | Hill Warden (`stall_wardens`) | 7-10 | Gorm the Hill Warlord (an outpost or tower ruins) |
| desert | Sands of the Sun | Desert Scout (`stall_scout`, desert towns) | 10-13 | The Sun King (a shrine or outpost) |
| snow | The Long Winter | Trapper (`stall_trapper`, snow villages) | 13-16 | The Winter Ogre (tower ruins or an outpost) |
| mountains | The Thane's Oath | Thane of the Hold (`hold_hall`, mountain holds) | 16-19 | The Barrow King (tower ruins) |

The chapters before the last are kill, collect and visit objectives in the biome: its places
(fields, shrines, dens, camps, outposts, tower ruins) and its creatures. The desert, snow and
mountains got new ones for it, each on an existing model with its own look and level (Dune
Raider and Archer, Sand Revenant, Sun Priest; Frost Wolf, Ice Revenant, Frost Ogre; Mountain
Reaver and Archer, Crag Brute, Barrow Wight; and the Dire Wolf in the forest), roaming their
biome (`biomes.json` `mobs`), with drops the chapters collect (Sun Sigil, Frost Pelt, Reaver's
Token).

**The foe:** `assets/scripts/quests/lairs.lua` summons it, with two or three followers, at the
nearest place of its kind 40..1000 m from the player, when the quest is taken and again when the
player talks to the giver while the quest is in the log and the foe isn't about (killed without
them, a restart, or the player logged out: the foe is the player's summon and leaves with them).
A message tells where: "The Ringleader: the foe waits at his camp, 340 m north-east of here." The
objective is an ordinary kill of the foe's creature id, so a party shares it. With no such place
near: "Nobody here knows where to look. Ask again in another town."

A rumor in town points at each chain once the player is of its level.

### Dungeon lead-ins

The Warden Below (`assets/data/quests/crypt_leads.json`) leads into the crypt: **Whispers of the
Warden** (level 6, the Mages Guild: find a crypt entrance, go down, lay two grave acolytes to
rest), then **The Warden's Fall** (level 8, the Temple: destroy the Bone Warden in the deepest
vault; a pick of a Lifedrinker rune, grave iron or rubies). A rumor leads to the first. The
Guard's Watch (Into the Crypt) is the other way in.

## The rules

- **Offered** when you are at least the quest's level, every quest it `requires` is done, it isn't
  in your log, it isn't done (unless `repeatable`), and you have fewer than 20 quests.
- **Accepting** and **handing in** only work from the last dialog the server sent you, while
  its giver is still there: within 8 m of the NPC, the block still in reach and unchanged, the
  item still in that bag slot. A quest offered by a kill stays open for 2 minutes. Walking away
  closes the dialog.
- **Handing in** needs every objective met. The `collect` items are taken, then the rewards
  given; if they don't fit in the bag, nothing happens and you are asked to make room. A quest
  with no `turn_in` tries again every tick, with a "make room" message at most every 15 s.
- **Abandoning** (from the log) forgets the quest's progress. It can be taken again. So does
  running out of time on a [timed quest](#time-limits).
- An NPC with both quests and a shop shows the dialog with a **Trade** button; one with nothing
  for you opens its shop as before. A chest that is also a quest block opens as a chest when it
  has nothing to say.

## In the game

- **The way there** (Stage 17): a quest taken while none is tracked is tracked by itself. The maps mark
  where its next step is, down to the building in the town you're in, and then whoever takes it.
Stage 11: an NPC with a [dialogue](DIALOGUE.md) talks first; one of its answers usually opens
the window below.

- **Talking:** the interact key talks to whoever the cursor is on, within 5 m. With nothing usable under
  the cursor (Stage 17), it's whoever stands nearest in front of you.
- **Marks:** a gold **!** over an NPC that has a quest for you, a gold **?** over one you can hand
  a quest in to.
- **The dialog** (`quest` screen): what the giver says, the objectives with their counts, where to
  hand it in, the rewards, and Accept, Complete, Trade or Goodbye. When a giver has several, a
  list at the top picks one (`!` offered, `?` ready, `...` under way). Escape closes it.
- **The log** (J, `quests` screen): your quests on the left, the chosen one's text, objectives
  and rewards on the right, and Abandon.
- **The tracker** (`quest_tracker` screen): down the right edge, your first five quests and their
  objectives, or "Return to ..." once one is ready. Hidden while the log is open.
- Progress shows as a toast ("Kill Wolf: 3 / 4"); completing plays `quest.complete`, a new
  dialog `quest.offer` (`assets/audio/events/ui.json`).

## Saving

The log is JSON in the character row's `quests` column (schema v4,
[PERSISTENCE.md](PERSISTENCE.md)): `{"active": [{"id", "progress": [...], "visited": [[...], ...]}], "done": [...]}`.
`visited` (only when a visit objective has counted somewhere) holds, per objective, the placement
keys of the places it counted, so the same crypt never counts twice, even after a restart.
Stage 11: `"heard"` lists the rumors the character has overheard ([DIALOGUE.md](DIALOGUE.md#rumors)),
a timed quest has `"time_left"` (seconds; a quest that became timed since gets a full clock), and
`"contracts"` maps each bounty contract handed in to the rotation it was done in (only the latest
rotation's are kept).
Loading drops quests the data no longer has and clamps progress to each objective's count, so
quests can be renamed or removed without breaking saves (their progress is lost).

## Messages

The client sends `Talk` (E on an NPC; replaces `VendorOpen` from the client), `UseItem`,
`QuestAccept`, `QuestComplete` and `QuestAbandon`; the server sends `QuestLogState` and
`QuestOffer` (protocol v15, [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md#quest-messages-v15)).

No message changed for `visit` and `script` objectives: the client reads the same quest files and
the log carries only counts. Stage 11 (still v18): `QuestComplete` may carry the `choose_one` pick
(an int, from 0), and each quest in `QuestLogState` carries the seconds left on its clock.

## Scripting

Scripts see `OnQuestAccepted`, `OnQuestCompleted` and (Stage 11) `OnQuestFailed` (`player, quest`; it also has `why`) and, for any talk,
`OnNpcInteracted` ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#43-events-bqeventson)). The
`bq.quests` table controls quests (code: `bindQuestApi` in `GameServerQuests.cpp`). `player` is
the entity id events pass; an unknown quest id is a script error, and a player who has left is
simply `false` / `"none"`. Changes reach the player's log and are saved like any other progress.

| Function | Returns | What it does |
|---|---|---|
| `bq.quests.give(player, quest)` | `true` or `false, why` | puts the quest in the log (with `OnQuestAccepted` and a "Quest accepted" message). Skips `level` and `requires`, the script decides; refused when it's already in the log, done (and not repeatable), or the log is full |
| `bq.quests.complete(player, quest [, choice])` | `true` or `false, why` | hands it in now, wherever the player is and whatever its objectives: gives the rewards (refused if they don't fit), takes no `collect` items, fires `OnQuestCompleted`. `choice`: which `choose_one` option (1-based, default 1; out of range is an error) |
| `bq.quests.abandon(player, quest)` | `true` if it was in the log | drops it and its progress |
| `bq.quests.fail(player, quest [, why])` | `true` if it was in the log | Stage 11: drops it, undone, with "Quest failed: Name (why)" and `OnQuestFailed`, as when a timed quest runs out. `why` is cut to 80 characters |
| `bq.quests.status(player, quest)` | `"none"`, `"active"`, `"ready"`, `"done"` | ready: every objective met. A repeatable quest is never `"done"` |
| `bq.quests.progress(player, quest)` | `{count, ...}` or `nil` | each objective's count, 1-based; `collect` reads the bag. `nil` when it isn't in the log |
| `bq.quests.setProgress(player, quest, objective, n)` | `true` if it changed | sets one objective (1-based) of any kind but `collect`, clamped to 0..count. A wrong objective number is an error |
| `bq.quests.advance(player, key [, n])` | `true` if the player's own moved | adds `n` (1..999, default 1) to every `{"script": key}` objective in the player's log, and in the logs of party members within 40 m where the objective has `"party": true` |
| `bq.quests.info(quest)` | `{id, name, level, repeatable, time_limit, choices, chain, chapter, objectives}` or `nil` | each objective as `{kind, target, count, text}`. Stage 11: `time_limit` in seconds (0 = none), `choices` the number of `choose_one` options, `chain` and `chapter` only for a chapter of a chain |

The shipped `assets/scripts/quests/dungeons.lua` is the pattern for `script` objectives: it turns
an event into a key, so any quest can name it.

```lua
bq.events.on("OnDungeonEntered", function(e)
    bq.quests.advance(e.player, "enter_" .. e.dungeon)   -- {"script": "enter_crypt"}
end)
```

## Not built yet

Nothing on the quest list. Chains, time limits, rewards to choose, escorts and defences and bounty
contracts came in Stage 11.

## Tests

| File | Covers |
|---|---|
| `test_first_hour.cpp` | Stage 17 milestone 6: the First Steps chain adds up to level 4, each taker gives the next, each step has a hint; in every town one can start in, for 5 seeds, everyone it needs stands somewhere, the barracks has its two dummies with room round them and the inn its fire. Over ENet a new character plays all of it to level 4 with a player's own actions (it is moved between places, and its wolves are put in its way) and is offered Wolves at the Gate. The hints ([HINTS.md](HINTS.md#tests)) |
| `test_factions.cpp` | Stage 11 milestone 15, over ENet: taking a biome chain's last quest summons its foe, owned by the player, with its followers, 30 m or more away at the nearest place of its kind; talking to the giver doesn't summon a second, and brings it back once it's gone; the player's kill makes the quest ready. Milestone 12, over ENet: a board posts 3..5 of six contracts, the same each time; one not posted is refused; one handed in to a Bounty Hunter pays a voucher and leaves the board for that player until a later rotation, also after a restart; later rotations post others and the contract can be taken again. Milestone 11, over ENet: `bq.moveTo`, `bq.attack`, `bq.despawn`, `bq.groundY`, `bq.places` and their refusals; a passive pilgrim is attacked, walks where it's sent and never fights; what a removed creature summoned leaves; `bq.quests.fail`; an unowned ward removes itself; an escort with an ambush advances on arrival; a killed ward fails the quest with the reason; abandoning removes the ward; a defence advances once its wave is beaten. Milestone 10: handing in without a pick or with a wrong one is refused and the pick arrives in the bag; a 2-second quest fails, leaves the log undone and can be taken again. Organizations: `{"org": id}` givers and turn-ins, which npcs reach them, the check for an org nobody works for, the shipped orgs and quests; over ENet a priest gives an org quest, a smith can't take it, a shrine keeper does |
| `test_quests.cpp` | Stage 11: the six biome chains (four chapters each, giver and turn-in, rising levels, each requiring the one before, standing in every reward, kill targets that roam the biome, a last chapter killing the foe the lair script names, three choices), each giver at an anchor in a part its biome's town types place, levels 1 to 19, the crypt's lead-ins and a rumor for each; bounty contracts (repeatable, the two refusals, the log's record of rotations, saving and junk) and the shipped board, contracts, Bounty Hunter and guild halls; the shipped Pilgrim's Way (an escort and a defence, the chain, the passive pilgrim); `choose_one` (items and gear, the reward line, each refusal), time limits (the clock, failing, saved and loaded, the wire), chains (chapters, each refusal) and the shipped Guard's Watch. Before: the shipped quests load and use each kind of giver; bad files refused with a reason; visit targets (POI, town part, town; not unknown, not a dungeon room, count 1..50) and script keys; visiting several different places (each place once, a party member's place, saved and loaded, junk in a save, a lowered count); gear rewards (each rule refused with its reason, parts put in slot order, the name); each kind's `party` default, overriding it, collect refused, and shared progress counting only where it's on; their default texts and progress, `setProgress`; the log's rules (offers, progress, collect, completing, repeatable, the 20-quest limit); saving and loading; message round trips and junk |
| `test_quest_loopback.cpp` | over ENet: talk to an NPC, accept, a `talk` objective, hand in for gold and items, not twice; read an item for a quest, abandon, take it again and deliver it; out of range and wrong-giver requests refused. Standing in a POI completes a visit to its kind and not another, and counts once toward a visit of two; every `bq.quests` function, and its errors; a gear reward arrives in the bag as built, with a uid. In a party of two with a third player beside them: a talk and a shared script step count for the partner, an unshared one and a `"party": false` talk don't, and the outsider gets nothing |
