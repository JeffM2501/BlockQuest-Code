# Lua Scripting (Stage 3)

Gameplay scripts run **on the server only**, in a sandboxed Lua 5.4 (`bq/script/ScriptHost`). The
client runs a separate, UI-only host for tooltip hooks. Nothing a client script does can change
the game.

## Where scripts live

| Path | Loaded by | Purpose |
|---|---|---|
| `assets/scripts/*.lua`, `scripts/gear/`, `scripts/affixes/`, `scripts/items/` | server, at start (sorted) | event handlers and hook modules |
| `assets/scripts/client/` | client only | UI hooks |
| `assets/scripts/lib/` | `bq.require` only | shared modules |

Gear and affix definitions point at their module with `"script": "assets:/scripts/..."`.

## Sandbox and limits

- **One Lua state per side, one environment per script file.** Globals a script defines are
  private to it; the `bq` table is shared.
- **Libraries:** `base` (without `dofile`, `loadfile`; `load` only takes text), `string`,
  `table`, `math`, `utf8`, `coroutine`. No `io`, `os`, `package`, `debug`, `require`.
- **`bq.require("scripts/lib/x")`** loads through the VFS only, paths under `scripts/`, cached.
- **Instruction limit:** 1,000,000 per call (count hook every 1,000 instructions). A runaway
  handler is aborted with an error; the server keeps running.
- **Memory limit:** 64 MB for the whole state (custom allocator).
- **Errors** are caught per call and logged with file and line.
- Lua is compiled as C++ (`SOL_USING_CXX_LUA`), so errors unwind C++ frames safely.

## Hot reload (Dev)

The server watches `assets:/scripts` (`--no-hot-reload` turns it off) and polls once a second.
When a file changes, that script's handlers are removed and the file runs again in a fresh
environment. Its old state is **not** kept: keep durable state in the game (inventories, world),
not in script globals. The client hot-reloads its UI scripts the same way.

## Events (`bq.events.on`)

Systems emit events during the tick; after the simulation step, the `EventBus` dispatches them in
order, first to C++ subscribers and then to Lua handlers (in load order). Unknown event names are
an error at registration, so typos fail loudly.

| Event | Payload | Emitted |
|---|---|---|
| `OnItemGathered` | `player, item, count, node, x, y, z` | per drop, after a successful gather |
| `OnItemCrafted` | `player, item, recipe, station, kind` (`refine`, `part`, `assemble`, `upgrade`, `affix`) | after each craft |
| `OnClassLevelUp` | `player, class, level` | per level gained (Stage 4) |
| `OnCreatureKilled` | `player (0 = nobody), creature, x, y, z` | when a creature dies (Stage 4) |
| `OnPlayerDied` | `player, killer` | when a player dies (Stage 4) |
| `OnAbilityCast` | `player, ability, target` | when an ability goes off (Stage 4) |
| `OnPOIDiscovered`, `OnDungeonCleared`, `OnNpcInteracted` | — | reserved, accepted now, emitted from Stage 5 |

Events are notifications. To change a result as it happens, use a hook.

```lua
bq.events.on("OnItemCrafted", function(e)
  if e.kind == "assemble" then bq.message(e.player, "Nice " .. e.item .. "!") end
end)
```

## Hooks (module scripts)

A gear or affix script returns a table of functions. The server calls them for **equipped** gear:

| Hook | Called | Arguments |
|---|---|---|
| `modifyStats(ctx, stats)` | whenever stats are recomputed | `ctx = {gear, upgrade}`; change `stats.<name>` |
| `gatherTime(ctx, values)` | gather start | `ctx = {player, item, node, tool}`; change `values.seconds` |
| `onGather(ctx, values)` | per drop, before it's given | same `ctx`; change `values.count` |
| `tooltip(ctx)` | client UI | return a string or a list of strings |

```lua
-- assets/scripts/affixes/prospector.lua
return {
  onGather = function(ctx, values)
    if string.find(ctx.item, "_ore$") and bq.random() < 0.25 then values.count = values.count * 2 end
  end,
  tooltip = function() return { "25% chance to double ore drops" } end,
}
```

## Server API (`bq.*`)

Stage 4 adds the combat API and ability hooks (`canCast`, `onCast`, `modifyDamage`, `onHit`):
see [CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#lua-server).

| Function | Returns |
|---|---|
| `bq.log(text)` | — |
| `bq.version` | `"stage3"` |
| `bq.player(id)` | `{id, name, x, y, z, stats = {...}}` or `nil` |
| `bq.give(id, item, n [, variant])` | count that didn't fit; errors for unknown items |
| `bq.take(id, item, n)` | `true` if exactly `n` were removed |
| `bq.count(id, item)` | how many the player has |
| `bq.hasAffix(id, affix)` | number of equipped pieces with it |
| `bq.message(id, text)` | shows a toast to that player |
| `bq.item(id)` | read-only `{id, name, category, max_stack}` or `nil` |
| `bq.random()` / `bq.random(n)` | `[0, 1)` / integer `1..n`; seeded from the world seed, so runs are reproducible |
| `bq.events.on(name, fn)` | — |
| `bq.require(path)` | the module's return value |

Player ids are entity ids, as in event payloads.
