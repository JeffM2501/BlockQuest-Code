# ADR-0026: One Editor app, sharing the client's renderer through ClientCore

**Status:** accepted (Stage 7, 2026-12-03)

**Context.**
- Stage 7 asks for a Stamp Builder, a Primitive Model Builder and an Animation Editor that preview
  assets exactly as the game draws them.
- The renderer, the ImGui SDL_GPU glue and the embedded fallback shaders lived inside the Client
  project, so no other app could use them.
- The project owner chose one app with three tabs over three separate tools.

**Decision.**
- **`ClientCore`** (static lib, Windows) holds the client code both apps need: the SDL_GPU
  `Renderer` (split by pass into `Renderer`, `RendererWorld`, `RendererEntities` and `RendererUi`),
  `EmbeddedAssets`, `ImGuiGlue` and `ViewCamera`. The split was a move with no change in behaviour.
- **`Editor`** (`src/tools/editor/`) links ClientCore and Shared. Each tool is an `EditorTool` tab
  over one document; the app owns the window, docking, files, camera, gizmo and undo shortcuts.
- **Documents live in Shared** (`bq/edit`) with no SDL or GPU code, so the unit tests cover every
  edit and the `--selftest` mode drives the tools headless.
- The Editor reads and writes the loose `assets/` folder directly.

**Consequences.**
- One build target, one set of camera and file conventions, one place for shared panels (such as
  a model preview in the stamp or animation tabs).
- Previews use the real renderer and the real loaders, so "it looks right in the Editor" means it
  looks right in game.
- The Client links one more library; a renderer change now rebuilds both apps.
- Tool code can't reach game-only client code (networking, the game UI), which keeps the Editor
  from depending on a running server.
