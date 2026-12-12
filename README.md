# BlockQuest — code

Voxel multiplayer RPG (C++20, SDL3 + SDL_GPU, ENet, Lua 5.4). Authoritative dedicated server,
predictive client, up to 128 players per world, and an Editor for stamps, models and animations.
**Stages 0-10 are done** (Stage 10: the world map, bind points, recall, caravans, gathering and
crafting skills, shared nodes, recipe scrolls and add-ins; its play test is still to run, as is
Stage 9's);
each stage's log is in [docs/stages](docs/stages).

## Workspace

This repo is one of three sibling folders:

```
BlockQuest-Workspace/
  code/     this repo — source, premake, scripts, docs
  assets/   separate Git LFS repo — data, Lua, stamps, textures, models, audio
  cache/    generated, untracked — build output, compiled shaders, packs, tools (safe to delete)
```

## Quick start (Windows, Visual Studio 2026 or 2022 with the C++ workload)

```powershell
scripts\setup.ps1          # checks prereqs, creates cache/, fetches DXC, compiles shaders
scripts\build.ps1          # generates cache/build/BlockQuest.sln and builds Debug
scripts\run_tests.ps1 -NoBuild
scripts\run_server.ps1     # terminal 1 (loopback only)
scripts\run_client.ps1     # terminal 2
scripts\run_multi_client.ps1 -Count 3 -Seconds 10
```

To just generate the solution and build from Visual Studio, double-click `generate_project.bat`
(or run `generate_project.bat vs2022`), then open `../cache/build/BlockQuest.slnx` (`.sln` for vs2022).

Linux (Server + Tests only): `scripts/build.sh debug --run-tests`.

## Documentation

To add content or extend the game, start with the two guides:
- [docs/ENGINEERING_GUIDE.md](docs/ENGINEERING_GUIDE.md): data, Lua and engine changes (blocks,
  creatures, items, recipes, abilities, dungeons, scripts).
- [docs/ART_GUIDE.md](docs/ART_GUIDE.md): textures, POI stamps, models and animations in the
  Editor.

Everything else (engine internals, decisions, stage logs) is indexed in
[docs/README.md](docs/README.md).
