# Build, run & test

## Prerequisites

| Need | Windows | Linux (Server + Tests) |
|---|---|---|
| Compiler | Visual Studio 2026 (v145) or 2022 (v143), "Desktop development with C++" | GCC 13+ or Clang 17+ (C++20 `<format>`) |
| Git + Git LFS | required (the assets repo uses LFS) | required |
| Premake 5.0.0 | committed: `tools/premake/windows/premake5.exe` | committed: `tools/premake/linux/premake5` |
| DXC | fetched by `scripts/setup.ps1` into `cache/tools/dxc` | n/a (shaders are built on Windows) |
| SDL3 3.4.20 | committed prebuilt VC package in `external/SDL3` | n/a (no client on Linux) |

## Scripts (`code/scripts`)

| Script | Does |
|---|---|
| `setup.ps1` | Checks prerequisites, recreates `cache/` layout, downloads DXC, compiles shaders |
| `generate.ps1 [-Action vs2026\|vs2022]` | Runs premake. Output: `cache/build/BlockQuest.sln(x)` |
| `build.ps1 [-Config Debug\|Dev\|Release] [-Target A,B] [-NoGenerate]` | Generate + MSBuild |
| `compile_shaders.ps1 [-Embed]` | HLSL → `cache/shaders/{dxil,spirv}`. `-Embed` refreshes `embedded/EmbeddedShaders.inc` |
| `run_tests.ps1 [-NoBuild] [doctest args]` | Builds + runs `Tests` |
| `run_server.ps1 [-Public]` | Starts the server, bound to 127.0.0.1 unless `-Public` |
| `run_client.ps1 [-Connect host:port] [-Name n]` | Starts a client |
| `run_multi_client.ps1 -Count N [-Seconds S]` | Loopback server + N clients. Logs to `cache/logs`, and checks every client handshook and quit cleanly |
| `clean_cache.ps1 [-KeepTools]` | Deletes `cache/` contents |
| `build.sh [debug\|dev\|release] [--run-tests]` | Linux: gmake build of Server + Tests |

The generated solution lives in `cache/build`. Open it in Visual Studio to debug. `Client` and
`Tests` use `code/` as their working directory, but path resolution doesn't depend on it.

## Command-line options

**Server:** `--port N` `--max-players N` `--tick-rate N` `--name S` `--bind 127.0.0.1`
`--run-seconds N` (auto-exit) `--assets DIR` `--cache DIR` `--log debug`

**Client:** `--connect host[:port]` `--name S` `--no-connect` `--gpu-driver direct3d12|vulkan`
`--gpu-debug` / `--no-gpu-debug` (debug layer is on by default in Debug) `--width/--height`
`--quit-after N` `--protocol-override N` (to test version rejection) `--assets DIR` `--cache DIR` `--log debug`

## Firewall note

A server bound to all interfaces triggers a Windows Firewall prompt the first time. The run scripts
bind to loopback, so local development never needs a firewall rule. Use `run_server.ps1 -Public`
(or no `--bind`) when other machines need to connect, and allow the prompt.

## From a clean cache

```powershell
scripts\clean_cache.ps1
scripts\setup.ps1
scripts\build.ps1 -Config Debug
scripts\run_tests.ps1 -NoBuild
```
