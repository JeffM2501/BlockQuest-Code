# VFX: particles for spells, fire and other effects

Particle effects are client presentation only, like audio:
- The effect files live in `assets/vfx/`, outside `data/` and outside the content hash, so changing one never stops a client connecting.
- The server sends nothing new. Effects hang off events every viewer already gets: casts, projectiles, combat events, statuses, block updates and animation events.

Code:
- `src/shared/bq/vfx/` is headless and unit-tested in `test_vfx.cpp`.
- `src/clientcore/gpu/RendererParticles.cpp` and `shaders/particle.*.hlsl` draw it.
- `src/client/ClientVfx.cpp` holds the game hooks.
- `src/tools/editor/VfxTool.*` is the Editor's VFX tab.

## How it fits together

| Piece | Where | Does |
|---|---|---|
| `VfxDefs` | `bq/vfx/VfxDefs` | parses and checks `assets/vfx/*.json`; unknown keys and bad values are errors that name the file, effect and emitter |
| `ParticleSystem` | `bq/vfx/ParticleSystem` | plays effects by name: spawns, moves and ages particles (structure-of-arrays pool), writes the draw lists and lights |
| `ParticleAtlas` | `bq/vfx/ParticleAtlas` | packs `assets/textures/particles/*.png` into one RGBA texture |
| `Renderer` particles | `clientcore/gpu/RendererParticles.cpp` | one instance buffer, two pipelines (additive, premultiplied alpha), drawn after water |
| hooks | `client/ClientVfx.cpp` | turns game events into `play` / `stop` calls and keeps attached effects on their owners |
| VFX tab | `tools/editor/VfxTool` | edit effect files with a live preview ([TOOLS_EDITOR.md](TOOLS_EDITOR.md#vfx-tab)) |

Each frame the client:
1. moves attached effects (hands, projectiles, statuses, blocks);
2. calls `update(dt, camera)` and `build()`;
3. merges the effects' lights into the frame's point lights (the 64 nearest are kept).

The renderer draws particles last in the world pass:
- They are depth-tested against the world but never write depth, so they show over and under water.
- The alpha list is drawn far to near, then the additive list.

## Files

```
assets/vfx/*.json                 effects (every file is loaded; ids must be unique across files)
assets/textures/particles/*.png   sprites (white shapes with alpha: the emitter's colour tints them)
```

Both folders are watched in Dev builds. Saving an effect file or a sprite reloads them in a running client, and the log says `vfx: N effects, M sprites`.

Release builds read both from the pack (`cook` includes them).

A file is `{ "effects": { "<id>": { ... }, ... } }`:

```json
{
  "effects": {
    "block.campfire": {
      "comment": "Notes are allowed on effects and emitters.",
      "cull_distance": 50,
      "light": { "color": "#FF8030", "radius": 6, "intensity": 2, "flicker": 0.3 },
      "emitters": [
        { "name": "flames", "rate": 45, "shape": "disc", "radius": 0.22, "life": [0.35, 0.65], "velocity": [0, 1.1, 0],
          "size": [[0, 0.35], [0.4, 0.45], [1, 0.08]], "sprite": "flame", "frames": 4, "blend": "emit",
          "color": [[0, "#FFE8A0"], [0.5, "#FF7020"], [1, "#501000"]], "alpha": [[0, 1], [0.8, 1], [1, 0]], "intensity": 1.2 }
      ]
    }
  }
}
```

### Effect keys

| Key | Default | Meaning |
|---|---|---|
| `emitters` | (required) | the emitters, all starting together |
| `light` | none | a point light that follows the effect (below) |
| `cull_distance` | 60 | metres; past this from the camera the effect doesn't spawn or draw (its clock keeps running) |
| `comment` | | ignored |

An effect ends when all its emitters have finished and their particles have died. An effect with a looping emitter runs until the game stops it.

### Emitter keys

**Spawning:**

| Key | Default | Meaning |
|---|---|---|
| `rate` | 0 | particles per second |
| `burst` | 0 | particles at the start: a number or `[min, max]` |
| `duration` | 0 | seconds a `rate` emitter runs; 0 = until the effect is stopped (a loop) |
| `delay` | 0 | seconds before the emitter starts |
| `max_particles` | 256 | cap for this emitter |

**Shape and direction:**

The direction is the one the effect was played with: up by default; for a projectile trail, its flight direction.

| Key | Default | Meaning |
|---|---|---|
| `shape` | `point` | `point`, `sphere`, `box`, `ring`, `cone` or `disc` |
| `radius` | 0 | sphere, ring, cone and disc size (m) |
| `size_box` | `[0,0,0]` | box size (m) |
| `angle` | 180 | spread around the direction, in degrees (0 = straight along it) |
| `surface` | false | born on the shape's surface rather than inside it |
| `scale_with_radius` | false | multiply the shape and `offset` by the radius the effect was played with (an ability's `radius`) |
| `offset` | `[0,0,0]` | moves the shape from the effect's position |

Directions by shape:
- sphere: outward;
- ring: outward across the direction;
- point, box, disc and cone: within `angle` of the direction.

**Motion:**

| Key | Default | Meaning |
|---|---|---|
| `life` | 1 | seconds: a number or `[min, max]` |
| `speed` | 0 | m/s along the particle's direction: a number or `[min, max]` |
| `velocity` | `[0,0,0]` | added velocity (m/s), e.g. `[0, 1, 0]` to rise |
| `gravity` | 0 | m/s² down; negative floats up |
| `drag` | 0 | slows particles (per second) |
| `rotation`, `spin` | 0 | starting angle (degrees) and degrees per second |
| `local` | false | particles move with the effect (auras, shields) instead of staying where they were born (trails) |

**Look:**

| Key | Default | Meaning |
|---|---|---|
| `size` | 1 | metres over life: a number or curve keys `[[t, size], ...]` with t from 0 to 1 |
| `size_scale` | 1 | per-particle multiplier: a number or `[min, max]` |
| `color` | white | `"#RRGGBB"`, `"tint"`, or gradient keys `[[t, colour], ...]` |
| `alpha` | 1 | opacity over life (number or curve) |
| `intensity` | 1 | brightness multiplier; above 1 glows in the HDR image |
| `sprite` | soft dot | a file in `textures/particles` (no extension) |
| `frames`, `fps` | 1, 0 | flipbook frames side by side in the sprite; `fps` 0 plays them once over the particle's life |
| `blend` | `add` | below |
| `align` | `camera` | `camera` billboards, or `velocity` streaks along the motion (sparks, trails) |
| `stretch` | 0 | with `velocity` align: extra length per m/s |

`"tint"` (as a colour, a gradient key or a light colour) is the colour the game played the effect with:
- an ability's `color` for abilities;
- the status colour for statuses;
- the block's light colour for blocks;
- the block's debug colour for break debris.

One generic effect can therefore serve many abilities.

### Blend modes

| Blend | Looks | Use for |
|---|---|---|
| `add` | light: adds to what's behind and is unlit, so it glows at night and fades in fog | magic, sparks, embers, glows |
| `alpha` | solid, lit by the sun, ambient and point lights, fogged | smoke, dust, debris, leaves, snow |
| `emit` | solid like `alpha` but unlit (its own colour), fogged | flames and fireballs that must read in daylight |

`emit` exists because additive flames wash out against a bright sky; keep its `intensity` at or below about 1.25.

### Lights

| Key | Default | Meaning |
|---|---|---|
| `color` | white | `"#RRGGBB"` or `"tint"` |
| `radius`, `intensity` | 6, 1 | reach (m) and brightness |
| `flicker` | 0 | 0 to 1 random flicker (fire) |
| `fade_in`, `fade_out` | 0, 0.3 | seconds; the light fades out after the last emitter stops |
| `offset` | `[0,0,0]` | from the effect's position |

## Effect names (bindings)

Names follow the audio events ([AUDIO.md](AUDIO.md)), so the same moment can have a sound and an effect.

| Name | Plays | Where |
|---|---|---|
| `ability.<id>.cast` | while a cast with a cast time runs; stops on complete or interrupt | both hands of the caster (model sockets) |
| `ability.<id>.release` | the cast completes | the caster's hand, pointing at the target |
| `ability.<id>.projectile` | while a projectile flies (trail) | the projectile, played along its flight |
| `ability.<id>.impact` | a projectile ends; melee-arc and targeted hits; a dash lands | the hit point or target |
| `ability.<id>.area` | a self AoE fires; a ground AoE lands (after its `delay`) | the caster's feet or the target point, with `radius` = the ability's radius |
| `status.<id>` | while an entity has the status | the entity, looping |
| `block.<name>` | while a block with `particles` is within 40 m of the camera | the block (torch, campfire, forge, lantern, crystal, ...) |
| `block.break.<name>`, `block.break` | a block is broken | the cell, tinted by the block's colour |
| `vfx.<tag>` | an animation clip's `vfx:<tag>` event | the model |
| `combat.hit`, `combat.crit`, `combat.heal` | the same filtered combat events that make sounds and numbers | the target |
| `player.levelup` | you level up | you |
| `entity.death` | an entity in view dies | where it fell |

**Fallbacks:**
- When `ability.<id>.<phase>` doesn't exist, `ability.default.<phase>` plays, tinted by the ability's colour. Every ability shows something before it has its own art.
- Statuses fall back to `status.default.harmful` or `status.default.helpful`.
- Block breaks fall back to `block.break`.
- Unknown names are ignored quietly.

### Adding an effect for a new spell

1. Give the ability a `color` in `data/abilities/*.json` (the defaults use it).
2. Add the phases you want to `assets/vfx/abilities.json`, for example `ability.chain_lightning.projectile` and `.impact`. Start from a similar effect: in the Editor's VFX tab, select it, Duplicate, and rename.
3. Tune it in the Editor's preview:
   - Tint: the ability's colour.
   - Radius: its radius.
   - Move with "Aim along motion" for trails.
4. Save. A running client reloads it.
5. `Tests --test-case="*shipped*"` checks every shipped effect parses and its sprites exist.

## Budget and quality

The particle pool is shared by every effect, and the quality setting sets its size:

| Quality | Particles | Spawn rate |
|---|---|---|
| `high` (default) | 16384 | ×1 |
| `medium` | 8192 | ×0.7 |
| `low` | 4096 | ×0.4 |
| `off` | 0 | nothing plays |

How it's set:
- The client flag `--particles off|low|medium|high`.
- The combo in the F3 Debug window's Particles section. The game has no settings screen yet.

When the pool is full, emitters nearest the camera spawn first, and farther ones wait.

**CPU cost:**
- 16k live particles update and build in about 1.4 ms in Dev (`test_vfx.cpp` checks it stays under 4 ms).
- F3 shows the live counts, culled effects, refused spawns and timings.

The F3 Particles section also has:
- a Reload button;
- "Play in front", which plays any effect by name 4 m ahead.

## Dev flags (client)

| Flag | Does |
|---|---|
| `--particles off\|low\|medium\|high` | quality (above) |
| `--vfx NAME` | plays an effect on the ground in front of the player; looping effects follow, one-shots replay |
| `--vfx-every S` | replay interval for a one-shot `--vfx` (default 2) |
| `--vfx-tint #RRGGBB`, `--vfx-radius R`, `--vfx-ahead M` | the tint, radius and distance `--vfx` plays with |
| `--auto-cast id[,id...]` | online: casts these abilities in turn, aiming through the screen centre (screenshots, load checks) |
| `--auto-cast-every S` | seconds between auto-casts (default 2); the first is at 3 s |
| `--class ID`, `--spec ID` | online: picks a starter class / specialization once the character arrives |
| `--screenshot-at S` | takes `--screenshot` after S seconds instead of at the first frames |

For example, a pyromancer dropping meteors against a local test server started with `--start-level 20`:

```
Client --connect 127.0.0.1:27120 --hidden --hide-ui --class mage --spec pyromancer --pitch -18 --auto-cast meteor --screenshot shot.png --screenshot-at 5
```

## Rendering details

Particles are camera-facing quads built in the vertex shader from a 64-byte instance:
- position and size;
- colour and alpha;
- sprite rectangle and flipbook frame;
- stretch axis and rotation.

**Fade and lighting:**
- Quads fade out within about a metre of the camera, so a burst in your face doesn't fill the screen.
- `alpha` particles are lit half by the sun plus ambient and the frame's point lights.
- `emit` particles carry a negative alpha so the fragment shader skips lighting.

**Soft particles** (fading where a quad meets the ground) aren't done: the depth target isn't sampleable. Keep flat effects a few centimetres above the ground (`offset`).

See [SHADERS.md](SHADERS.md) for the shader files and bindings.

## Tests

`test_vfx.cpp` covers:
- parsing and error messages;
- spawn counts and lifetimes;
- gravity, drag, and local and world attachment;
- determinism with a seed;
- the budget, nearest-first spawning and culling;
- draw output (tint, far-to-near sorting, sprites, lights and the `emit` blend);
- atlas packing;
- handles and hot reload;
- the 16k benchmark;
- the shipped content: every effect parses, every sprite exists, and every ability and status resolves to an effect.

The Editor's `--selftest` opens every effect file in the VFX tab, plays each effect, and checks that each one survives save and reopen unchanged.
