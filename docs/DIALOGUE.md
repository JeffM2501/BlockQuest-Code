# NPC dialogue

Stage 11. Town NPCs can talk: a **dialogue** is a small graph of what an NPC says and what the
player can answer. Answers can depend on the player (level, class, a quest, standing, the hour,
what they carry) and can do things: open the NPC's usual window, its shop, give a quest, or tell
a Lua script. NPCs with no dialogue work as before: talking to them opens their quests and
services straight away.

Code: `bq/quest/Dialogue` (the data, conditions and checks, shared), `bq/sim/GameServerDialogue.cpp`
(the server), `DialogueState` in `bq/net/QuestMessages` (the wire), the dialogue window in
`client/ui/QuestUi.cpp` and `assets/ui/screens/dialogue.json`.

## The file format

`assets/data/dialogue/*.json`, each `{ "dialogues": [ ... ] }`, loaded in path order with the
game's content and checked against the creatures, quests, factions and items. A bad file stops
the game from loading, with the dialogue's id in the message. No files is fine.

```json
{ "id": "innkeeper_talk", "npcs": ["innkeeper_npc"],
  "start": [ { "if": { "hours": [22, 6] }, "node": "late" }, { "node": "greet" } ],
  "nodes": {
    "greet": { "text": "Come in, {name}, come in!",
      "choices": [
        { "text": "What's the news?", "next": "news" },
        { "text": "I'd like a room.", "do": ["services"] },
        { "text": "Goodbye." } ] },
    "news": { "text": "...", "choices": [ ... ] } } }
```

| Field | Notes |
|---|---|
| `id` | unique across all files |
| `npcs` | creature ids, each an `npc`; an npc is in one dialogue at most |
| `start` | a node id, or a list of `{"if": condition, "node": id}`: the first whose condition holds opens the conversation. None holds: the NPC acts as if it had no dialogue |
| `nodes` | `{id: {"text", "choices"}}` |
| node `text` | what the NPC says, 1..1024 characters; `{name}` becomes the player's name |
| node `choices` | 1..12 answers; the server shows only those whose `if` holds (none: a "Goodbye.") |
| choice `text` | 1..200 characters; `{name}` works here too |
| choice `if` | a condition (below); none = always |
| choice `next` | the node to go to; none = the conversation ends |
| choice `do` | actions, in order (below) |

**Conditions** (every key given must hold):

| Key | Holds when |
|---|---|
| `level`, `max_level` | the player's level is at least / at most this |
| `class` | the player's class is this |
| `quest` + `state` | the quest is `none` (never taken), `active`, `ready` (active, objectives met), `done` (handed in; the default) or `available` (the player could take it now: level and prerequisites) |
| `standing` | `{"faction": f, "tier": t}`: at least that tier with a faction that has reputation |
| `hours` | `[from, to]` in game hours (0..24); wraps past midnight (`[22, 6]`) |
| `item` + `count` | the bag holds at least `count` (default 1) |
| `not` | a condition that must not hold |

**Actions:**

| Action | Does |
|---|---|
| `"services"` | ends the conversation and opens the NPC's usual window: its quests, Trade, Bind here, Heal, Travel ([QUESTS.md](QUESTS.md#in-the-game)) |
| `"shop"` | ends the conversation and opens its shop ("They have nothing to sell" if it isn't a vendor) |
| `{"accept_quest": id}` | gives the player the quest, with the usual checks (level, prerequisites, standing, the log's limit); refused, the player stays on the node and hears why |
| `{"script": key}` | fires `OnDialogueAction {player, npc, creature, dialogue, node, key}` for Lua ([SCRIPTING.md](SCRIPTING.md#events)) |

`services` and `shop` open another window, so each must be the last action of its choice, with no
`next`.

## In the game

Press E on an NPC. If it has a dialogue, the dialogue window opens with its line and the answers;
click one or press its number (1-9). Talking counts for `talk` quest objectives and fires
`OnNpcInteracted` as before. The window closes when the conversation ends, when the player walks
more than 8 m away, when the NPC is gone, or when a [shift change](TOWNS.md#shifts-and-routines)
sends the NPC off duty. Esc or the close button only hides it. Off-duty staff and NPCs whose
faction the player is Hostile with refuse to talk, as for every service.

The server checks every answer again when it arrives: an answer that isn't on the node, or whose
condition no longer holds, is refused with "You can't say that".

**Shipped** (`assets/data/dialogue/townsfolk.json`):
- **Villagers and farmhands** chat: news, where to find work, and (from level 2) rumours of lights
  in the crypts. After 22:00 they send you to bed.
- **Innkeepers** greet you by name, share the news (pointing you at the Temple while Ashes to
  Ashes is available), and "I'd like a room" opens their usual window (Trade and Bind here).
- **Farmers** talk about the harvest; "Need a hand?" opens their quests.
- **Guildmasters** turn newcomers away; from level 7 they offer to put your name forward to the
  Mages Guild, which gives The Guild's Errand straight from the conversation.

## Messages

- `DialogueState` (78, server to client): the NPC's entity, its name, the line, and the answers
  that hold, each with its index in the node. Entity 0 closes the window.
- Action `DialogueChoose` (126): ints `npc entity, choice index`.

Both are part of protocol v18 ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)).

## Tests

`test_factions.cpp`: the file format; opening nodes by condition (the hour wrapping past
midnight); level, class, `not`, quest states, standing and the `{name}` text; each kind of bad
file refused with its reason; the shipped dialogue loading; the message round trip and junk. Over
ENet: the guildmaster's greeting with the player's name, an answer that isn't there and one to an
NPC you aren't talking to refused, Goodbye closing the window; at level 7 The Guild's Errand
taken from the conversation and its answer gone (and refused) after; `services` handing over to
the quest dialog; a `script` action reaching the event bus; `shop` on an NPC that sells nothing;
and walking off ending the conversation.
