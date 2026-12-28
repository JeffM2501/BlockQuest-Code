# Asset Loader / Virtual Filesystem

Code: `src/shared/bq/vfs/`. Used identically by Server, Client, Tests, and (later) Tools.

## Virtual paths

```
assets:/data/game.json        authored content (assets/ or a .bqpak)
cache:/shaders/dxil/x.vert.dxil   generated content (cache/)
embedded:/shaders/...         compiled into the binary (fallbacks)
```

Paths are normalized: forward slashes, no `.` segments. `..`, absolute paths, drive letters, and NUL
bytes are **rejected**, so a path (from Lua, data files, or the network) can never escape its mount.
Mount names are lowercase.

```cpp
vfs::AssetSystem assets;
vfs::initAssetSystem(assets, cli, embeddedSource);        // resolve + mount everything
auto text = assets.vfs.readText("assets:/data/game.json");
auto files = assets.vfs.list("assets:/data/blocks");     // sorted, de-duplicated
```

## Root resolution (`PathConfig`)

For each of `assets/` and `cache/`, the first match wins:

1. CLI: `--assets DIR`, `--cache DIR` (relative to the working directory)
2. Environment: `BQ_ASSETS_DIR`, `BQ_CACHE_DIR`
3. `bq.config.json` next to the executable: `{ "assets": "../../assets", "cache": "..." }`
   (relative to the config file; `{user}` at the start is the player's own folder)
4. Default: walk up from the **executable's directory**, then from the working directory, to the
   first folder containing both `code/` and `assets/`. Use its `assets/` and `cache/`.

**A package** ([PACKAGING.md](PACKAGING.md)) has `"packs"` in its `bq.config.json`: the folder with the
`.bqpak`. Then `assets/` isn't needed, rule 4 isn't used, and `cache/` gets no layout.

So it works from Visual Studio, from scripts, from `cache/build/bin/...`, or from a deployment folder
that has a `bq.config.json`. A missing `assets/` is a hard error. `cache/` is created on demand
(`build/ shaders/ packs/ logs/ tools/`). The overlay and the logs show each root and which rule chose it.

## Mount stacks & Dev vs Release

Each mount is a priority-ordered stack of `IFileSource`s. The highest priority that has the file wins.

| Source | Used for |
|---|---|
| `LooseFileSource` | Debug/Dev: `assets/` read directly, supports `lastWriteTime` for hot reload |
| `PackFileSource` | Release: `cache/packs/*.bqpak` mounted at priority 100 |
| `MemoryFileSource` | `embedded:/` fallbacks and tests |

- **Debug/Dev** (`AssetMode::Loose`): `assets:/` comes from the loose `assets/` folder.
- **Release** (`AssetMode::Packed`): `assets:/` comes from every `.bqpak` in `cache/packs`. With no
  pack, Release refuses to start unless given `--loose-assets`.

## Game UI files (Stage 6B)

`assets/ui/theme.json`, `assets/ui/screens/*.json` and `assets/ui/images/*.png`, plus the fonts in
`assets/fonts/` (GAME_UI.md). They load through the VFS like everything else. In Dev they
hot-reload; Release reads them from the pack. They're not part of the content hash, so a UI change
never stops a client connecting.

## The cooker (Stage 6A)

`Cooker` (`src/tools/cooker`, `bq/game/AssetCooker`) packs `assets/` into `cache/packs/game.bqpak`.
`scripts\build.ps1 -Config Release` runs it after every Release build; `scripts\cook.ps1` runs it
alone (re-run it after editing assets if you use Release binaries).

1. It loads the full game content from the loose folder: any bad data fails the cook.
2. It packs every file except hidden files, `*.md`, `*.tmp` and `*.bak`.
3. It pre-cooks every text-layer stamp body to `cooked/stamps/<id>.bqstamp`: `"BQCS"`, the
   FNV-1a of the stamp JSON, then the `.bqstamp` body. `loadStamp` uses it when the hash matches
   the JSON next to it and cooks the layers otherwise.
4. It loads the content again from the finished pack and requires the same content hash. Dev
   (loose) and Release (packed) builds of the same assets always agree.

`FileWatcher` polls watched virtual paths and reports changes. Stage 3 hooks it to Lua and data
hot reload. A scan lists every watched directory and reads every file's timestamp, which on Windows
takes tens of milliseconds for the client's folders, so game loops call `startBackground()`: a
worker thread scans every half second and `poll()` only collects what it found. The client's
texture, model, UI and UI-script watchers and the server's script watcher run that way (before,
the scans caused a ~60 ms hitch twice a second in Dev). Tests and tools poll synchronously.

## `.bqpak` format (v1)

Little-endian; built by `vfs::buildPack()` (the cooker calls it).

```
char[4]  magic "BQPK"
u16      version = 1
u16      flags   = 0 (reserved: compression, encryption)
u32      entryCount
entry[entryCount]:
    u16 pathLength, u8 path[pathLength]   normalized relative path ("data/game.json")
    u64 offset                            from start of the data blob
    u64 size
u8[]     data blob
```

The loader validates magic, version, normalized paths, and that every entry fits in the blob.

## Content layout (`assets/`)

| Folder | Contents | Tracking |
|---|---|---|
| `data/` | `game.json`, `blocks/*.json`, `items/*.json` (+ recipes, classes, loot later) | Git (text) |
| `scripts/` | Lua gameplay scripts | Git (text) |
| `stamps/<id>/` | `<id>.stamp.json` + `<id>.bqstamp` | json: Git, body: LFS |
| `textures/` | art (`textures/models/*.png`: model face textures, Stage 7) | LFS |
| `audio/` | `events/*.json` and `zones/*.json` (Git), `sfx/*.wav` and `music/*.wav` (LFS); music is streamed with `Vfs::openRead` ([AUDIO.md](AUDIO.md)) | Git + LFS |
| `models/` | `<id>.bqmodel` primitive models; `models/parts/<part>.bqmodel` gear parts (Stage 7) | LFS |
| `animations/<model>/` | `<clip>.bqanim` keyframe clips (Stage 7) | LFS |
| `shaders/` | game shaders (engine debug shaders live in `code/shaders`) | Git |

Models and clips are runtime binaries made in the Editor ([MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md),
ADR-0027): the Cooker packs them unchanged after reading every one with the runtime readers (a
file that doesn't read fails the cook). They are client presentation, outside the content hash;
the data that names them (`model` in creatures, parts and `game.json`) is hashed and checked when
content loads.

`.gitattributes` forces LF line endings on JSON/Lua. This matters because the **content hash**
covers the raw bytes of `assets:/data/**`, and a CRLF checkout would otherwise make a Windows client
and a Linux server disagree.
