# ADR-0018: A JSON character file until SQLite

**Status:** superseded by ADR-0022 (Stage 6A): characters live in SQLite; these files are imported once.

**Context.** Classes, levels and XP are pointless if a server restart forgets them, but the
spec puts proper persistence (SQLite characters, inventories, region files) in Stage 6. Stage 3
already saved action bars as one JSON file per name (ADR-0015).

**Decision.** Widen that file into a character file, `cache/server/characters/<name>.json`:
`{version, class, spec, level, xp, action_bar}`, written with temp-file-then-rename on every
change. The server also keeps records in memory by name so reconnects are instant. Stage 3 action
bar files are migrated on first load. Saved values are re-validated against current data (an
unknown class is dropped, the level clamped). Inventories are still not saved.

**Consequences.**
- Progress survives reconnects and restarts for play testing now.
- No accounts: the same name means the same character.
- Stage 6 replaces the file with SQLite rows; the JSON maps one-to-one onto them and can be
  imported once.
