# Stage 11 play test: living towns and narrative

**Goal:** check the [Definition of Done](STAGE_11.md) by hand. Town staff keep shifts and
townsfolk keep routines. Creatures and NPCs belong to factions, and a player's standing with each
rises and falls and unlocks discounts, wares and quests. Guards fight monsters, and players who
are Hostile; priests heal. NPCs talk through dialogue trees, rumors add leads, and quests come
from organizations, offer choices, run on timers, ask for escorts and defences, and form chains.
Bounty boards post rotating contracts that pay vouchers, which an Artificer turns into rolled
gear. Each biome has a chain from level 1 to the cap, and the crypt has lead-ins. Everything
survives a restart. About two hours (towns take walking; the Dev panel shortens the rest).

**Setup:**
- `play_test.bat` (Dev build, starter kit, stations, dev merchants and Dev commands).
- **Use a new character for sections A-N**, so it starts Neutral everywhere with an empty quest
  log: with the server from `play_test.bat` running, start a second client yourself:
  `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Stage11`.
  Keep the old `Tester` for section P.
- Near spawn (south-west): the Outpost Trader, the **Shrine Keeper** (Temple), the Banker and the
  **Temple Priest** at (-15.5, 4.5).
- Towns: walk until the minimap shows walls or roofs, or use F3, **World**, **Next POI >**. A
  walled town or city has a temple, an inn, the market stalls, the **adventurers' guild** (bounty
  board, Bounty Hunter, Artificer), Town Guards, and the **wardens' stall** with its green awning
  in the guild quarter (Village Reeve, Forester, Hill Warden). Desert towns have the Desert Scout
  (yellow awning), snow villages the Trapper (blue), and mountain holds the Thane in their hall.
- F3 opens the Debug window. Its Dev panel has **+1 level / Level 10 / Level 20**, **Rep Hostile ...
  Rep Exalted** (every faction's standing at that tier), and creature spawns. Its World panel has
  **Time of day** and **Set on server**.
- Keys: **E** talk, **1-9** dialogue answers, **J** quest log, **P** character window (its
  Reputation tab), **M** world map.

Record each step as Pass / Fail / Notes.

## A. Factions and standing

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Target a Town Guard, a villager, a wolf and a bandit | NPCs that leave you alone have green names; the wolf and bandit don't | |
| A2 | P, Reputation tab | Townsfolk, Temple, Mages Guild, Bounty Hunters Guild and the other guilds, all Neutral (0). No monster factions | |
| A3 | Kill a few wolves and a bandit | The tab shows Townsfolk standing going up (and Bounty Hunters for some kills) | |
| A4 | F3: **Rep Friendly** | "You are now Friendly with ..." for each faction; the tab shows Friendly everywhere | |
| A5 | F3: **Rep Neutral** | Back to Neutral (0) | |

## B. What standing unlocks

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Neutral: open a trainer's or merchant's Buy tab | No discount; the rarer recipe scrolls show red "Requires Friendly", Buy greyed out | |
| B2 | F3: **Rep Friendly**, open it again | "Your standing: 5% off." and lower prices; the scrolls can be bought | |
| B3 | **Rep Honored**, then **Rep Exalted** | 10 % and 15 % off | |
| B4 | At level 3, talk to a Town Guard while Neutral, then Friendly | **The Guard's Trust** is offered only once Friendly | |
| B5 | **Rep Hostile**, talk to any merchant or priest | Service refused | |

## C. Guards

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | In a town, F3: spawn a wolf or a brute near a guard | The guard attacks it; the monster fights back; the guard goes back to its post afterwards | |
| C2 | Watch the streets for a minute | Some guards patrol (6 in a city, 3 in a walled or desert town, 2 in a hold or snow village) | |
| C3 | F3: **Rep Hostile** | Guards' names turn orange and they attack you. Others in town leave you alone | |
| C4 | **Rep Neutral** again | Guards leave you alone | |

## D. Priests

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Get hurt (or poisoned), talk to the Temple Priest | A **Heal** button; it restores full health and mana and lifts harmful statuses | |
| D2 | Get hurt again at once and talk to them | Heal counts down from a minute | |
| D3 | Talk to them unhurt | Nothing to mend: no cooldown starts | |

## E. Shifts and routines

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | In a town, F3 World: **Time of day** 17:55, **Set on server**; stand by a market stall | Around 18:00 a second merchant walks in, takes over, and the first walks off. The stall is never empty | |
| E2 | Buy from the night merchant | Same stock and prices | |
| E3 | Talk to the outgoing one before they leave | "The ... is off duty. Find the night shift at the post." | |
| E4 | Set 20:00, then 23:00; watch the townsfolk | Evenings they gather at the inn; at night they go home. By day (10:00) they wander | |
| E5 | Repeat E1 at 05:55 | The day staff take over at 06:00 | |

## F. Organization quests

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | At level 5, talk to the Shrine Keeper by spawn | **Ashes to Ashes** (Temple) is offered | |
| F2 | Take it and look in the log (J) | "Hand it in to a member of the Temple" | |
| F3 | Finish it and hand it in to a town's priest instead | Accepted: any Temple member takes it | |
| F4 | A blacksmith or a merchant | Doesn't offer or take Temple quests | |

## G. Dialogue

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | Talk to a villager or farmhand | A dialogue window with numbered answers; 1-9 picks them | |
| G2 | Talk to one after 22:00 | They send you to bed | |
| G3 | Talk to an innkeeper | News, renting a room (bind) and the shop are among the answers | |
| G4 | At level 7, talk to an enchanter or guildmaster | **The Guild's Errand** through the dialogue | |

## H. Rumors

| # | Do | Expect | Result |
|---|---|---|---|
| H1 | Stand by walking townsfolk, an inn or a market stall for a few minutes | An overheard line in chat now and then (at most one every 3 minutes) | |
| H2 | J | Leads from rumors are listed under the quests | |
| H3 | Keep listening | No rumor twice; one whose quest you've taken isn't heard | |
| H4 | F3: **Level 10**; listen in a town again | The biome chains' rumors for your level (the Hill Warden's, the Scout's) can come up | |

## I. Choices, timers and chains (The Guard's Watch)

| # | Do | Expect | Result |
|---|---|---|---|
| I1 | Level 1: a Town Guard offers **Wolves at the Gate** | The dialog shows the chain and chapter (The Guard's Watch, 1 of 3) | |
| I2 | Finish it and **Into the Crypt**; take **The Last Watch** | A 15 minute clock in the dialog, the log and the tracker | |
| I3 | Log out for a minute and back in | The clock didn't run while you were away | |
| I4 | Let it run out (or log a second character in to wait) | "Quest failed"; it leaves the log and can be taken again | |
| I5 | Finish it in time and hand it in | "Choose one": handing in needs a pick; the pick arrives in the bag | |
| I6 | J | Chains under way are listed with their chapters | |

## J. Escort and defend (The Pilgrim's Way)

| # | Do | Expect | Result |
|---|---|---|---|
| J1 | Level 3: Temple (Shrine Keeper or a priest), **The Pilgrim's Road** | A Pilgrim appears and walks toward the nearest shrine in 20 m legs, waiting for you | |
| J2 | Walk with them | Two wolf ambushes; the Pilgrim never fights back | |
| J3 | Let the Pilgrim die (take it again after) | The quest fails with the reason | |
| J4 | Reach the shrine | The objective completes | |
| J5 | **Vigil at the Shrine** (level 5) | Three waves of skeletons; beating them completes it. Walking away fails it | |

## K. Bounty boards

| # | Do | Expect | Result |
|---|---|---|---|
| K1 | In an adventurers' guild hall, use (E) the bounty board | 3-5 contracts of different levels, marked as contracts | |
| K2 | Look at a board in another town | Different contracts | |
| K3 | Take one, finish it, hand it in to any Bounty Hunter | Gold, Bounty Hunters Guild standing and an **Artificer's Voucher** | |
| K4 | Use the board again | That contract is gone for you: "You've done that contract..." | |
| K5 | Wait for the next rotation (24 real minutes) | New contracts; the one you did can come back | |

## L. The Artificer

| # | Do | Expect | Result |
|---|---|---|---|
| L1 | With a voucher, talk to the Artificer beside the board | A **Commission** button | |
| L2 | Open it; pick a weapon and Might + Swift | The window lets you pick the item type and one or two focuses | |
| L3 | Commission it | The voucher is gone; a piece of gear at your level with stats that fit the focus arrives in the bag | |
| L4 | Try without a voucher, or with a full bag | Refused with the reason | |

## M. The biome chains

| # | Do | Expect | Result |
|---|---|---|---|
| M1 | Level 1: in a walled town or city, find the wardens' stall (green awning, the guild quarter) | The Village Reeve, the Forester and the Hill Warden behind the counter | |
| M2 | Talk to the Village Reeve | **Wolves in the Wheat**, chapter 1 of The Reeve's Troubles | |
| M3 | Play through to **The Ringleader** (F3 +1 level as needed) | Each chapter needs the one before; each pays Townsfolk standing | |
| M4 | Take The Ringleader | "The Ringleader: the foe waits at his camp, N m <direction> of here." Rask and two bandits stand at a camp that way | |
| M5 | Talk to the Reeve again while Rask lives | No second Rask | |
| M6 | Kill Rask; hand it in | "Choose one" of three pieces of gear | |
| M7 | F3: **Level 10**; a desert town's Desert Scout (yellow awning) | Sands of the Sun; the desert has Dune Raiders, Dune Archers, Sand Revenants and Sun Priests | |
| M8 | Level 13: a snow village's Trapper; Level 16: a mountain hold's Thane (in the hall) | The Long Winter and The Thane's Oath; frost wolves, ice revenants and frost ogres in the snow; reavers, crag brutes and barrow wights in the mountains | |
| M9 | F3: **Level 20**; take a last chapter (The Barrow King) | The foe appears at its place with its followers; bigger than its kind | |
| M10 | Log out with a foe waiting, log back in, talk to the giver | The foe is back (it left with you) | |

## N. The crypt's lead-ins

| # | Do | Expect | Result |
|---|---|---|---|
| N1 | Level 6: an enchanter (Mages Guild) | **Whispers of the Warden**: find a crypt entrance, go down, lay two grave acolytes to rest | |
| N2 | Finish it, then a priest (Temple) | **The Warden's Fall** (level 8): destroy the Bone Warden; pick a Lifedrinker rune, grave iron or rubies | |

## O. A restart keeps everything

| # | Do | Expect | Result |
|---|---|---|---|
| O1 | With standings, a quest with a clock, a chain half done, rumors heard and a contract done this rotation: close the server window and run `play_test.bat` again | All of it is as you left it; the clock resumes; the contract is still done for this rotation | |

## P. Upgrading an old save

| # | Do | Expect | Result |
|---|---|---|---|
| P1 | Join as `Tester` (the character from earlier stages) | It loads (schema v6 → v7 in the server log): Neutral everywhere, quests and items as before | |

## Q. The Editor

| # | Do | Expect | Result |
|---|---|---|---|
| Q1 | `Editor.exe`, Quests tab, open `quests/biomes.json` | 24 quests, no problems; the **Quest chains** window lists the six chains | |
| Q2 | Pick The Ringleader | Its "Choose one" section with three gear rewards; Standing rewards; the preview shows the chain and chapter | |
| Q3 | Rename a chain's quest | The chain follows; a dialogue or rumor that names a quest shows a problem when it's renamed | |
| Q4 | Town tab, open `walled_town`, lay it out | The wardens' stall is among the market parts, with no "overlaps another part" in the script log | |

## Issues found

| Section | What happened | Fixed? |
|---|---|---|
| | | |
