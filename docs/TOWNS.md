# Towns and cities

The overworld generator founds towns: villages, walled towns, cities and a dwarven hold dug into a
mountain. A town is laid out by a **Lua script** from many **town part** stamps, placed the way a
dungeon places rooms. Each part blends into the terrain like a single POI stamp. Both the server
and every client run the same scripts on the same seed, so a town is part of the deterministic
world (ADR-0006, [ADR-0030](decisions/ADR-0030-town-layouts-in-lua-on-both-sides.md)). Every town
gets a name from its seed, and once a player comes near, the server fills it with
[townsfolk](#townsfolk): pedestrians on the roads, and farm workers who keep the
[day and night](#day-and-night) clock.

Code:
- `bq/worldgen/TownData` (definitions, themes, the script check);
- `bq/worldgen/TownPlanner` (sites, the Lua sandbox, layouts);
- `bq/worldgen/StampPlacer` and `WorldGenerator` (parts as POIs, roads, levelling with many parts);
- `bq/edit/TownDocument` and the Editor's Town tab (`src/tools/editor/TownTool`);
- `bq/worldgen/TownLife` (where townsfolk walk) and `bq/sim/GameServerTowns.cpp` (spawning and
  walking them, the clock);
- `bq/core/DayClock.h` (hours and the sun).

## Files

Everything lives under `assets/data/towns`, so it is covered by the content hash the client and
server compare:

| Path | What |
|---|---|
| `types/<id>.town.json` | a town type: where it is founded, how big, which script, its required districts, themes and parameters |
| `scripts/<name>.lua` | layout scripts: `return { layout = function(ctx) ... end }` |
| `lib/<name>.lua` | helpers scripts load with `require("<name>")` (`townlib.lua` ships) |
| `themes.json` | block swaps that re-skin parts per biome |
| `names.json` | name styles: the parts a town's name is made from |

The parts are stamps of type `town_part` under `assets/stamps/towns/` (see [STAMPS.md](STAMPS.md#town-parts)).
The world switches towns on in `assets/data/worldgen/world.json`:

```json
"towns": { "enabled": true, "region": 768, "density": 0.75, "spawn_clearance": 48, "min_distance": 600 }
```

- `region`: the side of a town region in metres. A region holds at most one town.
- `density`: the chance a region has a town, times the centre biome's `town_density` (default 1).
- `spawn_clearance`: no town square comes this close (metres) to the world spawn.
- `min_distance`: minimum distance (metres, 0..4096) between town centres across regions.

The shipped world has about one town per square kilometre (768 m regions, 3 in 4 with a town).
`region` must be 256..4096 and a multiple of `poi_region_size` (128); a region too small for a
type's square (a city's is 300 m across) simply gets fewer of that type.

A biome can also weight town types with `"town_weights": { "city": 2.0 }` in `biomes.json`.

## Town types

```json
{
  "id": "walled_town", "name": "Walled Town", "tier": "town",
  "script": "walled_town",
  "biomes": ["plains", "forest", "hills"], "weight": 1.0,
  "radius": 100, "relief": [0, 16], "min_parts": 30,
  "districts": ["temple", "market", "crafting", "farm", "guild", "guard", "wall", "house"],
  "themes": { "forest": "forest", "hills": "hills" },
  "names": "common",
  "folk": { "pedestrians": 14, "pedestrian_creatures": ["villager", "villager_b", "villager_c", "villager_d"],
            "farm_workers": 1, "farm_worker_creatures": ["farmhand"], "work_hours": [7, 19],
            "guards": 3, "guard_creatures": ["town_guard"] },
  "params": { "market_half": 9, "rings": [16, 36], "water": [{ "id": "well", "w": 3 }], "...": "..." }
}
```

| Key | Meaning |
|---|---|
| `id`, `name`, `tier` | identity; `tier` (hamlet, village, town, city) is free text for scripts and the UI |
| `script` | the layout script in `scripts/` |
| `biomes` | where it may be founded (empty = any) |
| `weight` | its pick chance among the types allowed in a biome |
| `radius` | half the side of the square the layout must stay inside (16–400 m) |
| `relief` | `[min, max]`: the natural height range allowed over that square (metres) |
| `min_parts` | a layout that places fewer parts is dropped (no town there) |
| `districts` | districts every layout must contain: the tests and the Editor check them |
| `themes` | biome name → theme id; `"*"` is any other biome |
| `names` | the [name style](#names) in `names.json` (none: every town is called `name`) |
| `folk` | its [townsfolk](#townsfolk) |
| `params` | free JSON handed to the script as `ctx.params` |

The shipped types:

| Type | Biomes | Script | Notes |
|---|---|---|---|
| `walled_town` | plains, forest, hills | `walled_town` | market square, two ring roads, a wall with four gates, wells and ponds among the houses, farms outside |
| `city` | plains, hills, forest | `walled_town` | radius 158, four ring roads, two temples and two guilds, a fountain on the square, the `city` theme |
| `desert_town` | desert | `walled_town` | sandstone theme, desert houses |
| `snow_village` | snow | `walled_town` | one ring road, longhouses, a smaller wall |
| `mountain_hold` | mountains, hills | `mountain_hold` | a gate on the downhill slope, set into a hill; tunnels lead down to a great hall and six halls in the rock |

## Districts and parts

A part belongs to one **district**. A script places parts by district and tag, and a town type
lists the districts it requires:

| District | Shipped parts | What is inside |
|---|---|---|
| `temple` | `temple_small`, `temple_large`, `hold_temple` | a priest (`priest_npc`, who binds respawn points), an altar |
| `market` | `stall_general`, `stall_metal`, `stall_tailor`, `stall_jeweler`, `pawn_shop`, `stall_alchemist`, `warehouse`, `broker_office`, `bazaar_stall`, `stall_steward`, `stall_wardens`, `stall_scout`, `stall_trapper`, `market_well`, `hold_hall` | vendors (`general_store`, `metal_merchant`, `tailor`, `jeweler`; Stage 13: `pawnbroker` in every town (in a mountain hold, the great hall) and `alchemist` in walled towns and cities; their stalls stand round the square in cities and snow villages, and in a quarter in walled and desert towns, whose squares have no room; the `wholesaler` in a `warehouse` in a quarter of cities and walled towns; Stage 13 milestone 6: the `broker` in a `broker_office` in a quarter of every town (in a mountain hold, the great hall); milestone 7: a Bazaar (the `bazaar_steward` at a `stall_steward` and 4 `bazaar_stall`s in walled towns, 8 in cities, in the NW quarter of walled towns and the NE of cities), whose `stall_merchant` anchors are stalls to rent; milestone 9: the `consigner` beside the Steward in `stall_steward`); the biome chains' quest-givers ([QUESTS.md](QUESTS.md#biome-chains)): the Village Reeve, Forester and Hill Warden at `stall_wardens` (walled towns and cities), the Desert Scout at `stall_scout` (desert towns), the Trapper at `stall_trapper` (snow villages), the Thane in `hold_hall` |
| `crafting` | `smithy`, `carpentry`, `tailor_shop`, `enchanter_tower`, `hold_forge` | craft trainers (`smith_trainer`, `carpenter_trainer`, `enchanter_trainer`) and their stations (forge, workbench, runeforge) |
| `farm` | `field_wheat`, `field_carrot`, `farmhouse`, `barn`, `ranch_cows`, `ranch_sheep`, `ranch_horses`, `hold_farm` | crops (farmland, wheat, carrots; glowcaps underground); [ranches](#ranches) with a herd |
| `guild` | `guild_adventurers`, `guild_mages`, `hold_guildhall`, `company_hall` | a guildmaster; Stage 11: the adventurers' halls have a bounty board, a Bounty Hunter ([QUESTS.md](QUESTS.md#bounty-contracts)) and an Artificer ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#rolled-gear)); Stage 12: `company_hall` (one in a walled town, two in a city) has a Hall Clerk who lets it to a player company, and the company vault block ([SOCIAL.md](SOCIAL.md#company-halls)) |
| `guard` | `guard_tower`, `barracks`, `hold_gate`, `hold_barracks` | town guards |
| `wall` | `wall_12`, `wall_6`, `wall_3`, `wall_1`, `wall_gate`, `wall_tower` | the protective wall, in pieces that step over hills |
| `house` | `house_small`, `house_medium`, `house_long`, `house_tall`, `desert_house*`, `snow_longhouse`, `hold_dwellings` | homes |
| `civic` | `inn`, `town_sign`, `mailbox` | buildings for everyone (the inn's Innkeeper sells food and binds respawn points); the [signposts](#signposts) by the roads in |
| `connector` | `hold_tunnel_6`, `hold_corridor_8` | passages that only join other parts |
| `water` | `well`, `garden_pond`, `fountain` | water features among the houses; the fountain is a `centerpiece` |

**NPCs.** An `npc_anchor` marker names a vendor (the merchant stands there and trades, see
[SOCIAL.md](SOCIAL.md#merchants)) or an NPC creature that just stands there: town guards, priests,
guildmasters, and the animals in a [ranch](#ranches). It may also name a practice dummy (a creature with
`"dummy": true`), as the two in the `barracks` do. Content loading rejects an anchor that names none of these. Town NPCs use the starter
models in [MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md#starter-models).

**Part conventions** (the scripts rely on them):
- the front door faces **south** (+z, the last row) as authored, and `ctx.facing(dir)` turns it;
- the anchor is at y = 1: layer 0 is the floor or foundation, layer 1 is where you stand. Parts
  that hold water at floor level (`well`, `fountain`, `garden_pond`, `market_well`) have one more
  solid layer under it (anchor y = 2), because stamp water must be enclosed below; the generator's
  `Part.sink(block)` adds it;
- underground parts are rooms with a solid shell and doorways in the middle of the sides they
  join (N, E, S, W); passages are 3 wide and 5 high.

The parts are generated by `code/tools/stampgen/town_parts.py` (Python standard library only):

```
python code/tools/stampgen/town_parts.py [--assets ../assets] [--only id,id]
```

They are ordinary text-layer stamps, so the Editor's Stamp Builder edits them too. Running the
script again overwrites edits made in the Editor.

## Themes

`themes.json` lists block swaps. A town uses its type's theme for the biome at its centre; a
`ctx.place` call can name another (or `""` for none).

```json
{ "themes": [ { "id": "desert", "swap": { "wood_planks": "sandstone", "thatch": "sandstone_tiles" } } ] }
```

A swap keeps the voxel's shape. It is skipped for a voxel whose shape the new block can't take: a
ramp onto a block with `allow_ramp: false`, a partial onto one with `allow_partial: false`.

## How a town is founded

1. **A site per region.** The world is cut into town regions (`region` metres). The hash of the
   seed and the region decides whether it has a town (`density` × the centre biome's
   `town_density`).
2. **Up to eight candidate centres** are tried. Each must lie far enough inside the region that
   the biggest town type's square stays inside it, so two towns never meet.
3. **The type is picked from the biome at the candidate centre**, weighted by `weight` and the
   biome's `town_weights`. A small biome such as snow still gets its own towns.
4. **The site is checked:** the spawn clearance, the type's `relief` over a 9 × 9 grid across the
   square, room for the world's height, and `min_distance` from any higher-priority neighbouring
   region's town centre (a deterministic per-region priority keeps the result independent of query
   order).
5. **The layout script runs** once, when something first touches the town. Ordinary POIs stay out
   of any POI region a town square overlaps.

Sites need no Lua, and they are cached. Layouts are computed once per region and shared between
threads, so a chunk worker that needs a town waits for the first one to finish it.

## Layout scripts

A script returns a table with a `layout(ctx)` function. Everything it places goes into the plan;
an error, or fewer parts than `min_parts`, drops the whole town (the reason is logged).

```lua
local T = require("townlib")
local function layout(ctx)
  ctx.plaza({ x1 = ctx.x - 9, z1 = ctx.z - 9, x2 = ctx.x + 9, z2 = ctx.z + 9, block = "cobblestone" })
  ctx.place({ part = "market_well", x = ctx.x, z = ctx.z, on_plaza = true })
  local road = T.road(ctx, ctx.x, ctx.z + 10, ctx.x, ctx.z + 60, 4, "gravel")
  T.fill(ctx, T.frontage(road, "E"), T.picker(ctx, { { id = "house_small" } }), 1)
  ctx.spawn_point(ctx.x, ctx.z + 3)
end
return { layout = layout }
```

### `walled_town`: farms and water

The `walled_town` script (every surface type) reads its parameters from `params`; its header
lists them all. Farms and water features:

| Param | Meaning |
|---|---|
| `farms_per_house` | farm parts per house (default 1/6), so bigger towns get more farms |
| `farms_min` | never fewer farms than this (default 4) |
| `water` | `[{id, w}]`: water parts mixed in among the houses, by weight |
| `water_chance` | the chance a house plot takes a water part instead (default 0.07) |
| `centerpiece` | a part for the middle of the market square instead of `market_well` (the city's `fountain`) |
| `signs` | `false`: no [signposts](#signposts) (default: one by each main road) |

Farms first go along a **farm track**, a ring road 6 m outside the wall (when the town square
leaves room for fields), then along the main roads beyond it. If the square runs out of room the
log says `farms: N of M fit`. The wall margin (`wall_margin`) leaves the room, which is why the
town radii grew with this change (walled town 100, city 158, desert town 94, snow village 76).

### `ctx` reference

**About the town:**

| Field | |
|---|---|
| `ctx.id`, `ctx.name`, `ctx.tier` | the town type |
| `ctx.town_name` | this town's own name ([Names](#names)) |
| `ctx.x`, `ctx.z`, `ctx.radius` | the centre, and half the square's side |
| `ctx.x1`, `ctx.z1`, `ctx.x2`, `ctx.z2` | the square (inclusive) |
| `ctx.biome`, `ctx.theme` | the biome at the centre and the theme in use |
| `ctx.seed` | the town's seed |
| `ctx.districts` | the type's required districts |
| `ctx.params` | the type's `params` |

**Randomness** (seeded per town; Lua's `math.random` is removed):
- `ctx.rng.float()`, `ctx.rng.int(a, b)`, `ctx.rng.chance(p)`;
- `ctx.rng.pick(list)`, `ctx.rng.shuffle(list)`;
- `ctx.rng.weighted(list, weights)`: `weights` is a list of numbers or a field name (default `weight`).

**Questions:**

| Call | Returns |
|---|---|
| `ctx.height(x, z)` | the natural terrain height |
| `ctx.ground(x1, z1, x2, z2)` | `avg, lo, hi` natural height over the rectangle |
| `ctx.biome_at(x, z)` | the biome name |
| `ctx.parts{district=, tag=, biome=}` | the parts that match, sorted by id; parts limited to biomes must list the town's biome (`biome = false`: any) |
| `ctx.part(id)` | `{id, district, tags, biomes, underground, sx, sy, sz, anchor_y, leveling}` or nil |
| `ctx.size(id, rot)` | the footprint `w, d` after `rot` quarter turns |
| `ctx.facing(dir)` | the rotation that turns a south-facing front to face `"N"`, `"E"`, `"S"` or `"W"` |
| `ctx.free(x1, z1, x2, z2)` | true if nothing is placed there |
| `ctx.count(district)` | parts placed so far in a district |
| `ctx.log(...)` | a line for the server log, the world preview and the Editor |

**Placing:**

| Call | |
|---|---|
| `ctx.place{part, x, z, rot, mode, y, gap, max_slope, theme, on_plaza}` | places a part centred on (x, z); returns `{x1, z1, x2, z2, w, d, y, top, index}` (`top`: one above its highest layer), or `nil, reason` |
| `ctx.fits{...}` | the same check without placing: `true`, or `false, reason` |
| `ctx.road{x1, z1, x2, z2, width, block, keep_clear}` | paints a road (a capsule) on the surface |
| `ctx.plaza{x1, z1, x2, z2, block, level, leveling, y}` | levels a rectangle (and paves it if `block` is given) |
| `ctx.mound{x1, z1, x2, z2, top, slope, open, floor}` | raises a [hill](#hills) over a rectangle: `true`, or `false, reason` |
| `ctx.spawn_point(x, z)` | where visitors arrive (`--spawn-town`); default the centre |

`ctx.place` options:
- `rot` (0–3, default 0): clockwise quarter turns;
- `mode`: `"surface"` or `"underground"` (default from the part);
- `y`: the world y of the part's walking layer. Underground parts need it; surface parts default
  to the average ground under them;
- `gap` (default 1): the clear cells kept to other parts. `0` lets pieces touch (walls, stalls,
  joined rooms);
- `max_slope` (default the part's): the most the natural ground may vary under it;
- `theme`: another theme id, or `""` for none;
- `on_plaza`: stand on the plaza that holds the whole footprint, at its height.

Reasons a part is refused: unknown part, outside the town square (with its levelling band),
too steep, overlaps another part, not on a plaza, outside the world's height.

**Roads** suppress trees and features under them. A straight road along x or z also keeps parts
off its cells (`keep_clear = false` turns that off); parts may touch it.

### `townlib`

`assets/data/towns/lib/townlib.lua` holds the helpers the shipped scripts share:

| Helper | |
|---|---|
| `T.DIRS`, `T.OPPOSITE`, `T.ORDER` | direction vectors and names |
| `T.road(ctx, x1, z1, x2, z2, width, block)` | paints a road and returns its record |
| `T.frontage(road, side, setback)` | one side of a straight road where lots face it |
| `T.place_on(ctx, f, part, extra)` | the first lot along a frontage that takes the part; `nil, reason` |
| `T.fill(ctx, f, pick, gap, extra)` | lines a frontage with parts from `pick()` |
| `T.place_required(ctx, parts, frontages)` | each part on the first frontage that takes it; logs any that don't fit |
| `T.wall_ring(ctx, x1, z1, x2, z2, gates)` | corner towers, gatehouses and wall pieces of 12, 6, 3 and 1, with a rampart walk you can follow all the way round ([The rampart walk](#the-rampart-walk)) |
| `T.stalls_around(ctx, cx, cz, half, stalls)` | market stalls round a square, facing in |
| `T.picker(ctx, list)` | a weighted picker over `{ {id=, w=}, ... }` |
| `T.merged(t, extra)` | `t` with `extra`'s fields copied in, in a fixed order |

### The rampart walk

A player can walk the whole way round a walled town's ramparts without jumping: no step on the
walk is over 2 blocks, the most auto-climb takes ([CLIMBING.md](CLIMBING.md)).
- **Pieces meet the walk on one layer.** The wall pieces' walk is on their layer 7. The gatehouse
  and the corner towers stand higher, so where the 3-thick wall meets them a 3-wide ramp starts on
  that same layer and climbs one block per cell: three ramps up onto each of the gatehouse's
  tower tops, and one ramp through a gap in a corner tower's parapet, then a step onto its deck.
- **Corner towers are turned to suit their corner.** As authored, their ramps are on the east and
  south sides; `wall_ring` turns each tower so those face its two walls. A tower has no
  ground-floor door, because a wall would block it; its stair is reached from the deck.
- **Wall pieces stay within a step of their neighbours.** Each piece still levels its own ground,
  but `wall_ring` places it at most 2 above or below the piece, gatehouse or tower beside it,
  as close to its own ground as that allows. Where the two ends of a run are further apart than
  its pieces can climb, long pieces are split (12 into 6 and 6, 6 into 3 and 3, 3 into 1, 1 and 1),
  each of which can step again. A breach (ground too steep for any piece) still breaks the walk.

The parts come from `town_parts.py` (`wall_gate`, `wall_corner`); keep the ramps there if you
change them. `WALL_STEP` in `townlib.lua` is the step.

### The sandbox and its limits

Each layout runs in a fresh Lua 5.4 state:
- only the `base`, `string`, `table`, `math` and `utf8` libraries;
- no `load`, `dofile`, `loadfile` or `collectgarbage`, and no `io` or `os`;
- no `math.random` or transcendental functions (`sin`, `cos`, `exp`, `log`, ...), because they can
  differ between machines. Use `ctx.rng`, arithmetic and `math.sqrt`;
- 64 MB of memory and 50 million instructions per layout;
- `require` loads `lib/` files only.

Lua's string hash seed is fixed at build time (`luai_makeseed` in `premake/deps.lua`), so
`pairs` visits a table in the same order on every machine. Scripts should still prefer `ipairs`
and sorted keys.

## In the world

**Caravan Master.** Every town gets one, whatever its type: the server puts `game.json`
`travel.master` (`caravan_master`) on the town's arrival point (`spawn_point`, else the centre)
when a player first comes within 128 m of it, facing south, where travellers arrive. Scripts don't
place it. See [WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#caravans).

**Levelling.** A town has many parts, each with its own levelling band. Inside a footprint the
ground is exactly the part's height. Between parts the height is a blend of the bands, weighted by
w⁴ so the nearest part dominates. With a single POI the result is the same as before, so worldgen
golden values do not change.

**Underground parts** (`underground: true`) are placed at the script's `y`, with no levelling
and no foundation skirt. They carve their rooms out of the rock.

<a id="hills"></a>**Hills** (`ctx.mound`). The ground over the rectangle rises to at least `top`, and falls away
beyond it at about `slope` metres per metre (default 0.8, steepening, with a little noise), blended
into the land around it. A hill only ever adds ground, so where the land is already high enough
nothing changes. `open` (`"N"`, `"E"`, `"S"` or `"W"`) cuts the hill away in front of that side,
flaring out, so a building inside keeps its face clear; `floor` fills that cut with an approach:
2 m level with the floor, then a ramp down to the land (1 in 3, narrowing). The slopes must stay
inside the town square (else `false, reason`). The mountain hold raises one over its gate (its
top plus 1, open on the outward side, floor at the door) and one over each tunnel (its top plus
`cover`), so the gate always stands in a hillside and the tunnels never break the surface.

**Roads and plazas** paint the biome's surface block; plazas also level the ground like an
all-"keep" stamp. Parts with `on_plaza` stand on that level.

**Streets are graded.** When a town is laid out, each road (not plazas) gets a height profile, a
point every 2 m (`TownRoad::profile`, `TownPlanner::profileStreets`):
- the land along it (levelled by the town's parts, under its hills) averaged over about 16 m;
- held to a grade of at most 0.15 (1 in 7), except where two fixed points need more, which then
  get an even slope instead of a step;
- fixed points: its ends keep the land there (a gate, a wall, a door); where it runs through a
  levelled part (a gate, a plaza) it takes that part's level; where it crosses a road graded
  before it, it takes that road's height, so crossings are flat.

The ground is pulled to the profile on the road and blends back over 2.5 m beside it
(`gradeTownRoads`); footprints of levelled parts keep their own level, and overworld roads leave
graded streets alone. Along every street, no step is over half a block per metre.

**Roads between towns.** Each town is linked by road to its nearest towns. A road leaves through
the town's own road that points most towards its neighbour (a walled town's gate road), and roads
from shrines, outposts, ruins and crypts join the network. See [WORLDGEN.md](WORLDGEN.md#roads).

**Markers** work as on any POI: vendors and NPCs stand at `npc_anchor`, chests fill, spawners
spawn. Each part has a unique POI key (`PlacedStamp::key`), so two stalls never share a vendor.

## Mailboxes

Every town has one `mailbox` ([SOCIAL.md](SOCIAL.md#mail)) near where visitors arrive: walled
towns try 3 m east or west of the arrival spot by the centrepiece, then a little further; a
mountain hold puts it beside the gate road, on the left of a traveller walking up. The part
(`stamps/towns/mailbox`) is a post with the `mailbox` block on top; the block borrows red cloth
and pine textures until the art agent draws its own. A town type gets none if the part is
missing.

## Bazaar stalls in the world

Stage 13 milestone 8 ([SOCIAL.md](SOCIAL.md#bazaar-stalls)). A `bazaar_stall` part is a stall
because of its `npc_anchor` for a vendor with `"stall": true`. Two `custom` markers place what
the client draws on it (`ClientSigns.cpp`, `updateBazaarStalls`):
- **`stall_display`**, one per counter cell: goods stand on the block in that cell (on its top,
  so a half-height counter works), spread along the cells in the part's x order. The stall has 5.
- **`stall_sign`**, one: the sign hangs in that cell, 0.6 m above its floor, a 4 × 0.8 m board
  facing the part's front (its local +z) and back. It shows the renter's name, or "For Rent".

The sign is baked like a signpost's and drawn by the same pipeline; goods cards use it too, cut
out where the icon is transparent. `Client --no-connect --spawn-town city --stall-demo` fills the
stalls near you with sample renters and goods and stands you at one (for screenshots).

## Signposts

Every town has signposts with its name on the roads that lead in:
- **walled towns** (every surface type) put a `town_sign` by each of the four main roads, near
  the edge of the town square, on the right of a traveller walking in and facing them. A spot on
  too steep a slope moves inwards up to 8 m;
- a **mountain hold** puts one by the road down from its gate.

`signs: false` in a type's `params` turns them off.

The part (`town_sign`, from `town_parts.py`) is a 5 × 2 m board of light planks on two posts. The
blocks carry no text: the **client writes the name** (`ClientSigns.cpp`). Client and server lay
out the same towns, so the client reads the name from its own town plan, and nothing is sent.
- Each name is **baked once into a texture**, the first time one of its signs is in range: a
  painted panel with a dark outline and the name centred on it, rasterised from ImGui's font at
  128 pixels a metre, with mips. A town's texture is released when the client next looks for signs
  and the town is no longer near.
- The renderer draws that texture on a **quad just off each face** of the board
  (`RendererSigns.cpp`, `shaders/sign.*.hlsl`), in the world pass with depth test and depth write.
  Anything closer, such as a gate arch, hides it as it hides the board, and it is lit (sun,
  ambient, point lights) and fogged like the models. Each face reads left to right from its own
  side; the far face is culled.
- Faces are drawn within 128 m of the camera. The client looks for signs in the town plans within
  160 m of the camera, again every 32 m it moves. It doesn't draw them in dungeons.

The client expects the board where the generator puts it (layers 3 and 4, the whole width). If you
change the part, keep the board there or update `kBoardY` / `kBoardW` / `kBoardH` in
`ClientSigns.cpp`.

## Names

A town's name is made from its type's **name style** and its site's seed, on the client and the
server alike, so everyone calls it the same. `assets/data/towns/names.json`:

```json
{ "styles": [
  { "id": "common",
    "forms": ["{start}{end}", "{start}{end}", "{side} {start}{end}", "{start}{end} {tail}"],
    "lists": { "start": ["ash", "bram", "..."], "end": ["ford", "bury", "..."],
               "side": ["upper", "old", "..."], "tail": ["green", "market", "..."] } } ] }
```

A form is text with `{list}` placeholders; each is replaced by a seeded pick from that list. A
form listed twice is picked twice as often. Every word gets a capital: "ash" + "ford" makes
"Ashford", and "{side} {start}{end}" can make "Old Ravenmere". Loading refuses a form that names a
missing list, an empty list, and a town type whose style is not in the file.

| Style | Used by | e.g. |
|---|---|---|
| `common` | walled town, city | Bramwell, Upper Briarwick, Hartmere Green |
| `desert` | desert town | Kesrah, Sulbabir Wells |
| `northern` | snow village | Rimeheim, Wolfvik Lodge |
| `hold` | mountain hold | Durgath, Iron Kelrund, Thardok Halls |

The client shows the name as a banner when you walk into the town's square, and as the minimap's
title while you are in it. The server logs it, and the Editor shows it with the layout.

## Townsfolk

Pedestrians and farm workers are `npc` creatures (`villager`, `villager_b` to `_d`, and `farmhand`
in `creatures.json`): nobody's enemy, and they can't be hurt. The server spawns a town's folk the
first time a player comes within 128 m of it, and they stay. The town type sets how many there are:

| `folk` key | Meaning |
|---|---|
| `pedestrians` | how many walk the roads and squares, day and night (0–64) |
| `pedestrian_creatures` | npc creatures they are, used in turn |
| `farm_workers` | how many work each farm-district part (0–4) |
| `farm_worker_creatures` | npc creatures they are |
| `work_hours` | `[start, end]`: the hours farm workers spend in the fields (default `[7, 19]`) |
| `guards` | Stage 11: how many guards patrol the roads like pedestrians, day and night (0–16; [FACTIONS.md](FACTIONS.md#guards)) |
| `guard_creatures` | `guard` creatures they are |

**Where they walk.** `buildTownLife` turns a layout into a graph. It puts a point every 5 m along
each road, a 6 m grid over each paved square and plaza, and a point in the middle of each
underground hall. It joins road points that meet, and joins halls that touch each other and the
roads outside. It also records each farm with the graph point nearest it, the **square** (the
point nearest the centre), and the **night spot**, by the inn (the `civic` part nearest the
centre) or else the square. A walker goes from point to point and steers between them like any
creature, using the nav grid and A* when the way isn't straight.

- **Pedestrians** pick a point 15–70 m away, walk the shortest route there, and stand for 2–10 s,
  in their working hours (the type's `work_hours`). Stage 11: after work they go to the tavern
  (the night spot) until `shifts.tavern_until`, then home (a graph point each one is given) for the
  night; see [Shifts and routines](#shifts-and-routines).
- **Farm workers** walk to spots in their field during work hours and stand there "working" for
  3–9 s. When work ends, they walk the roads to the night spot (spread over 10 s, not all at
  once) and stand about there until morning, then go back.
- A walker that makes no progress for 10 s tries elsewhere. After three failures it is put where
  it was going, if no player is within 48 m to see it.

The Editor's Town map draws the graph (yellow; underground points purple), the farms (green) and
the night spot (a star). `Server --no-townsfolk` (Dev) leaves towns empty.

### Shifts and routines

Stage 11. In a town with townsfolk, every **service post** has two staff: one for the day shift and
one for the night shift. Posts are the merchants, trainers and bankers at `npc_anchor` vendor
markers, every other npc at an `npc_anchor` (priests, innkeepers, and the like; guards are
[guard posts](FACTIONS.md#guards)), and each town's Caravan Master. Both staff are the same
creature, so they look different but do the same job.

- **The clock** (`game.json` `"shifts"`): the day shift runs from `day_start` (6) and the night
  shift from `night_start` (18). Off duty, day staff spend the evening at the tavern until
  `tavern_until` (22) and then go home; night staff spend the day at home.
- **Handover:** at a shift change the incoming staff walks to the post. When it is within 1.6 m it
  takes over: the vendor's stock moves to it (the shelves don't refill), and so does a Caravan
  Master's role. Any window a player had open with the outgoing staff (shop, bank, travel, quest
  dialog) closes with "The Temple Priest hands over to the night shift." The outgoing one then walks
  off. A post is never empty. A handover that takes longer than `handover_limit_seconds` (90) puts
  the incoming staff at the post.
- **Off duty**, staff refuse to talk, trade, bank, bind, heal or carry anyone: "The Temple Priest
  is off duty. Find the night shift at the post."
- Staff with no `move_speed` of their own stroll at 2.2 m/s.
- Without townsfolk (`--no-townsfolk`, or a town that hasn't woken), a post has one NPC on duty all
  the time, as before. Like every creature, staff and folk stand still where the server hasn't
  loaded the ground (away from players).
- `GameServer::servicePosts()` lists the posts (tests); `townFolk()` gives each walker's routine
  (`wander`, `tavern`, `home`, `post`) and home.

## Ranches

A ranch is a farm-district part: a 15 × 13 paddock with a lean-to shelter, hay bales, a trough
and a herd. `ranch_cows` keeps 3 cows, `ranch_sheep` 4 sheep and `ranch_horses` 2 horses. Town
types mix them into their `farms` list beside the fields, so they go wherever farms go:

| Town type | Ranches in `farms` |
|---|---|
| `walled_town`, `city` | cows, sheep and horses (weight 1 each, against fields 2–3) |
| `snow_village` | sheep, cows |
| `desert_town` | horses |
| `mountain_hold` | none (its farm is underground) |

- **The animals** (`cow`, `sheep`, `horse` in `creatures.json`) are `npc` creatures like the
  townsfolk: nobody's enemy, and they can't be hurt. Each stands on an `npc_anchor` and wanders
  within its `patrol_radius` (2.5 m) at a slow walk. An npc with a patrol radius never jumps; when
  it is stuck it picks another spot (`GameServerAI.cpp`). Pressing E on one says it has nothing
  for you, as with any NPC.
- **The fence** is the `fence` model block (posts joined by rails, a whole 1 m cell to collide
  with: higher than the 0.51 m a creature can step), between log posts at the corners and the
  gateway, and a gate in the front for the way in: E opens it, and it closes by itself after 8
  seconds (not on anyone standing in it). See [Model blocks](ENGINEERING_GUIDE.md#model-blocks)
  and [Gates](ENGINEERING_GUIDE.md#gates). Farmhands work a ranch like a field: they wander inside it in
  work hours.
- **The paddock is sized to the herd**: each animal's patrol circle, plus half its body and half a
  metre, stays inside the fence (`test_towns.cpp` checks it).
- **Hay bales** are `hay_bale`, a block with the thatch textures that themes leave alone (themes
  swap `thatch` for each town's roofing).

The parts come from `ranch()` in `code/tools/stampgen/town_parts.py` (`--only ranch_cows,...`).
The models come from `scripts/make_starter_models.py --only cow,sheep,horse`
([MODELS_AND_ANIMATION.md](MODELS_AND_ANIMATION.md#starter-models)). To see one, run
`Client --no-connect --spawn-stamp ranch_sheep`; that logs where the nearest is. For the animals,
join a server run with `--allow-debug-spawn` using `--spawn x,z` there.

## Day and night

The server owns a clock: `game.json` `"day": { "minutes": 24, "start_hour": 8 }` is 24 real minutes
per day, starting at 08:00 (`minutes: 0` stops the clock). Hours run from 0 to 24. The sun rises at
6, is highest at 12 and sets at 18 (`bq/core/DayClock.h`).

- The server sends `WorldTime` (protocol v12) when a player joins, every 60 s, and whenever the
  time is set. The client runs the clock between messages and moves the sun with it; night uses
  the renderer's dark sky and ambient.
- `Server --time 21` (Dev) starts the clock at 21:00. `Client --no-connect --time 21` does the
  same offline. `--sun` still holds the sun still for screenshots.
- In the client's Debug window (F3, View), the **Time of day** slider moves the local clock;
  **Set on server** sends `SetTimeOfDay` (servers with `--dev-commands`). **Hold the sun still**
  brings back the elevation and azimuth sliders.

## Where new characters start

A new character begins in the inn of the walled town nearest the world's origin (Stage 17 milestone 5;
`bq/worldgen/TownStart.h`). `game.json` says so:

```json
"start": { "place": "town", "reach": 8192 }
```

- **Which town:** the nearest one whose type asks for the `wall` district and whose layout has a part with an
  `innkeeper` anchor. It comes from the seed alone, so everyone on a world starts in the same town. The world
  of the shipped seed starts in Rowanton, 600 m south-west of the origin.
- **Where in it:** on the inn's floor, facing the innkeeper. The places are cells that can be walked to from the
  innkeeper, with a roof overhead and nothing in the cells around. New characters take them in turn.
- **Their first bind point is that spot** ([WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#bind-points)).
- **Nobody is moved.** A character with a saved place comes back to it, and one from before with no bind point
  still wakes at world spawn when it dies.
- **`"place": "origin"`** is the old way: world spawn, with no bind point. It is also what happens when no such
  town lies within `reach` metres (0 to 32768); the server's log warns about it.
- **`Server --start-place town|origin`** overrides the file. `play_test.bat`, `play_test_online.bat` and the load
  tests pass `origin`, where the arena, the dev vendors and the portals are. Tests get `origin` unless they set
  `GameServerConfig::startInTown`.

The server looks for the town before it lets anyone in, and logs its name. `Client --no-connect` still starts
at the origin.

## Seeing towns

| How | |
|---|---|
| `scripts\world_preview.ps1 -Radius 4096 -Scale 16` | a map with town parts coloured by district (underground parts darker) and roads; the log lists every town |
| `scripts\world_preview.ps1 -Center x,z -Radius 160 -Scale 1` | a close-up; with one or two towns in view the log also prints each script's `ctx.log` lines |
| `Client --no-connect --spawn-town walled_town` | spawn at the nearest town of that type (or `any`) within 4 km |
| `Client --no-connect --only-town city` | a world where every town is that type, in any biome |
| `--spawn-lift 60 --pitch -45` | start 60 m up, flying: an overhead view for screenshots |
| `Client --no-connect --spawn-town city --stall-demo` | the Bazaar's stalls filled with sample goods, standing at one ([above](#bazaar-stalls-in-the-world)) |
| `Server --allow-debug-spawn --time 21` and `Client --spawn x,z` | see a town's folk at night (the client log prints each `--spawn-town`'s centre) |
| `Server` at startup | logs the towns within 1 km of spawn |
| the Editor's **Town** tab | edit a type and see its layout on real terrain ([TOOLS_EDITOR.md](TOOLS_EDITOR.md#town-tab)) |

## Adding a town type

1. Copy a file in `assets/data/towns/types/` (or press New in the Editor's Town tab), give it a
   new `id`, and pick its biomes, size, relief and districts.
2. Reuse `walled_town.lua` through `params`, or write a new script in `scripts/`.
3. Add parts with the Stamp Builder (type `town_part`, a district and tags) or the generator
   script.
4. In the Town tab, press **Find a site**. Fix anything in the problems list, and any district the
   layout missed. Then press **Test in game**.
5. Pick a name style (or add one to `names.json`) and set its `folk`.
6. Run the tests: `test_towns` lays out every type and checks that each required district is built;
   `test_townsfolk` checks its names and walking graph.

## Tests

`src/tests/test_towns.cpp` checks:
- that the shipped data loads, and that bad types, themes and scripts are refused;
- that the sandbox is closed: no `io`, `os`, `load` or `math.random`, and endless loops, memory
  bombs and errors fail cleanly;
- that `pairs` order and the rng are the same in fresh states;
- that layouts are the same whatever order the world is queried in, and POI keys are unique;
- that parts never overlap and stay inside their square, and no ordinary POI lies inside a town;
- that every type builds all its required districts;
- that the ranches' animals are moving npcs whose wandering stays inside the fence, that each
  fence has one gap, and that walled towns and cities lay ranches out among their fields;
- that every type puts up its signposts (four for walled towns, one for a hold), each by a road;
- that the part voxels reach generated chunks on levelled ground;
- that a mountain hold's halls can be walked to from outside its gate;
- that a walled town's rampart walk crosses every join between wall pieces, gatehouses and towers
  with no step over 2 blocks, and goes all the way round when there is no breach;
- that the test world has no towns, so the worldgen golden values hold.

`src/tests/test_townsfolk.cpp` checks:
- that names are the same for the same seed, varied, capitalised and on every site, and that bad
  name styles are refused;
- that folk settings load and bad ones are refused;
- the day clock, the sun, and the `WorldTime` message;
- that every type's walking graph joins most of the town, its farms and its night spot;
- that on a loopback server a town's pedestrians and farm workers appear when a player comes near,
  that the bot hears the clock, and that a farm worker leaves its field for town when night falls;
- Stage 11: that every post has a day and a night member of staff, the day one at the post and
  trading at 10:00 and the night one at home and refusing to talk; that at 19:30 the night staff
  take over every post and the vendors with them; that the day staff and the pedestrians go to the
  tavern; and that at 23:00 they go home and a pedestrian gets there.

`src/tests/test_start.cpp` checks:
- that `game.json` `start` loads and bad values are refused;
- for five seeds, that the start is in the nearest walled town, the same whatever was looked at before, and
  that every place is on a full block inside the town's walls, with a roof and room for a body;
- that no town in reach gives no town start, and such a server uses world spawn;
- that over ENet a new character stands in the inn and is bound there, a second one stands beside it, a death
  and a restart keep that, and characters from before stay where they were.

The Editor's self-test opens, validates and re-saves every town type, and lays out a walled town.
