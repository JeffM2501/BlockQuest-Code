# World map and travel

Stage 10 ([stages/STAGE_10.md](stages/STAGE_10.md)): getting around a world several kilometres
across: bind points, recall, exploration, the world map and the caravans.

## Bind points

Where a character comes back after dying in the overworld.

- **Who binds:** an NPC creature with `"binds": true` (it must also be `npc`). The Temple Priest
  (`priest_npc`, in every `temple_small`, `temple_large` and `hold_temple`) and the Innkeeper
  (`innkeeper_npc`, the `innkeeper` merchant in the `inn` of walled towns and cities) do. With
  `play_test.bat` (dev vendors) a Temple Priest also stands at (-15.5, 4.5), beside the merchants.
- **The first one** is where a new character starts: the inn of the nearest walled town
  ([TOWNS.md](TOWNS.md#where-new-characters-start)).
- **How:** E on them opens their dialog (`Talk`, 25). A binder always talks, even with no quests:
  the dialog shows **Bind here** and where you are bound now ("You are bound to Ashford."). Bind
  here sends `Bind` (27, the npc's entity id). The server checks the creature binds, both are in
  the overworld within 5 m, and the player is alive, then stores the player's own position and the
  name of the town square around the npc (the npc's name outside a town). It saves at once and
  answers "You will return to Ashford when you die".
- **Respawning:** `Respawn` in the overworld puts a bound player on that spot. A player who never
  bound (from before Stage 17, or on a server that starts people at the origin) comes back at the world spawn. Dying in a dungeon still brings you back to its
  entrance.
- **Saved:** `characters.has_bind`, `bind_x`, `bind_y`, `bind_z`, `bind_name` (schema v6,
  [PERSISTENCE.md](PERSISTENCE.md)). Binding again replaces it.
- **Wire:** protocol v17 adds `u8 bind` (and with it `str boundTo`) to `QuestOffer`, and the `Bind`
  action ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)).
- **Recall** takes you to the bind point on purpose: see [Recall](#recall).
- **Tests:** `test_bind.cpp`: who binds, the dialog fields, the save, and over ENet an unbound
  death at the world spawn, a priest binding, a death far away coming back to the bind point, a
  bind from too far refused, and the bind point after a server restart.

## Recall

A spell every character knows (`recall` in `data/abilities/basics.json`, listed with the weapon
basics in the server's `kBasics`), for going home without dying.

- **Casting:** a `self` ability with a 10 s cast and a 30 min cooldown, off the global cooldown.
  Moving more than a step breaks it (as for every cast); so does taking damage
  (`breaks_on_damage`). An interrupted recall spends nothing and starts no cooldown.
- **Effect:** `"effect": "recall"`. When the cast completes the server moves you to your bind point,
  or to the world spawn if you never bound. It can't be cast in a dungeon ("You can't recall from
  here").
- **The bar:** it is in the Abilities window (K) but not on the default action bar, which would
  shift every slot after the basics; drag it to a slot.
- **Saved cooldown:** `characters.recall_ready_at` (unix seconds, schema v6) holds when it is ready
  again, so the cooldown keeps running while you're logged out and a restart doesn't reset it.
  On joining, the remaining time goes into the character's cooldowns, and the client counts it down
  as for any ability.
- **Tests:** `test_bind.cpp`, "recall over the network": moving breaks it, a brute's hit breaks it,
  then left alone it brings you home; the next cast is refused, and after a server restart the
  cooldown is still about 30 minutes.

## Exploration

What the world map may show a character (`bq/world/Exploration.h`, server side in
`sim/GameServerMap.cpp`).

- **Fog-of-war cells:** the world is cut into 64 × 64 m cells. Every half second an overworld
  player reveals each cell that comes within 96 m of them (the nearest point of the cell, so
  standing still reveals a 4 × 4 block). A teleport reveals where you land, not the way between.
  Dungeons reveal nothing. At most 60 000 cells per character (about 245 km²).
- **Visited towns:** coming within 64 m of a town's centre visits it once: "Discovered Ashford".
  Towns are kept by their town region (`TownKey`), so a client with the world seed finds the
  town's name, centre and layout itself. The Caravan Masters (milestone 5) will offer visited
  towns.
- **Portals and other places** aren't stored: the client knows where they are from the seed and
  shows those in explored cells.
- **To the client:** `MapState` (73, protocol v17). At join the whole map goes out (`full`, split
  into messages of at most 8192 cells), then only what's new, when something is. The bind point
  (x, z, name) goes with every message, and binding sends one. The client and the test bot keep it
  in a `net::MapView` (`m_game.worldMap`, `BotClient::map()`).
- **Saved:** `characters.explored` (BLOB: little-endian i16 cell pairs, sorted) and
  `characters.towns_visited` ("x,z;x,z"; schema v6), with the character's other saves. Loading
  skips anything malformed.
- **Tests:** `test_map.cpp`: revealing cells, visiting towns, the save forms, `MapState` and
  `MapView`, the save; over ENet cells arriving as the player moves, discovering the nearest
  town, the bind point on the map, and everything after a server restart.

## The world map

**M** opens and closes it (so does a click on the minimap; Esc closes it; Shift+M now hides the
minimap). `screens/worldmap.json`, `client/ui/WorldMapUi.cpp`, tiles in `bq/ui/WorldMapTiles`.

- **The picture is the seed's.** Each explored cell gets a 16 × 16 tile (4 m a pixel) painted by
  the world preview's code (`ui::paintWorldTile`, `renderWorldPreview`): biome colours, hill
  shading, lakes and streams, roads and town plazas. No voxels are needed, so ground the client
  never loaded shows too. Tiles are painted on the client's workers (Stage 17: a cell in
  land not looked at before takes over a second, since its roads are planned first), nearest the
  view first while the map is open, and one at a time while it's closed, so it's mostly ready when
  opened. Cells not painted yet are a lighter brown than the fog.
- **Fog:** cells the server hasn't told this character about (`m_game.worldMap`) are dark.
- **Moving around:** it opens on the player and follows them; dragging pans (and stops
  following), **Centre on me** follows again. The wheel or - / + zoom between 2, 4, 8 and 16 m a
  pixel; the zoom is saved in `ui_layout.json`. In a dungeon it shows the world outside.
- **Markers:**
  - **Towns** whose centre is explored: a square and the town's name, gold once visited.
  - **Dungeon portals** in explored cells, from the same placement query as the minimap, with the
    dungeon's name and level (Stage 15).
  - **The bind point**, with the name of where you're bound.
  - **Quests:** a gold `!` on every place a Visit objective still wants (by stamp id, or a town
    type for its square) in explored ground, and the `!` / `?` of NPCs in sight, as over their
    heads. A place already counted towards an objective that wants several is still marked: the
    client doesn't know which ones counted.
  - **Party members** in sight, named, and the player as an arrow.
  - **Pins:** right-click places one, right-click on one removes it, **Clear pins** removes them
    all. Up to 50, kept per character name in `ui_layout.json` (`map_pins`), on this computer only.
- **Tests:** `test_map.cpp` checks that tiles are the seed's (the same twice, opaque, different
  elsewhere) and that composing puts fog, pending and tile pixels in the right places; the
  `--ui-screenshot` sample shows the window.

## Caravans

Fast travel between towns, for gold (`sim/GameServerTravel.cpp`, `client/ui/TravelUi.cpp`,
`screens/travel.json`).

- **The Caravan Master** (`caravan_master`, a creature with `npc` and `caravan`) stands on every
  town's arrival point. The server puts one there when a player first comes within 128 m of the
  town, so every town type has one without its script placing it. `game.json` `travel.master`
  names the creature.
- **Talking** to one opens the dialog with **Travel** (`QuestOffer.caravan`), even with no quests.
  Travel sends `CaravanOpen`; the server answers with `CaravanState`: this town's name and every
  other town the character has [visited](#exploration), nearest first, with the distance and the
  fare. The window closes when you walk more than 7 m from the master, die, or press Esc.
- **The fare:** `base_fee` plus `fee_per_100m` for every started 100 m, centre to centre in a
  straight line, at most `max_fee` (`game.json` `travel`; 5, 1 and 250). A trip of 1.6 km costs 21
  gold.
- **Travelling** (`CaravanTravel` with the town's region): refused for a town not visited, this
  town, while fighting, or without the gold. Otherwise the fare is taken, the character is saved,
  and they arrive 3 m south of the destination's Caravan Master: "The caravan takes you to
  Millbrook for 21 gold". The trip is instant.
- **Tests:** `test_travel.cpp`: the config and its refusals, the creature, `CaravanState` and
  the Travel flag; over ENet visiting two towns, the list at the first one's master, refusing an
  unvisited town and this one, the fare and the arrival, and walking away closing the window.
