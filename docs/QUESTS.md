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

Each objective has exactly one kind key, a `count` (1..999, default 1), an optional `text`
for the log (otherwise "Kill Wolf", "Bring Wolf Pelt", ...) and `party` ([below](#party-progress)):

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

The shipped quests (`assets/data/quests/starter.json`) use one of each giver:

| Quest | Giver | Turn in | Objectives |
|---|---|---|---|
| Wolves at the Gate | Town Guard (npc) | Town Guard | kill 4 wolves, bring 2 wolf pelts |
| The Bandit's Orders | a Bandit (kill one, level 2+) | Town Guard | talk to a Town Guard |
| Rest for the Restless | a bone pile (block) | by itself | kill 5 skeletons |
| A Letter for the Smith | a Weathered Letter (item; found in chests) | Master Smith | bring the letter |
| Into the Crypt (level 2, after Wolves at the Gate) | Town Guard | Town Guard | visit a crypt entrance; go down into the crypt (a script step). Rewards a Glowing Iron Sword +1 |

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

Stage 11: an NPC with a [dialogue](DIALOGUE.md) talks first; one of its answers usually opens
the window below.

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
and a timed quest has `"time_left"` (seconds; a quest that became timed since gets a full clock).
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

Scripts see `OnQuestAccepted`, `OnQuestCompleted` and (Stage 11) `OnQuestFailed` (`player, quest`) and, for any talk,
`OnNpcInteracted` ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#43-events-bqeventson)). The
`bq.quests` table controls quests (code: `bindQuestApi` in `GameServerQuests.cpp`). `player` is
the entity id events pass; an unknown quest id is a script error, and a player who has left is
simply `false` / `"none"`. Changes reach the player's log and are saved like any other progress.

| Function | Returns | What it does |
|---|---|---|
| `bq.quests.give(player, quest)` | `true` or `false, why` | puts the quest in the log (with `OnQuestAccepted` and a "Quest accepted" message). Skips `level` and `requires`, the script decides; refused when it's already in the log, done (and not repeatable), or the log is full |
| `bq.quests.complete(player, quest [, choice])` | `true` or `false, why` | hands it in now, wherever the player is and whatever its objectives: gives the rewards (refused if they don't fit), takes no `collect` items, fires `OnQuestCompleted`. `choice`: which `choose_one` option (1-based, default 1; out of range is an error) |
| `bq.quests.abandon(player, quest)` | `true` if it was in the log | drops it and its progress |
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

Nothing on the quest list. Chains, time limits and rewards to choose came in Stage 11.

## Tests

| File | Covers |
|---|---|
| `test_factions.cpp` | Stage 11: over ENet, handing in without a pick or with a wrong one is refused and the pick arrives in the bag; a 2-second quest fails, leaves the log undone and can be taken again. Organizations: `{"org": id}` givers and turn-ins, which npcs reach them, the check for an org nobody works for, the shipped orgs and quests; over ENet a priest gives an org quest, a smith can't take it, a shrine keeper does |
| `test_quests.cpp` | Stage 11: `choose_one` (items and gear, the reward line, each refusal), time limits (the clock, failing, saved and loaded, the wire), chains (chapters, each refusal) and the shipped Guard's Watch. Before: the shipped quests load and use each kind of giver; bad files refused with a reason; visit targets (POI, town part, town; not unknown, not a dungeon room, count 1..50) and script keys; visiting several different places (each place once, a party member's place, saved and loaded, junk in a save, a lowered count); gear rewards (each rule refused with its reason, parts put in slot order, the name); each kind's `party` default, overriding it, collect refused, and shared progress counting only where it's on; their default texts and progress, `setProgress`; the log's rules (offers, progress, collect, completing, repeatable, the 20-quest limit); saving and loading; message round trips and junk |
| `test_quest_loopback.cpp` | over ENet: talk to an NPC, accept, a `talk` objective, hand in for gold and items, not twice; read an item for a quest, abandon, take it again and deliver it; out of range and wrong-giver requests refused. Standing in a POI completes a visit to its kind and not another, and counts once toward a visit of two; every `bq.quests` function, and its errors; a gear reward arrives in the bag as built, with a uid. In a party of two with a third player beside them: a talk and a shared script step count for the partner, an unshared one and a `"party": false` talk don't, and the outsider gets nothing |
