# Stage 6B: The game UI and the Stage 6 load gate

The second half of Stage 6 (6A: persistence, social, economy). **Stage 6 Definition of Done:**
players keep their progress across server restarts, and the server stays stable under full
128-player gameplay load. See STAGE_6.md for the summary of both halves.

**Decisions with the project owner:**
- **Screens:** laid out in JSON (`assets/ui`, hot-reloaded), behaviour in C++.
- **Look:** stone and parchment, from replaceable 9-slice images.
- **Scope:** the kit is for the game only (tools stay on ImGui).
- **The gate:** 10 minutes with everything on, plus an observer client.
- **Fonts:** Cinzel and Alegreya Sans (both SIL OFL) downloaded for text, alongside the RPG Awesome
  icon font.

## What was built

| Area | Where | Notes |
|---|---|---|
| UI core | `bq/ui` (Shared, no SDL / GPU) | node tree, anchors and row / column stacks, fill, min / max, scrolling lists, hit testing, focus, typing and clipboard, drag and drop, tooltips, window dragging, JSON screens and theme, draw list with scissors; drops pointers to removed nodes |
| Text | `bq/ui/Font`, `TextEdit` | stb_truetype (ImGui's bundled copy), on-demand glyphs in one RGBA atlas, kerning, wrapping, measuring; UTF-8 edit model that never splits a character |
| GPU | `Renderer`, `shaders/ui.*.hlsl` | one pipeline, straight alpha, scissored commands; only the atlas rows that changed are uploaded; drawn after ImGui's background layer (world markers) and before ImGui's windows |
| Client glue | `GameUi.cpp` | SDL input first (what the UI uses never reaches the game), text input on focus, scale from the window height or `--ui-scale`, window positions in `cache/client/ui_layout.json`, Dev hot reload, `--imgui-ui` fallback |
| Screens | `assets/ui/screens/*.json`, `client/ui/*.cpp` | HUD (player frame, statuses, cast and gather bars, target frame, toasts, gold, menu buttons, floating combat text), action bar, inventory with paper doll and bin, crafting (five tabs, lists and slot pickers), character, class picker, abilities and actions, death screen, dungeon (portal countdown, banner, Leave, boss frame), chat, party frame, invites, player panel, trade, merchant, duel, right-click menus |
| Minimap | `bq/ui/Minimap`, `client/ui/MinimapUi.cpp`, `screens/minimap.json` | north-up, painted from the loaded columns (one tile a column, repainted when it changes), slope shading, 3 zoom levels, M to hide; markers for the player, party, players, creatures, the target and POIs; dungeons cut the roof away |
| Item and ability icons | `assets/ui/icons.json`, `icon` in items / parts / gear / abilities, `ActionDef::icon` | RPG Awesome names from its stylesheet; slots draw the glyph in the item's (or material's) colour; initials when there's none; a test checks every name |
| Art and fonts | `scripts/make_ui_art.py`, `assets/fonts` | 16 procedural stone / parchment images; Alegreya Sans, Cinzel; RPG Awesome icons picked from a contact sheet (`Cooker --icon-sheet`) |
| Offline rendering | `bq/ui/SoftRaster`, `--ui-screenshot` | the same draw list rasterized in software: screenshots without a window, tests, the icon sheet |
| Part stacks in trades | protocol **v9** | `TradeOffer` takes (slot, count) pairs; `TradeState` reports counts; the server hands over just that many |
| Saved parties | schema **v2** | `parties` / `party_members`; restored with everyone offline for 30 min; members rejoin on login; an empty party waits for its slots to expire |
| Load gate | `run_load_test.ps1 -Final` | 128 bots × 10 min, combat + dungeons + social + restart, observer client; new checks: I/O thread stalls, memory growth, data folder size, no unplanned disconnects |
| Code style | `.clang-format`, `scripts/format.py` | Allman braces across `src/`; multi-line lambdas formatted from the outer scope |

## Tests

| File | Covers |
|---|---|
| `test_ui.cpp` | every item, part, gear, ability and action icon exists; the minimap's tiles, composing and colours; triangles in the software rasterizer; UTF-8 and the edit model; font metrics, wrapping, baking; layout (anchors, stacks, fill, padding, min / max, scrolling, clipping); input (clicks, disabled, focus and typing, paste, drag and drop, windows, removed nodes); every shipped screen and icon loads; bad themes and screens are refused; 9-slice drawing, software rasterizing, scale |
| updated | `test_social_loopback` (a part-stack trade), `test_persistence_loopback` (a party survives a restart), `test_database` (schema v2) |

Debug, Dev and Release: 169 test cases, 73,436 assertions, all passing; zero warnings; `format.py --check` clean.

## The Stage 6 load gate (Release, `-Final`, with the observer client)

128 bots for 600 s with combat, dungeons, social and a server restart at 300 s, plus an observer
client running the game UI. Run on 2026-12-03 (an earlier headless run, `-NoClient`, also passed).

| Metric | First half | Second half (after the restart) | Target |
|---|---|---|---|
| tick avg / p99 / max | 8.16 / 13.95 / 27.6 ms | 6.16 / 8.85 / 29.4 ms | 10 / 25 ms |
| down / up per player | 5.80 / 2.76 KB/s | 5.17 / 2.80 KB/s | 32 / 4 KB/s |
| I/O thread slowest job | 3.1 ms | 3.1 ms | 250 ms |
| memory (2 min → end) | 180 → 179 MB | 169 → 173 MB | +20% |
| data folder | game.db 4.2 MB, regions 7 KB | game.db 4.2 MB | |

**Observer client** (D3D12, 1280×720, about 100 players drawn): average frame 1.67 ms, p99
2.50 ms (target 16.7 ms). 22 of 161,641 frames were over 16.7 ms, the worst 628 ms, which matches
the server restart and reconnect.

**Other results:**
- **Persistence:** all 128 bots came back after the restart, and all 128 kept their level, gold
  and items.
- **Connections:** no bot lost the server other than at the planned restart.
- **Activity:** 30,440 casts, 495 deaths, 61 bots in 31 dungeon instances, 32 parties, 2,539 chat
  lines, 41 trades.

PASS.

**Memory check.** It compares minute 2 with the last second that still had players on, because
the working set is trimmed once the bots leave.

## Bugs found and fixed during the stage

- **Bar text was drawn in the bar's colour** (red on red): bars use `color` for the fill, so the
  text now uses the style's colour, with a shadow.
- **`.items()` on a temporary JSON value**, the same dangling iteration as in Stage 5, emptied the
  theme. Fixed by binding locals.
- **Screen roots marked invisible** in JSON hid the party frame and player panel even when the
  screen was shown. Screen visibility now controls them.
- **A party disbanded the moment everyone logged off**, so a restart lost it. Parties now wait for
  their members' slots to expire.
- **Name tags and target markers were drawn over the game's windows**, because ImGui (background
  layer included) was drawn after the whole game UI. The game UI now draws from a callback at the
  end of ImGui's background layer.
- **Seams between minimap tiles:** blocks on a tile's edge were shaded without looking into the
  next column, leaving unshaded lines every 32 blocks on slopes. They now use the neighbour's
  heights.
- **The first Allman pass merged the closing `});` of multi-line lambdas** onto their last
  statement. `LambdaBodyIndentation: OuterScope` fixes it, and the merged lines were split back.

## Deviations from the plan

- **World overlays stay on ImGui's background layer:** telegraph rings, target markers, name tags,
  station labels, yells and the duel ring. The kit draws quads only. Floating combat text moved to
  the UI's world layer. The game UI is drawn between ImGui's background layer and its windows,
  so these markers stay under the game's windows.
- **No combo boxes:** crafting choices are selectable lists and clickable part slots.
- **Window positions are remembered** for screens whose root is a window (all the movable ones).
- **The ImGui screens stay behind `--imgui-ui`.** Delete them in Stage 7 once 6B is play-tested.

## Not verified by hand

Everything in STAGE_6B_PLAYTEST.md. Checked so far:
- offline screenshots of every screen;
- a short live run (GPU pipeline, atlas upload and scissors, chat box, class picker, inventory and
  crafting drawn over the world).

## Not in this stage

- A full-screen world map (the minimap shows only what's loaded around the player).
- Icons rendered from the item models (Stage 7). Slots use RPG Awesome glyphs until then.
- Controller / keyboard navigation of the UI.
- A real login.
- The authoring tools (Stage 7).
