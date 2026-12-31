# Items, inventory and crafting

Everything here is **server-authoritative**. Clients send `PlayerAction`s; the server validates,
changes the inventory, and replicates the result. The rules live in Shared (`bq/items/`), so the
server, the client's preview UI and the tests use the same code.

**Adding** an item, material, part, gear piece, affix, recipe, loot table or vendor, with every
field and the load error a mistake gives, is in the Engineering Guide:
[5.3 Loot tables](ENGINEERING_GUIDE.md#53-loot-tables),
[5.4 Crafting recipes and stations](ENGINEERING_GUIDE.md#54-crafting-recipes-and-stations) and
[5.5 Items and gear](ENGINEERING_GUIDE.md#55-items-and-gear). Its worked example is the wolf
pelt → wolf leather → hide wrap chain. This page covers how the systems work.

## Data (`assets/data/items/`, `assets/data/loot/`, `assets/data/vendors/`)

All `*.json` files in both folders are merged into one `ItemDatabase`. Each file may contain any of
the sections below. Ids are global: stackable items and parts share one namespace because both
sit in inventory slots by id.

An overview of the sections (full field tables in the guide):

| Section | Defines | Key fields |
|---|---|---|
| `materials` | crafting materials | `category` (metal, wood, hide, cloth, gem), `tier` 1–5, `multiplier`, `color`, `bonus` stats, `item` (the stackable item that supplies one unit) |
| `parts` | part templates | `categories` it can be made of, `cost` in material units, base `stats`, `visuals` boxes, `icon`, `model`, optional `models` map (per-body-type / fit-key overrides, [ART_GUIDE.md](ART_GUIDE.md#mobs-with-multiple-body-types--modular-equipment)), and `socket` (Stage 7) |
| `gear` | gear templates | `slot`, `parts` (named part slots with `accepts` and `optional`), base `stats`, `tool` (`pick`/`axe`), `weapon` (Stage 4: `melee` default for weapons, `bow`, `staff`, `shield`; Stage 14: `dagger`), `script`, `icon` |
| `items` | stackable items | `category` (material, refined, rune, prop, misc, consumable), `max_stack`, `color`, `affix` (runes), `place_block` (props), `consumable` (consumables, below), `value` (gold; Stage 6A, defaults by category), `icon` |
| `affixes` | modifiers | `flat` and `percent` stats, `glow` colour, `script`, allowed `slots`, `focus` (Stage 11: the [rolled-gear](#rolled-gear) focuses a scripted affix counts for), `heroic` (Stage 15: only from its Heroic rune; rolled gear never gets it, [DUNGEONS.md](DUNGEONS.md#heroic)), `unique` (Stage 15: only on a rare creature's unique gear, [COMBAT.md](COMBAT.md#rare-creatures)) |
| `recipes` | refining / kits | `station` block (or none), `inputs`, `outputs` |
| `sets` | gear sets (Stage 14) | `name`, `affix` (its pieces'), `seal` (the item the Artificer takes), `level` (20), `bonuses` by pieces worn (`"2": {flat, percent, script}`); see [Gear sets](#gear-sets) |
| `loot_tables` | chest loot | `rolls_min`/`rolls_max`, weighted `entries` (`item`, optional `variant`, `min`/`max`), `gold` `[min, max]` (Stage 6A) |
| `vendors` | merchants (Stage 6A) | `creature` (an npc), `sells` (`item`, `variant`, `count`, `price`, `stock`, or finished `gear` with its `parts`), `buys` categories, `sell_rate`, `markup`, `restock_seconds`; see SOCIAL.md |

**Icons (Stage 6B).** `icon` is an RPG Awesome name without the `ra-` prefix (`"sword"`,
`"gold-bar"`; the full list is `assets/ui/icons.json`). Slots draw it in the item's colour: the
material's colour for parts and stacks with a variant, so an iron blade and a copper blade share
the `blade-bite` icon in different colours. Without an icon a slot shows a colour swatch and the
initials. `test_ui` fails on a name the font doesn't have.

**Validation** happens at load: every reference must resolve (materials → items, gear → parts,
runes → affixes, props and stations → blocks, block `gather`/`loot` → items, blocks and tables),
ids must be unique, and no two ids may share a 32-bit hash. Bad data stops the server and client
from starting, with the file and the reason in the error.

### Consumables

Stage 9 ([STAGE_9.md](stages/STAGE_9.md)). An item with `"category": "consumable"` has a
`consumable` block; shipped ones are in `items/consumables.json`.

| Field | Default | Meaning |
|---|---|---|
| `cooldown_group` | the item id | items in one group share a cooldown (`potion`, `bandage`, `food`) |
| `cooldown` | 0 | seconds before the group can be used again |
| `cast_time` | 0 | seconds standing still; moving 0.5 m, losing health or a stun interrupts it, and nothing is used up |
| `use` | `any` | `any`, `combat` (only in a fight) or `out_of_combat` |
| `heal`, `mana`, `stamina` | 0 | restored when it lands (heal shows as a combat number) |
| `apply_status` | `[]` | status ids put on the user |
| `clear_status` | `[]` | status ids removed; `"harmful"` removes every harmful status |

It must do something (restore, apply or clear), and its status ids must exist. On the server
(`GameServerConsumables.cpp`) `UseItem` on a bag slot with a consumable checks the rules, starts
the cast or uses it at once, and takes one from the stack when it lands; abilities can't be cast
during it. Cooldowns are kept per player and group and aren't saved. A quest item's `UseItem`
still opens its quest dialog. In the bag, double-click or right-click > Use; drag it (or
right-click > Add to action bar) onto the action bar to use it with a key. A running cooldown goes
to the client in `CharacterState.cooldowns` with the ability cooldowns, under
`itemCooldownHash(group)` (the hash of `item:<group>`), so the bar can draw the sweep with no new
message. The tooltip lists what it restores, grants and cures, its cast time, combat rule and
cooldown.

### Bank

Stage 9 (`items/Bank.h`, `sim/GameServerBank.cpp`). Every character has a personal bank: two tabs
of 36 slots to start, and two more for gold (`game.json` `bank.tab_prices`, 500 and 2500). A
**banker** is a vendor with `"bank": true`. Bankers stand in every adventurers' guild (walled
towns, cities, desert towns, snow villages) and in the mountain hold's hall, and `--dev-vendors`
puts one near spawn. Talking to one opens the bank, and walking more than 7 m away closes it.

While it's open, `BankMove` moves, splits, merges or swaps between bag and bank slots (bank refs
are 1000 + index), `BankDeposit` puts a whole bag stack into the bank (topping up stacks first),
and `BankBuyTab` buys the next tab. The server sends the whole bank in `BankState` after every
change ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md#bank-messages-v16)). Bank items are saved as
inventory rows at refs 1000+, and the tab count in `characters.bank_tabs` (schema v5), so banked
gear keeps its uid.

**The window** (`screens/bank.json`, `ui/BankUi.cpp`) opens on the left with the inventory beside
it. Its tab buttons switch tabs (tabs not bought yet are greyed, and **Buy tab (N g)** asks before
spending). Drag between bank and bag to move (shift: half a stack). Double click a bag slot to
deposit it and a bank slot to withdraw it (onto a stack of the same kind with room, else the first
empty bag slot). Right click offers **Deposit in bank**, **Withdraw** and **Withdraw half**.
**Esc** or the close button closes it.

### Durability

Stage 9. Every `GearInstance` has `durability` 0-100. Each death takes `death_loss` (10) from every
equipped piece. At 0 the piece is **broken**: it stays equipped and visible, but
`Inventory::equipped()` leaves it out, so it gives no stats, affixes, glow or script hooks. The
server says "Your Iron Sword broke. A smith can repair it."

**Repairs:** vendors with `"repairs": true` (the Master Smith, Ore and Ingots in every market and
hold hall, and the Outpost Trader) show **Repair all (N g)** in their window, and a worn piece's
right-click menu offers **Repair (N g)** while one is open (`VendorRepair`, 74). One piece costs
`ceil(value × lost / 100 × repair_rate)` gold, at least 1. `repair_rate` is 0.25.

**Off switch:** `game.json` `"durability": { "enabled": false }`. Then gear never wears, saved
gear loads whole, and tooltips and slots show nothing about it.

**In the UI:** tooltips show "Durability 70 / 100" (or "Broken: ..."), and a worn slot's corner
shows the percentage, or "Broken". Durability travels in the slot encoding (protocol v16) and is
saved in `inventory.durability` (schema v5).

### Mounts

Stage 15 milestone 9 (`GameServerMount.cpp`). A mount is a **Bridle**: an item in the `mount`
category whose `mount` block names a riding status. Using it from the bag or the action bar
summons the mount; using any Bridle while riding gets off at once. The Bridle is kept.

```json
{ "id": "bridle_warhorse", "name": "Warhorse Bridle", "category": "mount", "max_stack": 1, "value": 1000,
  "mount": { "status": "warhorse", "level": 20 } }
```

The riding status (`assets/data/statuses/statuses.json`) carries the speed and the look. It isn't
harmful and lasts until you get off (any `duration` is ignored):

```json
{ "id": "warhorse", "name": "Warhorse", "harmful": false, "percent": { "move_speed": 1.0 },
  "mount": { "model": "horse", "color": "#3A2A22", "saddle": 1.05, "scale": 1.1 } }
```

- **Summoning:** `cast_time` seconds (2) standing still, out of combat, on foot in the overworld,
  not swimming or climbing, at the Bridle's `level`. Moving or being hit interrupts it, as with
  consumables.
- **Riding:** `move_speed` goes up by the status's percent. You can't climb (the movement code
  stops it on both sides) or gather.
- **Getting off:** using a Bridle; being hit; attacking or casting anything; swimming; entering a
  dungeon or any realm but the overworld; dying.
- **Seen by others:** `EntityAppearance.mount` (protocol v26) is the riding status's id hash. The
  client draws its `model` under the rider in its `color`, at `scale`, and seats the rider
  `saddle × scale` metres up, playing `riding_loop` (for now the pose of
  `sitting_idle_loop`, resting on the horse's back). The rider's legs don't walk.
- **The checks:** a Bridle names a status with a `mount` look; a `mount` look is never harmful.

| Bridle | Speed | Level | Where from |
|---|---|---|---|
| Riding Horse | +60% | 1 | the Stablemaster, 800 gold |
| Warhorse | +100% | 20 | the Stablemaster, 4 000 gold (level 20 to buy) |
| Frost Charger | +100% | 20 | the Frozen Barrow's Heroic, about 1 in 10 (`frost_wight_heroic_mount`) |
| Clockwork Strider | +80% | 10 | the Artificer at Friendly, 2 500 gold, one in stock |

**The Stablemaster** stands at the gate of the **stables** (`stamps/towns/stables`, a stand-in
copied from the horse ranch until the art agent's part comes), in the south-east quarter of every
walled town, city and desert town. Bridles bought from a store sink their gold as `mounts`
([SOCIAL.md](SOCIAL.md#gold-in-and-out)). He buys Bridles back at 30% of their value.

**Gold by level** (Stage 16 milestone 12, `test_gold_by_level.cpp`): a bot takes quests open to its
level in any order, loots everything it kills and sells it all to whoever pays best. It buys
nothing, and doesn't do dungeons, bounties, rares, gathering or crafting, which pay on top. Six runs, three
going from quest to quest and three with five more kills on the way to each:

| Level | Gold made | Of it: quests / coins from kills / sales |
|---|---|---|
| 10 | 430-660 | 0-300 / 95-290 / 130-240 |
| 20 | 2 050-2 350 | 140-930 / 630-1 130 / 640-910 |
| 30 | 6 100-6 800 | 570-2 890 / 1 730-3 310 / 1 770-2 400 |

It could pay for the Riding Horse at level 11-13, and for the Warhorse as well at 27-28: later than
the level 10 and 20 the prices were set for in Stage 15.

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
| Refine | per recipe | inputs → outputs (ore + coal → ingot at a forge, log → planks by hand, hide → leather at a workbench, meat at a campfire, potions at an alchemy table) |
| Craft part | workbench | part + material → `part:material`; costs `part.cost` × the material's item; the material's category must be allowed |
| Assemble | workbench | gear template + one part per required slot (optional slots may stay empty) → a new `GearInstance` |
| Upgrade | forge | +1 level (max 5); costs `2 + level` × the first part's material item |
| Affix | runeforge | consumes a rune; at most 2 affixes, no duplicates, respects the affix's `slots` |

### Add-ins

Stage 10 ([STAGE_10.md](stages/STAGE_10.md), milestone 10). A recipe may take optional
**add-ins**: extra items that turn its first output into a **variant** of it.

```json
{ "id": "brew_healing", "inputs": [ ... ], "outputs": [ { "item": "minor_healing_potion", "count": 1 } ],
  "add_in_slots": 2, "add_ins": [ { "item": "ruby", "count": 1, "variant": "potent" },
                                  { "item": "amethyst_shard", "count": 1, "variant": "clarifying" } ] }
```

The output item lists its variants. Only consumables have them, and their bonuses add to what the
consumable does:

```json
"variants": { "potent": { "name": "Potent", "heal": 40 }, "clarifying": { "name": "Clarifying", "mana": 25 } }
```

| Field | Default | Notes |
|---|---|---|
| recipe `add_ins[]` | `[]` | `item`, `count` (1..64), `variant` (one the first output has); each item once |
| recipe `add_in_slots` | 1 with add-ins, else 0 | how many add-ins one craft may take: 0..3, at most the number of `add_ins` |
| item `variants.<id>` | | `name` (put in front of the item's), `heal`, `mana`, `stamina` (added), `apply_status` (more statuses). Ids are 1..24 characters without `+` |

`Refine` takes the add-in item ids after the recipe id (strs). The server refuses an item that is
not an add-in of the recipe, the same add-in twice, or more than `add_in_slots`; then it takes
the inputs and the add-ins and makes the first output with the variant. Several add-ins make one
variant string, sorted and joined with `+`: ruby and amethyst make a
`minor_healing_potion:clarifying+potent`, "Clarifying Potent Minor Healing Potion" (heals 100,
restores 25 mana). Variant stacks are kept apart from plain ones. Using one applies its bonuses
and takes it, not a plain one. The action bar uses plain ones first. Recipe inputs are always
plain items.

Shipped: healing potions (ruby: Potent, +40 health; amethyst: Clarifying, +25 mana; both at
once), cooked meat (wildflower: Herbed, +40 stamina), stamina tonics (apple: Sweetened, +30
stamina). In the crafting window each add-in is a toggle on its recipe card, and the output line
shows the variant's name.

## Stats

```
gear   = (gear.stats + Σ parts (part.stats × material.multiplier + material.bonus)) × (1 + 0.08 × upgrade)
         + Σ affix.flat
player = (game.json player_stats + Σ gear + Σ set.flat) × (1 + Σ affix.percent + Σ set.percent)
         then Lua modifyStats hooks of equipped gear and affix scripts (equipment order),
         then of the set bonuses worn (Stage 14, below)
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
- **Props** (workbench, forge, runeforge, campfire, lantern): click it in the crafting menu (the
  hammer on the right of the HUD, or B) to arm it, then left-click to place against the face under the cursor (crosshair in first person), **X** to pick it back up. Placement needs air,
  flat solid ground, reach, nobody standing there, at most 8 props per player, and at least 2 m
  outside every POI footprint. Only the owner can pick a prop up. On partial-height or ramp
  terrain (most gentle ground) the prop takes the partial's place, standing on the full block
  beneath it; the ghost outline shows where, and picking the prop up restores the ground (or the
  plant it replaced).
- Every world change goes out as a small `BlockUpdate` (ADR-0013).

## Rolled gear

Stage 11. `bq/items/GearRoller` makes one finished piece for a slot, a level and one or two
**stat focuses**, out of the same templates, parts, materials, upgrades and affixes crafted gear
uses: a rolled piece is ordinary gear (same wire and save format) and can be upgraded, repaired
and given runes like any other. The same arguments and seed give the same piece. The
**Artificer** uses it; loot and Stage 12's Artificers Guild can too.

| Focus | Stats |
|---|---|
| Might | `damage`, `attack_speed`, `crit_chance` |
| Guard | `armor`, `max_health`, `block_power`, `ward`, `dot_resist` |
| Arcane | `spell_power`, `max_mana`, `mana_regen`, `healing_power` |
| Swift | `move_speed`, `jump_power`, `max_stamina`, `stamina_regen`, `sprint_cost`, `climb_cost` |
| Craft | `gather_speed`, `light_radius` |

A part, material or affix **touches** a focus when it gives one of those stats (an affix with a
`focus` list touches just those: the scripted Prospector's and Woodsman's are Craft, Lifedrinker
is Might). The roll, for a slot among weapon, offhand, helm, chest, legs, boots, ring and amulet:

- **Template:** one for the slot, never a pickaxe, whose required parts can all be made; those
  with a part touching the focus are preferred (an Arcane weapon is a staff).
- **Parts:** for each part slot, a part touching the focus if one fits; an optional slot is
  filled when its part touches the focus, otherwise half the time.
- **Material:** never a relic. The **tier cap** is 1 below level 5 and one more every 5 levels
  (tier 2 at 5, 3 at 10, 4 at 15, 5 at 20). The material comes from the top two tiers under the
  cap (the best there is below if none), preferring one whose bonus touches the focus. A part
  nothing under the cap makes (a gem setting at level 1) takes the lowest tier that does.
- **Upgrade:** 0 to level / 6 (at most +5).
- **Affixes:** one, two from level 10, allowed in the slot; those touching the focus first.

**The Artificer** (an npc with `"artificer": true`; the Artificers Guild's) stands in every
adventurers' guild hall. Its dialog offers **Commission**, which opens a window: pick what to make
and one or two focuses, then hand over an **Artificer's Voucher** (`game.json` `artificer.voucher`;
bounty contracts pay them, [QUESTS.md](QUESTS.md#bounty-contracts)). The piece is made at the
player's level and goes to the bag. Refusals: "You need Artificer's Voucher", "Pick what to make",
"Pick one or two focuses", "Make room in your bag first", "Too far away". `artificer.png` shows the
window ([GAME_UI.md](GAME_UI.md)). Stage 13: it is a merchant too, with a **Trade** button for
runes, gems and affixed gear ([SOCIAL.md](SOCIAL.md#merchants)).

Stage 11 also added six stat affixes so every focus has some: **Keen** (+0.04 crit), **Brutal**
(+3 damage), **Stalwart** (+3 armour), **Hale** (+20 health), **Sage's** (+4 spell power) and
**Wellspring** (+25 % mana regen). No runes give them yet; only the roller does.

Stage 14 milestone 8 added **of Fortitude** (+0.1 `dot_resist`, [COMBAT.md](COMBAT.md#damage-over-time))
for the off hand, helm, chest, legs and boots; it counts for Guard. An affix whose name starts
with "of " goes after the gear's name (a Stalwart Iron Helm of Fortitude), the others before.

Tests: `test_items.cpp` rolls every slot, focus pair and a spread of levels against the shipped
items (valid parts and materials, the tier cap, upgrades, affix counts and slots, the same piece
for the same seed) and checks that the focus steers the template, gem and affixes;
`test_factions.cpp` commissions over ENet (port 27314): the dialog flag, each refusal, a staff
for an Arcane weapon at level 12, a full bag, and range.

## Gear sets

Stage 14 milestone 9. A set (`assets/data/items/sets.json`) is a **set affix** ("of the Vigilant")
and **bonuses** for how many pieces carrying it are worn: one each, broken ones not counted
(`setPieces`). Every bonus whose `pieces` is reached adds its `flat` stats before percentages and
its `percent` to them; a bonus `script` gets `modifyStats` (context `set`, `pieces`, `bonus`)
after the gear and affix hooks, and `tooltip`.

- **Where pieces come from:** only the Artificer. Commission with a set picked (from the set's
  `level`, 20) takes the set's **seal** in place of the voucher; the piece carries the set's affix
  first and, from level 10, one more rolled affix. Only the set affix's slots can be made
  ("The Vigilant set has no piece for that slot"; below the level: "The Vigilant set needs level
  20"). Seals drop from level 20 and higher creatures: the Barrow King (`barrow_king_spoils`, one in
  14 per roll for each) and, from milestone 10, the level 21-30 creatures (`remote_drops` and
  `deep_drops`, one in 20 per roll for each;
  [AI_AND_NAVIGATION.md](AI_AND_NAVIGATION.md#wandering-mobs)).
- **Never otherwise:** the roller doesn't pick set affixes for ordinary pieces, runes can't name
  them (load error), and `applyAffix` refuses them.
- **The tooltip** names the set, the pieces you wear, and each bonus, "(active)" when reached.
- **Scripts (milestone 11):** Vigilant's 4-piece bonus also gives +2 armour for every 100 health
  (`scripts/sets/vigilant_4.lua`), Devout's +2 healing power for every 100 mana
  (`devout_4.lua`). A bonus script's `onDamageDealt` runs as gear's does. The Editor's Classes tab
  edits `sets.json` ([TOOLS_EDITOR.md](TOOLS_EDITOR.md#classes-tab)).

| Set | Affix (each piece) | Slots | 2 pieces | 4 pieces |
|---|---|---|---|---|
| Vigilant (Fighter) | +2 armour, +10 health | off hand, helm, chest, legs, boots | +6 armour | +10 % health, +0.1 DoT resist, +2 armour per 100 health |
| Magus (Mage) | +2 spell power, +10 mana | weapon, helm, chest, ring, amulet | +6 spell power | +25 % mana regen, +0.03 crit |
| Devout (Healer) | +3 healing power, +10 mana | off hand, helm, chest, legs, amulet | +6 healing power | +25 health, +20 % mana regen, +2 healing power per 100 mana |
| Shadow (Rogue) | +0.01 crit, +1 damage | weapon, helm, chest, legs, boots, ring | +0.04 crit | +8 % attack speed, +5 % move speed |

Tests: `test_items.cpp` (small data: parsing, the sorted bonuses, every load error, pieces worn and
broken, the 2 and 4 piece bonuses with flat before percent, runes, the roller; and the shipped
sets: slots, stats, seals, the Barrow King's loot, names, four Vigilant pieces);
`test_factions.cpp` over ENet (port 27355): the level, seal, slot and set refusals, two Vigilant
pieces for two seals, an ordinary piece still for a voucher, and the 2-piece armour on the server
and in the client's stats. Milestone 11: the two bonus scripts, only at four pieces (`test_items`).

## Shipped content notes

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

**Cooking and alchemy (Stage 9):** a campfire cooks **Raw Meat** (wolves, brutes) and **Apples**
into food; an **Alchemy Table** (workbench: planks, clay, wildflowers) brews potions from **Clay
Vials** (forge: clay and coal) with wildflowers, plus an amethyst shard for mana or flax for the
stamina tonic. Linen makes bandages at a workbench. General Goods sells the ingredients, the
table and the cheap consumables.

**The guides' worked example (Stage 8):** wolves drop **Wolf Pelts** (`wolf_drops`); two refine
into **Wolf Leather** at a workbench, a tier 2 **hide** material (multiplier 1.2, +0.05 attack
speed). The **Hide Wrap** grip part takes any hide, and the sword's hilt slot accepts it.

## UI

The inventory (**I**), crafting (**C**) and Actions (**K**) windows, the action bar and the HUD
are game UI screens since Stage 6B ([GAME_UI.md](GAME_UI.md)); Dear ImGui is only for Dev debug
windows. Crafting previews use the same shared calculator as the server, and the server checks
every request again.

- **Action bar** (ADR-0015): 12 buttons (1–9, 0, -, =) for actions, abilities and consumables
  (Stage 9), kept per character by the server. A new bar is Auto Attack, the class's abilities and
  Interact; a saved bar without Auto Attack gets it at load. Placeables don't go on it: the
  **crafting menu** (hammer, right of the HUD, B) lists the ones in the bag with counts, arms one
  on a click, and has Pick Up. A consumable button shows how many are
  in the bag and its group's cooldown sweep, and uses one from the smallest stack.
- Debug (station labels in the F3 Debug window, on by default): labels over stations, campfires
  and lanterns within 16 m; stations are green when in crafting reach. The client counts as a
  station the workbench, forge and runeforge plus every block a recipe names as its `station`.

## Testing aids (Dev servers)

- `--starter-kit`: every player joins with materials, stations and two runes (the crafting menu
  then lists the six placeables), cooking and brewing ingredients and a few
  consumables. `--spawn-stations` puts a workbench, forge, runeforge, campfire and alchemy table
  just ahead of the player.
- `--demo-gear`: every player joins wearing a full set in one of three material schemes (visual
  QA, load testing appearance data). Stage 14: also a dagger, a bow and a staff in the bag, and four
  of each set's seal for the Artificer.
- `--no-hot-reload`: don't watch `assets:/scripts`.
