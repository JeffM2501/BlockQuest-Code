# Stage 17: First Release

**Definition of Done:** someone who has never seen the project downloads the game, signs in, and plays
their first hour without help or a command line.
- **Download:** one zip for Windows holds the game; it runs on a machine with no developer tools and
  finds the servers by itself. A server zip for Windows and Linux.
- **Settings:** sound, display, controls and accessibility options in the game, saved, and applied
  without a restart.
- **A game menu:** Esc leads to settings, the character list and quitting.
- **Keys** can be changed, and every hint on screen names the player's own key.
- **The first hour:** new characters start in a town, and a short chain of quests teaches the game.
- **Updates:** an old game says so and offers the new one, before sign-in.
- **When it breaks:** a crash leaves a report the player can send.
- **A real server** runs on the internet, with Google, GitHub and Discord sign-in tried for real.
- **Every test passes,** with no "known failures".

> **In progress** (approved 2026-12-23 with the proposed answers, see [Decisions](#decisions)).

**Why this stage.** The feature plan (`working _docs/mmorpg-features-plan.md`) ended with Stage 16.
What it leaves unbuilt is small (boats, storage chests). The game can be hosted online now, but nobody
outside the project could get it, set it up or find their way in it. Other themes are
[below](#not-in-this-stage).

## What's there now

- **No settings.** Volumes, view distance, FOV and vsync are command-line flags or sliders in the F3
  debug window, and none is saved. No full screen, no mouse sensitivity.
- **No menu.** Esc closes windows. `/logout` (Stage 16) is the way back to the characters.
- **Keys are fixed** in the code (`ClientApp.cpp` and others), and texts name them ("Press E").
- **Developer keys are live in Release:** F2 (uncapped FPS) and F3 (the debug window).
- **The start is empty.** New characters appear alone in the plains at (0, 0). The nearest town,
  Rowanton, is about 630 m away, and nothing says so. The first quest givers are in towns.
- **Quests thin out:** about 55 for levels 1-7, about one a level from 10 to 19, none from 20 to 30.
- **No package.** `build.ps1 -Config Release` leaves `Client.exe`, `SDL3.dll` and a 6.6 MB pack in
  three folders. The game keeps its files in a `cache/` folder it finds from where it is.
- **The Master Server's address** is only a flag (`--master-url`). Without it the sign-in screen offers
  local play.
- **A game of another version** is refused with `VersionMismatch` or `ContentMismatch`, after signing
  in and choosing a server.
- **No log file and no crash report** from the client: its log goes to standard output.
- **Close to the limits at 128 players** (Stage 16): tick 9.3 of 10 ms, upstream 3.8-3.9 of 4 KB/s. A
  server's first tick takes about 3.4 s, with ticks of 0.3-0.6 s while many join.
- **Seen but not explained:** a real client froze for about 12 s just after joining, in two runs of
  Stage 16 milestone 11.
- **Known failures:** `test_roads` (two roads side by side for over 60 m), `test_edit_stamp`
  (`crypt_entrance`), the Editor self-test (`playtest.json` needs a quest from another file),
  and six dead image links in `concept_art_showcase.md`.
- **Never tried:** a VPS, Caddy, the systemd units, the real sign-in providers.

## Proposed defaults (change before approving)

**Settings** (`settings.json` in the player's folder; a flag still wins for that run):

| Tab | Options |
|---|---|
| Sound | master, music and effects volume; mute when in the background |
| Display | window, borderless or full screen; vsync; frame limit; view distance; FOV; particles; brightness |
| Controls | mouse sensitivity, invert Y, camera distance, first or third person; the key list |
| Interface | UI scale, chat text size, stats strip, damage numbers, auto loot |
| Accessibility | colours for enemy and ally that don't rest on red and green, less camera shake and flashing, hold or toggle for block and sprint |

**Game menu** (Esc with nothing open): Resume, Settings, Help, Characters, Quit. The world goes on
behind it. Leaving during a fight keeps the character in the world for 10 s, so it's no escape.

**Keys:** every action has a name, a default key and a second key. A key used twice is shown and
settled when set. Texts use `{key:interact}` and show the player's own key.

**Player files:** `%LOCALAPPDATA%\BlockQuest` in the packaged game (settings, sign-in, key files, known
servers, logs, crash reports). The workspace keeps using `cache/`.

**The start:** `game.json` says where new characters appear: `town` (the inn of the nearest walled town)
or `origin` (today's). Tests, load tests and `play_test.bat` keep `origin`. Existing characters aren't
moved.

**The first hour:** a chain of about eight quests in the starting town, levels 1 to 4: talk, equip,
fight a dummy, gather, craft, cook, bind at the temple, and a wolf hunt outside the gate that leads
into the quests already there. Each step shows one hint, which goes away for good once done or
dismissed. Hints can be turned off.

**Releases:**
- **Version numbers** like `0.17.0`, in the game, the server, the zip's name and a git tag.
- **`scripts/package.ps1`** builds, tests, cooks and makes the zips, with the licences of everything
  inside.
- **The Master Server** answers `/client/latest` (version, page, notes). The game asks before sign-in;
  an old one shows "A new version is out" with a button to the download page. It doesn't replace
  itself.
- **The server list** marks servers of another version, and they can't be picked.

**Crash reports:** a small dump and the last log, kept in the player's folder. The next start offers to
open the folder. Nothing is sent by itself.

**Load targets:** the present ones stay, with room to spare: upstream at or below 3 KB/s and the tick
average at or below 8 ms with 128 players; no server tick over 250 ms while 128 join.

## Milestones

| # | Milestone | Status |
|---|---|---|
| 1 | A clean start: the known test failures and dead links fixed; `run_tests.ps1` passes whole on Windows, and the full suite on Linux | done |
| 2 | Settings: `settings.json`, the settings window, full screen, everything applied live | done |
| 3 | The game menu; leaving during a fight; developer keys only with `--dev-tools` in Release | done |
| 4 | Keys: named actions, changing them, texts that show the player's own key | done |
| 5 | The start: new characters begin in a town | done |
| 6 | The first hour: the starting quests and the hints | done |
| 7 | Smooth joining: the server's first tick, ticks while many join, the client's freeze after joining | done |
| 8 | Room at 128 players: upstream and tick cost down to the new targets | done |
| 9 | Log files and crash reports, game and server | done |
| 10 | The package: player files in their own folder, the Master Server's address built in, licences, the client and server zips | done |
| 11 | Versions and updates: `/client/latest`, the notice, the server list | done |
| 12 | A real server on the internet, with real sign-ins (needs the project owner) | in progress: the server runs at `odyssey.hopto.org`, and a player on another machine signed in and played. That showed models without textures in towns (more textured faces than the renderer had room for), fixed in 0.17.1. 0.17.2 made sign-in and the services safer, and testing keys decide who may play. Still to try: Google, a backup restored, an update with an announced shutdown, a day of running |
| 13 | Play test and wrap-up (`STAGE_17_PLAYTEST.md`): the first hour on a clean Windows machine, by people new to the game | planned |

Each milestone ends with its tests passing, the docs updated, the Editor self-test and the full
suite green, and a commit when the project owner asks.

**Order:** 1 comes first, so that a red test means something from then on. 2 to 4 build on each other,
as do 5 and 6, and 10 to 12. 7, 8 and 9 stand alone.

## Milestone notes

**1. A clean start.** Each failure is settled for its cause: the data is wrong, or the check is. No
check is loosened just to pass. The roads and the crypt stamp belong to other agents' work, so what
changes there is kept small and written down.

What each one was:
- **`test_edit_stamp`: the data was wrong.** `crypt_entrance` had three lava blocks on the edge of its
  roof (not a marker problem, as Stage 14 had noted). Lava there spills once anything near it changes,
  and one block was also beside a hole over the waiting chamber, where lava does 30 damage. The three
  now stand on parts of the roof that hold them. The test prints each stamp's problem from now on.
- **`test_roads`: the check was too wide.** The two roads (from the barrow and the outpost near 1600, 550
  to the same shrine) run 24-30 m apart, but on a hillside with 14-20 m of height between them, so they
  can't be one road. The check now counts a stretch only where a road within `max_grade` could cross
  from one to the other. The 60 m limit is the same; the longest such run is 44 m. Letting spurs see
  more of each other (16 planning tiers for 4) was tried and dropped: planning took 2.4 times as long,
  every world's roads moved, and another pair ran side by side for 61 m.
- **The Editor self-test: the check was wrong.** It read each saved quest file alone, but the game reads
  them all together and a quest may require one from another file. It now adds the other files' quests.
- **The docs:** the six images in `concept_art_showcase.md` were linked by a path on one computer. They
  were in the same folder all along.
- **Found on Linux:** `test_combat_loopback` and `test_dungeon_loopback` both used port 27231, so one failed
  whenever they ran at the same moment. Each test server has its own port now.

Checked: every test file on Windows (597 cases, 6 files at a time) and on Linux (all 597, the two files
above run again after the port changed), the Editor self-test and `check_docs.py`: nothing fails.

**2. Settings.** One table of options (name, kind, range, default, what applies it) drives the file, the
window and the flags. A damaged file gives the defaults and keeps the old one beside it.
- **Tests:** round trip, unknown and out-of-range values, a flag over a saved value, the window drawn
  by `--ui-screenshot`.

Built as planned; [SETTINGS.md](../SETTINGS.md) lists every option. What came out differently, or was
found on the way:
- **View distance online (protocol 36).** The server fixed a client's distance when it joined, so the
  new `ViewDistance` action tells it a changed one. The window offers up to 384 m, the most the server
  sends; `--view-radius` still goes further offline.
- **No camera shake.** The game has none, so "Less flashing" covers what there is: the red flash on
  hits, flickering lamps, pulsing bars and marks.
- **The camera is remembered:** V and the mouse wheel change the same options as the window.
- **The UI kit has a slider now**, in the Editor's UI tab too.
- **Lists scrolled to their end stopped short** by up to 32 pixels (the chat's newest line was cut).
  The content's height was worked out from a huge scroll offset, and lost its precision. Fixed.
- **Esc** opens the window when nothing else is open, until milestone 3 puts the game menu there.

Checked: all 605 cases on Windows and on Linux, the Editor self-test, and the client run offline with
saved, damaged and old files, borderless and in full screen. Not checked by hand: the window used with
a mouse, the sounds, and the two "press once" keys.

**3. The menu.** The server keeps a character that leaves while fighting for 10 s, still hittable; coming
back in that time takes it over. A crash or a lost connection gets the same.
- **Tests:** leaving in and out of a fight, coming back in time, a server shutdown meanwhile.

Built as planned ([COMBAT.md](../COMBAT.md#leaving-during-a-fight),
[GAME_UI.md](../GAME_UI.md#the-game-menu), [BUILD.md](../BUILD.md#developer-keys)). What was decided or found
on the way:
- **"In a fight"** is the state the client already shows: 5 s since the last hit given or taken. The 10 s
  don't grow with new hits.
- **Coming back keeps everything:** health, statuses, cooldowns, and the monsters' anger. A character left in a
  dungeon is still in it.
- **The dead no longer rise by leaving.** Leaving while dead used to bring you back at full health where you
  fell. Now you are where Respawn would have put you.
- **Kicks, bans and shutdowns** don't wait the 10 s.
- **Developer keys:** besides F2 and F3, the offline keys for flying and jumping between POIs.
- **Esc closes every window now.** It passed over the inventory, crafting, character, actions, quests,
  vendor and class windows.
- **A closed window let go of the mouse only when it moved:** its tooltip stayed, and clicks there didn't
  reach the world. Fixed in the UI kit.
- **`--press`** (testing) presses keys and buttons in a running game, so windows can be tried without a hand on
  the mouse.

Checked: all 607 cases on Windows and on Linux, the Editor self-test, and the menu's buttons in a running
client, offline and online. Not tried: leaving a real fight from the client (the tests do it with bots).

**4. Keys.** One action table replaces the key checks in the client. The server doesn't change.
- **Tests:** defaults equal today's keys; conflicts; a rebound key works and shows in tooltips and
  hints; no fixed key names left in the UI files (a check that fails on new ones).

Built as planned ([SETTINGS.md](../SETTINGS.md#keys)). What was decided or found on the way:
- **Keys have their own tab** in Settings, not a list under Controls: there are 40.
- **A key is a place on the keyboard,** named by what is printed there. Before, moving went by place and
  everything else by letter.
- **Mouse buttons and Shift, Ctrl or Alt** with a key can be set too.
- **A taken key moves** to the new action, and the window names the one that lost it.
- **B works now.** The tooltip of the crafting stations named it, but pressing it did nothing.
- **The server's texts** can name keys as well: each client fills in its own.

Checked: all 613 cases on Windows and on Linux, the Editor self-test, and changing keys in a running client.
Not tried: holding a changed movement key, the mouse's side buttons, and a keyboard that isn't US.

**5. The start.** The town comes from the seed, as towns do, so every player on a world starts in the
same one. The first bind point is there too. If a world has no town in reach, `origin` is used, with a
warning in the log.
- **Tests:** a new character stands on a floor inside the walls, for several seeds; load tests still
  start at `origin`.

Built as planned ([TOWNS.md](../TOWNS.md#where-new-characters-start)). What was decided or found on the way:
- **Inside the inn,** facing the innkeeper, on 32 places taken in turn.
- **Cities count as walled towns;** mountain holds don't. The shipped world starts in Rowanton, a walled town
  600 m south-west of the origin.
- **"In reach" is 8192 m** (`start.reach`). Finding the town took under 0.2 s on the 8 seeds tried.
- **`Server --start-place`** overrides `game.json`. The play test scripts and the load tests use it.
- **A character that leaves before the world has loaded** has no saved place; it starts in the town again.
- **Characters from before** keep their place, and wake at world spawn if they never bound.

**6. The first hour.** Quests are data (`starter.json`), so they can be changed without code. Hints are
data too, each tied to an event.
- **Tests:** a bot plays the chain from creation to level 4; every quest's giver exists in every walled
  town.

Built as planned ([QUESTS.md](../QUESTS.md#first-steps), [HINTS.md](../HINTS.md)). What was decided or
found on the way:
- **"Every walled town" is every town one can start in,** which needs an inn. Desert and snow towns have
  none, so nobody starts there. 108 start towns on 5 seeds have everyone the chain needs.
- **Two practice dummies stand in every barracks.** Towns had none before; an `npc_anchor` may now name one.
- **Three new script events,** for steps no objective kind covers: `OnItemEquipped`, `OnPlayerBound`,
  `OnDummyHit`.
- **The innkeeper needed a new answer.** Innkeepers talk before they offer anything, which hid the first
  quest behind "I'd like a room".
- **The maps mark buildings now.** A merchant's or priest's place in a town was marked as the whole town,
  or not at all. A quest taken while none is tracked is tracked by itself.
- **New characters didn't face the innkeeper,** though milestone 5 said so: the client never heard which way
  to look. `ServerWelcome` says it now (protocol 37).
- **The interact key needed the cursor on the npc.** With nothing usable under the cursor it now talks to
  whoever stands nearest in front.
- **Seen hints are kept for the computer,** not for each character.
- **The guards' older quests don't wait for the chain:** a new character can take them at once.

Checked: all 623 cases on Windows and on Linux (three test files failed in the full run, were corrected and
rerun on both), the Editor self-test, and the start of the chain, up to taking the first quest, in a running
client. The later quests were played only by the test bot, not by hand.

**7. Smooth joining.** Measure first: which part of the first tick and of a join takes the time. The
client's world generator took 3.4 s to find the towns near spawn (Stage 16 milestone 14); the server
likely pays the same cost in its first tick, and it can be paid before players are let in. The 12 s
freeze needs a log that catches it before anything is changed.

Measured with a new log of slow ticks and frames ([LOAD_TESTING.md](../LOAD_TESTING.md#reading-the-server-csv)).
What was found, and changed:

| | Before | After |
|---|---|---|
| slowest tick, 128 joining a town | 3607 ms | 34 ms |
| into the world, average / slowest of 128 | 1495 / 3385 ms | 28 / 57 ms |
| the client's slowest frame while joining (Dev) | 0.7 s, or 1.3 s from a cold disk | under 0.25 s |

- **The first tick** was not the towns: it was the search for the world bosses' places. It runs before
  anyone is let in now, a boss to a worker. The server starts about 3 s later for it.
- **The client's world map** painted a tile a frame on the main thread, also while closed. In land not
  looked at before, one tile takes about 1.5 s, since its roads are planned first. Workers paint them now.
- **Models and animations** were read when first drawn: 348 files, slow from a cold disk. They are read
  ahead at the start now.
- **Starting a world** waited for the old one's jobs, and looked for every place within 1 km of spawn.
  Online it does neither now.
- **The 12 s freeze itself was not seen again,** so its cause is not proven. The map tiles fit best: a
  character with explored land far apart paid 1.5 s for each stretch of it.
- **A new target:** `tick_max_ms`, 250, for the slowest tick of a load test.
- **Left:** opening the world map for the first time takes 0.25 to 0.5 s (Dev): it lays out the towns in view.

Checked: all 627 cases on Windows and on Linux, the Editor self-test, joining and the world map in a running
client, and the load test with 128 bots and a restart. Its slowest tick was 92 ms. One tick average missed its
target, 10.3 of 10 ms, with everyone in view; milestone 8 is about that. The log of slow ticks adds nothing to it.

**8. Room at 128 players.** The client sends 30 packets a second, each with its last six inputs. Sending
20, one for each server tick, takes away a third of the packets, and so of their 24 bytes of encryption
and their headers. It adds up to 17 ms before an input leaves, so how it feels is checked at 100 ms of
delay and 2% loss. The tick's cost is measured part by part before choosing what to change.
- **Tests:** `run_load_test.ps1 -Master -Combat -Social -Restart -WithClient` at the new targets, and
  today's prediction tests with loss.

The plan's load test, first half (everyone in view, 128 bots and a client):

| | Before | After | Target |
|---|---|---|---|
| tick, average | 10.48 ms | 7.09 ms | 8 (was 10) |
| tick, p99 | 19.6 ms | 15.9 ms | 25 |
| upstream per player | 3.79 KB/s | 2.43 KB/s | 3 (was 4) |
| slowest tick, both halves | 878 ms | 154 ms | 250 |

- **The tick was in three even parts:** the simulation 4.0 ms, replication 3.1, streaming and sending 3.4.
  - Replication looked every entity up by hash for every player, and copied each name every tick. One
    packed table does it now (`EntityTable`): 1.8 ms.
  - Streaming searched 113 columns per player per tick, also with nothing to send. Quiet players are
    skipped now: 1.6 ms.
  - Creatures looking round walk a packed list of players, and block reads remember their column. The
    simulation takes 3.7 ms.
- **Input goes out 20 times a second** with the last 9 commands, so each still travels three times. Only
  what changed between commands is sent (protocol v38). Without that the target would have been missed.
- **How it feels,** at 100 ms each way and 2% loss: no correction and no lost input. The server hears of
  a turn 13 ms later; a key going down or up is sent at once. Its players stand still in 3.4% of ticks, not 1%, when a packet is lost; others see
  that only as far as interpolation doesn't hide it. Tested by numbers, not yet by hand.
- **A boss fight in the tests went badly** (`test_encounters`, on Linux). Over 600 fights, sending less
  often made no difference with bots on a real clock; the test moves its clock a whole tick at a time.
  About one fight in eight goes badly on any build, so the test gives the group up to three.
- **The slowest tick** was bots joining at debug spawn points, which only load tests do. Their server
  plans that land before it opens (`--plan-debug-spawns`).
- **Found and fixed:** `build.ps1 -Config Release -Target Cooker,Server` built both but didn't refresh the
  pack. Load tests between 21 and 27 December, milestone 7's too, ran on the pack of 21 December.

Checked: all 631 cases on Windows and on Linux, the Editor self-test, the plan's load test on the current
assets, and one with dungeons on the older pack (tick 5.5 ms, upstream 1.85 KB/s).

**9. Logs and crashes.** The last five logs are kept. Tokens and keys are never written to a log or a
report's text. A dump can hold anything in memory, so the player is told that before sending one.
- **Tests:** a test-only crash flag leaves a report that names the right function.

Built ([CRASH_REPORTS.md](../CRASH_REPORTS.md)):

- **Logs:** the game and the server each keep their last five, in `cache/client/logs` and
  `cache/server/logs`. A log over 10 MB goes on in a new file.
- **Secrets:** whoever gets a token or key registers it (`log::hide`), and the logger writes `[hidden]`
  wherever it turns up. So a message written later can't give it away.
- **Reports:** `report.txt`, a copy of the log and, on Windows, a dump of 50 to 200 KB (1 MB after a
  stack overflow). The next start shows a window about it, with a button for the folder.
- **Release builds on Windows now make a `.pdb`** beside each program. Without it a player's report
  has addresses, not names. The package (milestone 10) must keep it out of the zip and safe elsewhere.
- **Not caught:** a damaged heap that Windows stops at once, a killed process, a lost power cable.
- **Left for milestone 10,** and done there: folder flags with letters outside Windows' own code page.

Checked: all 636 cases on Windows and on Linux, the Editor self-test, and real crashes of the Release game
and server on Windows, with both buttons of the window.

**10. The package.** Tried from a path with spaces and accents, from a read-only folder, and on a
Windows without Visual Studio's libraries (built in, or shipped beside it).

Built ([PACKAGING.md](../PACKAGING.md)). What was decided or found on the way:

- **`package.ps1 -Linux`** makes all three packages and tries each one, unpacked, in a folder with a space and
  Japanese letters. They land in `releases/`, outside `cache/`, with the `.pdb` files kept apart from them.
- **The Linux server is a `.tar.gz`,** not a zip: it stays executable, and Ubuntu's servers have no `unzip`.
- **Every Windows program uses UTF-8 now.** Before, a player whose Windows user name has letters outside the
  computer's own code page could not have started the game.
- **The version is in `Version.h`,** and in the logs, crash reports and the program's properties. Milestone 11
  shows it in the game.
- **The Master Server's address** is a setting beside the program, filled in from `packaging/release.json`. That
  is empty until milestone 12 has a real one, so a package made today has no sign-in.
- **A game that can't start says why** in a window. It ended without a word before.
- **The programs named the folder they were built in,** and so the builder's user name. Fixed; the script checks it.
- **Crash reports got names only when started from the program's own folder** (milestone 9). Fixed.
- **`run_tests.ps1 -Parallel 6`** runs the tests in minutes.
- **For milestone 11:** with the Master Server unreachable, the start waits 8 s before the first screen.
- **For milestone 13:** no Windows without Visual Studio was at hand. The script checks instead that every DLL
  comes from the package or from Windows itself.

Checked: `package.ps1 -Linux` from start to end, which runs all 638 cases on Windows and on Linux and the Editor
self-test; the load test with 128 bots (slowest tick 131 ms); and by hand the packaged game from a read-only
folder, joining the packaged server, crashing, and starting without its assets. Not tried: a real Master
Server's address.

**11. Updates.** `package.ps1` writes what the Master Server serves; publishing a version is one command
there. The Master Server not answering never stops a player from trying to connect.

Built as planned ([UPDATES.md](../UPDATES.md)). What was decided or found on the way:

- **What makes a server "of another version"** is what the server itself checks: the protocol and the content
  hash. The version number is only shown. Servers from before say neither, and can be tried.
- **Publishing** is `manage_release.py publish latest.json`, or one command from the PC over ssh. It can be
  taken back.
- **Every version needs its notes,** `packaging/notes/VERSION.txt`; the docs check and the package fail
  without them.
- **The download page's address is still empty** in `packaging/release.json`: the repository for releases
  doesn't exist yet. Until it's set no `latest.json` is made, so no game hears of a new version.
- **The start waits for nothing now.** It asks the Master Server in the background; before, an unreachable one
  cost 8 s. Signing out still waits for its answer.
- **Only web pages (`https://`) can be behind the notice's button,** checked on both sides.
- **The list keeps what was picked** when it's refreshed, and a failed list says so; another text used to replace
  that message at once.
- **A refused game is told the server's version** in the message, also on servers that aren't in a list.

Checked: `package.ps1 -Linux` from start to end, which runs all 641 cases on Windows and on Linux and the Editor
self-test; the Master Server's 19 tests; and in the running Dev game against a local Master Server: the notice,
**Later**, a server of another version, joining one of the same, and a Master Server that doesn't answer. Not
tried: the button that opens the page, publishing over ssh (milestone 12), and the load test, as nothing in the
server's tick changed.

**12. A real server.** The owner provides the machine, the domain and the providers' accounts, and types
the secrets; `SERVER_OPERATIONS.md` is followed to the letter and corrected where it's wrong. Also tried:
a backup restored, an update with an announced shutdown, and a day of running.

Before the machine was touched, the guide's steps were tried here. What was wrong, and is fixed:

- **The copy step** sent the PC's own `master.db` to the server and left out `.env.example`, without which the
  setup script stopped halfway. A `git archive` is copied now.
- **The setup script assumed an empty machine.** It let SSH in on port 22 only and replaced any Caddyfile. It looks
  first now, and stops before changing anything that something else uses.
- **An update left the server down.** It was started again while still counting down to its shutdown.
- **The package had no console,** which the update needs: `bq-game.socket` is in it now, and `bq-backup.sh`.
- **The server's identity key** could be read by every user of the machine, but for its folder's rights.

Checked on Ubuntu 24.04 (WSL): the packaged server as a service with its console, shutdown, a backup made while it ran
and restored; and the setup script with stand-ins for installing and the firewall. Not tried yet: everything on
the real machine, HTTPS and the providers.

**13. Play test.** Three to five people who don't know the game, watched or recorded, with nobody
helping. What stops them is fixed here, or written down for the next stage.

## Not in this stage

- **Quests and things to do from 20 to 30.** The widest gap in the content. Proposed as Stage 18, when
  play tests show what people like.
- **Player homes** (the first design's "instanced player hubs"), **boats and storage chests.**
- **macOS and Linux games,** controllers, other languages.
- **A launcher that updates the game by itself,** and a store page.

## Decisions

| Question | Decision |
|---|---|
| Is "First Release" the right theme, or should content (20-30) or player homes come first? | First Release |
| Who gets it at first? | A closed test: people you send the link to |
| Where do the downloads live? | GitHub Releases, on a repository that holds only releases |
| Should Windows trust it (a code-signing certificate, paid each year)? Without one Windows warns "unknown publisher" | Not for the closed test; decide before a public one |
| Do you have a server and a domain for milestone 12? | Needed by then; the rest doesn't wait for it |
| Where do new characters start? | The nearest walled town's inn |
| Should leaving a fight keep the character in the world? | Yes, 10 s |
| Mount prices (800 and 4 000 gold, affordable at 11-13 and 27-28)? | Lower to 500 and 2 000, which the gold-by-level table puts near levels 10 and 20 |
