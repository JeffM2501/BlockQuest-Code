# Stage 4 play test: the Definition of Done by hand

**Goal:** confirm in the real client what the automated tests can't: a player picks a class,
fights the arena with responsive feedback, levels into a specialization, uses a Lua-scripted
ability, and a second client sees it all. About 20 minutes.

**Setup**
1. Close any old server window, then run `play_test.bat` (rebuilds, starts the server with
   `--combat-arena --dev-commands`, opens a client named *Tester*).
2. For the second-client steps, start another client from `code/`:
   `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Watcher`
3. To start fresh, delete `cache/server/characters/Tester.json` first.

Record each step as Pass / Fail / Notes. A step fails if the expected result doesn't happen or
feels wrong (lag, misleading feedback); write down what you saw.

## A. Class and first fight (Fighter)

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Join | "Choose your class" window: Fighter, Mage, Healer with descriptions and their specializations | |
| A2 | Click **Fighter** | Toast "You are now a Fighter"; bar slot 1 Strike, 2 Cleave; player frame shows "Lv 1 Fighter", health / stamina / mana bars | |
| A3 | Walk ~10 m east to the arena | Four dummies in a row (labels with F1), two brutes further out | |
| A4 | Point at the **Training Dummy**, left click | It becomes your target: red ring under it, marker over its framed nameplate; white damage number rises; it flashes red; target frame shows it and "your DPS" | |
| A4b | Press **Tab** a few times, then Esc | The target moves dummy to dummy (nearest first), then clears | |
| A5 | Spam left click | Hits at most about once a second (Strike's cooldown curtain on slot 1) | |
| A6 | Press 2 (Cleave) facing two dummies | Both take damage; stamina bar drops; slot 2 shows a 5 s cooldown | |
| A7 | Cleave the **Armored Dummy**, then the plain one | Armored takes noticeably less | |
| A8 | Stop for 10 s | Dummy health refills; DPS line goes away | |

## B. Defence

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Stand in front of the **Sparring Dummy** | Every ~3 s it turns red with a red ring under it, then hits you (red number, health drops) | |
| B2 | Hold **Q** facing it when it swings | "Blocked N" for less damage; stamina drops; you walk at half speed | |
| B3 | Press **Left Alt** (no keys) as it turns red | You dash backwards ~4.5 m, "Dodged" or no hit; stamina -25; no rubber-banding | |
| B4 | Alt + A | Dash to the left | |
| B5 | Spam Alt with empty stamina | Nothing happens (and no snapping back) | |

## C. Brutes, death, XP

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Walk within 12 m of a brute | It walks at you (steps up ledges), winds up (red), swings | |
| C2 | Fight it with Strike / Cleave until it dies | Its health bar empties; it falls flat and vanishes after ~3 s; loot toast ("Brute dropped: ..."); XP bar moves (60 XP) | |
| C3 | Run 35 m away from a brute that's chasing you | It gives up and walks home ("Immune" if hit on the way) | |
| C4 | Let a brute kill you | "You died" screen, can't move; **Respawn now** puts you at spawn with full health (or wait 15 s) | |
| C5 | ~20 s later | The brute is back at its spot | |

## D. Specialization and a Lua ability

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | P (Character window) → Dev **Level 10** | "Level 10"; new abilities in the window (Shield Bash, Charge, War Cry); they appear on the bar | |
| D2 | Choose **Berserker** | Whirlwind and Rage listed; Whirlwind on the bar | |
| D3 | Whirlwind next to two dummies, walking | Channel bar for 2 s; ~4 hits on each; you can move while spinning | |
| D4 | Charge (Lua: needs an enemy within 10 m) with nothing near | Refused: "Nothing to charge at" | |
| D5 | Charge toward a brute | You land next to it; it takes damage and is Dazed (status icon in the target frame) | |

## E. Ranged and healing (switch classes)

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Character window → Dev **Reset class**, pick **Mage** | Bar: Strike, Arcane Bolt, ... | |
| E2 | Point at a dummy, press Arcane Bolt | 1 s cast bar, a purple projectile flies to the dummy, damage number | |
| E3 | Cast it and walk during the cast | "Interrupted: you moved" | |
| E4 | Aim slightly off the dummy (marker still on it) | The bolt still flies straight at it (soft lock aims it at the dummy) | |
| E5 | Reset to **Healer** on the Watcher client; hurt Tester on the sparring dummy | | |
| E6 | Watcher points at Tester, casts Heal | Green "+N" over Tester on both screens; Tester's health rises | |
| E7 | Heal with nobody under the cursor | Heals yourself | |

## F. What the other player sees (Watcher)

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Tester fights near Watcher | Watcher sees Tester's projectiles, cast bar in the target frame, hit flashes, health bar on the nameplate | |
| F2 | Tester dies | Watcher sees the body flatten / greyed name | |

## G. Persistence

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | Note class / level, close the server window and run `play_test.bat` again | Same class, specialization, level, XP and action bar | |

## Notes

- Feel, not just function: does a hit feel instant? Do numbers and flashes line up with what you
  did? Is the red telegraph long enough to react?
- Known gaps: no animation (boxes only), no sound, ImGui HUD placement is provisional.
