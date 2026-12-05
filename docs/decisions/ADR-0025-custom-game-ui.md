# ADR-0025: Our own retained game UI, laid out from data

**Status:** accepted (Stage 6B, 2026-12-02)

**Context.**
- The spec moves the player-facing screens off Dear ImGui to a custom SDL_GPU UI (or RmlUi) in
  Stage 6.
- The project owner chose a custom UI over RmlUi, with layout in data files and behaviour in C++,
  a stone-and-parchment look, and a kit for the game only (tools stay on ImGui).

**Decision.**
- **The core is in Shared** (`bq/ui`), with no SDL or GPU:
  - a retained tree of nodes (panels, windows, labels, buttons, slots, bars, lists, inputs, ...);
  - layout by anchors and row / column stacks;
  - input handling (focus, drag and drop, tooltips, window dragging);
  - text via stb_truetype (ImGui's bundled copy, so no new dependency);
  - one RGBA atlas for glyphs and images;
  - a draw list of axis-aligned quads with scissor rectangles.
- **The client** feeds it SDL events and draws the list with one SDL_GPU pipeline, uploading only
  the atlas rows that changed.
- **Data.** Screens and the theme are JSON in `assets/ui` (hot-reloaded in Dev; cooked into the
  Release pack). They're outside `data/` and `stamps/`, so UI changes don't change the content
  hash or block connections.
- **Behaviour.** C++ binds by node id. Bindings rebuild a list only when its contents change, and
  the UI drops pointers to removed nodes every layout.
- **Offline rendering.** A software rasterizer of the same draw list renders screens with no GPU
  (`--ui-screenshot`, tests, the icon contact sheet).
- **Fallback.** The ImGui screens stay behind `--imgui-ui` for one stage as a fallback. (Removed in
  Stage 7 milestone 9, after the 6B play test.)

**Consequences.**
- One look for every screen, scalable and restylable without a rebuild, and tested without a GPU.
- No HTML/CSS layer (RmlUi) to learn or ship. In exchange the kit has only the widgets the game
  needs: no combo boxes or trees. Choices are lists and slot pickers.
- World-space overlays (rings, target markers, name tags) still use ImGui's background draw list.
  Floating combat text moved to the UI's world layer.
