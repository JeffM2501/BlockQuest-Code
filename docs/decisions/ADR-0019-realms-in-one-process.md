# ADR-0019: Dungeon instances are realms inside the one server process

**Status:** accepted (Stage 5, 2026-12-01)

**Context.**
- Stage 5 needs instanced dungeons entered from overworld portals.
- The server was built around one world: one generator, `ServerWorld`, streamer, creature
  set and replication grid.
- There were two ways to add instances:
  - separate dungeon server processes, which needs a handoff with reconnects, tokens and process
    management;
  - several worlds inside the existing process.

**Decision.**
- **Realms.** `GameServer` holds a map of `Realm`s:
  - Realm 0 is the overworld; every instance is another.
  - A realm owns everything that is per-world: its column source (a new `ColumnSource`
    interface that `WorldGenerator` and `DungeonGenerator` implement), `ServerWorld`,
    `ChunkStreamer`, nav grid, spawners, projectiles, AoEs, timers and props.
  - Players and combatants carry a realm id.
- **Isolation.**
  - Replication builds one spatial grid per realm.
  - Hits, aim rays, soft lock, AoEs, creature targeting and Lua queries refuse cross-realm pairs.
- **Moving between realms.**
  - The server sends `RealmChange` on both reliable world channels; the client rebuilds the realm
    from the seed (ADR-0021).
  - A client-side `RealmGate` drops old-realm traffic still in flight on the other channel.
- **Lifecycle.** Instances are created when a portal group launches, and torn down a minute after
  they empty.

**Consequences.**
- One port and one process. Entering a dungeon is instant with no reconnect, and bots and loopback
  tests cover it like anything else.
- Every per-world system had to take a realm (a mechanical refactor). New systems must too.
- The 128-player tick budget is shared between the overworld and all instances, so the load test
  now mixes both (`-Dungeon`). Instances are capped (32).
- Scaling past one machine would later need realms on other processes. The realm boundary is the
  seam where that would go.
