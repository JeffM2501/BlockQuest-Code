# Stage 8 play test: the newcomer run

**Goal:** someone new to the project adds each of the four kinds of content end to end with only
the two guides open, and the shipped worked example plays as the guides describe. **Every time you
have to open engine source, another doc, or ask someone, that's a guide bug: write down where you
were and what you needed.** About 2 hours; sections B–E can be split between people.

**Setup:**
- Read nothing but [ENGINEERING_GUIDE.md](../ENGINEERING_GUIDE.md) and
  [ART_GUIDE.md](../ART_GUIDE.md) (and the pages they link to, if you choose to follow a link;
  note when you had to).
- Dev build (`play_test.bat` builds it). The Editor:
  `..\cache\build\bin\Dev-x64\Editor\Editor.exe`.
- Practice content goes in `assets/` like real content. When you're done, either keep it (and push
  it) or throw it away with `git -C ..\assets checkout -- .` and `git -C ..\assets clean -n`
  (check the list, then `-f`).
- Pick your own names; the examples below use `practice_*`.

Record each step as Pass / Fail / Notes. In Notes, list each **guide gap**.

## A. Orientation (Engineering Guide 1–3, Art Guide 1)

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | From the guides alone, say which repository a new texture, a new data entry and a C++ change each go in | `assets/` for the first two, `code/` for the last | |
| A2 | Run `scripts\run_tests.ps1` | Tests, the Editor self-test and `check_docs` all pass | |
| A3 | Make a deliberate typo in a data file (e.g. a creature's `loot`); start `play_test.bat` | It refuses to start and names the file, the entry and the field, as the guide's error tables say; undo the typo | |

## B. A block and its texture (Art Guide 2, Engineering Guide 5.1)

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Paint a 16 × 16 PNG (or two: top and sides) and save it in `assets/textures/blocks/` under a name that isn't taken | The guide warned you to check the folder first | |
| B2 | Add a block with the next free id and your `textures` mapping | `play_test.bat` starts; the block is in the Stamp Builder's Blocks list | |
| B3 | Build it into a stamp (section E) or look at it in the Stamp Builder; repaint the PNG while a client runs | The texture updates in about a second, no restart | |
| B4 | Give it `gather` (pick, drops) as the guide shows | Gathering it in game gives the drops | |

## C. A creature with its model and animation (Engineering Guide 5.2–5.3, Art Guide 4–5)

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | In the Model tab, build a small creature (e.g. a four-legged `practice_boar`) following the wolf's steps: `root`, a body, legs, a head; colours; node sets; save to `models/` | The view shows it at the right size against the 1.8 m marker | |
| C2 | In the Animation tab, make `idle`, `walk` and `attack` (with a `hit` event) in `animations/practice_boar/`; check **Plays on** shows no missing nodes | Clips play in the Editor | |
| C3 | Add the creature (with `"clips": ["practice_boar"]`), a loot table, and a spawn table | The game starts; a mistake gives the error the guide's table lists | |
| C4 | Spawn it with F3 → Dev commands → Spawn in front of you | It walks, attacks with your clip (the hit lands on the `hit` event), and drops loot when killed | |
| C5 | Change a clip and save while the client runs | The creature uses the new clip within a second | |

## D. A craftable item and its recipe (Engineering Guide 5.4–5.5)

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Add a stackable item and a recipe that makes it at a station | It shows in the crafting window at that station, and crafts | |
| D2 | Add a material that item supplies and a part that accepts its category; let a gear slot accept the part | The part crafts in that material's colour and goes into the gear piece | |
| D3 | Give the part a model (Model tab, at the socket origin, `material` slot) | The crafted gear shows your model, in the material's colour | |

## E. A POI stamp (Art Guide 3)

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | In the Stamp Builder, build a small structure with partial blocks, ramps, a `mob_spawn` marker naming your spawn table from C3, and a `loot_chest`; set the anchor, type, biomes and blending | The Problems panel empties; the terrain preview looks right in all four turns | |
| E2 | Save; **Test in game** | A client opens offline next to it (no creatures offline, as the guide says) | |
| E3 | Follow the guide's steps to join a local server beside a real placement | Your creatures spawn there and the chest opens | |
| E4 | Change the marker's tag to a table that doesn't exist; start the game | Loading refuses with `mob_spawn tag '…' names no spawn table`; put it back | |

## F. The shipped worked example

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Find a wolf den (Art Guide 3: `--spawn-stamp wolf_den` offline gives its position) and walk up to its entrance | Slate and stone mound in a forest; 2–3 wolves come out when you pass the entrance | |
| F2 | Watch the wolves | They idle, walk, run and lunge with their own clips; dying, they roll onto their side | |
| F3 | Kill wolves | Wolf pelts drop (sometimes hide or bone dust) | |
| F4 | At a workbench, refine 2 pelts into Wolf Leather, craft a Hide Wrap from it, assemble a sword with the wrap as its hilt | Each step works; the sword shows the wrap in the leather's colour and gets the attack speed bonus | |

## G. The drift guards (Engineering Guide 6)

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | Change a number in a marked example in a guide (e.g. the wolf's `health`); run `scripts\run_tests.ps1` | `test_guides` fails and prints the guide's and the shipped entry side by side; undo it | |
| G2 | Break a link in any doc | `check_docs` names the file, line and link; undo it | |

## Guide gaps found

| Where in which guide | What was missing or wrong | Fixed? |
|---|---|---|
| | | |
