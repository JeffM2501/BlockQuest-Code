# Items, Inventory & Crafting (Stage 3)

Everything here is **server-authoritative**. Clients send `PlayerAction`s; the server validates,
changes the inventory, and replicates the result. The rules live in Shared (`bq/items/`), so the
server, the client's preview UI and the tests use the same code.

## Data (`assets/data/items/`, `assets/data/loot/`, `assets/data/vendors/`)

All `*.json` files in both folders are merged into one `ItemDatabase`. Each file may contain any of
the sections below. Ids are global: stackable items and parts share one namespace because both
sit in inventory slots by id.

| Section | Defines | Key fields |
|---|---|---|
| `materials` | crafting materials | `category` (metal, wood, hide, cloth, gem), `tier` 1–5, `multiplier`, `color`, `bonus` stats, `item` (the stackable item that supplies one unit) |
| `parts` | part templates | `categories` it can be made of, `cost` in material units, base `stats`, `visuals` boxes, `icon`, `model` and `socket` (Stage 7) |
| `gear` | gear templates | `slot`, `parts` (named part slots with `accepts` and `optional`), base `stats`, `tool` (`pick`/`axe`), `weapon` (Stage 4: `melee` default for weapons, `bow`, `staff`, `shield`), `script`, `icon` |
| `items` | stackable items | `category` (material, refined, rune, prop, misc), `max_stack`, `color`, `affix` (runes), `place_block` (props), `value` (gold; Stage 6A, defaults by category), `icon` |
| `affixes` | modifiers | `flat` and `percent` stats, `glow` colour, `script`, allowed `slots` |
| `recipes` | refining / kits | `station` block (or none), `inputs`, `outputs` |
| `loot_tables` | chest loot | `rolls_min`/`rolls_max`, weighted `entries` (`item`, optional `variant`, `min`/`max`), `gold` `[min, max]` (Stage 6A) |
| `vendors` | merchants (Stage 6A) | `creature` (an npc), `sells` (`item`, `variant`, `count`, `price`, `stock`), `buys` categories, `sell_rate`, `markup`, `restock_seconds`; see SOCIAL.md |

**Icons (Stage 6B).** `icon` is an RPG Awesome name without the `ra-` prefix (`"sword"`,
`"gold-bar"`; the full list is `assets/ui/icons.json`). Slots draw it in the item's colour: the
material's colour for parts and stacks with a variant, so an iron blade and a copper blade share
the `blade-bite` icon in different colours. Without an icon a slot shows a colour swatch and the
initials. `test_ui` fails on a name the font doesn't have.

**Validation** happens at load: every reference must resolve (materials → items, gear → parts,
runes → affixes, props and stations → blocks, block `gather`/`loot` → items, blocks and tables),
ids must be unique, and no two ids may share a 32-bit hash. Bad data stops the server and client
from starting, with the file and the reason in the error.

## Instances

| Kind | In a slot | Notes |
|---|---|---|
| Stackable | `ItemStack {item, variant, count}` | parts are stackable *variants*: `blade` + `iron` ×2; parts stack to 16 |
| Gear | `GearInstance {uid, gear, parts[{slot, part, material}], affixes[≤2], upgrade 0–5}` | unique, never stacks |

`Inventory`: 36 bag slots (0–35, the first row is the hotbar) and 9 equipment slots
(`kEquipBase + 0..8`: Weapon, Offhand, Helm, Chest, Legs, Boots, Ring 1, Ring 2, Amulet).

- `add` merges into existing stacks first and returns what didn't fit.
- `take` removes exactly *n* or nothing.
- `move` does move, split (count < stack), merge (respects max stack) and swap.
- `equip` moves gear into its slot, swapping out what was there; a second ring goes to ring 2.
- Every change marks slots dirty; the server sends just those slots (`InventoryDelta`).

## Crafting (`bq/items/Crafting`)

Every operation checks everything first and then applies, so it either fully happens or changes
nothing. Station recipes need that block within 4 blocks of the player (checked by the server; the
client greys out what it can't do).

| Action | Station | Rule |
|---|---|---|
| Refine | per recipe | inputs → outputs (ore + coal → ingot at a forge, log → planks by hand, hide → leather at a workbench) |
| Craft part | workbench | part + material → `part:material`; costs `part.cost` × the material's item; the material's category must be allowed |
| Assemble | workbench | gear template + one part per required slot (optional slots may stay empty) → a new `GearInstance` |
| Upgrade | forge | +1 level (max 5); costs `2 + level` × the first part's material item |
| Affix | runeforge | consumes a rune; at most 2 affixes, no duplicates, respects the affix's `slots` |

## Stats

```
gear   = (gear.stats + Σ parts (part.stats × material.multiplier + material.bonus)) × (1 + 0.08 × upgrade)
         + Σ affix.flat
player = (game.json player_stats + Σ gear) × (1 + Σ affix.percent)
         then Lua modifyStats hooks of equipped gear and affix scripts (equipment order)
         then clamps: move_speed 0.2–3, jump_power 0.5–2, gather_speed 0.1–10
```

Worked example (tested in `test_items.cpp`): an iron blade (damage 6 × 1.3 = 7.8, plus iron's
armor bonus 0.5) on an oak hilt (attack speed 0.1) in a sword (damage 2, attack speed 1) gives
damage 9.8, attack speed 1.1, armor 0.5. At +2 that's damage 9.8 × 1.16.

| Stat | Effect in Stage 3 |
|---|---|
| `move_speed` | scales walk and sprint speed, on the server *and* in client prediction (`scaledParams`), so faster gear doesn't rubber-band |
| `jump_power` | scales jump velocity (same path) |
| `gather_speed` | divides gather time |
| `light_radius` | with a `glow` affix, the player is a point light for everyone nearby |
| `damage`, `armor`, `attack_speed`, `max_health` | computed and shown; used from Stage 4 |

The server sends the final stats to their owner (`PlayerStats`), and the appearance (equipped
gear as id hashes plus glow) to everyone who can see the player (`EntityAppearance`).

## Gathering, chests and props

- **Nodes** are blocks with a `gather` definition (see SCHEMAS). Hold **E** on one: the server
  checks reach (5 m), the node and the tool (`tool_required`), then times
  `seconds / gather_speed`, halved with the right tool and adjusted by Lua `gatherTime` hooks. On
  completion it rolls the drops (Lua `onGather` hooks may change counts), fires `OnItemGathered`,
  swaps the block for its `depleted` block, and starts a regrow timer. Moving more than 1.5 m,
  looking away or the node changing cancels.
- **Chests** are blocks with `loot`. **E** rolls the table into the bag, the block becomes the
  `opened` block, and it refills later.
- **Props** (workbench, forge, runeforge, campfire, lantern): press its action bar button to arm
  it, then left-click to place against the face under the cursor (crosshair in first person), **X** to pick it back up. Placement needs air,
  flat solid ground, reach, nobody standing there, at most 8 props per player, and at least 2 m
  outside every POI footprint. Only the owner can pick a prop up. On partial-height or ramp
  terrain (most gentle ground) the prop takes the partial's place, standing on the full block
  beneath it; the ghost outline shows where, and picking the prop up restores the ground (or the
  plant it replaced).
- Every world change goes out as a small `BlockUpdate` (ADR-0013).

## Adding content (examples)

**A new material** (e.g. bronze): add a `materials` entry with `category: "metal"`, a tier,
multiplier and colour, and `item: "bronze_ingot"`; add the `bronze_ingot` item and a smelting
recipe. Every metal part can now be made of bronze, in bronze colours, with no code change.

**A new part:** add it to `parts` with its categories, cost, stats and `visuals` boxes (attach
points: `head`, `neck`, `chest`, `legs`, `feet`, `hand_r`, `hand_l`, `finger`, `back`), then list
it in a gear template's part slot `accepts`. Stage 7: make its model in the Editor's Model Builder
(`models/parts/<id>`, built at its socket's origin with the grip along +Y) and name it in `model`;
`socket` defaults to the first box's attach point. The client then draws the model on that socket
in the material's colour and uses it for the slot picture; the boxes stay as the fallback.

**A new gear piece:** add a `gear` entry with a slot and part slots. Optional `script` gives it
Lua hooks (`modifyStats`, `onGather`, `gatherTime`, `tooltip`).

**Rare dungeon materials (Stage 5):**
- **Bone Dust**: from crypt creatures. It refines with steel into **Gravesteel** ingots, the tier 4
  metal (multiplier 2.0, +5 max health).
- **Warden's Core**: the Bone Warden's guaranteed drop. It's the material of the new **relic**
  category, which only the **Warden's Blade** part accepts. That blade goes into the **Warden's
  Edge** sword.
- **Lifedrinker rune**: from the boss. It gives an affix whose `onDamageDealt` hook heals the wearer
  for 8% of the damage they deal.
- **Loot tables:** `crypt_trash`, `crypt_chest` (the vault's chests), `warden_core_drop` and
  `warden_spoils` (rolled by every player when the boss dies), and `bandit_drops`.

**A new affix:** add an `affixes` entry (stats, optional `glow`, `script`, `slots`) and a rune item
with `category: "rune", affix: "<id>"`, then a runeforge recipe or a loot table entry for the rune.

## UI (Dear ImGui prototype)

- **I** opens the inventory: bag grid, paper doll, stats (base vs final). Drag to move, shift-drag
  to split, right-click for a slot menu (add to action bar / place, equip/unequip, split), drop on the bin to discard. Tooltips show stats, parts,
  materials, affixes, upgrade level and Lua tooltip lines.
- **C** opens crafting: Refine, Parts, Assemble (live stat preview from the shared calculator),
  Upgrade, Affix. It shows nearby stations; missing inputs are red.
- Debug (station labels on in the F3 Debug window, the default): labels over stations, campfires and lanterns within 16 m; stations are
  green when in crafting reach.
- **Action bar** (ADR-0015): 12 buttons (1–9, 0, -, =) for actions and placeable shortcuts, kept
  per character by the server. **K** opens the Actions window to drag actions from.
- HUD: crosshair (first person), targeted-block outline and hint, ghost cell for props, gather progress
  bar, toasts for results and loot.
- Fly-down moved from **C** to **Ctrl** only.

## Testing aids (Dev servers)

- `--starter-kit`: every player joins with materials, stations and two runes (a new character's
  default action bar then lists the five placeables).
- `--demo-gear`: every player joins wearing a full set in one of three material schemes (visual
  QA, load testing appearance data).
- `--no-hot-reload`: don't watch `assets:/scripts`.
