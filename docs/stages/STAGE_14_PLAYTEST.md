# Stage 14 play test: classes

**Goal:** check the [Definition of Done](STAGE_14.md) by hand.
- **Classes:** four base classes, the new Rogue among them.
- **Choices:** a Path, House, Guild or School at 10, a specialisation at 20, the cap at 30.
- **Shared kits:** Ranger and the Paladins share a core.
- **Talents:** a tree per Path, a Mage's second school, and resets for gold at a Guildmaster.
- **`dot_resist` and gear sets.**
- **Saves:** everything survives a restart.

About seventy-five minutes. Section B needs **two clients**.

**Setup:**
- **Run `play_test.bat gear`** (Dev build, starter kit, stations, the arena and Dev commands).
  - Fully equipped, with a sword.
  - New in Stage 14: a dagger, a bow and a staff in the bag, and four of each set's seal.
  - It starts a client called `Tester`.
- **Use new characters**, so the class picker comes up. Start them yourself with the server from
  `play_test.bat` running: `..\cache\build\bin\Dev-x64\Client\Client.exe --connect
  127.0.0.1:27015 --name Cora`, and the same with `--name Dain`.
- **Near spawn:**
  - The **combat arena** is a little east: training dummies and brutes.
  - The Temple Priest, the Banker and the merchants stand south-west.
- **Towns:** use F3, **World**, **Next POI >** until a walled town or city. Its adventurers' guild
  has the **Guildmaster** (resets) and the **Artificer's bench** (sets).
- **F3 Dev panel:**
  - **+1 level**, **Level 10 / 20 / 30** (Level 30 is new) and **+1000 gold**.
  - **Reset class**, which opens the class picker again.
  - **Mobs ignore players**, which is on at start: untick it to be fought.
  - Spawn buttons for every creature, the level 21-30 ones included.
- **Keys:**
  - **P** opens the Character window (its **Talents** tab) and **K** the abilities.
  - **E** talks and **I** opens the bag.
  - **1-9** use the action bar.

Record each step as Pass / Fail / Notes.

## A. Choosing a class

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | As Cora, the class picker | Four classes: Fighter, Mage, Healer, Rogue; each names its paths (the Rogue: Thieves Guild, Defenders of the Wilds, Path of Discipline) | |
| A2 | Pick Rogue; P | "Rogue - level 1"; stamina; "Coming up" lists Backstab at 2 and onwards, the path choice at 10 and the specialisation at 20 | |
| A3 | K | Stab only; it is on the bar | |

## B. The Rogue

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Equip the dagger; hit a training dummy with Stab | Faster blows than the sword, each for less | |
| B2 | Dev **+1 level** to 8, one at a time | Backstab (2), Poison Blade (3), Hide (4), Evade (6), Smoke Bomb (8) arrive, each with a level-up message | |
| B3 | Hide | You walk at about 70%, and draw faint to yourself | |
| B4 | As Dain (another client), stand 20 m from Cora, then walk up to 6 m | At 20 m Cora is gone; within 8 m she appears, faint | |
| B5 | Cora invites Dain to a party; Dain walks back to 20 m | Dain now sees her at any distance, faint | |
| B6 | Cora Stabs the dummy | Hide ends; its cooldown starts then (10 s), not when it was cast | |
| B7 | Untick **Mobs ignore players**. Spawn a Brute 10 m off; Hide; walk to 4 m, then 2 m | It doesn't notice you at 4 m; at 2 m it does, and its blow ends Hide | |
| B8 | Dain holds a dummy's attention; Cora Backstabs it from behind, then from in front | From behind: about 2.5 × as much | |
| B9 | Poison Blade, three times | Poisoned, stacking | |
| B10 | Smoke Bomb next to a Brute that's fighting you | It's dazed and loses you | |

## C. Paths and talents (level 10)

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Cora: Dev **Level 10**; P | "Choose your path": the Rogue's three | |
| C2 | Choose Thieves Guild | "Rogue - level 10 - Thieves Guild"; Garrote now, Cheap Shot at 14 | |
| C3 | Talents tab | Knife, Dirty Tricks and Shadow, five rows each; 1 point; row 2 greyed, its tooltip says why | |
| C4 | Learn a row 1 talent; +1 level; learn it again | The rank and points follow; at 2 points the branch's row 2 opens | |
| C5 | Garrote a dummy; Cheap Shot (level 14) | Bleeding; stunned | |

## D. Specialisations, shared kits and level 30

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Cora: Dev **Level 20**; P | "Choose a specialization": Thief or Assassin only | |
| D2 | Choose Assassin; Eviscerate a dummy; at 24, Vanish | Eviscerate lands; Vanish leaves you hidden and evading | |
| D3 | Dev **Level 30** | Level 30; 21 talent points in all; "+1 level" goes no further | |
| D4 | Dev **Reset class**; Fighter; Level 20; Path of Nature, then Ranger | Aimed Shot (20), Hunter's Mark (24) and, at 28, Pinning Shot | |
| D5 | **Reset class**; Rogue; Level 30; Defenders of the Wilds; Ranger | The same Aimed Shot and Hunter's Mark, but Venom Arrow at 28 (no Pinning Shot) | |
| D6 | As Dain: Healer, Level 30, House of Light, Divine Paladin. P | The Paladin core (Lay on Hands, Consecration) and Spirit Ward at 28; "DoT resist 25%" in the stats | |

## E. A Mage's second school

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Dain: **Reset class**; Mage; Level 20; School of Fire; Pyromancer. Equip the staff | Meteor and the School's spells; Fire Storm and Combustion | |
| E2 | Talents: a Frost branch and an Arcana branch beside Fire's three | Both open; their row 1 talents name Frost Snap and Arcane Spark | |
| E3 | Learn the Frost branch's row 1 | Frost Snap is known, and chills a dummy | |
| E4 | Try the Arcana branch | Refused: only one second school | |

## F. Resets at the Guildmaster

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Dain (level 20, some talents): +1000 gold, F3 **Next POI >** to a town; at the adventurers' guild, E on the Guildmaster | "I'd like to rethink my training" opens the Talents tab with the three resets: 100, 400 and 800 gold (5, 20, 40 × level) | |
| F2 | Reset talents only | 100 gold gone; points back, School and Pyromancer kept; the next talents reset now shows 200 | |
| F3 | Reset everything from tier 2 | The School and specialisation are gone; "Choose your path" again; the cost was doubled too | |
| F4 | Walk away from the Guildmaster | (Dev servers offer resets anywhere; on a normal server they go when you leave.) Note what you see | |

## G. Damage over time

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | Cora (Rogue) poisons Dain (the Divine Paladin from D6) in a duel; time it | Poison Blade's 8 s lasts about 6 s on Dain; the damage per tick is the same | |
| G2 | At an Artificer or from loot: armour "of Fortitude" | Its tooltip: +10% DoT resist; worn, the Character window's DoT resist rises | |

## H. Gear sets

| # | Do | Expect | Result |
|---|---|---|---|
| H1 | Tester (Fighter, Level 20; the gear kit's seals): the Artificer's bench, Commission | A Set row: None, Vigilant, Magus, Devout, Shadow, each with the seals held; a set greys out the slots it has no piece for | |
| H2 | Commission a Vigilant helm, then boots | Each takes a seal, not a voucher; "Stalwart Helm of the Vigilant"-style names | |
| H3 | Wear both; hover one | The tooltip lists the set, "2 of 4 worn", and the 2-piece bonus "(active)" | |
| H4 | Make and wear two more pieces | The 4-piece bonus is active, with its script's text | |
| H5 | Dev **Reset class** to Fighter at level 10, then try a set piece | "The Vigilant set needs level 20" | |

## I. Levels 21-30

| # | Do | Expect | Result |
|---|---|---|---|
| I1 | Tester at Level 20: spawn a Rime Stalker (21), then a Bone Colossus (30); untick Mobs ignore players | Each fights at its level; the Colossus is far tougher | |
| I2 | Kill the Rime Stalker | XP toward 21; its loot may hold gold, gems or a seal | |
| I3 | Optional: travel 600 m or more from spawn into snow, mountains or desert, or 24 m under the surface in a cave | Level 21+ wanderers; none near spawn | |

## J. Keystones

| # | Do | Expect | Result |
|---|---|---|---|
| J1 | A Thieves Guild Rogue at 30: the Talents tab's row 5 | Cutthroat, marked as a keystone, with its text | |
| J2 | Learn it; hit a dummy below 30% | About a quarter more damage than above 30% | |

## K. Saves

| # | Do | Expect | Result |
|---|---|---|---|
| K1 | Note Cora's class, Path, specialisation, talents, gear and the reset count; close the server window and run `play_test.bat` again | All as they were | |
| K2 | Optional: a world folder from Stage 13 (`cache\server\world_<seed>` copied before this stage) | It loads; a character's old specialisation is cleared and the path choice is open, with the class, level, items and gold kept | |

## L. The Editor

| # | Do | Expect | Result |
|---|---|---|---|
| L1 | Editor, Classes tab: open `classes.json` | Classes, Kits, Talents (by tree and branch, keystones marked) and no problems | |
| L2 | Set a talent's row to 9 | Class problems names it; undo clears it | |
| L3 | Open `items/sets.json` | The four sets, their bonuses, and the two set scripts found | |

## Not in this play test

- **Balance:** `test_balance` measures it (`Tests.exe -tc="*balance*" --no-skip`, report in
  `cache\logs\balance_stage14.md`).
- **Scale:** `scripts\run_load_test.ps1 -Combat` (128 bots of four classes, Rogues hiding).
