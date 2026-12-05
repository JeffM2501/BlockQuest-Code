# Stage 7 play test: the authoring tools and animated avatars

**Goal:** each Editor tool makes an asset by hand that the game then uses with no conversion, undo
works everywhere, and avatars animate correctly in play. About 45 minutes.

**Setup:**
- Dev build. Editor: `..\cache\build\bin\Dev-x64\Editor\Editor.exe` (controls in
  [TOOLS_EDITOR.md](../TOOLS_EDITOR.md)).
- Game: `play_test.bat` (use `play_test.bat gear` for section E), and a second client for E7.
- Keep a Dev client running while editing models and clips: it hot-reloads them.

Record each step as Pass / Fail / Notes.

## A. The Editor shell

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Start the Editor | Files on the left, tool panels docked, the 3D view in the middle; Stamp, Model and Animation tabs in the menu bar | |
| A2 | Right drag, middle drag, wheel; hold right + WASD; F | Orbit, pan, zoom, fly; F frames the document | |
| A3 | Drag a panel somewhere else; quit and restart; View > Reset layout | Your layout comes back; Reset restores the default | |
| A4 | Change something, then File > New (or quit) | Save / Discard / Cancel is offered; Cancel keeps your work | |
| A5 | File > Recent files | The files you opened, newest first | |

## B. Stamp Builder

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | New stamp; place a 5×5 floor (Place, box brush), walls (hollow box), a ramp roof (R turns it), a torch | Each shows at once with the game's textures and light; disallowed shapes are greyed | |
| B2 | Add a `loot` marker and an anchor; set the type and biomes in the Stamp panel | Problems panel empties when the stamp is valid; a click on a problem looks at its voxel | |
| B3 | Select a region; copy, turn, paste; mirror it | Ramps, corners and markers turn with it | |
| B4 | PgDn a few layers; Solo | Everything above is cut away; the layer grid shows carved air in orange | |
| B5 | Terrain preview: pick a biome, Show on terrain, try all four turns | Foundation skirt, leveling and ramps as in game; editing is off until Back to editing | |
| B6 | Save; **Test in game** | A client opens offline next to your stamp (every POI is it) | |
| B7 | Open a crypt room (`stamps/dungeon/crypt_*`); move a wall; save; Test in game | The dungeon walks with your change (layouts are random; it may take a second try) | |
| B8 | Make a stamp bigger than 32×32×32; save | A `.bqstamp` body appears next to the JSON; it reopens and tests in game | |

## C. Model Builder

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Open `models/parts/blade` (or any gear part); add a box; move, turn and scale it with W / E / R | The gizmo works; one undo step per drag | |
| C2 | Drag the new node onto another in the Outliner; Mirror X; Ctrl+D; Delete | Re-parenting, mirroring (`_l` / `_r`), duplicate and delete all undo | |
| C3 | Set a face texture; paint on it in the pixel painter; Save PNG | The view updates while painting; the PNG is written | |
| C4 | Add a socket to `humanoid`'s hand and preview a sword on it | The sword sits in the hand | |
| C5 | Save the blade with a Dev client running, holding that weapon (`play_test.bat gear`) | The weapon in game changes within a second, on you and others; its inventory picture updates | |
| C6 | Change `material`-slot faces on a part and craft that part in two metals | One model, two colours | |

## D. Animation Editor

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Open `animations/humanoid/attack` | It plays on the humanoid; Space pauses; Left / Right step frames | |
| D2 | Select the right upper arm; turn it with the gizmo at a new time; press K on another node | Keys appear in the dope sheet at the playhead | |
| D3 | Box-select keys, drag them; right click one and change its easing; open the curve view | They move; the diamond colour shows the easing; curves show x / y / z | |
| D4 | Move the `hit` event; add a `footstep` | The Events row updates | |
| D5 | Turn on onion skins; set a base clip `run` with the `upper_body` mask | Blue / orange ghost poses; the attack plays over the running legs | |
| D6 | Plays on: `skeleton` | It plays; the missing-nodes list is empty (or names what's missing) | |
| D7 | Save the attack with a Dev client running; swing at a dummy | Your swing (and other players') uses the edited clip | |

## E. Avatars in the game

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | Third person: stand, walk, sprint, jump | Idle, walk, run (sped up with speed), jump in the air | |
| E2 | Attack a dummy with a sword; shoot a bow; cast a spell with a cast time | Attack swings so the hit lands with the damage; shoot; cast plays through to the release | |
| E3 | Hold Q to block; Left Alt to dodge; get hit | Block pose; dodge; a hit flinch on the upper body | |
| E4 | Die (spawn a brute, F3 Dev commands) | Death plays and stays down until respawn | |
| E5 | First person (V); then scroll out and back against a wall | Nothing of the player is drawn in first person (`--first-person-arms` brings back the arms and held weapon); the body doesn't fill the view when the camera is pressed into the head | |
| E6 | Look at a brute, skeleton, bone mage and the Bone Warden up close | Each is its model, animates, flashes red when hit; the Warden slams | |
| E7 | Second client: watch the first one fight from 10 m and from 80 m | Smooth near; still animating (less often) far away | |
| E8 | Inventory: parts and gear | Pictures of the models in their materials; items without a model keep their glyph | |

## F. Debug tools and play-test fixes

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | F1; F3 | A small stats strip toggles; the Debug window opens with Dev commands (levels, spawn creatures), world, network, POIs, view options | |
| F2 | Walk with the third-person camera through flowers and grass | The camera doesn't push in; blades right at the lens fade | |
| F3 | Walk around for a minute (F3 frame graph open) | No regular hitch | |
| F4 | Run `play_test.bat` while an old server is still open | It names the process and stops before building | |

## G. Undo and redo everywhere

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | In each tab, make five different edits, Ctrl+Z five times, Ctrl+Y five times | Back to the start, then back to all five; the Edit menu names each step | |
| G2 | Undo back to the saved state | The `*` clears | |
