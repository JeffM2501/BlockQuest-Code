# ADR-0015: Action bar, owned by the server and saved by character name

**Status:** accepted (Stage 3 play tests, 2026-12-01)

**Context.** Stage 3 shipped a block-game hotbar: bag slots 0–8 were the hotbar, keys 1–9 selected
one, and right/left click placed the selected prop. Play testing asked for an MMO-style action
bar instead: buttons for *actions* (and, from Stage 4, abilities), with placeable items as one
kind of shortcut rather than the point of the bar. Where the layout lives matters: it's part of a
character, and players expect it to follow the character, not the machine they played on.

**Decision.**
- **12 buttons** (keys 1–9, 0, -, =). Each holds nothing, an **action** (stable string id from a
  built-in list in `bq/items/ActionBar`) or an **item shortcut** (a stackable item id; only
  placeable props are allowed for now). The bag no longer has special slots.
- **Shortcuts reference items, not slots.** The button shows the total count across the bag and
  uses whichever slot holds the item, so reorganising the bag never breaks the bar.
- **The server owns the layout.** Clients send `SetBarSlot` / `SwapBarSlots` (PlayerAction kinds
  30 and 31); the server validates them (`validateBarSlot`), applies them and sends the whole bar
  back as `ActionBarState` (message 29, a dozen short entries). It also sends the bar on join.
  Protocol v5.
- **Saved by character name** as JSON in `cache:/server/actionbars/<name>.json` (unsafe
  characters become `_`), written to a temp file and renamed so a crash can't leave half a file.
  The server also keeps bars in memory, so reconnects are instant. A character with no saved
  bar gets a default: Interact, Pick Up, Inventory, Crafting, then one shortcut per placeable it
  carries. Entries that no longer validate (a removed action or item) load as empty buttons.
- **Using a button stays client-side.** Actions call the same code as their keys (E, X, I, C, F,
  V). Item shortcuts *arm* placement: the ghost outline follows the cursor, left click places it,
  and right click or Esc cancels. The server still checks every placement as before.

**Consequences.**
- Stage 4 abilities slot in as more action ids; the wire format and save file don't change.
- There's no account system yet, so two players who use the same name share a bar. Character
  persistence (inventory, position) will replace "by name" with a character id and move the bar
  into the character record; the JSON layout can be kept as that record's `action_bar` section.
- Item shortcuts are limited to props until consumables exist; widening that is a one-line rule
  change in `validateBarSlot`.
