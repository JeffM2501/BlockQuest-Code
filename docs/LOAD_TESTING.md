# Load testing (128 players)

## Run it

```powershell
scripts\build.ps1 -Config Release
scripts\run_load_test.ps1 -Bots 128 -Seconds 120 -WithClient
```

The script runs four steps:
1. It starts the dedicated server on loopback with `--allow-debug-spawn`, `--max-players Bots+8`
   (the DoD is 128 bots *plus* real clients), a stats CSV and a summary file.
2. It starts **`Bots`**, the harness.
3. With `-WithClient`, it starts a real game client in `--bench-observe` mode. The client orbits
   the hub where half the bots crowd, with the crowd in view and name tags on, and records frame
   times after the world and the crowd have arrived. It never shows the class picker.
4. It writes `cache/logs/loadtest_stage2.txt`: the server summary, the bot summary and the client
   summary, each target PASS/FAIL. Raw logs and `loadtest-<time>-server.csv` sit next to it.

Stage 3 adds two switches. `-Gather` gives everyone a starter kit and makes bots walk to nearby
resource nodes (found by regenerating columns, `bq/sim/NodeIndex`) and gather them. That
exercises actions, gather timers, `BlockUpdate` fan-out and regrow. `-DemoGear` dresses every
player in a full gear set, so appearance data is in the traffic too:

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 120 -WithClient -Gather -DemoGear
```

The bot summary then adds a line with gathers started, done and cancelled, failed actions, and
block updates received. Some gathers fail by design: bots don't know about depleted nodes or tool
requirements, and the server refuses those as it would for a real client.

Stage 4 added `-Combat` (arena creatures, bots fight). Stage 5 adds `-Dungeon`:
- the server builds a crypt portal near spawn;
- every other bot walks into it, and groups of up to 5 share an instance;
- those bots fight their way in while the rest fight in the overworld (with `-Combat`, around the
  arena ring).

Overworld POIs have creatures now in every load test (`--no-poi-creatures` turns that off), and
[wandering mobs](AI_AND_NAVIGATION.md#wandering-mobs) roam near every bot, up to 6 each
(`--no-wandering-mobs` turns them off). The bot
summary reports how many bots ended in how many instances.

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 90 -Combat -Dungeon
```

Stage 6A adds `-Social` and `-Restart`, and every run now uses a fresh data folder
(`loadtest-<time>-data`):
- `-Social`: bots form parties of four, send a chat line every 20-40 s (party chat once in a party),
  and pairs walk together and trade their first bag items.
- `-Restart`: the server stops cleanly halfway (`--run-seconds`, saving everything), a new server
  starts on the same data folder, and the bots (`--reconnect`) reconnect. Each bot checks it got
  back the level, gold and item count it had: the bot summary's `PASS persistence` / `FAIL
  persistence` line counts toward the result. Both servers' summaries are judged.

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 90 -Combat -Dungeon -Social -Restart
```

### Community

Stage 12 adds `-Community` (with the server's `--community-load`):
- the first 100 bots join one company, Load Testers, as they log in (the first leads it);
- each bot befriends the next 100 bots, two a second (about 50 s for a full list), once everyone has logged in;
- bots ask `/who` every 15-30 s and mail a random bot every 10-20 s (letters are free and go from
  anywhere in this mode).

The server summary adds a `social per player` line over the whole run, the join burst included:
friend lists, rosters, mailboxes and `/who` answers, average (≤ 1 KB/s) and worst second
(≤ 8 KB/s). The bot summary adds a `community` line: friends per bot, the company's size, letters,
and how many rosters, friend lists and mailboxes each bot received.

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 120 -Community -Social -Port 27120
```

### Market

Stage 13 adds `-Market` (with the server's `--market-load`, and `--starter-kit` for goods to sell):
- the server starts with 10 000 listings from "Load Sellers" (`--market-seed N`): stacks of every
  item with a value and a fifth gear, at 0.8 to 2 times their value. A restart on the same data
  folder tops the seeded listings up to the number again;
- Broker 0 works from anywhere, and players are topped up to 5 000 gold as they log in;
- each bot searches every 3-6 s (a word from a short list, or none; a page and an order), lists
  a few of a stack from its bag every 15-30 s, and buys a row from its last search every 8-16 s;
- every 20 s, 16 bots buy one listing in the same frame: one wins, the rest are told "Already
  sold".

The server summary adds a `market search` line (average ≤ 1 ms, slowest ≤ 10 ms, over the whole
run) and a `market per player` line (the `MarketState`s sent: ≤ 1 KB/s average, ≤ 8 KB/s worst
second). The bot summary adds a `market` line (searches, listings, purchases, refusals by the
allowance and others, races) and `market races` (PASS when no race sold a listing twice).

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 120 -Market -Port 27130
```

### World boss

Stage 15 milestone 13 adds `-WorldBoss` (with the server's `--world-boss-load`). It implies
`-Combat`, with characters at level 30:
- the first world boss (the Elder Dragon) has one place, 25 m from spawn, where the crowd is. It
  rises 30 s after the start and 60 s after each kill, with a tenth of its health (the load bots
  have no gear or talents), so it dies, every fighter gets a roll, and it rises again; the other
  world bosses stay down;
- no arena creatures and no wandering mobs (`--no-wandering-mobs`): the combat bots fight the
  nearest creature within 60 m, so every bot that wanders within 60 m of it (about 55 of the 128)
  joins in and it scales to 20 fighters (the most). Dead bots respawn at spawn and walk back.

The server summary adds a `world boss` line: rises, kills, the most fighters it counted, and the
tick while it was up (after the warm-up) against the normal tick targets.

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 300 -WorldBoss -Port 27140
```

Stage 15 milestone 13 result (Release, 128 bots, 300 s): PASS. Three rises and two kills (58 and
53 players credited, each with their own roll), up to 54 fighters; the tick while it was up
averaged 6.1 ms (p99 9.4, max 22.0); downstream 12.8 KB/s and upstream 2.7 KB/s per player.

**Stage 16: `-Master`, everyone signed in** (milestone 13).
- **Setup:** the script starts a local Master Server (`master_server/`) on `-MasterPort` (18080) with
  the dev login on and a new database, and stops it at the end. The game server registers with it and
  runs `--auth master`. Each bot signs in as a player of its own, eight at a time, before the run's
  clock starts, then goes through the token check and the character lobby.
- **Python:** `master_server\.venv`, which `master_server\start_master_server.bat` makes on its first
  run, or `-MasterPython path\to\python.exe` with `master_server\requirements.txt` installed.
- **The bots summary adds** the sign-in time, the time to the lobby (the token checked), the time into
  the world, and the last two again after `-Restart`; and PASS or FAIL: every bot signed in and played,
  and none is missing at the end.
- **The server summary adds** what encryption costs, with or without `-Master` (sessions are always
  encrypted): 24 bytes a packet, already counted in the bandwidth lines.

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 120 -Combat -Social -Restart -Master -WithClient -HiddenClient -Port 27120
```

Milestone 13 result (Release, 2026-12-22): PASS.

| Metric | First half | After the restart | Target |
|---|---|---|---|
| tick avg / p99 / max | 9.27 / 16.45 / 18.9 ms | 9.16 / 16.21 / 22.1 ms | 10 / 25 ms |
| down / up per player | 18.55 / 3.82 KB/s | 19.54 / 3.91 KB/s | 32 / 4 KB/s |
| of it encryption, down / up | 1.56 / 0.74 KB/s | 1.76 / 0.74 KB/s | |
| token checked, avg / p99 | 0.27 / 0.82 s | 2.00 / 2.57 s | |
| in the world, avg / p99 | 0.47 / 1.28 s | 2.64 / 3.88 s | |

- **Joining:** 32 bots a second at first; all 128 at once after the restart, while the server is still
  in its slow first ticks. The server checks one token at a time.
- **The Master Server adds no load:** runs without it measure the same tick and bandwidth.
- **Upstream is close to its target.** Encryption is a fifth of it: input goes out 30 times a second in
  small packets.
- **The observer** drew 64 players on average, p99 9.8 ms. It had never connected in Release since the
  sign-in screen came; benchmarks now skip that screen.
- **Found and fixed:** with a restart, p99 was 28-37 ms, with or without the Master Server. Creatures'
  first searches built nav columns at 2.3 ms each, several in one tick
  ([AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md)).

Stage 17 milestone 8, the same command: PASS at tighter targets. Tick 7.09 ms (p99 15.9) and upstream
2.43 KB/s with everyone in view. Six runs measured 7.1 to 7.9 ms, so the tick is not far below its 8.
Release programs read the packed assets: run `scripts\cook.ps1` after changing `assets/`.

**Stage 6B: `-Final`, the Stage 6 gate.**
- **Setup:**
  - 128 bots for 600 s with `-Combat -Dungeon -Social -Restart` (the restart at 300 s);
  - an observer client (`--bench-observe`, running the game UI) for the first half.
- **Reports:** written to `loadtest_stage2.txt` and `loadtest_stage6.txt`.
- **Extra server checks:**
  - the I/O thread's slowest job (≤ 250 ms);
  - memory growth from minute 2 to the end (≤ +20%, a leak guard);
  - the data folder's size.
- **Extra bot check:** no bot loses the server more than once (only the planned restart).
- **`-NoClient`** skips the observer window: for headless machines, or when someone is using the
  desktop.
- **`-HiddenClient`** (Stage 7) runs the observer without showing its window: it still renders
  and measures every frame. Use it when someone is using the desktop or over a remote session.
- **Port:** `-Port` (default 27015) picks the server port; use another one (for example 27120)
  while a play-test server is running.
- **Players drawn** (Stage 7) counts the other players the observer drew that frame, as animated
  models or boxes (before Stage 7 it was the box count divided by three).

```powershell
scripts\run_load_test.ps1 -Final
```

`-StreamFull` re-runs with every chunk sent as data. That's the worst case for the full-data path,
reported as informational in `loadtest_stage2_streamfull.txt`.

## Targets (`assets/data/game.json`, `load_test`)

| Target | Value | Measured on |
|---|---|---|
| server tick average | ≤ 8 ms (10 before Stage 17) | every tick after a 20 s warm-up (50 ms budget at 20 Hz) |
| server tick p99 | ≤ 25 ms | same |
| slowest tick | ≤ 250 ms | the whole run, the first tick and everyone joining included (Stage 17) |
| downstream per player | ≤ 32 KB/s | average of per-second server wire bytes ÷ players, over the seconds after the warm-up with at least half the peak player count (so the seconds while the bots leave at the end don't count) |
| upstream per player | ≤ 3 KB/s (4 before Stage 17) | same, received |
| client p99 frame time | ≤ 16.7 ms | observer client with the crowd drawn (it must see ≥ 32 players, or the check fails) |

**Bandwidth** is ENet's wire count (payload, ENet headers and acks) plus 28 bytes of UDP/IPv4
header per datagram. That's what a real network carries, before Ethernet framing.

## Bots (`src/bots`, `bq/sim/BotClient`)

```
Bots --count 128 [--connect host:port] [--seconds 120] [--hub-share 0.5] [--hub-radius 60]
     [--spread 600] [--stream-radius 6] [--join-rate 32] [--summary-out FILE]
     [--master-url URL]
```

- **Real clients:** each bot is a real ENet client running the real protocol. It does the
  handshake, sends 60 Hz input in 20 Hz batches with redundancy, and receives snapshots, spawns and
  the whole chunk stream (decoded and counted).
- **No prediction or rendering:** bots steer from the server's position in their snapshots.
- **Hub bots:** `hub-share` of them wander within `hub-radius` of spawn. That's the crowd worst
  case, with 40–80 players in each one's area of interest.
- **Explorers:** the rest walk to random waypoints within `spread`, streaming new terrain
  continuously.
- **Behaviour:** they sometimes sprint or pause, and jump when stuck.
- **Load:** one thread drives every bot at about 250 Hz. 128 bots cost well under 1 ms per harness
  frame.

## Reading the server CSV

One row per second:
- `tick_avg_ms`, `tick_p99_ms`, `tick_max_ms`, and the `sim/replication/stream` split;
- `wire_sent/received`, `datagrams_*`, `snapshot_bytes`, `stream_bytes`;
- `columns_loaded`, `generating`, `avg_entities_known`, `max_oldest_update_s`;
- `social_bytes` (Stage 12);
- `gold_made` and `gold_sunk` (Stage 13): gold the server made and sank that second, the money
  supply's flow ([SOCIAL.md](SOCIAL.md#gold-in-and-out)). Sum them over an hour to compare with
  the `economy` log line.
- `market_searches`, `market_search_ms` (all of them), `market_search_max_ms` and
  `market_bytes` (the `MarketState`s sent) (Stage 13 milestone 13).
- `hidden_players`: players hidden at the end of the second (Stage 14 milestone 12).
- `world_bosses_up`, `world_boss_fighters`: world bosses up at the end of the second and the
  fighters they count for scaling (Stage 15 milestone 13).

**Slow ticks and frames name themselves** (Stage 17, `bq/core/FrameWatch`). The server logs a pass of
its loop over 150 ms, and the client a frame over 250 ms, with what the time went on, longest first:

```
[server] slow tick: 3607 ms (social_economy 3607)
[perf] slow frame: 723 ms (ui: world map 712, avatars 6, render 3)
```

- A section's time leaves out the sections inside it. `BQ_FRAME_SECTION("name")` adds one.
- A pass that goes on for 2 s (the client's: 1 s) is logged while it lasts, with where it is stuck.
- The server's line also covers the network and logins between ticks, which the tick times don't.
- `a player joins` over a second is a debug spawn point: its height needs the roads around it planned.
  Players who start in a town or come back don't use one. The load test's bots do, so its server plans
  700 m around spawn before it opens (`--plan-debug-spawns 700`).

The first ~10 s show the join burst: the initial chunk stream and spawns.

The server summary's **sim split** line (Stage 12) says where the simulation step's time goes,
in ms per tick over the steady state, biggest first: `movement` (players), `world` (loading),
`combat` (with `combat:creatures`, `combat:players`, `combat:spawning` and `combat:statuses`
inside it), `quests`, `scripts` and the rest. It also gives the creatures thinking and the A*
searches per tick. It found the Stage 11-12 slowdown: creatures searching paths again every
second ([AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md#navigation-bqnavnavgrid-adr-0020)).

Stage 4 adds `-Combat`: the server builds the combat arena plus a ring of 40 dummies and brutes
(`--combat-arena --arena-creatures 40`, accepted by Release servers too), and bots pick a class,
walk to the nearest creature, attack and dodge its telegraphs (`--combat`). The bot summary adds a
combat line (casts, rejected casts, hits dealt and taken, deaths).

Stage 14 milestone 12: bots take all four classes (a quarter each, by seed) and characters start at
level 10 (`--start-level 10`), so each has its kit. Every 20 s a Rogue hides and holds its attacks
for 4 s, then strikes, which ends it (bots fight dummies that never die, so waiting for a far
target would never hide them); the bot summary counts the hides, and the server CSV
the hidden players each second. Hidden players are sent to others only within 8 m
([CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#hidden)), so the replication filter is under
load too.

```powershell
scripts\run_load_test.ps1 -Bots 128 -Seconds 90 -Combat
```

## Results

See [stages/STAGE_2.md](stages/STAGE_2.md) for the numbers on the dev machine. Later gates: [stages/STAGE_6B.md](stages/STAGE_6B.md)
(the Stage 6 gate) and below.

### Stage 7 milestone 8: the gate with animated models

`scripts\run_load_test.ps1 -Final -HiddenClient -Port 27120`, Release, run on 2026-12-04. The same
gate as Stage 6 (128 bots, 600 s, combat, dungeons, social, a restart at 300 s), with players and
creatures now drawn as animated models with gear on their sockets.

| Metric | First half | Second half (after the restart) | Target |
|---|---|---|---|
| tick avg / p99 / max | 8.09 / 11.59 / 26.2 ms | 6.07 / 9.24 / 32.4 ms | 10 / 25 ms |
| down / up per player | 5.97 / 2.80 KB/s | 4.89 / 2.78 KB/s | 32 / 4 KB/s |
| I/O thread slowest job | 4.0 ms | 3.3 ms | 250 ms |
| memory (2 min → end) | 172 → 164 MB | 174 → 169 MB | +20% |

**Observer client** (D3D12, 1280×720, window hidden, 47 players drawn on average with name tags
and the game UI, up to 96 in view): average frame 1.64 ms, p50 1.58, p95 2.16, **p99 2.83 ms**,
max 13.6 ms, 0 of 164,362 frames over 16.7 ms. Stage 6 had p99 2.50 ms with about 100 box
avatars. A 90 s run with 128 bots in the arena (71 players drawn on average) measured p99 2.92 ms.

**Bots:** all 128 came back after the restart with their level, gold and items; none lost the
server other than at the restart; 31,140 casts, 476 deaths, 67 bots in 32 dungeon instances, 32
parties, 2,537 chat lines, 49 trades.

PASS. Found while preparing it: the observer counted "players drawn" as box instances ÷ 3, which
reads near zero once players are models, so the crowd check would have failed; it now counts the
players `buildAvatars` actually draws.
