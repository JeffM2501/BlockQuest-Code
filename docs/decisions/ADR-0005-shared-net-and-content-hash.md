# ADR-0005: Networking session layer in Shared, plus a content-hash handshake

**Status:** accepted (Stage 0, 2026-11-30)

**Decision 1.** `ServerHost` and `ClientConnection` live in `Shared` (SDL-free), not in the apps.
The dedicated server, the loopback tests, and the Stage 2 128-bot load harness all use the same code.

**Decision 2.** The handshake carries a 64-bit FNV-1a hash of every file under `assets:/data`. The
server rejects mismatches (`ContentMismatch`). A data-driven game where client and server disagree
on item stats or block ids would desync silently, so we fail loudly at connect time instead.

**Consequences.** Data files need stable bytes across platforms (LF endings are enforced in
`assets/.gitattributes`). Lua scripts aren't hashed yet. Revisit in Stage 3, when client-side UI
scripts appear.

**Update (Stage 1).** The hash now also covers `assets:/stamps/**`, because stamps and
`data/worldgen` decide what the deterministic generator builds (protocol version 2).
