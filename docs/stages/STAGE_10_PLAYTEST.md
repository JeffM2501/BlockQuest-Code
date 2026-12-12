# Stage 10 play test: exploration and progression

**Goal:** check the [Definition of Done](STAGE_10.md) by hand. A player explores and sees the world
map fill in, binds at a priest or innkeeper, respawns and recalls there, and pays a Caravan Master
to ride to a town they have visited. Gathering and crafting raise skills that gate nodes and
recipes and pay off in speed and bonus results. Nodes are shared for a minute after the first
pull. Recipes past the basics come from scrolls, and some recipes take add-ins. Everything
survives a server restart. About an hour and a half (the town legs take walking).

**Setup:**
- `play_test.bat` (Dev build, starter kit, stations, dev merchants and Dev commands).
- **Use a new character for sections A-I**, so it starts with no skills, no bind and an empty
  map: with the server from `play_test.bat` running, start a second client yourself:
  `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Stage10`.
  Section F needs a third client (`--name Stage10b`). Keep the old `Tester` for section K.
- Near spawn: the stations a few metres north; south-west, the Outpost Trader (-6.5, 4.5), the
  Shrine Keeper, the Banker and a **Temple Priest** at (-15.5, 4.5).
- Towns: walk until the minimap shows walls or roofs; a town's centre is where "Discovered" fires.
  Walled towns and cities have an **inn** (Innkeeper), a **smithy** (Master Smith) and the
  enchanter's tower (Master Enchanter); General Goods stands at market stalls.
- F3 opens the Debug window. Its Dev panel has **Skills 1 / 10 / 50** (set every skill to that
  level), levels and creature spawns.
- Keys: **M** world map (Shift+M hides the minimap), **P** character window (**Shift+P** its
  Skills tab), **C** crafting, **K** abilities, **E** talk / gather.

Record each step as Pass / Fail / Notes.

## A. Bind points and respawn

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Talk to the Temple Priest (E) | The dialog has **Bind here** and "You aren't bound anywhere yet." | |
| A2 | Bind | "You are bound to ..." in the dialog; the server log says where | |
| A3 | Walk 100 m away and die (F3: spawn brutes) | You respawn at the priest, not at world spawn | |
| A4 | In a walled town, talk to the Innkeeper | Bind here and a shop of food and bandages; binding there moves your bind point to the town | |
| A5 | Enter the crypt portal (north-west of spawn) and die inside | You come back at the crypt's entrance, as before (dungeons ignore the bind point) | |

## B. Recall

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Open abilities (K); drag **Recall** onto the action bar | It's there for every class; the tooltip says 10 s cast, 30 min cooldown | |
| B2 | Cast it and walk | The cast breaks; no cooldown starts | |
| B3 | Cast it and let a brute hit you | It breaks on the hit | |
| B4 | Cast it standing still, untouched | After 10 s you're at your bind point; a 30 min sweep starts | |
| B5 | Log out and back in | The cooldown is still running (it's saved) | |
| B6 | In the crypt, try it (Dev: wait it out or restart with a fresh name) | "You can't recall from here" | |

## C. Exploration and the world map

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Press M at spawn | A full-screen map: terrain only around where you've been, fog everywhere else; you, the portal and your bind point are marked | |
| C2 | Walk a few hundred metres and open it again | The explored area grows behind you (about 96 m either side) | |
| C3 | Drag and wheel | It pans and zooms (2-16 m a pixel) | |
| C4 | Reach a town's centre | "Discovered <town>"; the town is named on the map | |
| C5 | Right-click the map twice; right-click one pin; **Clear pins** | Pins appear, one goes, then all go. Pins come back after a client restart | |
| C6 | Take a quest with a place to visit; party with Stage10b | Quest places and the party member are marked | |
| C7 | Click the minimap; press Esc | The map opens; Esc closes it. Shift+M hides and shows the minimap | |

## D. Caravans

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | In the first town, talk to the **Caravan Master** at the arrival point | The travel window lists no other towns yet (only visited ones) | |
| D2 | Walk to a second town; talk to its Caravan Master | The first town is listed with its distance and fare (5 g plus 1 g per 100 m, at most 250) | |
| D3 | Travel without enough gold, then with enough | Refused first. Then "The caravan takes you to ... for N gold", and you arrive by that town's Caravan Master | |
| D4 | Open the window and walk away | It closes | |

## E. Skills, gates and perks

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Shift+P | The Skills tab: Gathering (Mining, Woodcutting, Foraging) and Crafting skills, all level 1, empty bars. Under some, "Level 2: ..." says what opens next | |
| E2 | Pick wildflowers, cut oak, mine copper or coal (with a pick) | Each harvest fills that skill's bar; "Your Mining is now level 2" on a level-up | |
| E3 | Try a pine log or iron ore at level 1 (F3: Skills 1) | "Needs Woodcutting 2" / "Needs Mining 2"; nothing is taken | |
| E4 | Crafting (C), Refine: look at Iron Ingot and Steel Ingot | "Needs Smithing 2 (you: 1)" in red, Craft greyed out; each card shows its XP, like "+12 Smithing XP" | |
| E5 | Parts tab: a blade, then steel and gravesteel | The material list shows the level each needs; the details say whether you have it | |
| E6 | Upgrade tab with a piece of gear | The Smithing level the next step needs | |
| E7 | F3: **Skills 50**; gather and craft for a while | Faster gathers, sometimes a bonus ore or plank, a bonus part, a masterwork piece (starts at +1). Low recipes say "No ... XP (too easy now)" | |
| E8 | F3: **Skills 1** again | Back to the gates in E3-E4 | |

## F. Shared nodes

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Stage10 and Stage10b stand by one copper node; Stage10 harvests it | Stage10 gets ore; the node stays standing | |
| F2 | Stage10 tries it again | "You already harvested this; it is left for others" | |
| F3 | Stage10b harvests it | They get ore too | |
| F4 | Wait a minute | The node turns to stone and regrows later, as before | |

## G. Known recipes

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | Crafting, Refine: scroll down | Gravesteel Ingot, Prospector's Rune, Woodsman's Rune, Minor Mana Potion and Stamina Tonic are greyed at the end: "Not known yet: learn it from a recipe scroll" | |
| G2 | Buy a scroll: Master Smith (gravesteel), Master Enchanter (runes) or General Goods (potions) | Its tooltip says "Teaches ..." | |
| G3 | Double-click it (or **Learn**) | "You learned to make ..."; the scroll is gone; the recipe moves up among the known ones and shows in the Skills tab under Recipes learned | |
| G4 | Use a second scroll of the same recipe | "You already know how to make ..."; the scroll is kept | |
| G5 | Craft it at its station | It works (with the skill level it needs) | |

## H. Add-ins

| # | Do | Expect | Result |
|---|---|---|---|
| H1 | At the alchemy table, Refine: Minor Healing Potion | "Add-ins: 0 of 2 chosen (optional)", with Ruby -> Potent and Amethyst Shard -> Clarifying | |
| H2 | Tick Ruby | "1 of 2 chosen"; the output reads "Potent Minor Healing Potion" | |
| H3 | Tick Amethyst too and craft | "Clarifying Potent Minor Healing Potion"; one vial, two wildflowers, a ruby and an amethyst are gone | |
| H4 | Hover it in the bag | It heals 100 and restores 25 mana; it sits in its own stack, apart from plain potions | |
| H5 | Put plain potions on the bar, get hurt and press the key | A plain one is used first. Double-clicking the variant uses it and its bonus | |
| H6 | Cook meat with a wildflower at the campfire; brew a stamina tonic with an apple | Herbed Cooked Meat (+40 stamina), Sweetened Stamina Tonic (+30 stamina) | |

## I. The windows

| # | Do | Expect | Result |
|---|---|---|---|
| I1 | P, then click the tabs | Character and Skills switch; the face preview only shows on Character | |
| I2 | Gain XP with the Skills tab open | The bar moves as you gather | |
| I3 | Learn a recipe or tick an add-in with crafting open | The window redraws at once | |

## J. A restart keeps everything

| # | Do | Expect | Result |
|---|---|---|---|
| J1 | With a bind point, a running recall cooldown, explored land, visited towns, skills, learned recipes and a variant potion: close the server window and run `play_test.bat` again | All of it is as you left it. A node pulled before the restart still runs out on time (who harvested it is forgotten) | |

## K. Upgrading an old save

| # | Do | Expect | Result |
|---|---|---|---|
| K1 | Join as `Tester` (the character from earlier stages) | It loads (schema v5 → v6 in the server log): unbound, an empty map, every skill at level 1, only the basic recipes | |

## Issues found

| Section | What happened | Fixed? |
|---|---|---|
| | | |
