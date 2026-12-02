# ADR-0022: SQLite for characters, written on one I/O thread

**Status:** accepted (Stage 6A, 2026-12-01)

**Context.**
- The spec asks for SQLite for characters, inventories, gear and progression.
- The 20 Hz tick must not stall on disk: an fsync can take tens of milliseconds.
- 128 players change state constantly.

**Decision.**
- Vendor the SQLite amalgamation (`external/sqlite`, public domain) as a static library. Wrap it in
  a small RAII layer (`Database`, `Statement`, `Transaction`) that logs errors and never throws.
- One `IoThread` owns the write connection and runs persistence jobs in order: character saves,
  account rows, region files and world state. The tick builds plain copies of the rows and posts
  them.
- Dirty characters are batched into one transaction every 5 s; logouts, level ups and trades save
  at once. Shutdown flushes and waits.
- Loads at join are synchronous reads on a second connection: a few indexed queries, under a
  millisecond. WAL mode keeps them from blocking on the writer. The newest copy of every character
  touched this session stays in memory, so a reconnect never reads a row still queued for writing.
- The schema version lives in `PRAGMA user_version`. `migrate` applies one step per version and
  refuses files from a newer server.
- Gear is stored inline in its inventory row (uid, template, parts and affixes as JSON) rather than
  in a separate table, since a gear piece is always in exactly one slot.

**Consequences.**
- No disk I/O on the tick thread except the occasional small read at join.
- A crash loses at most the last few seconds of changes. Trades are atomic across both players.
- The database is one file per world; copying it with the server stopped is a full backup.
- Async loads (players frozen while their character arrives) were not needed at this scale. Revisit
  them if joins ever show up in tick times.
