# Lua scripting: internals

Gameplay scripts run **on the server only**, in a sandboxed Lua 5.4 (`bq/script/ScriptHost`). The
client runs a separate, UI-only host for tooltip hooks. Nothing a client script does can change
the game.

**Town layout scripts** (`assets/data/towns`) are not run by this host. They are worldgen: the
town planner runs each layout in its own fresh, closed state on both sides, with no `bq` table, a
seeded `ctx.rng` and no `math.random` ([TOWNS.md](TOWNS.md#layout-scripts),
[ADR-0030](decisions/ADR-0030-town-layouts-in-lua-on-both-sides.md)).

**Writing scripts** (where files go, every `bq.*` function, every event and its payload, every
hook with its `ctx` and `values`, and three complete examples) is in
[ENGINEERING_GUIDE.md, section 4](ENGINEERING_GUIDE.md#4-lua-scripting-reference). `test_guides`
fails if that guide's function or event tables stop matching the server. This page covers how the
scripting layer works.

## The host

- **One Lua state per side, one environment per script file.** Each file runs in its own
  `sol::environment` that falls back to the shared globals; globals a script defines stay private. The
  `bq` table is shared.
- **Libraries:** `base` (without `dofile`, `loadfile`; `load` only takes text, never bytecode),
  `string`, `table`, `math`, `utf8`, `coroutine`. No `io`, `os`, `package`, `debug`, `require`.
- **`bq.require("scripts/lib/x")`** loads through the VFS only, paths under `scripts/`, and caches
  the module's value. Every script that requires a module gets the same copy, so a library can
  keep state they share (Stage 11: escorts, [QUESTS.md](QUESTS.md#escort-and-defend)). Loading
  a script drops only its own cached module.
- **Instruction limit:** 1,000,000 per call, checked by a count hook every 1,000 instructions. A
  runaway handler is aborted with an error; the server keeps running.
- **Memory limit:** 64 MB for the whole state, through a custom allocator.
- **Errors** are caught per call (`sol::protected_function`) and logged with file and line.
- Lua is compiled as C++ (`SOL_USING_CXX_LUA`), so errors unwind C++ frames safely.

Loading: `GameServer::initGameplay` creates the host, registers the known event names, seeds
`bq.random` from the world seed, binds the API (`bindScriptApi`, `bindCombatApi`,
`bindDungeonApi` in `sim/GameServer{Items,Abilities,Dungeons}.cpp`, `bindQuestApi` and
`bindQuestEventApi` in `sim/GameServerQuest{s,Events}.cpp`), then runs every
`assets:/scripts/**.lua` except `client/` and `lib/`, in path order. A hook module is a script like any other: the table it returns is kept with it,
and `callHook` looks the hook up there by the path the data names.

## Hot reload (Dev)

The server watches `assets:/scripts` (`--no-hot-reload` turns it off) and polls once a second, off
the tick thread. When a file changes, that script's event handlers are removed and the file runs
again in a fresh environment; its own `bq.require` module, if any, is dropped. A change under
`scripts/lib/` clears the whole cache and reloads every script. Old globals are **not** kept. The client hot-reloads its UI scripts the same way.

## Events

Systems emit events during the tick (`EventBus::emit`, `sim/EventBus.h`). After the simulation
step `EventBus::dispatch` sends them in emission order, first to C++ subscribers and then to Lua
handlers in load order; events emitted by handlers go out in the same dispatch, after the rest.
Unknown event names are an error at registration (`bq.events.on`), so typos fail loudly. `OnChat`
is the one event called at once, before the message goes out, so a handler can rewrite or drop it
([SOCIAL.md](SOCIAL.md)).

Events are notifications: to change a result as it happens, the system calls a **hook** on the
module named by the data (`callHook` / `creatureHook` at the call site). Missing hooks are skipped.

## Adding to the API

A new `bq.*` function, event or hook is engine work; the steps and what to update with it are in
[ENGINEERING_GUIDE.md, section 6](ENGINEERING_GUIDE.md#6-engine-extension-points).
