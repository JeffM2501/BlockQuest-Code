# Stage 16: Online Readiness

**Definition of Done:** a community server can run on the internet safely.
- **Login:** players sign in through the Master Server (Google, GitHub or Discord), and the game server
  admits only valid sessions. Nothing secret crosses the network in the clear: game traffic is
  encrypted and the server's identity is checked.
- **Characters:** an account holds up to 4 characters per server (the server sets it), chosen,
  created (name, class and look) and deleted before entering the world.
- **Moderation:** players are `player`, `mod` or `admin`. Mods and admins kick, mute, ban,
  announce, move players and inspect them, from the game or the server console.
- **Records:** trades, market sales, mail, vault moves, deletions and every moderator action are
  written to an audit log that admins can search.
- **Abuse limits:** connections, logins, actions and names are limited.
- **Old worlds carry over:** characters claimed by a key file can be moved to a Master Server
  account once.
- **Scale:** 128 bots log in through a local Master Server, encrypted, within the load test's
  targets.
- **Stage 15's leftovers:** raids and rare and world boss timers survive a restart, a vendor
  sells the fishing rod, and gold by level is measured.

LAN and Dev play keep working without a Master Server (today's key files).

> **Done** (2026-12-23). Approved 2026-12-21, with the open questions answered the same day
> ([Decisions](#decisions)). Play test: [STAGE_16_PLAYTEST.md](STAGE_16_PLAYTEST.md). Milestone 1 (encryption) done:
> protocol v29, [ADR-0031](../decisions/ADR-0031-encrypted-game-session.md). Milestone 2 (token login)
> done: protocol v30, [Master Server logins](../PERSISTENCE.md#master-server-logins). Milestone 3 (the
> lobby) done: protocol v31, schema v21, [the character lobby](../PERSISTENCE.md#the-character-lobby).
> Milestone 4 (the create and select screens) done: protocol v32.

Source: `working _docs/mmorpg-features-plan.md` §5.4 (Real Authentication, Multi-Character
Slots & Admin Tools), listed there as the last stage. Stage 15 left content complete.

## What's there now

Another agent's "master service" commit (2026-12-20) built the outside pieces; little of it is
joined to the game yet.

- **The Master Server** (`code/master_server/`, Python, FastAPI, SQLite): Google and GitHub
  OAuth (`/auth/{provider}/start`, `/callback`), a dev login (`/auth/dev/login`, with
  `ALLOW_DEV_LOGIN`), sessions (random 32-byte tokens, stored hashed, with an expiry), logout,
  the server directory (`/servers`), and approved game servers that register, heartbeat and
  validate tokens with a secret key (`manage_servers.py`). Deployment notes for a Linux VPS
  behind Caddy. Its own pytest suite. **Not in the docs** (only its README).
- **The game server** (`--master-url`, `--server-secret`): registers, heartbeats and can
  validate a token on a background thread (`net::MasterClient`), but **only logs the result**.
  `ClientHello` has no token field, so no token reaches it.
- **HTTP** (`net::HttpClient`) uses WinHTTP. **On Linux it's a stub** that always fails, so a
  Linux server can't use the Master Server.
- **The client's startup screens** (`StartupFlow.h`, `ui/StartupUi.cpp`): Login, Server select and
  Character select, on by default in Release or with `--startup-menu`. With `--master-url` it
  logs in through the dev login and lists the directory; without it, a stub login and a local
  server. **The character list is local:** names kept in the client's cache, not asked of the
  server.
- **Character slots (schema v19):** `player_accounts`, `accounts.owner_player_id`, and
  `CharacterStore` create, list, count and delete per player, with `--max-characters` (default
  4). Tested (`test_character_slots`), **not used by the server yet**.
- **Lobby messages** `CharacterList`, `CharacterSelect`, `CharacterCreate`, `CharacterDelete`
  and `CharacterActionResult` (types 95-99) and `DisconnectReason::AuthFailed` and
  `TokenExpired` exist and round-trip. **No server or client code sends them.**
- **Identity today (ADR-0023):** a name belongs to the first 32-byte key file that used it, sent
  in the clear. "It is not authentication."
- **Classes** are picked in the world after joining (Stage 14's picker); looks with `SetLook`.
- **Limits already there:** chat (5 messages in 5 s), `/who` (once a second), movement input
  (a burst cap). Nothing limits connections, logins or other actions.
- **Records already there:** the company log (`company_log`) and market sales (`market_sales`).
  No audit log.
- **No roles or moderation.** Dev commands (`--dev-commands`) are all or nothing per server.
- **Saves:** schema v20, protocol v28.

## Proposed defaults (change before approving)

**Auth modes** (`--auth`):

| Mode | Who | How a player is known |
|---|---|---|
| `key` (default without `--master-url`) | LAN, Dev, tests, `play_test.bat` | today's key file per name (ADR-0023), unchanged |
| `master` (default with `--master-url`) | public servers | a Master Server session token; the player id owns the characters |

**Encryption** (both modes, a new ADR):
- **Library:** Monocypher 4 (one C file, CC0 or BSD, no build system), vendored in `external/`.
  Builds the same on Windows and Linux.
- **Handshake:** X25519 key exchange in the hello. Each server has a long-lived identity key in
  its data folder (`server_identity.key`) and signs the exchange with it (Monocypher's EdDSA).
- **Trust:** in `master` mode the client gets the server's public key from the Master Server's
  directory (registered with it) and refuses a server that doesn't match. A direct connection
  trusts the first key it sees for that host and port and warns if it changes, as SSH does.
- **Packets:** every packet after the hello is sealed (XChaCha20-Poly1305), with a counter per
  direction against replay. About 24 bytes more per packet.

**Login:**
- **The client:** "Sign in with Google", "GitHub" or "Discord" opens the system browser at the
  Master Server (Discord is a new provider there). The client polls a one-time login code until the browser finishes (no web view in the
  game). The dev login stays for Dev builds and tests.
- **The token** goes to the game server only inside the encrypted hello. The game server checks
  it with the Master Server before admitting anyone (a few hundred ms; the client shows
  "Signing in...").
- **Sessions** last 30 days (the Master Server's setting). Log out in the client revokes it.

**Characters:**
- **4 per account per server** (`--max-characters`, 1-32). Names are unique per server.
- **Character select** lists name, class, level and where they are, from the server, with the
  character drawn.
- **Create:** name, class (the Stage 14 picker moves here), and look (the layered look editor),
  before entering the world.
- **Delete:** type the name to confirm. Characters of level 10 or more are kept 30 days in
  `deleted_characters` so an admin can restore them; the name is freed at once.

**Roles and moderation:**
- `player`, `mod`, `admin` per account (Master Server player) on each game server.
- **The first admin** is set from the server console or command line
  (`--grant-admin <name>`). Admins then grant roles in game.

| Command | Who | Does |
|---|---|---|
| `/kick name [reason]` | mod | disconnects them |
| `/mute name minutes [reason]` | mod | no chat, mail or trade requests |
| `/ban name days\|perm [reason]` | admin (mod: up to 3 days) | refused at login; by account and its last address |
| `/unban name`, `/unmute name` | as above | |
| `/announce text` | mod | a server-wide banner and chat line |
| `/tp name`, `/summon name` | mod | go to them, bring them to you |
| `/inspect name` | mod | level, class, gold, bags, bank, mail, recent audit rows |
| `/role name player\|mod\|admin` | admin | |
| `/reload` | admin | reloads scripts (hot reload today) and data that can change live |

- **Mods are seen as moderators:** a `[GM]` tag on their name while they choose (`/gm on`).
- **Dev commands** stay a server flag (`--dev-commands`), off on public servers.

**The audit log** (`audit_log` in `game.db`): time, kind, actor, target, and a JSON detail. Kinds:
trade, market sale, mail sent and taken, vault in and out, character created and deleted, login
and logout (with address), and every moderator command. Kept 90 days (`--audit-days`). Mods and
admins search it with `/audit name [kind] [days]`, and the console with `audit`.

**The server console:** the server window takes commands: `announce`, `kick`, `ban`, `role`,
`audit`, `players`, `save`, and `shutdown [minutes]` (counted down to players: 10, 5, 1 minute and
10 s).

**Abuse limits:**
- **Connections:** 4 at once and 10 a minute per address.
- **Logins:** a bad or expired token 5 times in 5 minutes from one address blocks it for 5
  minutes.
- **Actions:** each player's actions are held to 30 a second, and costly ones (market search,
  `/who`, mail send) keep their own limits.
- **Names:** 3-16 letters, no reserved names (GM, Admin, Moderator, NPC names) and none on a word
  list (`assets/data/names/blocked.txt`).

**Old worlds:** a key-claimed character can be moved to a Master Server account once: sign in,
then present the old key file on Character select ("Claim a character"). Unclaimed characters
stay playable in `key` mode.

## Milestones

| # | Milestone | Status |
|---|---|---|
| 1 | Encryption: Monocypher, the server identity key, the X25519 handshake, sealed packets, first-use trust for direct connections (protocol v29, an ADR) | done |
| 2 | Token login: the hello carries the session token; the server checks it with the Master Server before admitting; `AuthFailed` and `TokenExpired`; `--auth key\|master` | done |
| 3 | The character lobby on the server: `CharacterList` after login, select, create and delete over the wire; slots per account; `deleted_characters` (schema v21) | done |
| 4 | Create and select screens: name, class and look before entering; the character drawn on select; the in-world class picker kept only for characters without one | done |
| 5 | Signing in with Google, GitHub and Discord from the client: the browser and a login code; the server's public key in the directory; logout | done |
| 6 | Linux: the HTTP client (libcurl), a Linux server with a Master Server over HTTPS; the operator's guide (`docs/SERVER_OPERATIONS.md`) | done |
| 7 | Old worlds: claiming a key-file character for a Master Server account (protocol v33) | done |
| 8 | Roles and moderation: roles, the commands, mutes and bans (protocol v34, schema v22) | done |
| 9 | The audit log and its search | done |
| 10 | The server console and announced shutdowns | done |
| 11 | Abuse limits: connections, logins, actions and names (protocol v35) | done |
| 12 | Stage 15's leftovers: raids and rare and world boss timers saved, the rod at a vendor, gold by level measured (schema v24) | done |
| 13 | Scale: 128 bots through a local Master Server, encrypted, in the load test | done |
| 14 | Play test and wrap-up (`STAGE_16_PLAYTEST.md`, docs) | done |

Each milestone ends with its tests passing, the docs updated, the Editor self-test and the full
suite green, and a commit when the project owner asks.

## Milestone notes

**1. Encryption.**
- `bq/net/Crypto.h`: key pairs, the exchange, seal and open, wrapping Monocypher.
- **Where:** the hello and welcome carry the public keys and the signature; after them, the host
  seals and opens every packet on every channel. ENet stays as it is underneath.
- **Tests:** a round trip; a tampered, replayed or reordered packet is dropped; a server whose key
  changed is refused with a clear message; bots and the existing suites run encrypted.

**2. Token login.**
- `ClientHello` gets the token (in `master` mode) in place of the key. The player waits in a
  pending state, receiving nothing, until the Master Server answers; a timeout of 10 s refuses
  them.
- The Master Server's player id becomes the owner (`player_accounts`, v19). The player's name
  for chat stays the character's name.
- **Tests** use `MasterClient`'s injected HTTP function, so no Python runs in the C++ suite. The
  Master Server's own pytest suite covers its side.

**3. The lobby.** The server sends `CharacterList` after login and enters the world only on
`CharacterSelect`. Create and delete go through `CharacterStore` (v19). In `key` mode the lobby
is skipped, as today: the name is the character.

**4. The screens.** The startup screens ask the server for the list instead of the local cache.
Create offers the four classes and the look editor's parts and colours; the character is drawn
in the select screen with its gear.

**5. Signing in.** Discord joins Google and GitHub in the Master Server. A Master Server endpoint
pair: start a login code, and poll it. The client
opens the browser with the code, polls every 2 s for up to 5 minutes. The register call sends
the server's public key; `/servers` lists it.
- **Done:** `MasterClient`'s `masterLoginStart` and `masterLoginPoll`; the login screen's provider
  buttons, Cancel and "Open the Page Again"; the session kept for 30 days
  ([PERSISTENCE.md](../PERSISTENCE.md#master-server-logins)); a listed server whose key doesn't
  match is refused. Real providers need their client IDs and secrets (`master_server/README.md`);
  the flow was tested with the `dev` provider, curl standing in for the browser.

**6. Linux.** `HttpClient` on libcurl (a system package, listed in BUILD.md), HTTPS checked
against the system's certificates. `SERVER_OPERATIONS.md`: the Master Server on a VPS behind
Caddy, a game server's secret and flags, backups, updates, and what to watch.
- **Done:** built and tested on Ubuntu 24.04 (GCC 13, WSL 2), Dev and Release with the cooked
  pack. A Linux server registered with a Master Server over HTTPS and let a Windows bot in with
  its session token; an unknown certificate authority, a wrong host name and a wrong secret were
  refused. Not tried: a real VPS, Caddy and the systemd unit.

**7. Old worlds.** "Claim a character" on Character select sends the old key; the server checks
it against `key_hash` and moves the account to the player. Once moved, the key no longer works.
- **Done:** [PERSISTENCE.md](../PERSISTENCE.md#claiming-a-key-files-character). The player can pick
  another address's key file, for a world that moved.

**8. Moderation.** Commands go as actions (like the Dev commands) and are checked on the server
against the role. A mute and a ban carry an end time and a reason, saved; the banned player is
told why and until when. A ban covers the account and the last address it used; `/unban` lifts
both.
- **Done:** [MODERATION.md](../MODERATION.md). Protocol v34, schema v22. Moderators aren't caught by
  an address ban, and `127.0.0.1` is never banned by address (every player behind a tunnel shares
  it). `/reload` reloads scripts; data files still need a restart. `/inspect` got its audit rows
  with milestone 9.

**9. The audit log.** Written on the I/O thread with the rest of the save. The search returns
the newest 50 rows matching a name, a kind and an age.
- **Done:** [MODERATION.md](../MODERATION.md#the-audit-log). Schema v23. Also `claimed`, and
  `mail_returned` for letters that go back with something in them. The search runs on the I/O
  thread and answers a moment later. `runServerCommand("audit ...")` works already and answers in
  the server's log; the console comes with milestone 10.

**10. The console.** The server reads lines from its standard input on a thread and runs them on
the tick. `shutdown` counts down, saves and stops.
- **Done:** [MODERATION.md](../MODERATION.md#the-server-console). `shutdown` without minutes gives 10
  seconds; `shutdown now` and `shutdown cancel` too. A Linux service gets its console through a
  named pipe ([SERVER_OPERATIONS.md](../SERVER_OPERATIONS.md#the-console-of-a-service)). The client
  says "The server has shut down."

**11. Abuse limits.** Kept in memory per address and per account. A limit hit is logged, not
punished.
- **Done:** [MODERATION.md](../MODERATION.md#limits). Protocol v35. `127.0.0.1` isn't limited, as with
  address bans. Names keep digits, spaces, `-` and `_`. A server adds blocked words in its data
  folder, since the shipped list must match the game's.

**12. Stage 15's leftovers.**
- **Saved:** raids (their parties, leader and assistants) and each rare's and world boss's next
  time, place and whether it's up, so a restart doesn't roll a public server's schedule again.
- **The rod:** a vendor entry may build gear from parts (`"gear"` with its parts and materials);
  the General Store sells a fishing rod.
- **Gold by level:** a bot sweep that levels characters through quests and kills and reports their
  gold at 10, 20 and 30 against the mount prices.
- **Done:** schema v24. Timers run on while the server is down
  ([COMBAT.md](../COMBAT.md#world-bosses)). The rod costs 73 gold. **Gold is lower than Stage 15
  estimated** ([the table](../ITEMS_AND_CRAFTING.md#mounts)): the Riding Horse is in reach at 11-13 and
  the Warhorse at 27-28, not 10 and 20. The prices are unchanged; that's the project owner's call.

**13. Scale.** `run_load_test.ps1 -Master` starts a local Master Server with the dev login and
128 bots that sign in through it. The targets stay as they are; the summary adds the login time
and the bytes encryption adds.
- **Done:** PASS with combat, parties, a restart and an observer client
  ([LOAD_TESTING.md](../LOAD_TESTING.md)). A token is checked in 0.3 s on average (2 s when all 128 come
  back at once after a restart). Encryption adds 8-9% down and 19% up; upstream is 3.8-3.9 KB/s of the
  4 allowed.
- **Fixed on the way:** slow ticks after a server start (p99 28-37 ms with a restart, now 16) from
  creatures' path searches; the Release observer client, stuck on the sign-in screen.

**14. Wrap-up.** [STAGE_16_PLAYTEST.md](STAGE_16_PLAYTEST.md) checks the Definition of Done by hand:
signing in, characters, an old character, moderation, the audit log, stopping the server, and raids
over a restart.

**Found while wrapping up:**
- **Nobody could restore a deleted character.** The game promised that an admin could, and the kept
  copies were there, but no command used them. Admins and the console now have `/restore name`
  ([MODERATION.md](../MODERATION.md#commands)).
- **Signing in couldn't be play tested:** `play_test.bat` has no Master Server. `play_test_online.bat`
  starts one, a game server behind it and a client, and more clients with accounts of their own.
- **There was no way back to the characters** but the F3 debug window's Disconnect. `/logout` in chat
  goes to Select Character.
- **Leaving the world froze the game** for 3.4 s (Dev build): the client made its world generator anew,
  and found the towns near spawn again. It keeps the generator while the seed is the same (now 6 ms).
- **After a shutdown the list said "No characters on this server yet".** It now says it isn't connected.
- **The create screen's hint was wrong:** it said names have 2 to 24 characters; new ones have 3 to 16.

**Wire and save versions:** protocol v35 (v29 to v35 in this stage), schema v24 (v21 to v24).

## Left for later

- **Never tried for real:** a VPS with Caddy and the systemd units, and signing in with Google, GitHub
  and Discord themselves (section J of the play test).
- **Close to the load test's limits:** with 128 fighting players the tick averages 9.3 of 10 ms and
  upstream 3.8-3.9 of 4 KB/s. Sending input less often, or several inputs a packet, would win back most
  of what encryption adds upstream.
- **A server's first tick** takes about 3.4 s, and ticks of 0.3-0.6 s come up while many players join at
  once.
- **A menu in the world** (Esc: characters, settings, quit); `/logout` is the only way for now.
- **Mount prices** are the project owner's call: gold comes later than Stage 15 estimated (milestone 12).
- **A restored character** comes back without its friends, letters or party.
- **The stamp check** (`test_edit_stamp`, `crypt_entrance`) and `test_roads`' long parallel run still
  fail, both from before Stage 15.

## Art for the art agent

- **Startup screens:** a background for Login, Server select and Character select, and the
  Google, GitHub and Discord buttons.
- **Character select:** a backdrop the character stands in front of.
- **Moderation:** a `[GM]` badge for nameplates and chat.

## Decisions

The open questions, answered by the project owner on 2026-12-21:

| Question | Answer |
|---|---|
| Encryption library | **Monocypher** |
| Key mode on public servers | **Allowed with a flag** (`--auth key`) |
| Characters per account | **4** per server (`--max-characters`) |
| Deleted characters | **Kept 30 days from level 10** for an admin to restore; the name is freed at once |
| Bans by address | **Always:** a ban covers the account and its last address |
| Sign-in providers | **Google, GitHub and Discord** (Discord is new in the Master Server) |
| Who reads the audit log | **Mods and admins**, addresses included |
| Stage 15's leftovers | **A milestone here** (milestone 12) |
