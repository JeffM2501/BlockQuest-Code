# ADR-0003: Compile HLSL with DXC until SDL_shadercross ships a release

**Status:** accepted (Stage 0, 2026-11-30)

**Context.** The spec names SDL_shadercross. It has no tagged release. Its binaries exist only as
GitHub Actions artifacts, which need an authenticated download, and building it from source needs
CMake + DXC + SPIRV-Cross.

**Decision.** `compile_shaders.ps1` uses Microsoft's official DXC release (fetched to
`cache/tools/dxc`) to emit DXIL and SPIR-V. The script already supports `-Compiler shadercross`.

**Consequences.** D3D12 and Vulkan are covered. Metal (MSL) waits for shadercross, which is fine
because there's no macOS target yet. HLSL sources follow SDL_GPU binding rules, so switching
compilers needs no shader changes.
