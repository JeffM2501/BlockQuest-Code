# Settings

The player's options (Stage 17 milestone 2): sound, picture, mouse, interface and accessibility.
One table in the code describes them all, and drives three things: the file they are saved in, the
Settings window, and the command-line flags.

| Where | What |
|---|---|
| `src/shared/bq/game/Settings.h/.cpp` | the table, the values, `settings.json` (no SDL or GPU: `test_settings.cpp` tests it) |
| `src/client/ClientSettings.cpp` | reads the file and the flags at the start, applies each option when it changes, saves |
| `src/client/ui/SettingsUi.cpp`, `assets/ui/screens/settings.json` | the window |

## The window

It opens:
- from the [game menu](GAME_UI.md#the-game-menu) (Esc), or with Esc on the start screens;
- with `/settings` in the chat;
- with the **Settings** button of the Login, Select Server and Select Character screens.

Esc or Close closes it (back to the game menu, if it was opened there). Every change is in force at once: there is no Apply button, and nothing asks
for a restart. **Reset This Tab** puts one tab back to the defaults.

## The options

| Tab | Option | Values (default first) |
|---|---|---|
| Sound | Master volume, Music, Effects | 0–100% (100%, 70%, 100%). Effects is everything but the music |
| | Quiet in the background | off, on: no sound while another program is in front |
| Display | Window | window, borderless, full screen |
| | Vertical sync | on, off (F2 switches it too, where the [developer keys](BUILD.md#developer-keys) work) |
| | Frame limit | none, 30, 60, 90, 120, 144, 165, 240 |
| | View distance | 384 m, down to 128 m ([below](#view-distance)) |
| | Field of view | 70°, 50–100° |
| | Particles | high, medium, low, off ([VFX.md](VFX.md#budget-and-quality)) |
| | Brightness | 100%, 70–160%: multiplies the colour grade's gamma ([RENDERING_GRADE.md](RENDERING_GRADE.md)) |
| Controls | Mouse sensitivity | 1.0×, 0.2–3× |
| | Invert up and down | off, on |
| | Camera | third person, first person (V and the mouse wheel switch it too, and it is remembered) |
| | Camera distance | 6 m, 1.5–15 m (the mouse wheel changes it too) |
| Interface | Interface size | automatic (from the window's height), 75–200% |
| | Chat text | small, medium, large |
| | Stats strip | on in Dev builds, off in shipping builds (F1 switches it too) |
| | Damage numbers | on, off |
| | Auto loot | off, on (the loot window's checkbox is the same option) |
| Accessibility | Enemy and ally colours | red and green, orange and blue: name plates, health bars, target rings, attack warnings, map dots, combat numbers |
| | Less flashing | off, on: no red flash on hits; lamps, marks and bars hold still |
| | Press once to block, Press once to sprint | off, on. A sprint pressed on ends when you stand still; typing ends both |

There is no option for camera shake: the game has none.

## View distance

The client draws the land within the view distance, and the server sends it. The client asks for its
distance when it joins (`ClientHello.streamRadius`), and says a new one with the `ViewDistance`
action (protocol 36) once the slider has rested for a second. The server clamps it to
`network.stream_radius_max`, unloads what is now too far (past the distance + 2 columns), and sends
what is missing, nearest first. A column is 32 m.

## The file

`cache/client/settings.json`; `--settings FILE` uses another. It is written a second after the last
change, and at exit; first to a temporary file, so a crash never leaves half of one.

```json
{
  "sound": { "master": 1.0, "music": 0.7, "effects": 1.0, "mute_in_background": false },
  "display": { "window": "borderless", "vsync": true, "frame_limit": "none", ... }
}
```

- An option that is missing has its default.
- An unknown option, or one with the wrong kind of value, is named in the log and skipped.
- A number out of its range is brought to the nearest end.
- A file that isn't JSON gives the defaults. It is kept beside as `settings.json.bad`.

The interface size and Auto loot used to be in `ui_layout.json`. They are taken from there the first
time, when there is no `settings.json`.

## Flags

A flag wins over the saved option for that run, and is never saved. Changing the option in the window
ends the flag's hold on it.

| Flag | Option |
|---|---|
| `--volume V`, `--music-volume V`, `--sfx-volume V` | the volumes, 0–1 (`--ui-volume` and `--ambient-volume` turn their own part of Effects down further) |
| `--view-radius N` | View distance, in columns; 3–24, further than the window goes |
| `--no-vsync` / `--uncapped` | Vertical sync off and no frame limit |
| `--particles off\|low\|medium\|high` | Particles |
| `--ui-scale S` | Interface size, 0.5–3 |
| `--first-person` / `--third-person` | Camera |
| `--hide-overlay` | Stats strip off |
| `--width W`, `--height H`, `--hidden` | Window: a plain window |

Benchmarks (`--bench`, `--bench-observe`) and `--ui-screenshot` neither read nor write the file, so
they come out the same on every machine; nor do they, or runs with `--settings`, write
`ui_layout.json`. `--open-settings [TAB]` opens the window at the start.

## Adding an option

1. Add it to `Opt` (Settings.h) and, in the same place, to `kTable` (Settings.cpp).
2. If something must happen when it changes, add it to `ClientApp::applyOption`; else read it with
   `m_settings.get`, `on`, `index` or `choiceValue` where it is used.
3. Add it to the table above. The file, the window and the tests pick it up on their own.
