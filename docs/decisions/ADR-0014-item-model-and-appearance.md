# ADR-0014: Item model: stackable variants, unique gear instances, hashed appearance

**Status:** accepted (Stage 3, 2026-11-30)

**Context.** Gear is modular: a sword is a blade, a hilt and an optional guard, each made of some
material, plus affixes and an upgrade level. The design needs inventories that stay small on the
wire, crafting that can't duplicate or lose items, and nearby players seeing what everyone wears,
for up to 128 players.

**Decision.**
- **Two kinds of slot content.** Stackable items are `{item, variant, count}`; parts are
  stackable variants (`blade:iron` ×2), so crafted parts stack like materials. Assembled gear is a
  `GearInstance` with a server-assigned uid, its parts and materials, affixes and upgrade. Gear
  never stacks.
- **Rules in Shared, authority on the server.** Crafting, stats and inventory rules are pure
  functions in `bq/items`. The server runs them for real; the client uses the same code for
  previews and greyed-out buttons. Every operation validates first, then applies (all or
  nothing).
- **Inventory replication** is owner-only and uses string ids: a full `InventoryState` on join,
  then `InventoryDelta` with only the dirty slots.
- **Appearance replication** goes to everyone who can see the player and uses 32-bit FNV hashes
  of ids: per equipped slot, the gear template, the parts and materials, and the upgrade, plus the
  glow colour and radius. It's sent after the spawn and whenever equipment changes. Clients
  resolve hashes against their own data; the content hash at the handshake guarantees both sides
  have the same data, and loading fails if two ids collide.
- **Visuals are data.** Each part lists boxes (attach point, offset, size, shade); the client
  draws them in the material's colour. Stage 7 can swap boxes for models without touching the
  protocol.

**Consequences.**
- A fully equipped player's appearance is about 220 bytes, sent rarely. Inventory deltas are tens of
  bytes per change.
- Changing a part's visuals is a data change that needs a matching client (it's in the content
  hash anyway).
- Gear uids are only unique per server run until persistence arrives.
- Stats can't drift between client and server for movement because prediction uses the stats the
  server sends.
