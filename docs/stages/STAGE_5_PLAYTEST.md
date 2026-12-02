# Stage 5 play test: the Definition of Done by hand

**Goal:** confirm in the real client what the automated tests can't. About 25 minutes:
- creatures path and fight sensibly in the world;
- two players enter the crypt together;
- they fight through it and beat the Bone Warden;
- they get its rewards.

**Setup**
1. Close any old server window, then run `play_test.bat`. It builds, then starts the server with
   `--dungeon-portal crypt --debug-paths` and a client named *Tester*.
2. For the second-client steps, start another client from `code/`:

   ```powershell
   ..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Watcher
   ```
3. Pick a class (Fighter is easiest), then in the Character window (P) press Dev **Level 10**. The
   crypt's creatures are level 6–10.

Record each step as Pass / Fail / Notes.

## A. Creatures in the world

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Turn the F1 overlay on (it lists the nearest POI) and walk to the nearest camp (bandits) or ruin (skeletons) | Its creatures are there: some wander a little near home | |
| A2 | Walk into view of one | It and the rest of its camp come for you; cyan path lines show their routes (F1) | |
| A3 | Watch an archer | It keeps ~14 m away, backs off if you rush it, and its arrows hit you | |
| A4 | Run up a hill, over partial steps / ramps | Melee creatures follow up steps and ramps without getting stuck | |
| A5 | Climb somewhere they can't reach (a 2+ block ledge) | They gather below, then after ~8 s give up and walk home ("Immune" if hit on the way) | |

## B. Into the crypt together

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Walk to the purple portal ~10 m north-west of spawn | A banner: "Entering The Sunken Crypt in 10... 1 / 5 in the group" | |
| B2 | Watcher walks in before it reaches 0 | Both banners show 2 / 5; at 0 you both arrive together in a dim room with a glowing portal | |
| B3 | Look around | "The Sunken Crypt" banner, then its name and a **Leave dungeon** button top right | |
| B4 | Walk into the exit portal | Back outside in front of the overworld portal; walk in again (alone this time: a new crypt) | |
| B5 | Second run vs first | The rooms and their order differ | |

## C. Fighting through

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Enter a combat room | The whole room's pack aggroes together | |
| C2 | Fight a **Bone Mage** | It shows a cast bar for Bone Bolt; a stun (Shield Bash) interrupts it | |
| C3 | Hurt a creature near a **Grave Acolyte** | The acolyte casts Grave Mend on it (green +N) | |
| C4 | The stairs corridor | Creatures path up the half steps and the ramp to reach you | |
| C5 | The vault (treasure) | Two crypt chests: E opens them (Bone Dust, Gravesteel...) | |
| C6 | Die in the crypt | You respawn at the crypt entrance, not outside | |

## D. The Bone Warden

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Enter the boss room | The Warden yells; the doorway behind you fills with purple barrier; the boss frame shows "Phase 1" and "The way out is sealed" | |
| D2 | Fight | Red circle telegraphs (Cleaving Slam) under you: moving out avoids the hit; its swing is telegraphed (red) | |
| D3 | Below 66% | "Rise, my archers!", four skeleton archers at the pillars, "Phase 2" | |
| D4 | Both players run out of the room (or die) | The seal opens, the Warden goes back to full, the archers vanish, "Phase" clears | |
| D5 | Fight again, below 33% | "Phase 3", it enrages, takes almost no damage (Bone Aegis) until the archers die; Bone Storm circles every 5 s | |
| D6 | Kill it | "The Sunken Crypt cleared! You receive: Warden's Core, ..." for **both** players; the seal opens; a portal appears where it fell | |
| D7 | Walk into that portal | Back in the overworld | |

## E. Rewards

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Inventory | A Warden's Core (and the spoils: Gravesteel / Lifedrinker rune / ...) | |
| E2 | At a workbench: craft part **Warden's Blade** from Warden material, then assemble **Warden's Edge** with a hilt | A new sword with high damage; it shows on your avatar | |
| E3 | (If you got one) Affix the Lifedrinker rune to a weapon, hit things | You heal a little on each hit | |

## Notes

- Feel: are creatures' paths believable? Is the boss readable (telegraphs long enough, phases
  clear)? Does entering / leaving feel instant?
- Known gaps: boxes instead of animated models, no sound, ImGui HUD, the portal group is a time
  window until Stage 6 parties.
- Offline layout preview: `Client.exe --dungeon crypt --dungeon-seed N`.
