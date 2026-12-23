# Stage 16 play test: online readiness

**Goal:** check the [Definition of Done](STAGE_16.md) by hand: players sign in, keep their characters
on their account, and a server can be moderated and stopped without surprises.

About an hour. Sections D to G need **two clients**, H needs **four**. Section J (a real server on the
internet) is separate and optional.

**Setup:**
- **Run `play_test_online.bat old` first,** for section C: the same world without sign-in. It starts a
  server and a client called `Oldtimer`.
- **Then `play_test_online.bat`** (in `code/`; Dev build). It opens:
  - the **Master Server** window (this machine only, with a development sign-in in place of Google,
    GitHub and Discord). The first run makes its Python environment and downloads its packages, so it
    needs Python and the internet once;
  - the **game server** window, `PlayTest`: type commands into it (`help` lists them);
  - **client 1**, on the sign-in screen.
- **More players:** `play_test_online.bat client 2` (then 3, 4). Each has its own sign-in.
- **To run it again:** close the clients, type `shutdown now` in the game server's window, and run
  `play_test_online.bat`. The Master Server window may stay open.
- **Kept in** `cache\online_play_test`: the world, the accounts, and each client's sign-in. With
  everything closed, delete that folder to start over.
- **In the world:** everyone joins fully equipped. The Crypt's waiting room is north-west of spawn,
  the merchants south-west. **F3 Dev panel:** Level 10, +1000 gold.

Record each step as Pass / Fail / Notes.

## A. Signing in

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Client 1: **Sign in (development)** | The browser opens a page asking for an account; the game waits, with **Open the Page Again** and **Cancel** | |
| A2 | **Cancel**, then sign in again; account `jo`, display name `Jo` | The page says you can return to the game; within 2 s the game shows Select Server, "Signed in as Jo", and `PlayTest` Online | |
| A3 | **Select Server** | Select Character, "0 of 4" | |
| A4 | Close the client; `play_test_online.bat client 1` | Straight to Select Server, still signed in | |
| A5 | **Sign Out**, then sign in as `jo` again | The sign-in screen; afterwards the same account and characters | |
| A6 | Client 2: sign in as `cy`, display name `Cy` | Another account: "Signed in as Cy", no characters | |

## B. Characters

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Client 1: **Create New Character**; try the four classes and the look editor | The character is drawn as you change it | |
| B2 | Name it `GM Jo`, then `Ab` | Each refused, with why (a name kept for staff; 3 to 16 characters) | |
| B3 | Name it `Josie`, **Create**, **Enter World** | In the world with that class and look, no class window | |
| B4 | Leave the world: `/logout` in chat | Back at Select Character at once: Josie with her class and level, drawn in her gear | |
| B5 | Create characters until "4 of 4", then one more | Refused: the most this server allows | |
| B6 | Client 2: create `Josie` | Refused: the name is taken | |
| B7 | Client 1: **Delete Character** on a level 1 one: type a wrong name, then the right one | Refused, then gone, and its name is free | |

## C. An old character

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | (From the setup) `play_test_online.bat old`: Oldtimer picks a class, Dev **Level 10**, +1000 gold; close the client, then `shutdown now` in the server's window | The window closes | |
| C2 | `play_test_online.bat`; client 1, Select Character: **Claim an Old Character**, `Oldtimer`, **Claim** | "Oldtimer is yours now.", level 10 in the list | |
| C3 | Enter the world with it | Its gold and items as they were | |
| C4 | Client 2: claim `Oldtimer` | Refused | |

## D. Roles and moderation (two clients)

Josie (client 1) and a character of Cy's (client 2, `Cyrus` here) in the world.

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Cyrus: `/kick Josie` | Refused (without a party it's not his to use) | |
| D2 | Server window: `role Josie admin` | Josie is told; `/help` now ends with the moderators' and admins' commands | |
| D3 | Josie: `/gm on`, then say something | Cyrus sees `[GM]` before her name, over her head and in chat | |
| D4 | Josie: `/announce Hello` | A banner and a chat line for both | |
| D5 | Josie: `/mute Cyrus 1 testing`; Cyrus says something, then again after a minute | He's told until when and why; after a minute he can talk again | |
| D6 | Cyrus walks into the Crypt's waiting room and goes in; Josie: `/tp Cyrus` | Josie is beside him in the dungeon | |
| D7 | Josie leaves the dungeon; `/summon Cyrus` | Cyrus is beside her outside, "Josie brought you here." | |
| D8 | Josie: `/inspect Cyrus` | His account, level, gold, gear, bags, bank, mail, and recent audit rows | |
| D9 | Josie: `/kick Cyrus bye` | He's back at Select Character with the reason, and can enter again | |
| D10 | Josie: `/ban Cyrus 1 testing`; Cyrus tries to come back | Refused with why and until when; Josie isn't affected | |
| D11 | Josie: `/unban Cyrus` | He can enter again | |

## E. Deleted by mistake

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Cyrus: Dev **Level 10**, leave the world, **Delete Character** | The box says an admin can restore him for 30 days; he's gone from the list | |
| E2 | Josie: `/restore Cyrus`, with client 2 still at Select Character | "Restored Cyrus (level 10)"; he's back in client 2's list at once | |
| E3 | Enter the world with him | Level, gold, gear and bags as they were | |

## F. The audit log

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Josie and Cyrus trade an item and gold | | |
| F2 | Josie: `/audit Cyrus trade` | The trade: who, what each way, when | |
| F3 | Josie: `/audit Cyrus` | Also his logins, his deletion and what moderators did to him | |
| F4 | Server window: `audit Josie mod` | Every command Josie gave | |

## G. Stopping the server

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | Server window: `players` | Both, with level, account and address | |
| G2 | `shutdown 5`, then `shutdown cancel` | A banner each time | |
| G3 | `shutdown 1` | "1 minute", then "10 seconds"; both clients land on Select Character with "The server has shut down." and a **Reconnect** button | |
| G4 | Run `play_test_online.bat` again; client 2: **Reconnect** | Both back in without signing in again; characters, roles and gold as they were | |
| G5 | Close the Master Server window while both play, then have client 2 leave the world and come back | Those playing stay in; coming back is refused: try again. Starting `play_test_online.bat` again (after `shutdown now`) puts it right | |

## H. Raids over a restart (four clients)

| # | Do | Expect | Result |
|---|---|---|---|
| H1 | Two parties of two; one leader `/rinvite`s the other and names an assistant (`/raidassist name`) | The raid window shows both parties | |
| H2 | `shutdown now`, start again, everyone enters the world | The raid is back, with its leader and assistant | |

## I. The fishing rod

| # | Do | Expect | Result |
|---|---|---|---|
| I1 | Optional, a walk to a town (M, the map): its **General Goods** merchant | Sells a fishing rod for 73 gold; it fishes | |

## J. A real server (optional)

Needs a Linux machine, a domain name and the providers' own accounts; none of it has been tried yet.
Follow [SERVER_OPERATIONS.md](../SERVER_OPERATIONS.md).

| # | Do | Expect | Result |
|---|---|---|---|
| J1 | Sections 1 to 3 on a VPS: the Master Server behind Caddy, the game server as a service | Both checks at the end of each section | |
| J2 | A Release client with `--master-url https://auth.yourdomain.com` | A button for each provider you set up; signing in with each works | |
| J3 | `echo "players" \| sudo tee /run/bq-game.console` | The answer in the journal | |

## Not in this play test

- **Scale:** `scripts\run_load_test.ps1 -Master -Combat -Social -Restart` ([LOAD_TESTING.md](../LOAD_TESTING.md)).
- **Limits:** connections and failed sign-ins per address, and floods of actions: `test_limits`,
  `test_login`. This machine's own address isn't limited, so they don't show here.
- **Encryption:** tampered, replayed and reordered packets, and a server whose key changed:
  `test_crypto`.
- **Rare and world boss timers over a restart:** `test_world_bosses`.
- **Expired sign-ins** (30 days): `test_login`.
