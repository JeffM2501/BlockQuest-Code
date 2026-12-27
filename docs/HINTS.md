# Hints

Stage 17 milestone 6. Short tips for new players, one at a time, at the top left. Each belongs to
something: a step of the first quests ([QUESTS.md](QUESTS.md#first-steps)), or something that just
happened. A hint goes away for good once it's followed, dismissed ("Got it") or read.

Code: `src/shared/bq/game/Hints` (the data, its checks, and which hint shows),
`src/client/ui/HintUi.cpp` (what the client notices, the panel, the file) and
`assets/ui/screens/hint.json`.

## The file

`assets/data/hints/*.json`, each `{ "hints": [ ... ] }`. A bad file stops the game from loading, with
the hint's id in the message.

```json
{ "id": "put_it_on", "quest": "something_in_your_hands",
  "text": "Open your bag with {key:inventory} and double-click a weapon to put it on." }
```

| Field | Notes |
|---|---|
| `id` | unique; what is remembered as seen. Keep it when you change the text |
| `text` | up to 240 characters. Never write a key out: `{key:inventory}` shows the player's own ([SETTINGS.md](SETTINGS.md#keys)) |
| `quest` | shows while that quest is under way with something left to do |
| `on` | instead of `quest`: one of those below |
| `seconds` | how long a passing hint stays (3..120, default 20) |

| `on` | When | Stays |
|---|---|---|
| `start` | the character has no quest and has done none | until one is taken |
| `level_up` | a level gained | `seconds` |
| `low_health` | under a third of full health | `seconds` |
| `died` | the player dies | `seconds` |
| `bag_full` | the last bag slot fills | `seconds` |

## Which one shows

- **Lasting hints** (`quest`, `start`): the first in the file that holds and hasn't been seen. Once
  what it waits for is over, it was followed.
- **Passing hints** go over the lasting one, one after another, and it comes back after them.
- **Leaving the world** counts as neither: the hint is there again next time.

## Turning them off

**Settings, Interface, Hints.** Switching it off and on again starts them all over. Those seen are kept
in `cache/client/hints.json`, for every character on this computer.

## Tests

`test_first_hour.cpp`: the shipped file loads and every key it names exists; each kind of bad file is
refused; one at a time, passing over lasting; followed, dismissed and read ones stay gone, also after a
restart; leaving isn't following. The `hint` UI picture shows the panel.
