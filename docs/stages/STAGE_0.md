# Stage 0: Architecture & Tech Stack Setup

**Status:** complete on Windows. The Linux build is written but not yet verified (no Linux machine
available). Date: 2026-11-30.

## Scope delivered

- 3-folder workspace: `code/` (git), `assets/` (git + LFS, `.gitattributes`), `cache/` (untracked)
- Premake 5.0.0 workspace: `Shared`, `Server`, `Client`, `Tests` + vendored `enet`, `lua`, `imgui`.
  Debug/Dev/Release, C++20, warnings as errors in our code
- Vendored deps: SDL3 3.4.20, ENet 1.3.18, Lua 5.4.9, sol2, glm 1.0.3, EnTT 3.16.0, ImGui 1.93.1-docking,
  doctest 2.5.3, nlohmann/json 3.12.0
- Asset Loader / VFS: mounts, path-escape protection, CLI/env/config/default resolution, loose vs
  packed modes, `.bqpak` v1 format, embedded fallbacks, file watcher
- Schemas: 32-bit voxel bitfield, chunk `BQCH` (raw + RLE), stamp metadata JSON + `BQST` body, EnTT
  components, game/block/item JSON definitions with validation, content hash
- Networking: ENet session layer, handshake with version, content, and capacity checks, reasoned disconnects
- Server: 20 Hz fixed tick, graceful Ctrl+C shutdown, sandboxed Lua smoke script loaded via VFS
- Client: SDL3 window + SDL_GPU (D3D12, with Vulkan available), animated clear, debug triangle from compiled
  HLSL, ImGui overlay (paths, mounts, content, connection, RTT, FPS), clean disconnect on close
- Shader pipeline: HLSL → DXC → `cache/shaders/{dxil,spirv}`, plus embedded fallback blobs
- Scripts: setup, generate, build, compile_shaders, run_server, run_client, run_multi_client,
  run_tests, clean_cache, build.sh (Linux)

## Definition of Done: evidence

| DoD item | Result |
|---|---|
| Premake generates clean project files | `scripts/generate.ps1` → `cache/build/BlockQuest.sln`, no warnings |
| All four targets compile cleanly | Debug, Dev, and Release all build with 0 warnings in our code (`/W4 /WX`) |
| `Tests` passes | 23 test cases, 2082 assertions pass (Debug and Release) |
| Client opens SDL3 + SDL_GPU window clearing the swapchain | D3D12 device, animated clear + debug triangle + overlay at 60 FPS (vsync). Vulkan also checked with `--gpu-driver vulkan` |
| Client resolves `assets/` and `cache/` via the Asset Loader | Overlay and log show both roots (`default` rule), shaders loaded from `cache:/`, and an empty `--cache` falls back to `embedded:/` |
| Connects to local Server with clean handshake/disconnect | Server log: `handshake ok: client 1 'bob'` … `client 1 'bob' disconnected: ClientQuit`. `run_multi_client.ps1 -Count 3`: 3 handshakes, 3 clean disconnects |

Rejections were also checked by the loopback tests: version mismatch, content mismatch, server full,
and server shutdown.

## Known gaps / carried forward

- **Linux:** `scripts/build.sh` and the `gmake` config exist, and `Shared`/`Server` avoid Win32
  outside `#ifdef`, but nothing has been compiled on Linux yet. Add a CI job (GitHub Actions,
  ubuntu-latest) once the repo has a remote.
- **SDL_shadercross** is replaced by DXC for now (ADR-0003). No MSL output.
- **Release asset packs:** there's no cooker yet, so Release falls back to loose `assets/` with a warning (Stage 6).
- **Equipment slots** and **specialization trees** are still TBD in the spec. The item schema uses a draft slot list.
