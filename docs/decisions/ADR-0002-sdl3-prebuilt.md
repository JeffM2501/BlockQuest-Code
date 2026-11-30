# ADR-0002: Use the official prebuilt SDL3 VC package

**Status:** accepted (Stage 0, 2026-11-30)

**Context.** SDL3 is a large CMake project with many platform backends. Rebuilding it under
Premake means maintaining its source lists and config by hand. Only the Windows `Client` (and
later `Tools`) use SDL; `Server`/`Shared` must not.

**Decision.** Vendor `SDL3-devel-3.4.20-VC.zip` (headers, `SDL3.lib`, `SDL3.dll`). The Client
links the import lib, and a post-build step copies `SDL3.dll` next to the exe.

**Consequences.** Fast builds and an official binary. If we need SDL patches or other platforms
(Linux/macOS client), we'll revisit with a source build or a per-platform prebuilt package.
