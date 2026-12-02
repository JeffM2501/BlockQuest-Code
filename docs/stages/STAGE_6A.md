# Stage 6A: Persistence, social and economy

Stage 6 is built in two halves:
- **6A (this one):** persistence, the asset cooker, parties, chat, trades and economy, duels.
- **6B:** the custom SDL_GPU game UI, then the full load test.

**Stage 6 Definition of Done:** players keep their progress across server restarts, and the server
stays stable under full 128-player gameplay load. 6A delivers the first half of that and a first
128-bot run with a restart in the middle.

**Decisions with the project owner:**
- a name plus a client key for identity (no passwords yet);
- gold, a trade window and merchants for the economy;
- two halves with a play test between;
- 6B's UI is a custom SDL_GPU UI.

New 6A windows are ImGui until then.

## What was built

| Area | Where | Notes |
|---|---|---|
| SQLite | `external/sqlite` (3.54.1), `bq/persist/Database` | RAII wrapper, transactions, `user_version` migrations, integrity check on open (ADR-0022) |
| Writes off the tick | `bq/persist/IoThread` | one thread, one write connection, jobs in order; character saves, accounts, region files, world state |
| Characters | `bq/persist/CharacterStore`, `GameServerCharacter.cpp` | class, spec, level, XP, gold, position, action bar, inventory and gear (uids kept). Saved every 5 s (changed), 30 s (everyone), at logout, level ups, trades and shutdown; Stage 4 JSON imported once |
| Identity | `ClientHello.accountKey`, `validateHello` | the first key claims a name; `NameTaken`, `AlreadyOnline`; salted SHA-256 (`bq/core/Sha256`); keys in `cache/client/identity` (ADR-0023) |
| World deltas | `bq/persist/RegionFile`, `ServerWorld` | edited chunks per 32 × 32-column region file, rewritten whole and renamed; loaded over generated columns; timers and props in the database (ADR-0024) |
| Asset cooker | `src/tools/cooker`, `bq/game/AssetCooker`, `scripts/cook.ps1` | `cache/packs/game.bqpak`, content validated twice (loose and packed, same hash), stamps pre-cooked; Release needs the pack (`--loose-assets` otherwise) |
| Chat | `GameServerSocial.cpp`, `SocialUI.cpp` | say (30 m), party, whisper / reply, world, system; UTF-8 cleaning, 200 bytes, rate limit and mute; `OnChat` can rewrite or drop |
| Parties | same | up to 5, invite / accept / leave / kick / promote, offline slots kept 5 min, shared kill XP within 40 m, party frame; the leader takes the party into a dungeon, latecomers join inside, `JoinInstance` for members |
| Gold | `GameServerEconomy.cpp` | per-character counter in `CharacterState`; loot tables pay `gold: [min, max]` |
| Trades | same | gold plus up to 8 bag slots a side; any change clears both accepts; atomic swap with bag-space checks, saved in one transaction; cancels on distance, combat, death, realm change |
| Merchants | `assets/data/vendors`, npc creatures | at `npc_anchor` markers (outpost trader, shrine keeper); buy with stock and restock, sell by category at value × rate, buy back; item `value`s |
| Duels | `GameServerSocial.cpp`, `GameServer::hostile` | request / accept, 3 s countdown, 40 m ring, end at 1 health, forfeit, time limit; one hostility rule for every hit, AoE, heal and query |
| Protocol v8 | `SocialMessages`, `Protocol` | account key, reject reasons 8-9, messages 60-66, actions 50-82, gold in `CharacterState` |
| Bots and load | `bots/main.cpp`, `run_load_test.ps1` | `--social` (parties, chat, trades), `--reconnect` with a progress check; `-Social`, `-Restart`, a fresh data folder per run |

## Tests

| File | Covers |
|---|---|
| `test_database.cpp` | SHA-256 vectors, secure random; schema and migrations; characters, inventories and gear; partial and failing batches; meta; world state; Stage 4 import; `IoThread` |
| `test_region_file.cpp` | the format and its corruption cases; merging; `ServerWorld` save and load over generated terrain |
| `test_persistence_loopback.cpp` | a full restart over ENet: class, level, inventory, gear uids, position, a placed prop and world edits come back; `NameTaken`, `AlreadyOnline`; no reused uids |
| `test_cooker.cpp` | the cooked pack loads the same content and hash; pre-cooked stamps equal cooked JSON; stale cache entries ignored |
| `test_social_loopback.cpp` | chat cleaning, v8 messages; chat channels, mutes, `OnChat`; parties (XP, dungeon entry, leadership); trades; merchants; duels |
| updated | `test_action_bar`, `test_combat_loopback` (restart through the database), `test_dungeon_messages` (version) |

Debug, Dev and Release: 161 test cases, 73,113 assertions, all passing; zero warnings.

## Load test (Release, 128 bots, 90 s, `-Combat -Dungeon -Social -Restart`)

| Metric | Before the restart | After | Target |
|---|---|---|---|
| tick avg / p99 / max | 5.94 / 9.50 / 12.6 ms | 5.56 / 8.75 / 10.4 ms | 10 / 25 ms |
| down / up per player | 7.57 / 2.89 KB/s | 8.70 / 2.98 KB/s | 32 / 4 KB/s |

- **Persistence:** all 128 bots came back after the restart, and all 128 kept their level, gold and
  items.
- **Social:** 32 parties formed, 363 chat lines, 4 trades completed (pairs have to walk to each
  other first).
- **Combat and dungeons:** 3,744 casts, 76 deaths, 29 bots in 12 dungeon instances.

PASS. The cooked pack is 0.4 MB: 201 files plus 14 pre-cooked stamps, cooked in about 0.2 s.

## Bugs found and fixed during the stage

- **Empty text bound as NULL.** `sqlite3_bind_text` with an empty `string_view` (null data) stores
  NULL, which broke the `NOT NULL` inventory columns for gear rows. The wrapper now binds `""`.
- **`AlreadyOnline` before `NameTaken`.** It told a stranger the owner was online. The key is now
  checked first.
- **New message types dropped the client.** `peekType` only knew the old ranges, so the server
  disconnected bots for sending chat. The social range (60-66) is now accepted.
- **A stale iterator in account creation.** It was compared after the map insert; fixed.

## Deviations from the plan

- **Character loads at join are synchronous** reads on a second connection (well under a
  millisecond), not async with a frozen player. Writes are async. The in-memory copy covers
  reconnects before a save lands.
- **Gear lives in its inventory row** (uid, template, parts, affixes) instead of a separate `gear`
  table.
- **Region files are rewritten whole** with a rename instead of being sector-allocated. **Timers
  and props** are database tables saved in the same I/O job, not per-region side tables.
- **Health and mana aren't saved:** you come back at full health.
- **Party XP isn't split:** nearby members get the full XP.
- **Merchants** are the outpost trader and the shrine keeper (the stamps' existing anchors). There
  is no village stamp for a smith yet.
- **Duels clear harmful statuses** only. Bystanders can still heal duellists.
- **Trade offers** are whole bag slots (no splitting stacks in the window).

## Not verified by hand

Everything in STAGE_6A_PLAYTEST.md. The new windows (chat, party frame, trade, vendor, duel
banner and ring) have only been compiled. The bots exercise every server path.

## Not in this stage

The custom game UI and the full Stage 6 load test (6B). Real authentication and transport
encryption. Parties surviving restarts. Mail, auction house, guilds.
