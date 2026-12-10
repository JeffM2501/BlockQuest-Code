# Quests

A quest is attached to one thing in the world, which offers it:

| Giver | How the player gets the quest |
|---|---|
| an **NPC** (`{"npc": id}`, a creature with `npc: true`) | press E on it: its dialog lists what it has for you |
| a **mob** (`{"creature": id}`, any creature that isn't an npc) | kill it: the dialog opens for whoever got the kill |
| a **block** (`{"block": id}`) | press E on it |
| an **item** (`{"item": id}`, a stackable item) | read it from the bag: right-click > Read, or double-click |

A quest is handed in at an NPC or a block (`turn_in`), or, with no `turn_in`, it completes by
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
| `giver` | | exactly one of `npc`, `creature`, `block`, `item` (table above) |
| `turn_in` | none | `{"npc": id}` or `{"block": id}`. None: the quest completes by itself |
| `text` | | what the giver says when offering it |
| `progress_text` | a stock line | said by the turn-in NPC or block before the quest is done |
| `complete_text` | `text` | said when handing it in |
| `objectives` | | see below. A quest with no objectives needs a `turn_in` (a delivery) |
| `rewards` | | `xp`, `gold`, `items`: `[{item, variant, count}]` (stackable items or parts) |
| `level` | 1 | lowest level it is offered at (1..100) |
| `requires` | | quest ids that must be done first |
| `repeatable` | `false` | a repeatable quest is offered again once handed in |

Each objective has exactly one kind key, a `count` (1..999, default 1) and an optional `text`
for the log (otherwise "Kill Wolf", "Bring Wolf Pelt", ...):

| Kind | Target | Counts when |
|---|---|---|
| `kill` | a creature (not an npc) | it dies and you share the kill: the killer, anyone who fought it, and party members within 40 m, all within 60 m of it (as for XP) |
| `gather` | an item | you gather that item (each one counts) |
| `craft` | an item, part or gear | you refine, make or assemble it |
| `collect` | an item | you **have** that many in your bag; they are taken when you hand the quest in |
| `talk` | an npc | you press E on one |
| `use` | a block | you press E on one |

Progress only counts while the quest is in your log, and stops at the count. `collect` is the one
kind that is not stored: it is whatever the bag holds now.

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
- **Abandoning** (from the log) forgets the quest's progress. It can be taken again.
- An NPC with both quests and a shop shows the dialog with a **Trade** button; one with nothing
  for you opens its shop as before. A chest that is also a quest block opens as a chest when it
  has nothing to say.

## In the game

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
[PERSISTENCE.md](PERSISTENCE.md)): `{"active": [{"id", "progress": [...]}], "done": [...]}`.
Loading drops quests the data no longer has and clamps progress to each objective's count, so
quests can be renamed or removed without breaking saves (their progress is lost).

## Messages and scripting

The client sends `Talk` (E on an NPC; replaces `VendorOpen` from the client), `UseItem`,
`QuestAccept`, `QuestComplete` and `QuestAbandon`; the server sends `QuestLogState` and
`QuestOffer` (protocol v15, [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md#quest-messages-v15)).

Scripts see `OnQuestAccepted` and `OnQuestCompleted` (`player, quest`) and, for any talk,
`OnNpcInteracted` ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#43-events-bqeventson)).

## Not built yet

- Lua control of quests (`bq.quests.*`: give, complete or check a quest from a script), and
  objectives a script reports.
- Party-shared progress for anything but kills, and `visit` objectives (reach a place).
- Gear as a reward (rewards are stackable items and parts).

## Tests

| File | Covers |
|---|---|
| `test_quests.cpp` | the shipped quests load and use each kind of giver; bad files refused with a reason; the log's rules (offers, progress, collect, completing, repeatable, the 20-quest limit); saving and loading; message round trips and junk |
| `test_quest_loopback.cpp` | over ENet: talk to an NPC, accept, a `talk` objective, hand in for gold and items, not twice; read an item for a quest, abandon, take it again and deliver it; out of range and wrong-giver requests refused |
