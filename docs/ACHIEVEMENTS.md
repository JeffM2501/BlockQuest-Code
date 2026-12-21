# Achievements and titles

Stage 15 milestone 11. Achievements record kills, finds and firsts. Each gives points, and some
give a **title** that a player wears under their name.

- **Data:** `assets/data/achievements/*.json`, read by `AchievementDatabase`
  (`src/shared/bq/quest/Achievements.h`).
- **Server:** `src/shared/bq/sim/GameServerAchievements.cpp`.
- **Client:** the Achievements tab of the Character window (P), in `src/client/ui/CharacterUi.cpp`,
  and the title on nameplates (`ClientNet.cpp`).
- **Tests:** `src/tests/test_achievements.cpp`.

## Data

```json
{
  "categories": [ { "id": "combat", "name": "Combat" } ],
  "achievements": [
    { "id": "rare_10", "name": "Rare Collector", "text": "Defeat 10 rare creatures.",
      "category": "combat", "points": 20, "kind": "kill", "of": "rare", "n": 10,
      "title": "the Tracker" }
  ]
}
```

| Field | Notes |
|---|---|
| `id` | unique across every file |
| `name`, `text` | shown in the window; at most 48 and 200 characters |
| `category` | a category defined in the same or an earlier file; the window shows one at a time |
| `points` | 0..100 (default 10) |
| `title` | optional; at most 24 printable characters; no two achievements give the same title |
| `kind` | what is counted (below) |
| `of` | a string or a list. Every entry must match the thing counted: its id or one of its tags. Leave it out to count anything of that kind |
| `n` | the count to reach, or the value of a stat (default 1) |

**Count kinds** add up what the server reports:

| Kind | Counted when | Subject | Tags |
|---|---|---|---|
| `kill` | a creature dies: for everyone who shares the kill (the killer, those who fought it, party members near) | creature id | `rare`, `boss`, `elite`, `world_boss` |
| `dungeon` | a dungeon's boss dies: for everyone in the instance | dungeon id | `heroic` |
| `world_boss` | a world boss dies: for everyone credited ([COMBAT.md](COMBAT.md#world-bosses)) | creature id | |
| `quest` | a quest is handed in | quest id | `bounty` |
| `fish` | something is landed (not a bottle; [SKILLS.md](SKILLS.md#fishing)) | item id | `rare` |
| `gather` | resources are gathered (by the count gathered) | item id | |
| `craft` | something is crafted | item or gear template id | |
| `script` | a script calls `bq.achievement.add` ([Scripting](#scripting)) | | none: it takes no `of` |

**Stat kinds** look at the character once a second, so they also complete for characters who were
already there when the achievement was added:

| Kind | Value | `of` |
|---|---|---|
| `level` | the adventure level | none |
| `skill` | a skill's level ([SKILLS.md](SKILLS.md)) | the skill, required |
| `towns` | towns visited ([WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md)) | none |
| `explore` | map squares explored (64 m each) | none |

**Checks at load** (`achievementContentError`): an `of` entry must be a creature, dungeon, quest,
item or skill the kind can count, or one of the kind's tags. A `world_boss` must name a world
boss. `level` can't be above the level cap and `skill` can't be above the skills' max level.

**The 70 shipped achievements** are in seven categories: Adventure, Combat, Dungeons, World
Bosses, Exploration, Professions and Fishing. They cover every boss, rare, dungeon (normal and
Heroic) and world boss, plus level, quest, kill, fish, skill and travel milestones. 21 of them give
titles.

## On the server

- **Progress** is kept per character by achievement id. A count stops at `n`, and a stat never goes
  back (a lower value later doesn't undo it).
- **Completing one:**
  - The player gets a toast: "Achievement: Name (+N points)".
  - If it gives a title, the player also gets a chat line saying how to wear it.
  - Party members online get a chat line: "Hero earned the achievement [Name]".
  - Scripts get `OnAchievementEarned {player, achievement, points}`.
- **Data changes:** progress on an achievement the data no longer has is dropped at login.
- **Titles:** the `SetTitle` action (201, strs: the title, `""` for none) wears a title from a
  completed achievement and refuses anything else. The title travels in `EntityAppearance`, so
  everyone near sees it under the name.

## Scripting

Stage 15 milestone 12. `bq.achievement` ([ENGINEERING_GUIDE.md](ENGINEERING_GUIDE.md#42-server-functions-bq)):
- `give(player, id)` completes any achievement now: a quest's reward, a secret found by a trigger.
- `add(player, id [, n])` counts a `script` achievement. The other kinds are counted by the server
  only, so `add` refuses them.
- `get(player, id)`, `points(player)` and `title(player)` read what a player has.

An unknown achievement id is a Lua error, so typos show. A player who has left is not: `give`
returns `false` and `get` returns `nil`.

## The window

The **Achievements** tab of the Character window (P) shows:
- the total points and how many are done;
- the titles you've earned, as buttons to wear one, and **None**;
- a button per category with how many of it are done;
- each achievement in the chosen category, with its points and either a progress bar or the date
  it was done (UTC).

## Messages and saving

- **`AchievementState`** (101, protocol v28; [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)): at join,
  every achievement with progress. After that, only the ones that changed. Every message carries the
  title worn.
- **Schema v20** ([PERSISTENCE.md](PERSISTENCE.md)): `character_achievements` (account, achievement,
  progress, completed in unix seconds) and `characters.title`. Both are written with the character.
