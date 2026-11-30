# ADR-0004: Premake 5.0.0 with the vs2026 action (VS 2022 still supported)

**Status:** accepted (Stage 0, 2026-11-30)

**Context.** The spec says VS 2022. The dev machine has VS 2026 (v18) only. Premake 5.0.0 supports
both `vs2026` and `vs2022`.

**Decision.** `scripts/generate.ps1` picks the action matching the newest VS found by vswhere.
You can pass `-Action vs2022` to force it. Nothing in the code depends on the toolset.

**Note.** Premake 5.0 removed the `flags` API. We use `multiprocessorcompile "On"` and
`fatalwarnings { "All" }`.
