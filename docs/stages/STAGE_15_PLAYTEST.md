# Stage 15 play test: content

**Goal:** check the [Definition of Done](STAGE_15.md) by hand: something to do between level 10 and
30, alone and together.
- **Dungeons:** four, from level 6 to 24, each with a boss, and Heroic at 30.
- **Overworld:** rare creatures, and world bosses that are announced, scale and reward everyone.
- **Groups:** group loot, raids, ready checks and target markers.
- **Travel and pastimes:** mounts and fishing.
- **Achievements** and titles.
- **Saves:** everything survives a restart.

About ninety minutes. Sections C and D need **two clients**; section E needs **four**.

**Setup:**
- **Run `play_test.bat gear`** (Dev build, starter kit, stations, Dev commands, a waiting room
  for every dungeon).
  - Fully equipped, with the Stage 14 weapons and set seals.
  - New in Stage 15: a **fishing rod** in the bag, and a **Stablemaster** past the Broker
    (`--dev-stables`).
  - It starts a client called `Tester`.
- **More clients:** with the server from `play_test.bat` running,
  `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Cora`, and the
  same with `--name Dain` and `--name Edda`.
- **Near spawn:**
  - **Waiting rooms**, open-front stone rooms north-west of spawn, 8 m apart going west: the
    Sunken Crypt (6), the Bandit Stronghold (12), the Frozen Barrow (18), the Dwarven Depths (24).
  - The combat arena a little east; the merchants, Banker, Temple Priest, Broker and Stablemaster
    south-west, in a row going west.
- **F3 Dev panel:**
  - **+1 level**, **Level 10 / 20 / 30**, **+1000 gold**, **Reset class**.
  - **Mobs ignore players** is on at start: untick it to be fought (bosses included).
  - **Spawn in front of you:** every creature. A **world boss's** button raises it 15 m ahead as
    the real world boss (new); a **rare's** spawns it as a rare.
- **Keys:** **P** the Character window (its **Achievements** tab), **I** the bag, **E** talk, use
  and fish, **M** the world map, **Enter** chat, **1-9** the action bar.

Record each step as Pass / Fail / Notes.

## A. Dungeons

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Tester: M, the world map | Each waiting room is named with its dungeon and level | |
| A2 | Dev **Level 10**; walk into the Crypt's waiting room | "Entering The Sunken Crypt (level 6) in N..."; at 0 you're inside, with the dungeon's banner | |
| A3 | Untick **Mobs ignore players**; fight to the boss room | The Bone Warden's frame; at two thirds "Rise, my archers!" and **two** archers; at one third two more at the other pillars, Bone Aegis while they live, and Bone Storm circles | |
| A4 | Kill the Warden | The rewards (a Warden's Core and two `warden_spoils` rolls); "Cleared: Sunken Crypt" achievement toast | |
| A5 | Stand in the boss room's exit zone | Back outside the Crypt's waiting room | |
| A6 | Dev **Level 20**; the Bandit Stronghold | Varrick: Lord's Sweep (dazes); at two thirds a cutthroat and a crossbowman; at one third enraged, the other two pillars' guard, and Powder Kegs at you every 6 s | |
| A7 | Still 20; the Frozen Barrow | The Frost Wight: Wight's Cleave (chills); **two** Ice Shards at two thirds, each shattering where it dies; at one third two more and Frozen Floor | |
| A8 | Dev **Level 30**; the Dwarven Depths | The Forge Golem: Molten Floor from two thirds; at one third enraged, two sentinels and pools | |
| A9 | Leave by the entrance room's exit zone (5 s) and by the **Leave dungeon** button | Both return you outside the waiting room you used | |

The bosses are tuned for a group of five at the dungeon's level ([DUNGEONS.md](../DUNGEONS.md#balance)):
alone, the levels above help, and **Mobs ignore players** lets you watch the phases without dying.

## B. Heroic

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Tester at Level 20, Cora at Level 30, in a party; both step into the Crypt's waiting room | No **Heroic** button (not everyone is 30) | |
| B2 | Tester Dev **Level 30**; step out and in again | The countdown has **Heroic**; the leader picks it; both are told; the countdown says "(Heroic)" | |
| B3 | Inside | Every creature is level 30; the Warden's Bone Storm starts in phase 2 | |
| B4 | Kill the Warden | The normal rewards and the Heroic ones (the Gravewarden's rune may be among them); "Heroic: Sunken Crypt" | |
| B5 | Run it again in Heroic the same day | "You've had The Sunken Crypt's Heroic rewards today..."; the normal rewards still come | |
| B6 | A level 29 character steps into a Heroic group's waiting room | They start a group of their own | |

## C. Rare creatures (two clients)

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Tester: spawn **Old Greyjaw** | A gold name, "Rare" by the level; a gold crown on the minimap while it's in view | |
| C2 | Untick **Mobs ignore players**; kill it | Its spoils; "Something Rare" achievement; about one kill in five has **Greyjaw's ring** (+2% crit, +5% move speed). Spawn and kill it again to see it | |
| C3 | Cora (another client) watches from 30 m | Cora sees the gold name and crown too | |
| C4 | Optional: travel into forest or plains far from spawn | A rare among the wanderers now and then (1-3 hours apart each) | |

## D. Group loot (two clients)

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Tester invites Cora to a party | The party frame's **Loot** button reads Group; Tester is `(looter)` | |
| D2 | Spawn and kill Old Greyjaw near Cora (again until it drops gear or a rune) | Its gold is split at once; party chat says what dropped; both get the loot box (Need / Greed / Pass, votes, seconds left) for the gear and runes | |
| D3 | Tester votes Need, Cora Greed | The rolls and the winner in party chat; the item in Tester's bag | |
| D4 | Both Pass on the next box | The item goes to the looter | |
| D5 | Cora fills her bag; she wins an item | It arrives by mail ("Group loot") | |
| D6 | Right-click Cora in the party frame, **Make looter** | Cora is `(looter)`; only she may loot the next corpse | |
| D7 | **Loot** to Personal, then Free for all | Personal: each loots their own pool; Free for all: first come first served | |

## E. Raids, ready checks and markers (four clients)

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Tester and Cora in a party; Dain and Edda in another, Dain leading. Tester: `/rinvite Dain` | Dain's Accept brings Dain and Edda in; the raid window on the right shows two columns, Tester marked `*` | |
| E2 | `/ra hello` from each | Everyone sees raid chat; party chat stays in each party | |
| E3 | Tester: **Ready check** in the raid window | Everyone gets Ready / Not ready; the answers beside the names; a summary line at the end or after 30 s | |
| E4 | Tester: select a dummy, right-click the target frame, Skull; `/mark cross` on another | Everyone sees the symbols over them; Dain (a party leader) can mark for their party only | |
| E5 | Tester: `/raidassist Dain`, then Dain starts a ready check | Allowed | |
| E6 | Dain: `/raidleave` | Dain's party leaves; the raid disbands (one party left) | |

## F. World bosses

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Tester at Level 30, in a party with Cora: Dev spawn **The Elder Dragon** | "Rises in a moment", then to everyone online "The Elder Dragon has risen in the mountains near (x, z)!"; it stands 15 m ahead; the boss frame shows | |
| F2 | Press it again while it's up | Refused: "The Elder Dragon is already up" | |
| F3 | Untick **Mobs ignore players**; Tester and Cora fight it | Its health grows when the second fighter joins in the first minute; Dragonfire circles a moment after it marks the ground | |
| F4 | Walk 60 m+ away from it for 2 minutes | It heals and starts over (announced) | |
| F5 | Kill it (Dev **Level 30** helps; it's built for 10-20 fighters) | "The Elder Dragon has fallen! 2 heroes shared the spoils."; each gets their own roll; "Dragonslayer" with its title | |
| F6 | P, Achievements tab: wear the "Dragonslayer" title | It shows under your name, to Cora too | |

## G. Mounts

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | Tester at Level 10: Dev **+1000 gold**; the Stablemaster | A Riding Horse Bridle for 800; the Warhorse refused below 20 | |
| G2 | Use the Bridle from the bag | 2 s standing still, then riding: about 60% faster; the horse under you; Cora sees it | |
| G3 | Attack a dummy while riding; get on again and swim | Each gets you off | |
| G4 | Get on, then walk into a waiting room | You're on foot inside the dungeon | |
| G5 | Dev **Level 20**, **+1000 gold** to 4 000+: buy the Warhorse | About twice as fast | |

## H. Fishing

| # | Do | Expect | Result |
|---|---|---|---|
| H1 | M: find a river or lake near spawn and walk there; equip the fishing rod | It's held like a weapon | |
| H2 | Look at the water within 12 m, E | The bobber lands; after 4-15 s "A bite! Press E" | |
| H3 | Press E too early on the next cast | It's scared off | |
| H4 | On a bite: E, then hold E to reel, letting go when the strain is high | "You caught ..."; Fishing XP; "Gone Fishing" | |
| H5 | Hold E all the way on a strong fish (a pike, deeper water) | The line can snap | |
| H6 | Optional, in a town: an Innkeeper | Buys fish for about 45% of their value; sells River Perch (2 for 8 gold) and Speckled Trout (11 gold) | |
| H7 | At the campfire by spawn, cook a perch or carp | Grilled Fish; Cooking XP | |

## I. Achievements

| # | Do | Expect | Result |
|---|---|---|---|
| I1 | P, Achievements tab | Points, the title worn, seven categories; progress bars; dates on the earned ones | |
| I2 | Dev **+1 level** to a new level milestone | Its toast and points; a party member gets a chat line | |
| I3 | Wear a title, then None | Under your name and gone again | |

## J. Saves

| # | Do | Expect | Result |
|---|---|---|---|
| J1 | Note Tester's achievements, title, Bridles, the Heroic lockout and Fishing level; close the server window and run `play_test.bat gear` again | All as they were; the Crypt's Heroic rewards are still refused today | |
| J2 | The party | Restored, looting as Group with the leader as looter; the raid is gone (raids aren't saved) | |
| J3 | Riding when the server stopped | On foot after the restart, the Bridle kept | |

## K. The Editor

| # | Do | Expect | Result |
|---|---|---|---|
| K1 | Editor, **Achievements** tab: open `achievements.json` | Categories, the list, an achievement's fields with `of` offered per kind, no problems | |
| K2 | Give an achievement a title another one has | A problem names both; undo clears it | |
| K3 | **Tables** tab: open `dungeons/stronghold.json`, then `creatures/creatures.json` | The Encounters panel lists the Stronghold, then every rare and world boss, with no problems | |

## Not in this play test

- **Balance:** `test_encounters` fights every boss with bot groups (`Tests.exe -tc="Encounters:
  every*" --no-skip`, report in `cache\logs\balance_stage15.md`; DUNGEONS.md#balance).
- **Scale:** `scripts\run_load_test.ps1 -WorldBoss -Port 27140` (128 bots and a world boss by
  spawn; LOAD_TESTING.md#world-boss).
- **World boss schedules:** the real 4-6 hour timers. `--world-boss-scale 0.01` makes them
  minutes, but the places are 300-3000 m out.
