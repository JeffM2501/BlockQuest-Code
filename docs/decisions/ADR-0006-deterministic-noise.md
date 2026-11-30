# ADR-0006: Our own deterministic noise instead of FastNoiseLite

**Status:** accepted (Stage 1, 2026-11-30)

**Context.** World generation must produce bit-identical voxels on the client and the dedicated
server, on Windows (MSVC) and Linux (GCC/Clang), in Debug and Release. Stage 2 relies on this:
clients can generate base terrain locally and receive only deltas. FastNoiseLite is a good
library, but it uses lookup tables of floats and some `std::` math. Any future upgrade could
silently change every world, and nothing would pin its floating-point behaviour across compilers.

**Decision.** `bq/worldgen/Noise.h` is ~100 lines of our own code:
- SplitMix64 integer hashing;
- 2D gradient noise (8 gradients at 22.5° + 45k) and 3D gradient noise (12 edge gradients);
- a quintic fade, fBm, and a ridged multifractal.

It uses only `+ − × floor`. Placement distances use `sqrt`, which IEEE requires to be exactly
rounded. GCC/Clang build with `-ffp-contract=off`, and MSVC `/fp:precise` doesn't contract.
`test_worldgen.cpp` pins:
- the outputs as float **bit patterns**;
- one complete chunk hash, covering terrain, shaping, caves and stamps.

**Consequences.**
- Debug and Release already produce identical bits. Linux will be confirmed by the same tests once
  CI runs there.
- Any intentional noise change is a world change: update the goldens and bump the protocol version.
- We don't get FastNoiseLite's cellular/simplex variants for free. They can be added the same way
  when a biome needs them.
