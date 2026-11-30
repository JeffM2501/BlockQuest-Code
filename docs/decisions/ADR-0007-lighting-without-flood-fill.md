# ADR-0007: Voxel lighting without flood fill or shadow maps

**Status:** accepted (Stage 1, 2026-11-30)

**Context.** The spec asks for directional sunlight, baked per-vertex AO and simple dynamic point
lights, with fast meshing and no flood-fill light propagation stalls. Minecraft-style light
propagation needs neighbour chunks and re-propagation on every change, which makes meshing slow
and order-dependent. A sun shadow map looks better but costs a second geometry pass and cascade
tuning. You chose no shadow map for Stage 1.

**Decision.**
- **Sun:** `N·L` × sun colour, gated by a baked **sky-visibility** term.
- **Sky visibility:** per face, computed during meshing from the column-top heights of the 34 × 34
  neighbourhood. It drops by 2/15 per metre below the column top, which darkens caves, overhangs
  and interiors. It is a pure function of loaded voxels with no propagation.
- **Ambient:** a hemisphere (ground → sky colour by normal), scaled by sky visibility, with a small
  floor so caves aren't pitch black.
- **AO:** per-vertex, the classic 3-neighbour rule, with greedy merging limited to equal AO.
- **Point lights:** emissive block definitions (`light: {color, radius, intensity, flicker}`) are
  collected by the mesher. Each frame, the nearest 64 within 96 m go to a storage buffer, using
  windowed inverse-square falloff. They are lit through AO only, so they light caves.

**Consequences.**
- No sun shadows. Interiors under roofs are still darkened by sky visibility, but a tree doesn't
  cast a shaped shadow.
- More than 64 lights in view drops the farthest. Clustered or tiled lights can replace the flat
  list if Stage 5 dungeons need more.
- Sky visibility is per face (not per vertex), so it steps per voxel. AO hides most of that.
- **Upgrade path:** a single cascaded shadow map can be added later without changing chunk data or
  meshing.
