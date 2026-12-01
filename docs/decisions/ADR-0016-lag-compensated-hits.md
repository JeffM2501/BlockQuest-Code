# ADR-0016: Lag-compensated melee, server-simulated projectiles

**Status:** accepted (Stage 4, 2026-12-01)

**Context.** Combat is action-aimed: players swing at and shoot what they see. Remote entities
are drawn ~100 ms in the past (interpolation) and inputs take half a round trip to arrive, so a
server that tests hits against current positions makes melee feel like it misses things you
clearly hit. With 128 players the server must stay authoritative and cheap.

**Decision.**
- Every combatant keeps a 24-tick (1.2 s) ring of positions. A cast request carries the server
  tick the client was rendering; **melee arcs, soft-lock checks and instant targeted abilities
  rewind targets** to that tick, capped at 5 ticks (250 ms) so lag can't be abused.
- **Projectiles are simulated by the server at current time** (4 sub-steps per tick against solid
  terrain and hit boxes). Only their spawn and end are sent; clients fly them with the same
  ballistic formula. No per-tick projectile traffic.
- **Soft lock** is a hint the server validates (range, an 8° + size cone around the aim ray, line of
  sight, all rewound); it never bypasses those checks.
- Block and dodge are input buttons simulated in the shared character controller, so they are
  predicted exactly, and dodge invulnerability is decided where the server is anyway.

**Consequences.**
- Melee "hits what you saw" within 250 ms of latency; beyond that targets appear to escape.
- A player can be hit by something that, on their own screen, they had just left (the attacker's
  past) - the usual trade-off of favouring the shooter, bounded by the cap.
- Projectiles can be dodged by moving, at the cost of not being lag compensated.
- Cost: one position sample per combatant per tick, and a scan of combatants per melee hit (fine at
  hundreds; Stage 5 can use the spatial grid if creature counts grow).
