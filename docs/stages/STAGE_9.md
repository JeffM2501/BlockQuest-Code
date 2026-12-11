# Stage 9: Sustain and storage

**Definition of Done:** a solo player can carry potions and food, cook at a campfire and brew at
an alchemy table, use either from the bag or the action bar with a visible cooldown, keep spare
materials and gear in a personal bank in any town, and see their gear wear down on death until a
smith repairs it. Everything survives a server restart.

> **Done** (code and tests). All seven milestones landed; the hand check of the Definition of Done
> is [STAGE_9_PLAYTEST.md](STAGE_9_PLAYTEST.md), not yet played.

Source: `working _docs/mmorpg-features-plan.md` (in the workspace, outside this repo) §3.1, §3.2, §5.3.

**Decisions with the project owner:**
- The bank starts at 72 slots (two tabs of 36) and players can buy more tabs with gold, up to
  four, as a gold sink.
- Durability is on by default; `game.json` can turn it off for a server.
- Consumable cooldowns are server state only and are not saved: a restart clears them.

## Milestones

| # | Milestone | State |
|---|---|---|
| 1 | Consumable data and server use (cooldown groups, combat rules, cast time, effects) | done |
| 2 | Consumables on the action bar and in the bag UI: stack count, cooldown sweep, tooltips | done |
| 3 | Cooking (campfire) and alchemy (alchemy table) stations and recipes; starter content | done |
| 4 | Bank storage: schema v5, `BankOpen` / `BankMove` / `BankState`, banker NPC, tab purchase | done |
| 5 | Bank UI (`screens/bank.json`), quick transfer with the inventory window | done |
| 6 | Durability: `GearInstance` field, wire + save, loss on death, stats off at 0, Repair at smiths | done |
| 7 | Playtest and wrap-up (`STAGE_9_PLAYTEST.md`, docs) | done (play test to run) |

## Milestone 1: consumables on the server

> **Done.** The fields are in
> [ITEMS_AND_CRAFTING.md](../ITEMS_AND_CRAFTING.md#consumables) and the engineering guide's item
> table.

- **Data:** `ItemCategory::Consumable` and `ConsumableDef` (`items/ItemData`). The loader refuses
  a consumable without a `consumable` block, the block on any other category, an unknown `use`,
  negative amounts and an item that does nothing. `loadGameContent` checks the status ids.
- **Server** (`sim/GameServerConsumables.cpp`): `UseItem` on a consumable bag slot goes to
  `useConsumable`; anything else still goes to quests. It refuses when dead, stunned, already using
  an item or casting, on cooldown, or in / out of combat against `use`. A cast time is a pending
  use that `tickConsumables` finishes, or interrupts when the player moves 0.5 m, loses health or
  is stunned; nothing is used up and no cooldown starts. Abilities can't be cast during one.
- **Content:** `items/consumables.json` (minor healing and mana potions and a stamina tonic share
  the `potion` cooldown; linen bandage; cooked meat and baked apple are `out_of_combat` food that
  gives the new `well_fed` status). The dev starter kit carries potions, bandages and meat.
- **Client:** double-click or right-click > Use in the bag. Action bar, cooldown sweep and
  tooltips are milestone 2.
- **Tests:** `test_consumables_loopback.cpp` (data rules; over ENet: potion in combat, shared
  potion cooldown, food refused in combat and eaten with its cast time and buff, a bandage
  interrupted by moving and by damage then landing, a cure clearing harmful statuses).

## Milestone 2: consumables on the action bar

> **Done.**

- **Bar rules** (`items/ActionBar.cpp`): an `item` button may hold a consumable as well as a
  placeable. The default bar is unchanged (placeables only); players drag consumables on.
- **Cooldowns to the client:** no protocol change. The server sends `CharacterState` when an item
  cooldown starts, and lists running consumable cooldowns next to the ability ones under
  `itemCooldownHash(group)`. The client already counts those down.
- **HUD** (`ui/HudUi.cpp`, `ClientGameplay.cpp`): pressing a consumable button sends `UseItem` for
  the smallest stack; the button shows the bag count and the group's cooldown sweep, and its
  tooltip what the item does. Bag slots drop onto the bar; the bag's right-click menu offers
  "Add to action bar" (and "Place" only for placeables).
- **Tooltips:** `ClientApp::consumableLines` (restores, grants with the status's duration and
  description, cures, cast time, combat rule, cooldown and shared group), in the bag and on the bar.
- **UI shot:** the `--ui-screenshot` sample puts a healing potion on the bar part way through its
  cooldown.
- **Tests:** `test_action_bar` (a consumable is a valid bar item), `test_consumables_loopback`
  (the potion cooldown reaches the client with its total and the time left).

## Milestone 3: cooking and alchemy

> **Done.**

- **Stations:** a campfire is the cooking station, and the new **alchemy table** (block 87, item
  `alchemy_table`, made at a workbench from planks, clay and wildflowers, or bought at General
  Goods for 45) is the alchemy station. Both are ordinary recipe `station` blocks, so no new
  crafting code. Its textures reuse `slate_tiles` and `workbench_side` until the art pass.
- **Recipes** (`recipes.json`): cook meat and bake apples at a campfire; brew healing and mana
  potions and stamina tonics at an alchemy table; linen bandages at a workbench; clay vials (the
  potion bottle) at a forge. Every shipped consumable now has a recipe (a test checks this).
- **New ingredients:** **Raw Meat** (wolves and brutes drop it), **Apple** and **Clay Vial**
  (General Goods sells them). General Goods also sells the cheap consumables and buys
  consumables; the Outpost Trader sells food, bandages and a few potions.
- **Client stations come from the data:** the nearby-station scan used to be a fixed list of
  three blocks; now it's the fixed actions' stations plus every recipe's `station`, so a new
  station block needs no code.
- **Messages:** "needs an alchemy table within 4 blocks" / "Needs a campfire nearby"
  (`stationPhrase`, which also fixes "a alchemy_table").
- **Play tests:** `--spawn-stations` now also places a campfire and an alchemy table, and the
  starter kit adds an alchemy table and cooking and brewing ingredients.
- **Tests:** `test_consumables_loopback` (every consumable has a recipe at a real station; cooking
  and brewing are refused away from the station and work next to it), `test_gather` (the
  play-test stations include the new two).

**Not done:** town craft halls don't place alchemy tables yet (their stamps are art work). The
Refine tab lists every recipe in one list; filtering by station would help as recipes grow.

## Milestone 4: bank storage

> **Done** (server side; the window is milestone 5).

- **Container** (`items/Bank.h`): `Bank` holds four tabs' worth of slots and knows how many are
  usable. `moveContents` moves, splits, merges (up to the max stack) and swaps between any two
  slots; the bank actions use it for bag ↔ bank and bank ↔ bank.
- **Protocol v16:** actions `BankOpen` (110), `BankMove` (111), `BankBuyTab` (112), `BankClose`
  (113) and `BankDeposit` (114, one-click deposit, for the quick transfer in milestone 5);
  `BankState` (72) carries the whole bank after every change, and banker 0 closes the window.
- **Server** (`GameServerBank.cpp`): a banker is a vendor with `"bank": true`, so `Talk` and
  `VendorOpen` on one open the bank. The window closes beyond 7 m, on death and when changing
  realm. Tabs cost 500 and 2500 gold (`game.json` `bank`), and buying one saves at once.
- **Saving (schema v5):** `characters.bank_tabs`; bank items are inventory rows at refs 1000+, so
  `maxGearUid` still sees banked gear and no second table is needed.
- **Bankers in towns:** a `banker` anchor in the adventurers' guild (every walled town type) and
  the mountain hold's hall; `--dev-vendors` adds one at (-12.5, 4.5) next to the other two.
- **Client:** decodes `BankState` and keeps it (`m_game.bank`); there's no window yet, so talking
  to a banker in the game shows nothing until milestone 5.
- **Tests:** `test_bank.cpp`: moving rules, tabs, the message round trip; bank rows and tabs
  through the database; over ENet a banker opening the bank, deposit, withdraw, move within the
  bank, refusals, buying both tabs and walking away; the bank over a server restart.
  `test_social_loopback` and `test_quest_loopback` now expect three dev vendors.

## Milestone 5: the bank window

> **Done.**

- **Screen** (`assets/ui/screens/bank.json`): title with slots used, four tab buttons (only as
  many as the server allows; unbought ones greyed), **Buy tab (N g)**, a 4 x 9 slot grid for the
  current tab, a hint and gold.
- **Binding** (`ui/BankUi.cpp`): `BankState` opens it and the inventory next to it; a new banker
  starts on tab 1. Bank slots are named `bank.<ref>` so drags between bank and bag work both
  ways (shift: half a stack). Double click moves a slot across: from the bag it sends
  `BankDeposit`, from the bank a `BankMove` onto a bag stack of the same kind with room, else the
  first empty slot. Right click: **Withdraw**, **Withdraw half** in the bank, **Deposit in bank**
  in the bag. Buying a tab asks first. **Esc** and the close button send `BankClose`.
- **Inventory changes:** while the bank is open, double clicking a bag slot deposits it instead of
  equipping or using it; the bin ignores bank slots.
- **UI shot:** `--ui-screenshot` writes `bank.png` (three tabs bought, the fourth for 2500, a few
  stacks on tab 1, with the inventory).

**Not done:** dropping onto a tab button to move something to that tab, and sorting.

## Milestone 6: durability

> **Done.**

- **Data:** `GearInstance::durability` (0-100, `broken()` at 0); `game.json` `durability`
  (`enabled`, `death_loss` 10, `repair_rate` 0.25); vendor `"repairs": true` on the Master
  Smith, Ore and Ingots (every market stall and hold hall, so every town) and the Outpost Trader.
- **Broken gear counts for nothing** by one change: `Inventory::equipped()` skips it, and stats,
  affix percentages, glow, `hasAffix` and the gear and affix hooks all go through it. Appearance
  and weapon type use `gearAt`, so broken gear still shows and still decides the basic attack.
- **Wear** (`GameServer::wearOnDeath`): every death takes `death_loss` from each equipped piece
  and names what broke. Duels don't kill, so they don't wear.
- **Repair** (`VendorRepair`, 74): one piece or everything worn and carried, all or nothing on
  gold; `repairCost` = value × lost share × rate, at least 1. `VendorStock.repairRate` tells the
  client a vendor repairs.
- **Wire and save** (folded into protocol v16 and schema v5, both new in this stage): a `u8` after
  the gear upgrade; `inventory.durability`. With durability off, saved gear loads whole.
- **Client:** tooltip line, "NN%" or "Broken" in the slot corner, **Repair all (N g)** in the vendor
  window, **Repair (N g)** in the inventory's right-click menu while a smith's window is open. The
  UI shot shows worn boots, a broken ring and the repair button.
- **Tests:** `test_durability.cpp`: broken gear gives no stats but still shows; repair costs; the
  wire (and an out-of-range value refused) and the save; over ENet a death wearing gear, a piece
  breaking and its stats going, and a repair bringing everything back.

## Milestone 7: wrap-up

**Play test:** [STAGE_9_PLAYTEST.md](STAGE_9_PLAYTEST.md) checks the Definition of Done by hand:
consumables and their cooldowns, cooking and brewing, the bank (window, transfers, tabs, a town
banker), durability (wear, breaking, repairs, the off switch), a restart, and an old save upgrading
from schema v4. A character saved before Stage 9 keeps its bag, so the script uses a new name for
the new starter items.

**Wire and save versions:** protocol v16 and schema v5 each cover everything new in this stage
(bank and durability), since neither was released in between. Old saves migrate; old clients are
refused with `VersionMismatch`.

**`play_test.bat`:** its notes mention the new stations and the Banker. Nothing else changed: the
dev merchants and spawn stations it already turns on now include them.

**Found on the way:** `peekType` accepts message ids by range, so a new message type has to widen
the range too, or every decode of it fails.

**Found on the way:** `run_tests.ps1` builds and runs Debug; after an asset change such as a new
item category, the stale Debug binaries fail to load content until they are rebuilt.
