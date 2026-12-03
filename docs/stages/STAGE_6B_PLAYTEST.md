# Stage 6B play test: the game UI

**Goal:** every screen works in the real client with mouse and keys, looks right at different
sizes, and the theme hot-reloads. About 25 minutes.

**Setup:** `play_test.bat` (and a second client for the social steps, as in Stage 6A).

Record each step as Pass / Fail / Notes.

## A. HUD

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Join | Player frame (level, XP, health, stamina, mana), action bar with key labels, gold and four menu buttons bottom right, chat bottom left | |
| A2 | Fight a training dummy | Floating numbers in the new font; cast bar; target frame with health, statuses and DPS | |
| A3 | Hover a status icon and a bar button | Tooltips | |
| A4 | Drag a bar button onto another; right click one | Swapped; cleared | |
| A5 | Die (spawn a brute, Dev) | Red tint, "You died", Respawn now works | |
| A6 | Look at the minimap (top right); walk and turn; press - and + | The ground matches what's around you, north up; the arrow turns with you; trees, water and slopes visible; zoom 1 / 2 / 4 | |
| A7 | With Watcher, a creature and a POI nearby | Watcher green (at the edge when far), creatures red, the target ringed yellow, a village / camp / crypt entrance marked | |
| A8 | Place or break blocks next to you; press M twice | The map updates; M hides and shows it (remembered after a restart) | |
| A9 | Open the inventory next to a mob | The mob's name tag and health bar stay under the window | |
| A10 | Look over the bar, bag, equipment, trade and merchant slots | Every item shows an icon in its colour (parts in their material's colour); unusable bar buttons fade; hover tooltips unchanged | |

## B. Inventory and crafting

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | I | Inventory window: paper doll, stats, bag, bin, gold | |
| B2 | Drag items between slots; shift-drag a stack | Moved; half split off | |
| B3 | Double click gear; drag it back to the bag | Equipped; unequipped; the avatar changes | |
| B4 | Right click an item | Menu: Equip / Split / Add to bar / Place / Discard as fits | |
| B5 | Drop an item on the bin | Gone | |
| B6 | C: craft one thing in each tab (Refine, Parts, Assemble, Upgrade, Affix) | Requirements green / red, buttons enabled only when possible, results land in the bag | |
| B7 | Drag a window by its title; quit and relaunch | It's where you left it | |

## C. Character and abilities

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | New character | The class picker on parchment, readable | |
| C2 | P | Character window; Dev buttons; Level 10 → specialization buttons; Return to spawn (also from a dungeon) | |
| C3 | K, drag an ability onto the bar | It's on the bar and casts | |

## D. Social and dungeon

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Enter, type, Enter; `/w`, `/p`, `/help` | Chat works; colours per channel; Escape leaves the box | |
| D2 | Click Watcher → Invite / Trade / Duel / Whisper | Each works (party frame, trade window, duel prompt, chat ready with /w) | |
| D3 | Trade: offer part of a stack (right click a bag item in the trade window → Half), and gold | Watcher sees exactly that many; both accept; swapped | |
| D4 | Merchant: Buy, shift-Buy, Sell, Buy back | Gold and stock right; right click a bag item while the merchant is open → Sell | |
| D5 | Crypt portal with the party | Countdown banner, dungeon name tag and Leave button (under the minimap), boss frame with phase; the minimap shows the crypt's rooms, not its roof | |
| D6 | Restart the server with a party | Back in the same party after logging in | |

## E. Scale, reload, fallback

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Resize the window large and small; `--ui-scale 1.5` | Text stays sharp; windows stay on screen | |
| E2 | Edit `assets/ui/theme.json` (e.g. the gold colour) and save | Changes within a second | |
| E3 | F1 | The ImGui dev overlay still works on top | |
| E4 | `--imgui-ui` | The old ImGui screens (fallback) | |

## Notes

- **Feel:** readable at 1080p? Slot initials clear enough until real item icons (Stage 7)?
- **Known gaps:**
  - no item icons (colour swatches and initials);
  - no combo boxes (lists instead);
  - world rings and name tags still drawn by ImGui.
