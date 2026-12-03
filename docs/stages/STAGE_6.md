# Stage 6: Persistence, Social & Polish (summary)

**Definition of Done:** players retain progress across server restarts, and the server stays
stable under full 128-player gameplay load.

Built in two halves, each play-tested before the next:

| Half | What | Details |
|---|---|---|
| 6A | SQLite characters on an I/O thread, client-key identity, region files, the asset cooker, chat, parties, gold, trades, merchants, duels | STAGE_6A.md, PERSISTENCE.md, SOCIAL.md, ADR-0022..0024 |
| 6B | the custom SDL_GPU game UI replacing the ImGui screens, part-stack trades, saved parties, the 10-minute load gate | STAGE_6B.md, GAME_UI.md, ADR-0025 |

## The Definition of Done, item by item

| Roadmap item | Where it's met |
|---|---|
| Save / load characters, gear and progression (SQLite) | 6A: `game.db`. Class, level, XP, gold, inventory, equipment (gear uids kept), action bar and position; restart tests over ENet |
| World deltas (binary region files) | 6A: `regions/*.bqr`, edited chunks over generated terrain; timers and props in the database |
| Party / group systems | 6A parties (shared XP, entering dungeons together); 6B they survive restarts |
| Chat | 6A: say, party, whisper, world, system; cleaning, rate limit, Lua filter |
| Trading / economy basics | 6A: gold, trade window, merchants; 6B: part stacks |
| Opt-in PvP duels | 6A: ring, countdown, end at 1 health, one hostility rule |
| HUD / inventory / crafting UI moves to a custom SDL_GPU UI | 6B: every player-facing screen; ImGui kept for dev tools |
| Re-run the 128-player load test under combat and dungeon load | 6A (90 s with a restart) and 6B's gate (600 s, everything on, a restart halfway) |
| **Players keep progress across server restarts** | 128 / 128 bots kept level, gold and items through a restart in both load tests; `test_persistence_loopback` checks character, inventory, gear uids, position, world edits, props and parties |
| **Stable under full 128-player load** | the 6B gate: tick and bandwidth targets, I/O stalls, memory growth, no unplanned disconnects (STAGE_6B.md) |
