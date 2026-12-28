# Build, run & test

## Prerequisites

| Need | Windows | Linux (Server + Tests) |
|---|---|---|
| Compiler | Visual Studio 2026 (v145) or 2022 (v143), "Desktop development with C++" | GCC 13+ or Clang 17+ (C++20 `<format>`) |
| Git + Git LFS | required (the assets repo uses LFS) | required |
| Premake 5.0.0 | committed: `tools/premake/windows/premake5.exe` | committed: `tools/premake/linux/premake5` |
| DXC | fetched by `scripts/setup.ps1` into `cache/tools/dxc` | n/a (shaders are built on Windows) |
| SDL3 3.4.20 | committed prebuilt VC package in `external/SDL3` | n/a (no client on Linux) |
| HTTP (Master Server) | WinHTTP, part of Windows | libcurl: `sudo apt install libcurl4-openssl-dev` (HTTPS checked against the system's certificates, `ca-certificates`) |

## Scripts (`code/scripts`)

| Script | Does |
|---|---|
| `setup.ps1` | Checks prerequisites, recreates `cache/` layout, downloads DXC, compiles shaders |
| `generate.ps1 [-Action vs2026\|vs2022]` | Runs premake. Output: `cache/build/BlockQuest.sln(x)` |
| `build.ps1 [-Config Debug\|Dev\|Release] [-Target A,B] [-NoGenerate]` | Generate + MSBuild |
| `compile_shaders.ps1 [-Embed]` | HLSL → `cache/shaders/{dxil,spirv}`. `-Embed` refreshes `embedded/EmbeddedShaders.inc` |
| `run_tests.ps1 [-NoBuild] [-Parallel N] [doctest args]` | Builds + runs `Tests`, then `Editor --selftest` (Stage 7) and `check_docs.py`. `-Parallel 6` runs six test files at a time |
| `run_server.ps1 [-Public]` | Starts the server, bound to 127.0.0.1 unless `-Public` |
| `run_client.ps1 [-Connect host:port] [-Name n]` | Starts a client |
| `play_test.bat [gear\|fresh]` (in `code/`) | Builds Dev, starts a loopback server with spawned stations and the starter kit (`gear`: also fully equipped, `fresh`: empty inventory) and a client |
| `play_test_online.bat [old\|client N]` (in `code/`) | Stage 16: builds Dev, starts a local Master Server with the development sign-in, a game server behind it and a client on the sign-in screen (`client 2`: one more, with its own account; `old`: the same world on key files). Kept in `cache/online_play_test`. Needs Python ([the play test](stages/STAGE_16_PLAYTEST.md)) |
| `run_multi_client.ps1 -Count N [-Seconds S]` | Loopback server + N clients. Logs to `cache/logs`, and checks every client handshook and quit cleanly |
| `format.py [--check] [files]` | clang-format over `src/` with `code/.clang-format` (Allman braces, 4 spaces, no rewrapping); keeps one-line structs and enums on one line. Needs Python and clang-format (Visual Studio's "C++ Clang tools" ship one) |
| `make_ui_art.py` | Regenerates the placeholder game UI images in `assets/ui/images` (GAME_UI.md) |
| `cook.ps1 [-Config Release]` | Packs `assets/` into `cache/packs/game.bqpak` for Release (also run by `build.ps1 -Config Release`) |
| `package.ps1 [-Linux] [-MasterUrl URL] [-SkipTests] [-Force]` | The zips people download → `releases/VERSION` ([PACKAGING.md](PACKAGING.md)). `package.sh` makes the Linux server's |
| `run_load_test.ps1 [-Bots 128] [-Seconds 120] [-WithClient] [-StreamFull] [-Combat] [-Dungeon] [-Social] [-Restart] [-Master]` | Server + bots (+ observer client) → PASS/FAIL report `cache/logs/loadtest_stage2.txt` (see LOAD_TESTING.md) |
| `world_preview.ps1 [-Seed N] [-Radius m] [-Scale m/px]` | Top-down map of the generated world + POIs → `cache/debug/world_preview.png` |
| `bench_client.ps1 [-Seconds 60] [-Driver vulkan]` | Release client benchmark (fly route, vsync off) → `cache/logs/bench_stage1.txt` |
| `clean_cache.ps1 [-KeepTools]` | Deletes `cache/` contents |
| `build.sh [debug\|dev\|release] [--run-tests]` | Linux: gmake build of Server, Tests and Cooker; Release also cooks the pack. Running a server on Linux: [SERVER_OPERATIONS.md](SERVER_OPERATIONS.md) |

The generated solution lives in `cache/build`. Open it in Visual Studio to debug. `Client` and
`Tests` use `code/` as their working directory, but path resolution doesn't depend on it.

## Command-line options

**Server:** `--port N` `--max-players N` `--tick-rate N` `--name S` `--bind 127.0.0.1`
`--run-seconds N` (auto-exit) `--allow-debug-spawn` (bots/tests pick spawn points) `--plan-debug-spawns M` (plan the land M metres around spawn first, for load tests) `--no-fly` / `--allow-fly`
`--stream-full` (every chunk as data) `--test-edits` (pillar at spawn, exercises ChunkData) `--workers N`
`--stats-csv FILE` `--stats-warmup S` `--summary-out FILE` `--seed N` (override `game.json`)
`--starter-kit` (players join with stations and props, materials, runes) `--demo-gear` (players join fully equipped, with a dagger, bow, staff and four of each set seal in the bag)
`--start-place town|origin` (Stage 17: where new characters appear, instead of `game.json` `start.place`; [TOWNS.md](TOWNS.md#where-new-characters-start))
`--spawn-stations` (a workbench, forge and runeforge appear 3 m ahead of each joining player)
`--no-skill-gates` (anyone gathers and crafts anything, whatever their skill levels; [SKILLS.md](SKILLS.md#requirements))
`--combat-arena` (training dummies and brute spawners east of spawn) `--arena-creatures N` (a ring of N more, load tests; with it, `--start-level N` works in Release too)
`--dev-commands` (Character window Dev buttons: levels, class reset, return to spawn, spawn creatures; `JoinInstance`) `--start-level N`
`--no-legacy-import` (a new data folder doesn't take in the Stage 4 files in `cache/server/characters`; load tests)
`--dungeon-portal ID` (a portal to that dungeon a few metres north-west of spawn; Stage 15: a list `a,b` or `all` puts one per dungeon, 8 m apart going west) `--no-poi-creatures` (camps and ruins stay empty)
`--no-wandering-mobs` (no biome mobs roam near players)
`--no-world-bosses` (Stage 15: no world bosses rise) `--world-boss-scale S` (their timers and warnings times S; `0.01` makes hours into minutes for a play test) `--world-boss-load` (Stage 15 load test: the first world boss by spawn; LOAD_TESTING.md)
`--time H` (Dev: start the day clock at hour H, 0–24) `--no-townsfolk` (Dev: towns get no pedestrians or farm workers)
`--debug-paths` (Dev: send creature nav paths to clients; Debug window, View) `--dev-vendors` (Dev: two merchants and a banker near spawn) `--dev-broker` (Dev, Stage 13: a Broker past them) `--dev-stables` (Dev, Stage 15: a Stablemaster past the Broker)
`--data-dir DIR` (where the world is saved; default `cache/server/world_<seed>`) `--no-save` (keep nothing; see PERSISTENCE.md) `--identity-key FILE` (the server's identity key; default `server_identity.key` in the data folder, a new one each run with `--no-save`; ADR-0031)
`--master-url URL` (register with the Master Server, heartbeat, check logins) `--server-secret S` (or the `BQ_SERVER_SECRET` environment variable: the key `master_server/manage_servers.py` issued) `--public-host H` `--region S` `--heartbeat-seconds N` (5–300)
`--auth key|master` (Stage 16: how players are known: `key` files, ADR-0023, the default without `--master-url`; or Master Server session tokens, the default with it) `--max-characters N` (characters per Master Server player on this server, 1–32, default 4) `--grant-admin NAME` (Stage 16: makes that character's owner an admin; the character must exist, [MODERATION.md](MODERATION.md#roles)) `--audit-days N` (how long the audit log is kept, 1–3650, default 90) `--max-per-address N` `--connects-per-minute N` (Stage 16: connections from one address at once, default 4, and a minute, default 10; 0 = no limit) `--limit-loopback` (127.0.0.1 too; [MODERATION.md](MODERATION.md#limits)) `--no-console` (doesn't read commands from the server's window, [MODERATION.md](MODERATION.md#the-server-console))
`--no-hot-reload` (don't watch `assets:/scripts`) `--gen-preview FILE [--radius m]
[--preview-scale m/px] [--preview-center x,z]` (write a map to `cache/debug/` and exit; the log lists
the towns in view, and their scripts' logs when there are one or two) `--assets DIR` `--cache DIR` `--log debug`
`--log-dir DIR` (kept logs and crash reports there; [CRASH_REPORTS.md](CRASH_REPORTS.md)) `--crash-test KIND [--crash-after S]` (testing: crash on purpose)

**Client:** `--connect host[:port]` `--name S` `--no-connect` `--gpu-driver direct3d12|vulkan`
`--gpu-debug` / `--no-gpu-debug` (debug layer is on by default in Debug) `--width/--height`
`--quit-after N` `--protocol-override N` (to test version rejection) `--assets DIR` `--cache DIR` `--log debug`
`--log-dir DIR` (kept logs and crash reports there; [CRASH_REPORTS.md](CRASH_REPORTS.md)) `--crash-test KIND [--crash-after S]` (testing: crash on purpose)
`--ui-scale S` (game UI scale; default from the window height) `--ui-screenshot [DIR]` (draw every game UI screen offline to PNGs and exit, at 1600 × 900 or `--width` × `--height`; `--map-at X,Z` centres its minimap)
`--master-url URL` (the startup screens sign in and list servers through the Master Server) `--sign-in PROVIDER` (Dev: start signing in with that provider at launch) `--no-browser` (write the sign-in page's address to the log instead of opening the browser) `--session-token T` (send this token in the hello, for testing `--auth master` servers; with `--start-screen characters` the `--connect` server's character lobby opens at once) `--chat "LINE\|\|LINE"` (testing: types those chat lines or commands, the first 5 s after joining, the rest 3 s apart) `--press "4 Escape;5 #gamemenu.settings"` (testing: presses a key, by SDL's name for it, with `Shift+` before it if wanted, or clicks a button of the game UI, by its id, that many seconds after the start) `--enter NAME` (testing: enter the world with that character as soon as the lobby opens) `--claim NAME` (testing: claim that key file's character as soon as the lobby opens, with `--key-file` or this server's key) `--key-file FILE` (the account key; default `cache/client/identity/<host>_<port>.key`) `--known-servers FILE` (servers' identity keys trusted on first use; default `cache/client/identity/known_servers.txt`; ADR-0031) `--loose-assets` (Release: read `assets/` instead of the pack)
`--seed N` `--view-radius N` (columns, 3–24) `--no-vsync` (alias `--uncapped`; F2 or the Debug window toggles it at runtime) `--settings FILE` (instead of `cache/client/settings.json`; flags win over it, [SETTINGS.md](SETTINGS.md#flags)) `--open-settings [TAB]` (the Settings window open at the start) `--open-menu [help]` (the game menu, or its Help) `--dev-tools` / `--no-dev-tools` ([developer keys](#developer-keys))
`--spawn x,z` (connected: asks for a debug spawn) `--spawn-poi N` (N-th nearest POI) `--spawn-stamp ID` `--only-stamp ID` (offline: every POI is that stamp, spawn at the nearest; the Editor's Test in game) `--spawn-cave [x,y,z]` (in the nearest cave, or standing in that cell) `--spawn-town ID|any` (offline: at the nearest town of that type within 4 km, where its script puts visitors) `--only-town ID` (offline: every town is that type, in any biome; the Editor's Town tab Test in game) `--spawn-lift M` (start M metres up, flying: overhead screenshots) `--stall-demo` (offline: nearby Bazaar stalls rented and stocked with sample goods, standing at one; [TOWNS.md](TOWNS.md#bazaar-stalls-in-the-world))
`--dungeon ID [--dungeon-seed N]` (offline: walk a dungeon layout, for checking rooms)
`--first-person` (third person is the default) `--first-person-arms` (draw the arms and held weapon in first person; off by default, so first person shows nothing of the player) `--sun RADIANS` (hold the sun still at that elevation) `--time H` (offline: start the day clock at hour H; connected, the server's clock wins) `--yaw/--pitch DEG` `--hide-overlay` (no F1 stats strip) `--debug-window` (open the F3 Debug window) `--auto-walk` (walk forward on its own, turning slowly; with `--log debug`, frames over 25 ms are logged with a per-section breakdown) `--auto-climb` (hold Space and W: climb the wall ahead, [CLIMBING.md](CLIMBING.md)) `--hide-ui` (the world alone) `--no-audio` `--no-music` `--volume` / `--music-volume` / `--sfx-volume` / `--ui-volume` / `--ambient-volume 0..1` ([AUDIO.md](AUDIO.md))
`--hidden` (no window shown) `--screenshot FILE.png` (one frame, a second before `--quit-after`, else at 5 s) `--screenshot-at S` (take it after S seconds) `--box-avatars` (the Stage 3 boxes instead of models) `--open-ui` (Dev: open inventory and crafting) `--bench SECONDS [--bench-out FILE]`
`--bench-observe SECONDS [--bench-min-players N] [--bench-summary FILE]` (connected: orbit the bot crowd at spawn)
`--particles off|low|medium|high` (particle budget, [VFX.md](VFX.md#budget-and-quality)) `--vfx NAME [--vfx-every S] [--vfx-tint #RRGGBB] [--vfx-radius R] [--vfx-ahead M]` (play an effect in front of the player)
`--class ID` `--spec ID` `--auto-cast id[,id...] [--auto-cast-every S]` (connected, Dev: pick a class and specialization and cast abilities in turn through the screen centre; [VFX.md](VFX.md#dev-flags-client))

**Bots:** `--count N` `--connect host:port` `--seconds S` `--hub-share 0.5` `--hub-radius m` `--spread m`
`--stream-radius N` `--join-rate N/s` `--gather` (walk to nodes and gather them) `--combat` (pick a class, fight the nearest creature)
`--dungeon` (every other bot walks into the dev portal and fights in its instance) `--summary-out FILE` (see LOAD_TESTING.md)

**Editor (Stage 7, TOOLS_EDITOR.md):** `--open FILE` (a `.stamp.json`, `.bqmodel`, `.bqanim` or an `assets/vfx` `.json`; with an effect file, `--effect ID --time T --move --pause`) `--no-save-layout` (leave `imgui.ini` and the recent list alone)
`--dump FILE` (print a model or clip as JSON and exit) `--import IN.json --out OUT.bqmodel|OUT.bqanim` (write a
model or clip from that JSON) `--screenshot FILE.png` (write the 20th frame; with a clip, `--time T`
`--select NODE` `--curves` `--onion`) `--selftest` (save and reload one asset of each
kind, exit code 0 = pass) `--hidden --quit-after N` (smoke test without showing the window)
`--gpu-driver` `--gpu-debug` / `--no-gpu-debug` `--width/--height` `--assets DIR` `--cache DIR` `--log debug`.
The Editor always edits the loose `assets/` folder, in every build.

When connected, the client is server-authoritative: it predicts locally, the server decides, and F
asks the server for fly mode (allowed by default on Dev servers).

### Developer keys

F2 (uncapped FPS), F3 (the Debug window) and, offline, F (fly), P and O (next and previous POI) work in
Debug and Dev builds. A Release client needs `--dev-tools` (or `--debug-window`) for them. `--no-dev-tools`
turns them off in a Dev build, to see what players get. Flying online isn't one of them: the server
decides that.

**Client controls (MMO-style camera),** as they come; players can [change the keys](SETTINGS.md#keys): W/S move, A/D turn (strafe while the right button is
held), Space jump (fly: up), Ctrl fly down, Shift sprint, F fly/noclip, **Q hold to block, Left Alt
dodge** (in the direction you move, backwards with none), P / O next/previous POI (offline; online
P opens the Character window), F1 stats strip, F3 Debug window ([developer keys](#developer-keys)), Esc the game menu when nothing else is open ([GAME_UI.md](GAME_UI.md#the-game-menu)). The cursor stays free for the UI. In the world:

| Mouse | Does |
|---|---|
| Left-drag | orbit the camera around the character (it keeps facing its way; the camera swings back behind once you move) |
| Right-drag | steer: the character turns to face the camera and turns with the mouse |
| Both buttons | run forward |
| Left click | select what's under the cursor as your target (it never attacks); with a station armed from the crafting menu: place it (shift: keep it armed) |
| Right click | an enemy: select it and start **Auto Attack**; townsfolk: talk (as E); while placing: cancel (Esc too) |
| Wheel | zoom 1.5–15 m; forward past the closest distance into first person, back out of it |

The cursor hides while a button is held and comes back where it was pressed. V or F5 also toggles
first/third person. Third person starts by default (`--first-person` to change); in third person
the block under the cursor is targeted, in first person the one under the crosshair. Only blocks you
can use are marked: a white cube round a node you can gather, and a gold glow on a chest. A creature
under the cursor glows too (GAME_UI.md, Hover highlight). Keys drive the player unless a text field
has focus.

**Combat (connected, Stage 4):** pick a class when you first join (or later from the Character
window, P). The action bar starts with **Auto Attack** (key 1), then your class
abilities. Auto Attack swings your weapon's basic attack (Strike; Shoot with a bow; Bolt with a
staff) at your target whenever it's ready and in range, until you press it again, change target
or the target dies; its button pulses while it's on. Right click an enemy to select it and start
it. Abilities press a key or click; they go to your current target if it's the right kind and in
range, else where the cursor points (in third person) or at the crosshair (first person). The yellow marker over an enemy (or
ally) under the cursor is what you're hovering. Your **current target** has a pulsing ring
under it (red enemy, green ally), a marker over its head and a framed nameplate: click a mob or
press **Tab** (next enemy in front, nearest first) to pick one, Esc to clear; the first thing you
hit becomes it if you have none. At level 10
choose a specialization in the Character window. See COMBAT.md and CLASSES_AND_ABILITIES.md.
`play_test.bat` starts the server with the combat arena and Dev commands on (F3 Debug window).

**Dungeons (connected, Stage 5):** walk into a dungeon portal. `play_test.bat` builds one a few
metres north-west of spawn, and crypt entrances also appear in the world. Anyone else who steps in
during the 10 s countdown comes with you. Inside:
- the dungeon's name and a **Leave dungeon** button are top right;
- the boss frame appears at the top when the boss sees you;
- yells show over the boss.

Leave through the entrance portal, the button, or the portal that opens where the boss fell. See
DUNGEONS.md.

**Gameplay (connected, Stage 3):** I inventory, C crafting, K actions, O social, G company, hold E to gather a node or
press E to open a chest, X to pick up your prop. **Action bar** (bottom, keys 1–9, 0, -, =):
buttons hold actions (Auto Attack, Interact, Pick Up, Inventory, Crafting, Fly, Camera), abilities
and consumables. Click a button or press its key. Drag actions and abilities from the Actions
window (K) and consumables from the inventory onto it, drag buttons to swap them, right-click one
to clear it. **Crafting menu** (the hammer on the right, or B): the stations you carry (workbench,
forge, runeforge, campfire, lantern, alchemy table) and Pick Up; click one to arm it (ghost
outline at the cursor, left click places). The server keeps each character's bar
(`cache/server/characters/<name>.json`, with class and level), so it comes back next time you join with that name.
In the inventory: drag to move, shift-drag to split, right-click for a menu (add to action bar or
place, for placeables; equip/unequip; split stack).
**F1** shows a small stats strip in the top-left corner (FPS, position and biome, RTT); it is on
by default. **F3** opens the **Debug** window, which holds every debug readout and option, in
collapsible sections: the frame graph and uncapped FPS; **GPU memory** (the GPU, the VRAM this process
uses against the budget the OS gives it, shared system memory, and the chunk mesh pages; the VRAM
figures come from DXGI, so they count Vulkan's allocations too, and refresh twice a second); the player (position, chunk, the targeted
block, fly); **Dev commands** (servers with `--dev-commands`: levels, return to spawn, reset class,
spawn a creature in front of you); world streaming and GPU stats; the network panel; the nearest POI
with its markers and Prev / Next / Spawn jumps; view settings (view radius, sun, FOV, wireframe,
the stats strip, station labels, nav paths); and the connection, asset paths, content hash and
shader source. With station labels on (the default), workbenches, forges, runeforges, campfires
and lanterns within 16 m get a floating label with their distance from the camera. Stations are green when close enough to craft with
(4 blocks) and yellow otherwise; campfires and lanterns are white.

## Firewall note

A server bound to all interfaces triggers a Windows Firewall prompt the first time. The run scripts
bind to loopback, so local development never needs a firewall rule. Use `run_server.ps1 -Public`
(or no `--bind`) when other machines need to connect, and allow the prompt.

## From a clean cache

```powershell
scripts\clean_cache.ps1
scripts\setup.ps1
scripts\build.ps1 -Config Debug
scripts\run_tests.ps1 -NoBuild
```

## Code style

`code/.clang-format` is the style: Allman braces (every `{` on its own line), 4-space indents,
pointers and references on the type, no automatic line wrapping. Bodies written on one line
(getters, small lambdas, one-line structs and enums) stay on one line. Visual Studio's Format
Document (Ctrl+K, Ctrl+D) uses the file; `python scripts\format.py` formats everything, and
`--check` lists files that are off.
