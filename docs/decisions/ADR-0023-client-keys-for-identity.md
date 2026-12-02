# ADR-0023: A name is claimed by a client key (no passwords yet)

**Status:** accepted (Stage 6A, 2026-12-01)

**Context.**
- Until Stage 6 the same name meant the same character, so anyone could play as anyone.
- Persistence makes that matter. A real account system (passwords, encryption, recovery) is a
  project of its own, and plain-UDP passwords would be theatre.

**Decision.**
- The client makes 32 random bytes (the OS secure RNG) the first time it connects to a host and
  port, and keeps them in `cache/client/identity/<host>_<port>.key`. `ClientHello` (v8) carries
  them.
- The server stores `SHA-256(salt + key)` with a random 16-byte salt per account:
  - The first key used with a name claims it.
  - Later connections with another key are refused with `NameTaken`, checked before
    `AlreadyOnline` so strangers learn nothing about whether the owner is online.
- Names compare without case. Bots derive their key from their name, so they keep their characters
  across restarts.
- Stage 4 character files become unclaimed accounts: the first key to connect claims them.

**Consequences.**
- Nobody can take over a name by typing it.
- Moving to another machine needs the key file copied.
- It is not authentication: the key travels in the clear, and anyone with the file is that player.
  A real login (and transport encryption) is future work. The account row already has the place
  for it.
