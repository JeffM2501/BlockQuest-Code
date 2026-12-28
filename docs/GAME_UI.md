# The game UI (Stage 6B)

Everything the player sees on screen is drawn by BlockQuest's own UI kit through SDL_GPU (ADR-0025):
- the HUD, minimap, action bar, inventory, crafting, character, abilities, chat, party, trade,
  merchant, bank (Stage 9), dungeon and duel screens.

Dear ImGui stays for the developer tools: the F1 stats strip, the F3 Debug window (with the Dev
commands, which left the Character screen) and name tags. The world marks (quest marks, target
and telegraph rings, the debug labels over stations and lights) are drawn with ImGui's draw list but depth-tested against the
world ([World marks](#world-marks)).

**Layout:**
- `bq/ui/` (Shared, no SDL or GPU): fonts and text, the edit model, the node tree, layout, input,
  JSON loading and the draw list. Unit-tested and usable offline.
- `src/client/GameUi.cpp`: SDL input in, hot reload, scaling, remembered window positions,
  `--ui-screenshot`.
- `src/client/ui/*.cpp`: one file per group of screens (HUD, inventory, bank, crafting,
  character, dungeon, social, mail, company, vault) that binds the screens to the game state.
- `src/clientcore/gpu/RendererUi.cpp`: the UI pipeline (`ui.vert/frag.hlsl`), atlas upload,
  scissored draws; the world marks pass (`mark.vert.hlsl`).
- `assets/ui/`: `theme.json`, `screens/*.json`, `images/*.png`. The fonts live in `assets/fonts/`.
- The Editor's **UI tab** edits the theme and the screens with a live preview
  ([TOOLS_EDITOR.md](TOOLS_EDITOR.md#ui-tab)).

The Stage 3-6A ImGui screens (and `--imgui-ui`) were removed in Stage 7 after the 6B play test. If
the game UI fails to load, the client logs why and runs without screens; the F3 Debug window still
works.

## How it fits together

```
assets/ui/theme.json + screens/*.json ──load──▶ ui::Ui (nodes, fonts, atlas)
SDL events ──GameUi::routeUiEvent──▶ ui::Ui input   (what it uses never reaches the game)
game state ──updateHud / updateInventoryUi / ...──▶ node text, values, lists
ui::Ui::layout() ▶ ui::Ui::draw() ──▶ DrawList (pixels, UVs, colours, scissor) ──▶ Renderer (one pipeline, one atlas)
```

- Every frame:
  1. the bindings copy game state into nodes (text, bar values, visibility);
  2. the UI lays everything out;
  3. it produces a draw list of quads in physical pixels;
  4. the renderer uploads the changed atlas rows and the vertices, then draws them with one
     pipeline and scissor rectangles. The draw order is: the world, the colour grade, the world
     marks (depth-tested, see below), ImGui's background layer (name tags), the game
     UI, then ImGui's windows (dev tools). The game UI is drawn by a callback added at the end of
     ImGui's background layer (`Renderer::drawUiAfterImguiBackground`), so neither world marks
     nor name tags ever cover a game window.
- Lists that change (chat lines, bag contents, party members) are rebuilt only when their contents
  change (`uih::changed`), so hover and press state survive.
- The UI drops any pointer to a node a binding removed (`Ui::layout`).

## Screens (`assets/ui/screens/*.json`)

A screen is a named root node. `layer` orders screens (higher draws on top); `visible` is the
initial state. The client shows and hides screens (`Ui::show`).

```json
{ "name": "inventory", "layer": 2,
  "root": { "id": "inventory", "type": "window", "style": "window", "anchor": "right", "offset": [-24, -40],
            "children": [ { "type": "panel", "stack": "column", "spacing": 8, "children": [ ... ] } ] } }
```

| Node field | |
|---|---|
| `type` | `panel`, `window` (draggable by its top strip), `label`, `image`, `icon`, `button`, `slot`, `bar`, `list` (scrolls), `input`, `checkbox`, `spacer`, `slider` (`value` 0..1; C++ hears it move through `onSlide`) |
| `id` | how C++ finds it (`root->find("inv.gold")`) |
| `style` | a theme style; unset = `default` |
| `anchor`, `pivot`, `offset` | position in the parent: `"top_left"`, `"center"`, `"bottom_right"`, ... or `[x, y]` fractions; the pivot defaults to the anchor; offset in logical pixels |
| `size`, `min`, `max`, `fill` | `[w, h]` (0 = from the content); `fill`: `"w"`, `"h"`, `"both"` (take the parent's space; in stacks, share what's left) |
| `stack`, `spacing`, `align`, `padding` | `"row"` / `"column"` children; `align` across the stack (`start`, `center`, `end`, `stretch`); padding (number, `[x, y]`, `[l, t, r, b]`) overrides the style's |
| `text`, `wrap`, `text_align`, `font`, `color` | label / button text; inputs use `text` as the placeholder |
| `icon`, `image`, `value`, `tooltip` | an icon name from the theme; an image name; a bar's or slider's 0..1; a one-line tooltip |
| `visible`, `enabled`, `pass_through`, `draggable`, `max_length` | |

Slots also have:
- `badge` (top right, e.g. `+2` upgrades or key labels);
- `corner` (bottom right, stack count or seconds);
- `cooldown` (a dark sweep);
- `checked` (highlight).

All are set from C++.

## The theme (`assets/ui/theme.json`)

| Section | |
|---|---|
| `fonts` | name → `{file, size}` (logical pixels). Needs `body`; `icons` is the icon font. Fonts are re-baked at size × UI scale, so text stays sharp at every scale |
| `colors` | name → `#RRGGBB` / `#RRGGBBAA`; styles and nodes may use the name |
| `images` | name → `{file, slice}`. `slice` is the 9-slice margin in pixels (number or `[l, t, r, b]`; 0 stretches the whole image). Corners keep their size, edges and the centre stretch |
| `icons` | name → code point (hex) in the icon font (`rpgawesome.ttf`) |
| `styles` | name → `frame`, `frame_hover`, `frame_pressed`, `frame_disabled`, `tint`, `font`, `text`, `text_hover`, `text_disabled`, `fill`, `padding`, `base` (inherit another style) |

**Validation.** Loading checks that:
- every image and font file loads;
- slice margins fit their image;
- styles use only known images;
- `body` exists.

**Hot reload.** In Dev builds, editing anything under `assets/ui` reloads it within half a second.
Screens keep their visibility and windows keep their place. A broken file keeps the old UI and
shows the error as a toast.

**Fonts:**
- Alegreya Sans (body; SIL OFL);
- Cinzel (titles, banners; SIL OFL);
- RPG Awesome (icons; SIL OFL / BSD).

Their licence files sit beside them in `assets/fonts/`.

## Art

`scripts/make_ui_art.py` generates the starting stone and parchment images procedurally, with the
standard library only:
- window, parchment, panel, hud_panel;
- button (normal, hover, down, disabled);
- slot (normal, hover), input, tooltip;
- bar_back, bar_fill (white, tinted per bar);
- checkbox.

To replace one, draw a PNG with the same name, then keep or adjust its `slice` in the theme. The
atlas is 2048² RGBA, packed at load.

**Icons.** RPG Awesome (`fonts/rpgawesome.ttf`). An icon is named three ways, tried in order:
1. the theme's own aliases (`"icons"` in theme.json: `"bag"`, `"close"`...), whose values are a
   code point or an RPG Awesome name;
2. RPG Awesome's names, from `assets/ui/icons.json` (496 names, e.g. `"crossed-swords"`);
3. a hex code point (`"e97d"`).

**Item and ability icons.** Items, parts, gear and abilities name an `icon` in their data, and the
built-in actions have one in code. A slot with an icon draws it centred in the `slot_icon` font
(26 px), in the item's colour, over a faint wash of that colour. Dark colours are lifted towards grey
so they read (`ui::iconTint`). An unusable bar button fades rather than darkens. A slot without an
icon falls back to the colour swatch and initials. Status icons still use initials.

**Model pictures (Stage 7).** A part or piece of gear whose parts have models shows a picture of
them in their materials instead of the glyph: the client draws it on the CPU (`bq/model/ModelIcon`)
the first time a slot needs it and stores it as a UI image (`Node::image` on a slot,
`Ui::setImagePixels`). A slot whose picture is missing (no model, or a theme reload forgot it)
draws its glyph as before.

**Picking icons.** Browse `icons.json`, or `Cooker --icon-sheet FILE [--icon-range e900-e97f]
[--icon-scale 2]` to render the font's glyphs with their code points.

## Binding a screen from C++

```cpp
void ClientApp::bindInventoryUi()          // after every (re)load
{
    ui::Node* root = m_ui.screen("inventory");
    root->find("inv.close")->onClick = [this] { m_game.showInventory = false; };
    ...                                    // build slots, set onDrop / onRightClick / onDoubleClick
}
void ClientApp::updateInventoryUi()        // every frame
{
    m_ui.show("inventory", m_game.showInventory);
    root->find("inv.gold")->text = std::to_string(gold);
}
```

**Events** on a node:
- `onClick`, `onRightClick`, `onDoubleClick`;
- `onSubmit` / `onChange` (inputs);
- `onDrop(from)` (slots);
- `tooltipLines()` (rich tooltips built on hover).

**Drag and drop.** Pressing a slot and moving 5 px starts a drag; the slot follows the cursor. A
slot's `id` says what it carries:
- `bag.12`, `equip.103`, `bar.3`, `act.interact`, `abil.cleave`;
- the target's `onDrop` reads it.

**Menus.** `openMenu(title, {{"Equip", fn}, {"Split stack", fn}})` shows a small menu at the cursor.
An item without a function is shown disabled. Any click elsewhere closes the menu.

**Helpers** for nodes made in code are in `client/ui/UiHelpers.h`: `label`, `wrapped`, `button`,
`row`, `column`, `bar`, `changed`.

## Input

- **Order.** The game UI gets SDL events before the game (and after ImGui, which still sees
  everything). What it uses stops there:
  - clicks on its windows;
  - wheel over lists;
  - keys while an input has focus.
- **Mouse look.** While the mouse is looking (a button held in the world), the UI is skipped.
- **Text input.**
  - Enter opens chat with the box focused (`/` too, with a slash).
  - J opens the quest log; Escape closes a quest dialog.
  - Idle chat collapses to its input row: after 20 s with no new line, no typing and no cursor
    over the window, the line list slides shut (a quarter second). Any of those opens it again
    (`kChatIdleSeconds` in `ui/SocialScreens.cpp`).
  - Escape lets go of the keyboard.
  - Ctrl+A / C / X / V select, copy, cut and paste.
  - SDL text input is on only while a game-UI input has focus.
- **Key ownership.** `gameKeysEnabled()` and the camera checks ask both ImGui and the game UI
  (`uiWantsMouse`, `uiWantsText`).

## The game menu

**Esc** with nothing left to close opens the game menu (Stage 17 milestone 3; `src/client/ui/MenuUi.cpp`,
`gamemenu.json`, `help.json`). The world goes on behind it.

| Button | |
|---|---|
| Resume | closes it (Esc too) |
| Settings | the [Settings window](SETTINGS.md); closing that comes back here |
| Help | the player's own [keys](SETTINGS.md#keys), in a list; closing it comes back here |
| Characters | leaves the world for Select Character, as `/logout` does (online, when the game started with the sign-in screens) |
| Quit | closes the game |

In a fight it warns that the character stays for 10 seconds
([COMBAT.md](COMBAT.md#leaving-during-a-fight)). On the start screens, which have their own Quit, Esc
opens Settings. `--open-menu [help]` opens it at the start (screenshots).

## Scale and windows

- **Scale.** The UI scale follows the window height (1080 p = 1.0, in quarter steps, 1.0–2.0).
  The player can choose one (75–200%, [SETTINGS.md](SETTINGS.md)), and `--ui-scale 1.5` overrides both.
- **Saved layout.** Where the player dragged each window is saved to `cache/client/ui_layout.json`
  at exit.
- **On screen.** A window is kept wholly on screen, wherever it was dragged or saved; one bigger
  than the screen keeps its top-left corner on screen. Windows with a lot in them scroll instead
  of growing past the screen: the Character window (P) shows the class and abilities in one
  column and the appearance in another, and each scrolls past the screen height less 280 px (the
  window's top margin and room for the action bar). Above the appearance list, outside its
  scrolling, a live preview shows the player's head as each change is made
  ([MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md)).

## Hover highlight

What's under the cursor (third person) or the crosshair (first person) is marked, and only when there's
something to do with it. At most one thing is marked:

| Under the cursor | Marker |
|---|---|
| A live creature | The creature glows gold, gently pulsing. It wins over blocks unless a solid block is in the way, so flowers and grass in front of it don't steal it. |
| A loot block (`loot` in `blocks/*.json`, e.g. a chest) | The block itself glows gold, with "E: open …" under the cursor. |
| A harvestable block (`gather`) | The white wire cube round its cell, with "Hold E: gather …". |
| Any other block | Nothing. |

The yellow hover ring under a creature and the current target's ring and marker are unchanged
(BUILD.md, Combat). Arming a placeable still shows its green ghost cube.

**How it works:**
- `ClientApp::updateHover()` (ClientGameplay.cpp) picks the marker each frame from the block target
  (`targetRay`, 5.5 m reach) and the soft target (`updateSoftTarget`). It walks the aim ray through
  non-solid cells to check that no solid block hides the creature. The results are
  `m_game.hoverMob`, `hoverLoot` and `hoverHarvest`.
- The glow is drawn by the shaders, with one colour per frame, `FrameView::highlightColor` (linear
  RGB, pulse included):
  - an even glow plus a brighter rim, added before fog;
  - the voxel shader lights every face of the cell at `FrameView::highlightCell` (a face belongs to
    the cell just behind it);
  - model parts flagged with `model::kTexFlagHighlight` light up (`buildAvatars` flags the hovered
    creature's parts);
  - so do avatar boxes with a colour alpha over 1.5.
- The wire cube is ImGui lines in `drawGameplayHud`.

## Quests

The quest dialog (`screens/quest.json`), the quest log (J, `screens/quests.json`) and the
tracker (`screens/quest_tracker.json`) are bound in `client/ui/QuestUi.cpp`. The ! and ? marks
over NPCs are world marks ([below](#world-marks)), added in `drawNameTags`. What each shows is in
[QUESTS.md](QUESTS.md#in-the-game).

## World marks

Marks that point at something in the world keep a fixed size on screen but are hidden by whatever
stands in front of them, like any object: a wall, a hill or a block in front of an NPC hides its
quest mark. They are:

| Mark | Drawn in | Depth taken from |
|---|---|---|
| ! and ? over NPCs | `drawNameTags` (ClientNet.cpp) | the point over the head, pulled 0.5 m towards the camera |
| current target: ground ring and the arrow over its head | `drawCombatHud` (ClientCombat.cpp) | each ring point / the head point (0.5 m) |
| thin yellow ring under what's hovered | `drawCombatHud` | each ring point, pulled 0.3 m |
| telegraph rings (wind-ups, ground AoEs) | `drawCombatHud` | each ring point, pulled 0.3 m |
| the duel ring | `drawSocialHud` (ClientSocial.cpp) | each segment's ends, pulled 0.3 m |
| debug labels over stations and lights (F3, View) | `drawGameplayHud` (ClientGameplay.cpp) | the point over the block, pulled 0.5 m |

**How it works:**
- `WorldMarks` (`clientcore/gpu/WorldMarks.h`) holds an `ImDrawList` of its own (ImGui's font,
  anti-aliased lines) and a depth for every vertex. `ClientApp::m_marks` is reset after
  `ImGui::NewFrame()`; code draws into `m_marks.list()` with screen positions from
  `WorldMarks::project`, then calls `fill(depth)` (the whole shape at one depth, e.g. a glyph) or
  `fillNearest(points, n)` (each vertex takes the depth of the nearest projected point, e.g. a
  ring polyline on uneven ground).
- The depth is the reversed-Z depth of the world point the mark belongs to, **pulled a little
  towards the camera** first (`project`'s `pull`, at most half the way). A ring just above the
  ground and a mark just under an awning win the depth test against that surface instead of
  flickering or vanishing; anything really in front still hides them.
- `FrameView::marks` hands the list to the renderer. When there are marks the world pass keeps its
  depth buffer, and after the colour grade one pass (`mark.vert.hlsl` with `ui.frag.hlsl`, the UI
  blend) draws them into the window: depth test `GREATER_OR_EQUAL` against the world, no depth
  write, straight alpha. Marks are never graded, and overlapping marks blend in the order drawn.
- Name tags and the hover wire cube stay plain ImGui overlay: always on top.

## The minimap

A north-up map of the ground around the player, top right (`screens/minimap.json`,
`client/ui/MinimapUi.cpp`, `bq/ui/Minimap`).

- **Showing it.** Shift+M shows or hides it (M opens the
  [world map](WORLD_MAP_AND_TRAVEL.md#the-world-map), as does a click on the minimap); - / + zoom
  between 1, 2 and 4 blocks a pixel. Both are saved in `ui_layout.json`. The title is the biome (or the dungeon's name), with the coordinates
  under the map.
- **The picture.** 160 x 160 pixels, painted from the columns the client has loaded:
  - Each 32 x 32 column becomes a tile, one pixel per block: the top block's colour, shaded by the
    slope towards the north-west. Blocks on a tile's west and north edges compare with the
    neighbouring column, so there are no seams, and a tile is repainted when one of those two
    neighbours arrives or changes.
  - **Water** (lakes, streams, spills) over a block tints it blue, the same blue as the world
    preview: the bed shows through in the shallows, and deeper water is darker blue
    (`ui::mixColor`). Water surfaces aren't slope-shaded.
  - A block's colour is the average of its top texture (its debug colour if it has none),
    recomputed when the textures hot-reload.
  - A column is repainted only when it (or its west / north neighbour) changes. Columns are
    immutable, so a new pointer means new contents. At most 12 tiles are painted a frame, nearest first.
  - The tiles are composed around the player at most 15 times a second, and only when something
    changed. The image lives in the UI atlas (`Ui::setImagePixels`), so only its rows are uploaded.
  - **In a dungeon** the roof is cut away a few blocks above the player's feet, so the map shows
    the floor they're on.
- **Markers.** Drawn by the image node's `onDraw` hook, on top of the picture:
  - the player: a gold arrow pointing where the character faces;
  - party members: green, kept on the map's edge when they're further away;
  - other players: blue; creatures: red; a rare creature: a gold crown (Stage 15, while it's in
    view; [COMBAT.md](COMBAT.md#rare-creatures)); the current target: a yellow ring;
  - points of interest (overworld): dungeon entrances get the portal icon, villages and outposts
    a gold square, everything else a tan one.
- **Art.** Nothing to replace: the frame uses the `hud` style, and the colours come from the block
  textures.

## Offline screenshots

`Client.exe --ui-screenshot [DIR]` (default `cache/debug/ui`):
- draws every screen with sample data, with no window or GPU (the minimap shows the generated
  ground around the origin, or around block X, Z with `--map-at X,Z`);
- uses the same layout and draw list, rasterized in software (`ui::rasterize`);
- draws the startup screens too: `login.png`, `update_notice.png` ([UPDATES.md](UPDATES.md)), `server_select.png`, `character_select.png` and
  `character_create.png` (Stage 16: the class list, the look editor and the character drawn);
- writes `hud.png` (Auto Attack and three skills on the bar, the crafting menu open), `inventory.png`, `crafting.png`, `crafting_parts.png`,
  `crafting_addins.png` (the refine list scrolled to the healing potion), `character.png`,
  `skills.png` (the character window's Skills tab), `reputation.png` (its Reputation tab), `guilds.png` (its World Guilds tab), `actions.png`, `social.png`, `bank.png`, `quest.png`, `priest.png` (a priest's dialog: Bind here and a Heal still counting down), `dialogue.png` (an innkeeper's dialogue with three numbered answers), `quest_reward.png` (handing in a quest with a reward to choose, the second picked), `bounty_board.png` (a bounty board's four contracts this rotation, one picked), `artificer.png` (an Artificer's commission window: a weapon with Might and Swift picked), `social_who.png` and `social_friends.png` (Stage 12: the Social window's Who and Friends tabs), `mail_inbox.png` (Stage 12: the mail window, an unread letter with gold and two items open) and `mail_send.png` (writing a letter with gold and two attachments), `company_charter.png` (a registrar's charter form, filled in), `company_invite.png` (an invite into a company) `company.png` (the company window: an Officer's view, offline members shown, the purse and hall) `company_hall.png` (a Hall Clerk's ledger: a hall to let, the leader's purse able to pay) and `vault.png` (the company vault beside the bag: a Member's view with what's left today and the log), `quests.png` (a timed chapter of a chain, the chains under way and two leads from rumors), `worldmap.png` and `travel.png` (explored ground around
  the origin and the nearest town, a bind point, two pins and the crypts a quest wants).

It's useful for checking a theme or screen change without running the game.

`--ui-dump DIR` (with `--ui-screenshot`) also writes each screen as it was drawn, sample data
included, as screen JSON (`Ui::dumpScreen`): the Editor's UI tab fills its preview from these.

## Tests

`test_ui.cpp`:
- **Text:** UTF-8; the edit model (limits, words, selection, never half a character, control
  characters); font metrics, wrapping and glyph baking.
- **Layout:** anchors, stacks, fill, padding, min / max, scrolling and its clamp, clipped
  children.
- **Input:**
  - clicks, disabled buttons, press-and-leave;
  - focus, typing, paste and submit;
  - drag and drop;
  - window dragging;
  - nodes removed under the cursor.
- **Data:**
  - every shipped screen and the theme load, every icon is in the font;
  - bad screens and themes are refused with the reason.
- **Drawing:** 9-slice output, software rasterizing, the scale re-bakes fonts and keeps logical
  sizes.
