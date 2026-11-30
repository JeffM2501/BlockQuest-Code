# ADR-0001: Vendor third-party source in `code/external`

**Status:** accepted (Stage 0, 2026-11-30)

**Context.** Dependencies must build through Premake on Windows and Linux with no package
manager. Options: git submodules, vendored source, or a fetch script.

**Decision.** Vendor pinned, trimmed copies (headers + sources we compile, plus licenses) and commit them.

**Consequences.**
- A clone builds with no network access and no submodule steps, and every dependency change shows up in review.
- The repo is larger (about 35 MB, mostly SDL3 binaries). Upgrades are a manual folder swap
  (see DEPENDENCIES.md).
- Large tools (DXC) are *not* vendored. `setup.ps1` downloads them into `cache/tools`.
