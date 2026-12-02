# Stage 6A play test: saving, chat, parties, trades, merchants, duels

**Goal:** confirm in the real client what the automated tests can't. About 25 minutes:
- progress survives a server restart;
- names are protected;
- two players can chat, party up, trade and duel;
- merchants work;
- Release runs from the cooked pack.

**Setup**
1. Close any old server window, then run `play_test.bat`. It now also passes `--dev-vendors`.
2. For the second-client steps, start another client from `code/`:

   ```powershell
   ..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Watcher
   ```
3. Saves go to `cache\server\world_<seed>\`. To start from scratch, close the server and delete
   that folder.

Record each step as Pass / Fail / Notes.

## A. Saving

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Pick a class, press Dev **Level 10**, craft something, put a workbench down (bar + click), mine a few blocks | — | |
| A2 | Close the client, then the server window (Ctrl+C). Run `play_test.bat` again | The server log says `game database ... 1 account(s)` and `edited column(s) on disk` | |
| A3 | Look around | Same class and level, same inventory and equipment, standing where you logged out; the workbench and the holes are still there | |
| A4 | Pick the workbench back up (X) | It's yours: it goes into your bag | |

## B. Names

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | With Tester online, start a client `--name Tester --key-file %TEMP%\other.key` | Refused: "The name Tester belongs to another player" | |
| B2 | Start a second client `--name Tester` (same machine, default key) while the first is online | Refused: "Tester is already in the world" | |

## C. Chat

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Enter, type "hello", Enter | It shows in your chat and in Watcher's; a bubble over Tester's head on Watcher's screen | |
| C2 | Walk 40 m away and say something | Watcher doesn't get it; `/y` (world) does reach them | |
| C3 | `/w Watcher hi`, then Watcher types `/r back` | Pink whispers both ways | |
| C4 | Paste 6 lines quickly | "sending messages too fast: muted" | |
| C5 | `/help` | The command list | |

## D. Parties

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Click Watcher, press **Invite** in the Player panel | Watcher gets an Accept / Decline window; on Accept both see the party frame (`*` = leader, health bars) | |
| D2 | Kill a creature with Tester near Watcher | Watcher gets XP too | |
| D3 | Tester (leader) walks into the crypt portal with Watcher within 25 m | Watcher's banner shows the countdown too; both arrive in the same crypt | |
| D4 | Watcher leaves the dungeon, then walks into the portal again | Straight back to Tester's crypt ("Joining your party...") | |
| D5 | Right-click Watcher in the party frame → Make leader; then `/leave` | Lead passes; leaving disbands the pair | |

## E. Gold, trades and merchants

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Kill a few creatures / open a chest | "dropped: N gold, ..."; the gold shows bottom right | |
| E2 | Walk to the merchants south-west of spawn; aim at the Outpost Trader, press E | The trader's window: Buy / Sell / Buy back | |
| E3 | Sell some hides; buy back one sale; buy coal | Gold goes up and down; bag updates; stock counts down for limited items | |
| E4 | Walk away | The window closes | |
| E5 | Stand next to Watcher, click them, **Trade**. Watcher accepts. Offer gold and an item; Watcher offers an item | Both windows show both sides | |
| E6 | Tester accepts, then Watcher changes their offer | Tester's accept is cleared | |
| E7 | Both accept | "Trade complete"; items and gold swapped | |

## F. Duels

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Click Watcher, **Duel**; Watcher presses Fight | Countdown banner, an orange ring on the ground | |
| F2 | Hit each other | Damage only between you two (a third player or creature isn't involved) | |
| F3 | Bring Watcher to low health | At the killing blow Watcher stays at 1 health; "Tester wins the duel" | |
| F4 | Duel again and walk out of the ring | You lose ("left the ring") | |

## G. Release from the cooked pack

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | `scripts\build.ps1 -Config Release` | The build log ends with the cooker line (files, cooked stamps, content hash) | |
| G2 | Run the Release client against the Dev play-test server | It connects (same content hash) | |

## Notes

- **Feel:** is chat readable? Is the trade window clear about what changed? Are merchant prices
  sensible?
- **Known gaps:**
  - ImGui windows (the game UI comes in 6B);
  - parties don't survive a server restart;
  - the key file is the identity: copying it is copying the player.
