# Stage 13: Economy

**Definition of Done:** selling loot depends on where it's sold. A pawn shop in every town buys
anything, cheaply. Specialty stores pay more for their own kind of goods: smiths for weapons and
armour, the alchemist for herbs and potions, the tailor for cloth and hides. A wholesaler pays
more for full stacks of raw goods. The Artificers Guild buys and sells magical goods. Players
sell to each other three ways. A **Broker** in every town lists goods server-wide for a fee and
a cut. A rented **Bazaar stall** shows a player's priced goods on its counter in the market
square. A **consigner** takes goods to sell for a cut. All three are one market, searchable at
any Broker, and NPC buyers and sellers keep it stocked and priced within limits the server sets.
Proceeds and unsold goods come back by mail, every sale is all or nothing, and only one buyer
gets an item. Everything survives a server restart.

> **Done** (2026-12-18). The plan was approved on 2026-12-16. Play test:
> [STAGE_13_PLAYTEST.md](STAGE_13_PLAYTEST.md).

Source: `working _docs/mmorpg-features-plan.md` (in the workspace, outside this repo) §4.2
(layered economy). The plan's Stage 12 was split ([STAGE_12.md](STAGE_12.md#notes-for-stage-13)):
community became Stage 12, and this is the economy. Classes and Content becomes 14, Online
Readiness 15.

**Decisions with the project owner** (recorded in Stage 12):
- **NPC vendor channels:** a pawn shop (buys anything, low rates), specialty stores (pay more for
  their kind: smiths for weapons and armour, alchemists for herbs, tailors for cloth), a
  wholesaler (bulk raw materials and stacks), and the Artificers Guild as the magic merchant.
- **Player selling, all three channels:** Brokers in every town (list for a fee, a cut on sale;
  search by category, tier, slot, level and name; server-wide), rented Bazaar stalls in the
  market district that show a player's priced goods in-world, and consignment with a Bazaar npc
  for a cut. One `market_listings` store behind all three.
- **NPC market participation, bounded:** a periodic tick posts and buys goods within price and
  volume limits in `game.json`, so a small server has prices and stock; a server flag turns it
  off.
- **Mail carries it:** sale proceeds and expired listings arrive by mail (Stage 12 milestone 3).

## What's there now

- **Merchants** ([SOCIAL.md](../SOCIAL.md#merchants)): eleven vendors in
  `assets/data/vendors/vendors.json`. Each `buys` whole categories (material, refined, rune,
  prop, misc, part, gear) at one `sell_rate` (0.3-0.4). The general store and the outpost trader
  buy nearly everything at 0.3-0.35, so where loot is sold doesn't matter.
- **Values** (`itemValue`): item `value` (defaults by category), parts from their material, gear
  from its parts, upgrades and affixes.
- **Trade categories** (`tradeCategory`): gear, part, or the item's category. Nothing finer: an
  iron sword and a leather cap are both `gear`, flax and copper ore both `material`.
- **Mail** delivers system letters with gold and items (`bq.mail.send`, the company estate), so
  proceeds and returns need no new delivery path.
- **Town markets** (`market` district): the general, metal, tailor and jeweler stalls and the
  biome chains' quest stalls round a square ([TOWNS.md](../TOWNS.md#districts-and-parts)).
- **Versions:** protocol v19, save schema v13.

## Proposed defaults (change in `game.json` or the data files)

**Trade kinds.** A finer label than the category, so a store can prefer some goods:
- **Gear** by slot: `weapon` (main and off hand, bows, staves), `armour` (head, chest, legs,
  hands, feet, shields), `tool` (picks, axes), `jewellery` (rings, neck).
- **Stacks** by the material's category (`metal`, `wood`, `hide`, `cloth`, `gem`), plus item
  `tags` in the data: `herb` (wildflower, glowcap and any later herbs), `potion`, `food`,
  `magic` (runes, gems, cores, bone dust, vouchers).
- Every item still has its category, so a vendor's `buys` keeps working unchanged.

**NPC vendor channels.** Vendors gain `prefers` (kinds) and `prefer_rate`; what they buy but
don't prefer stays at `sell_rate`:

| Channel | Where | Buys | Pays | Sells |
|---|---|---|---|---|
| **Pawn shop** (new, `pawnbroker`) | `pawn_shop` part, every town's market | everything | 0.20 | a few odds and ends, and what players sold it (resold at 2× after an hour, for 24 h) |
| **General store** | market stall (exists) | consumables, props, misc | 0.30 | supplies, as now |
| **Smith** (`smith_trainer`) | smithy (exists) | metal, weapons, armour, tools | 0.50 preferred, 0.35 other | as now, plus repairs |
| **Metal merchant** | market stall (exists) | ore, ingots | 0.45 preferred | as now |
| **Tailor** | market stall (exists) | cloth, hide, cloth and leather armour | 0.50 preferred | as now |
| **Alchemist** (new, `alchemist`) | `stall_alchemist` part, walled towns and cities | herbs, potions, vials | 0.50 preferred | potions, vials, recipe scrolls |
| **Jeweler** | market stall (exists) | gems, jewellery | 0.50 preferred | as now |
| **Wholesaler** (new, `wholesaler`) | `warehouse` part, cities and walled towns | raw and refined materials only | 0.30, rising to 0.45 for a full stack | materials in bulk (20-100), 10% off per 20 |
| **Artificer** (Stage 11, gains a Trade tab) | adventurers' halls | runes, gems, cores, gear with affixes | 0.55, plus the Artificers' standing discount | runes and magical materials, some only at Honored and up |
| **Outpost trader** | the outpost | everything | 0.30 | unchanged: there is no town nearby |

The general store stops buying gear and materials, so the pawn shop is the buy-anything
channel. The sell window says where a thing would fetch more ("The tailor pays more for this").

**Player selling.** One market (`market_listings`), three channels:

| | **Broker** | **Bazaar stall** | **Consignment** |
|---|---|---|---|
| Where | a Broker in every town (`broker_office`, market district) | a rented stall in a walled town's or city's market | the Consigner at the Bazaar |
| Who can buy | anyone at any Broker | anyone at that stall | anyone at that Consigner |
| Up front | 1% of the price a day (at least 1 gold), not refunded | rent: 40 gold a day, 1 to 7 days ahead | nothing |
| On sale | 5% | 2% | 15% |
| Lasts | 1, 3 or 7 days (default 3) | while the rent is paid | 7 days |
| Limit | 20 listings per character | 12 slots per stall, one stall per character | 10 items per character per town |

- **Search** (at any Broker): name, category, kind, tier, slot, level range, price range;
  sorted by price, newest or time left; 50 rows a page. Stall and consignment goods show too,
  marked with their town, to buy there.
- **Buying:** the price comes out of the buyer's gold and the item goes to their bag (or by mail
  when the bag is full), in one transaction. Two buyers for one item: the first wins, the second
  is told "Already sold".
- **Proceeds:** the price less the cut arrives by mail ("Sold: Iron Sword, 240 gold"), from the
  Broker, the Bazaar or the Consigner.
- **Expiry:** an unsold item comes back by mail. Cancelling a Broker listing returns the item, not
  the fee. Lapsed stall rent returns the stall's goods by mail.
- **Prices:** a listing's price is 1 to 10 000 000 gold. The window shows the last 10 sale prices
  of the same item (median and range) to price against.
- **Stalls in the world:** each `bazaar_stall` part (4 in a walled town, 8 in a city, round the
  market square) has a counter with display spots and a sign. A rented stall's **stall merchant**
  (hired with the rent) stands behind it, the sign shows the renter's name, and up to 12 of its
  goods sit on the counter as item models. Pressing E on the stall merchant opens the stall's
  window; the renter can stock it there or from a Bazaar Steward.
- **Bazaar Steward** (`bazaar_steward`, one per Bazaar) rents stalls, renews and gives them up.

**NPC market participation.**
- **Reference price** per item: its `value` × 1.5 to start, then the median of its last 20
  player sales, kept within 0.5× to 3× its value.
- **NPC sellers:** every 10 minutes, the market posts goods from a basket in
  `assets/data/market/npc_market.json` (materials, refined goods, consumables, a few parts) at
  0.9× to 1.3× the reference price, at most `daily_volume` of each item a day, listed by
  "Merchant Guild" at Brokers for 3 days. Unsold NPC goods vanish.
- **NPC buyers:** every 10 minutes, the market buys player Broker listings priced at or below
  0.8× the reference price (only items in the basket), at most `daily_gold` per server day
  (default 5 000) and `daily_volume` per item. That gold is new to the economy, so the limits
  keep it small.
- **Off:** `market.npc.enabled = false` in `game.json`; Dev servers have a `/market tick` to run
  one at once.

**Gold sinks.** Broker fees and cuts, stall rent, consignment cuts, and the pawn shop's spread.
The server log and CSV gain gold made and gold sunk per hour, so a balance problem shows.

**Versions:** protocol v20 for the whole stage. Save schema: v14 `vendor_resale` (the pawn
shop's shelf, milestone 2), v15 `market_listings` and `market_sales` (price history), v16
`bazaar_stalls`.

## Milestones

| # | Milestone | State |
|---|---|---|
| 1 | Trade kinds and specialty stores: item `tags`, `tradeKinds`, vendor `prefers` and `prefer_rate`, "pays more" hints in the sell window | done |
| 2 | The pawn shop and the alchemist: `pawnbroker` and `alchemist` vendors, `pawn_shop` and `stall_alchemist` town parts, the pawn shop reselling what it bought, the narrowed general store | done |
| 3 | The wholesaler: bulk sell rates by stack size, bulk stock with quantity discounts, the `warehouse` part | done |
| 4 | The Artificer's Trade tab: magical goods bought and sold, affixed gear at a better rate, standing locks | done |
| 5 | The market on the server: schema v15 `market_listings` and `market_sales`, listing, cancelling, buying, expiry, fees and cuts, mail for proceeds and returns, one transaction each, the first buyer wins | done |
| 6 | Brokers and the Broker window: the `broker` npc and `broker_office` part, search with filters and pages, listing from the bag, My Listings, recent prices | done |
| 7 | Bazaar stalls: schema v16 `bazaar_stalls`, the `bazaar_stall` part, the Bazaar Steward, rent, the hired stall merchant, stocking a stall, buying at one | done |
| 8 | Stalls in the world: goods on the counter as item models, the sign with the renter's name, stall goods in Broker search | done |
| 9 | Consignment: the Consigner, leaving goods, the cut, buying there, consignment goods in Broker search | done |
| 10 | The NPC market: reference prices, NPC sellers and buyers on a tick, the basket and limits, the off flag, `/market tick` | done |
| 11 | Gold in and out: gold made and sunk per hour in the log and the server CSV, a Dev `/economy` summary | done |
| 12 | Lua and the Editor: events (`OnMarketSale`, `OnListingExpired`), `bq.market` (read prices, post as a named NPC seller), vendor `prefers` and the basket in the Editor; the self-test checks the new data | done |
| 13 | Scale: 128 bots listing, searching and buying over ENet; rate limits on search and listing; the buy race; search cost on a large market | done |
| 14 | Playtest and wrap-up (`STAGE_13_PLAYTEST.md`, docs) | done |

## Milestone 1: Trade kinds and specialty stores

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#merchants).

- **Data:** items gain `tags` (ores `metal`, logs `wood`, pelts and hide `hide`, flax `cloth`,
  wildflower `herb`, food `food`, potions `potion`, the clay vial `alchemy`). Vendors gain
  `prefers` and `prefer_rate`, checked at load. The smith, metal merchant, tailor, jeweler,
  carpenter, enchanter and innkeeper prefer their own goods (0.45-0.5); the smith's and
  carpenter's other rates drop from 0.4 to 0.35.
- **Shared** (`Inventory.h`): `tradeKinds`, `merchantRate`, `sellPriceEach` and
  `bestMerchantFor`, used by the server's `VendorSell`, the Sell tab and the bag's Sell menu.
- **Wire:** protocol v20: `VendorStock` gains `prefers` and `preferRate`.
- **Client:** the Sell tab prices with the preferred rate and says under an item's name which
  merchant pays more for it. `--ui-screenshot` adds `vendor_sell`.
- **Moved to milestone 2:** narrowing the general store, so towns keep a buy-anything merchant
  until the pawn shop opens.
- **Tests:** `test_economy.cpp` (new): trade kinds, every store's rates, who pays most, load
  checks, the `VendorStock` round trip.

## Milestone 2: The pawn shop and the alchemist

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#merchants), [TOWNS.md](../TOWNS.md#districts-and-parts).

- **Data:** the `pawnbroker` (buys anything at 0.2; sells lanterns, campfire kits and bandages;
  `resale`) and the `alchemist` (herbs, potions and vials at 0.5; sells potions, vials,
  wildflowers, the two potion recipes and the alchemy table). The general store now buys only
  consumables, props and misc, at 0.3.
- **Town parts:** `pawn_shop` (from `stall_general`, blue cloth) and `stall_alchemist` (from
  `stall_jeweler`, green cloth), for the art agent to restyle. Cities swap their second general
  store and jeweler for them; snow villages add a pawn shop round the square; walled and desert
  towns, whose squares are full, place them in a quarter; the mountain hold's great hall gains a
  pawnbroker anchor.
- **Server:** the resale shelf per pawn shop, listed after the shop's stock;
  `VendorBuy` checks the price the buyer saw; buying back takes a thing off the shelf, and a
  resold thing leaves its seller's buy back.
- **Save:** schema v14 `vendor_resale`: each shop's shelf by its place (vendor id and post),
  written with the character rows, so a sale and its shelf are saved together; a shop takes its
  shelf back as it spawns, less what ran out while the server was down.
- **Tests:** `test_economy.cpp`: the new rates and the narrowed general store, resale checks at
  load; over ENet (port 27330) a test pawn shop with quick timings: the delay, the price, a stale
  price refused, a sale taking it from the seller's buy back, a buy back before the shelf, the
  limit, expiry. A shelf round trips through the store (stacks, gear, times; empty deletes) and,
  over ENet (ports 27331-27332), survives two restarts: bought things stay gone, things that ran
  out while the server was down are dropped, and another shop's shelf is untouched.
  `test_towns.cpp`: every town type places a pawnbroker, and walled towns and cities an alchemist.

## Milestone 3: The wholesaler

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#merchants), [TOWNS.md](../TOWNS.md#districts-and-parts).

- **Data:** vendor `bulk` (`sell_rate`, `per`, `step`, `most`); a vendor with it may not sell
  below what it pays (markup × (1 - most) × 0.5, the deepest standing discount allowed, must
  stay above its best rate), so buying in bulk and selling back never makes gold. The
  `wholesaler` buys raw and refined materials at 0.3, rising evenly to 0.45 for a full stack,
  and sells ore, coal, logs, clay, planks, linen and leather in bundles of 20 to 100, 10% off
  per 20 past the first, at most 30%.
- **Shared:** `bulkSellRate`, `bulkDiscount` and `vendorPays` (`Inventory.h`); `bestMerchantFor`
  counts the stack, so the Sell tab's "pays more" hint points to the wholesaler for a full stack.
- **Server:** the sell rate for the stack as sold; listed prices carry the discount for one
  purchase, and `VendorBuy` takes it off everything bought at once (shift: five bundles).
- **Protocol:** `VendorStock` gains `bulkRate`, `bulkPer`, `bulkStep` and `bulkMost` (v20).
- **Client:** the Buy tab shows each bundle's discount and the bulk terms; the Sell tab prices
  each stack at its bulk rate.
- **Town part:** `warehouse` (from `barn`, for the art agent to restyle), in a quarter of
  cities and walled towns.
- **Tests:** `test_economy.cpp`: the rate and discount curves, the shipped wholesaler, `bulk`
  checks at load (the no-arbitrage rule included), `VendorStock` with the bulk terms; over ENet
  (port 27333) a whole stack sold at its bulk rate, one ore at the base rate, listed prices, and
  five bundles bought at 30% off. `test_towns.cpp`: walled towns and cities place a wholesaler.

## Milestone 4: The Artificer's Trade tab

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#merchants), [FACTIONS.md](../FACTIONS.md#world-guilds).

- **Data:** an `artificer` vendor on the `artificer` creature, so every Artificer's bench (the
  adventurers' guild halls and the holds' guildhalls) is a merchant too, with the Artificers
  Guild's standing. It buys runes, and prefers `rune`, `gem`, `magic` and `affixed` at 0.55. It
  sells runes, gems, bone dust and a sapphire focus gem, with the woodsman and prospector runes
  and the focus gem at Friendly, and the Lifedrinker rune and a Warden's Core at Honored. Bone
  dust, the Warden's Core and the Artificer's Voucher carry the `magic` tag.
- **Shared:** gear with affixes has the trade kind `affixed`, so an affixed sword sells best at
  the Artificer and a plain one still at the smith.
- **Standing pays:** a vendor with `standing_pays` adds the standing tier's discount to what it
  pays (the Artificer: 0.55 at Neutral, 0.70 at Exalted). At load, its best rate plus the
  largest tier discount must be at most 1 and below markup × (1 - that discount), so buying and
  selling back never makes gold (`standingPaysError`). The World Guilds tab lists the bonus at
  each tier.
- **Protocol:** `VendorStock` gains `payBonus` (v20).
- **Client:** the dialog offers Trade beside Commission; the Sell tab prices with the bonus and
  its hint says so.
- **Tests:** `test_economy.cpp`: the `affixed` and `magic` kinds, the shipped Artificer's rates,
  who pays most, its standing locks, `payBonus` on the wire, `standing_pays` checked at load;
  over ENet (port 27334) an affixed sword sold at Neutral, then at Exalted for 15% of value
  more, and the Honored rune unlocking.

## Milestone 5: The market on the server

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#the-market), [PERSISTENCE.md](../PERSISTENCE.md).

- **Data:** vendor `broker` (talking to it opens the market; no shipped Broker until milestone
  6); `game.json` `market`: `fee_per_day`, `fee_min`, `cut`, `days`, `default_days`,
  `max_listings`, `max_price`, with the defaults above.
- **Store (schema v15):** `market_listings` (one row per listing, its item in the shared item
  columns, the seller, price, fee, listed and expires) and `market_sales` (the newest 20 per
  market key). Both are written by `saveCharacters` in the character flush's transaction.
- **Server** (`GameServerMarket.cpp`): `MarketList`, `MarketCancel`, `MarketBuy` run the flush
  at once, so the gold, goods, letters and listing go in one transaction. The server is one
  thread: of two buyers, the first wins and the second is told "Already sold". Proceeds,
  cancelled goods that don't fit, goods bought into a full bag, and expired listings arrive by
  mail from The Broker. The sweep runs every 10 seconds.
- **Protocol:** `MarketState` (86); actions `MarketOpen`, `MarketSearch`, `MarketList`,
  `MarketCancel`, `MarketBuy`, `MarketClose` (157-162). Search here is by name only; filters,
  sorting and recent prices come with the Broker window (milestone 6).
- **Tests:** `test_economy.cpp`: the store, the terms, the `broker` flag and `MarketState`;
  over ENet (port 27335) listing, refusals, the fee, search, buying with the cut by mail, two
  buyers racing for one listing, cancelling and walking away; (port 27336) a restart with
  listings and price history kept, and a listing running out.
- **Later:** gold made and sunk per hour in the log and CSV came in milestone 11.

## Milestone 6: Brokers and the Broker window

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#the-broker-window), [TOWNS.md](../TOWNS.md).

- **Data:** vendor `broker` (Broker, `merchant_npc`); town part `broker_office` (a copy of
  `pawn_shop` with a `broker` anchor, for the art agent to restyle), placed in a quarter of
  every town type (in cities by the guilds and inns; in snow villages by the temple); the hold's
  great hall has a `broker` anchor beside the pawnbroker.
- **Server:** `MarketSearch` gains a trade category and kind, the slot, a tier range and a price
  range, and three orders; `tradeTier` (`Inventory.h`) gives an item's material tier.
  `MarketPrices` (163) puts the newest 10 sales of a bag item in `MarketState`.
- **Client:** the Broker window (Browse, My Listings, Sell) and the `broker`, `broker_mine` and
  `broker_sell` preview shots.
- **Tests:** `tradeTier`; the round trip; over ENet (port 27337) filters, orders, pages, refusals
  and recent prices; every town has a Broker.
- **Noticed:** with the city's office in its NE quarter, a city farm worker in the townsfolk
  test got stuck in its field at night (a stuck walker is moved only when no player is within
  48 blocks). The SE quarter doesn't trigger it; the pathing weakness is still there.

## Milestone 7: Bazaar stalls

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#bazaar-stalls), [PERSISTENCE.md](../PERSISTENCE.md).

- **Data:** vendors `bazaar_steward` (`"bazaar": true`) and `stall_merchant` (`"stall": true`);
  town parts `bazaar_stall` (a `stall_merchant` anchor) and `stall_steward`, both copies of
  `stall_general` for the art agent to restyle. They stand in a quarter (4 stalls in the NW of
  walled towns, 8 in the NE of cities), not round the square as planned: the squares are full.
  Other city quarters push a road pair just past the roads test's 60-block parallel limit, or
  strand the townsfolk test's farm worker (see milestone 6). `game.json`
  `market`: `stall_rent`, `stall_max_days`, `stall_slots`, `stall_cut`.
- **Store (schema v16):** `bazaar_stalls`; stall goods are `market_listings` on channel 1 that
  last while the rent is paid (the Broker sweep, search, limit and Cancel leave them alone).
- **Server:** a Steward finds its town's stalls in the town plan (`bazaarAt`), so every stall can
  be rented before it has woken. A stall's merchant is spawned on renting and when a rented
  stall's part wakes, and leaves when the stall closes. Rent runs out in the 10-second sweep.
- **Protocol:** `BazaarState` (87); actions `BazaarOpen` .. `BazaarClose` (164-171).
- **Client:** the Bazaar window, and the `bazaar` and `bazaar_stall` preview shots.
- **Tests:** the store, terms, flags and message; over ENet (port 27338) renting, renewing,
  stocking, buying, taking back, lapsing, giving up and walking away; (port 27339) a restart;
  stalls in walled towns and cities.

## Milestone 8: Stalls in the world

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#bazaar-stalls), [TOWNS.md](../TOWNS.md#bazaar-stalls-in-the-world).

- **Data:** the `bazaar_stall` part gains `custom` markers: 5 `stall_display` (the counter's
  cells) and a `stall_sign`. A restyled stall keeps them (the towns test checks).
- **Server:** every second, each player in the overworld gets the rented stalls within 160 m
  (`StallShow`) when what they would get changed. A Broker search includes stall goods, with
  where they're sold and the rent's time left; buying one there is refused with the stall's name.
- **Protocol:** `StallShow` (88); `MarketState` rows gain `where`. Still v20.
- **Client:** the sign shows the renter's name ("For Rent" when free), baked like the town
  signposts; goods stand on the counter. Gear and parts are their own models, turning slowly.
  Anything else (only parts and gear have models) is its icon on a card, cut out by a new alpha
  test in `sign.frag`, or a colour swatch when it has no icon. The Broker window marks stall
  goods and their button reads "At stall". `--stall-demo` stocks the stalls offline for
  screenshots.
- **Tests:** the message and the row round trip; over ENet (port 27340) what is shown as a stall
  is rented, stocked, bought from, left and given up, and stall goods in a Broker search;
  every stall part has its counter and sign.

## Milestone 9: Consignment

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#consignment).

- **Data:** vendor `consigner` (`"consign": true`), standing beside the Steward in the
  `stall_steward` booth (the Steward moves one cell over). A part of its own would have changed
  the quarters' layouts, which the roads and townsfolk tests are sensitive to (milestone 7).
  `game.json` `market`: `consign_cut`, `consign_days`, `consign_max`.
- **Server:** consigned goods are `market_listings` on channel 2, place `consign@<town>`, the
  town being the Bazaar the Consigner stands in (`bazaarAt`). They expire in the market's sweep,
  back by mail from The Consigner. Broker search finds them, marked; buying and cancelling them
  there is refused with where to go. No schema change.
- **Protocol:** `ConsignState` (89); actions `ConsignOpen` .. `ConsignClose` (172-176). Still v20.
- **Client:** the Consigner window (For Sale, Your Goods), and the `consign` and `consign_mine`
  preview shots.
- **Tests:** terms, flag and message; over ENet (port 27341) leaving, the limit, buying, Broker
  search, another town, taking back and expiry; a Consigner in walled towns and cities.

## Milestone 10: The NPC market

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#the-npc-market).

- **Data:** `assets/data/market/npc_market.json`, a basket of 22: ores, logs, hide, flax,
  wildflower, ingots, planks, leather, linen, vials, potions, bandages, cooked meat, and oak hilts,
  linen linings and copper blades. Checked at load (`bq/items/NpcMarket`). `game.json`
  `market.npc`: the proposed defaults above.
- **Server:** the Merchant Guild runs every `interval` from the market tick: it buys bargains
  first, then posts. Its listings are ordinary Broker listings (seller `#merchant_guild`), so
  search, buying and saving need nothing new; they vanish unsold. The day's totals are kept in
  memory, so a restart starts the day again (at most one more day's gold). No schema change.
- **Protocol:** dev action `DevMarketTick` (177), `/market tick`. Still v20.
- **Tests:** the reference price, basket and terms; over ENet (port 27342) posting, the lot
  limit, buying from and selling to the Guild, the gold cap, expiry and `/market tick`.

## Milestone 11: Gold in and out

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#gold-in-and-out).

- **Server:** a gold ledger (`bq/sim/GoldLedger`) tallies gold made and sunk by source.
  `giveGold` and `takeGold` take the source or sink; without one the gold is moving between
  players and isn't counted. Every hour the server logs the hour's tally (`economy`).
- **CSV:** the server stats CSV gains `gold_made` and `gold_sunk` a second.
- **Dev:** `/economy` (`DevEconomy`, 178): since the start, this hour, the last hour, and the
  online purses. Still v20; no schema change.
- **Not counted:** gold that a letter can't carry past the mail's limit, and the day's totals are
  in memory only (a restart starts them again).
- **Tests:** the ledger's sums, text and hours; over ENet (port 27343) Dev gold, a listing fee,
  a sale's cut, buying from the Guild and `/economy`.

## Milestone 12: Lua and the Editor

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#scripting-the-market),
> [TOOLS_EDITOR.md](../TOOLS_EDITOR.md#market-tab).

- **Lua:** `OnMarketSale` (every sale, the Guild's buying too) and `OnListingExpired`;
  `bq.market.reference`, `sales`, `post` (as a named NPC seller), `cancel` and `listings`
  (`GameServerMarketApi.cpp`).
- **NPC sellers** are any seller account starting with `#`: their takings sink and their goods
  vanish unsold, like the Guild's. Joining with a name that starts with `#` is refused, which
  also closes a gap from milestone 10 (a player called `#merchant_guild`).
- **Editor:** the Market tab (the basket) and the Vendors tab (sell rate, markup, prefers and the
  prefer rate), with the game's own checks (`bq/edit/TradeDocuments`, `TradeTools`).
- **Self-test:** both tabs open, save and reopen the shipped files with no problems, and refuse
  bad data.
- **Tests:** over ENet (port 27344) the Lua functions and events. Still v20; no schema change.

## Milestone 13: Scale

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#market-limits); the load test:
> [LOAD_TESTING.md](../LOAD_TESTING.md#market).

- **Allowances:** searches (and recent prices) 5 at once, refilling one a second; listings (at a
  Broker, a stall or a Consigner) 10 at once, refilling one every 2 s (`game.json` `market`
  `search_burst`, `search_every`, `list_burst`, `list_every`). A refused request costs nothing.
- **Search cost:** listings come and go through `putListing` and `dropListing`, which keep flat
  search rows with each item's name, kinds, tier, slot and key worked out once, and each seller's
  Broker listing count. A search walks the rows and orders only up to the page asked for. On
  10 000 listings in the Dev build the average search went from 0.77 ms (with the details cached
  per listing in a hash map) to 0.21 ms; the first version, which worked them out every search,
  took about 10 ms for the first search of a large market.
- **The buy race** needed no change: one thread, so the first buyer wins and the rest are told
  "Already sold". The tests and the load test race many buyers for one listing and check no gold
  is lost or made but the Broker's cut.
- **Measured:** `market_searches`, `market_search_ms`, `market_search_max_ms` and `market_bytes`
  in the stats CSV, and `market search` and `market per player` target lines in the summary.
- **Load test (`--market-load` on the server, `--market` on the bots):** 10 000 seeded listings,
  the market from anywhere, gold to buy with; bots search, list and buy, and 16 race for one
  listing every 20 s.

Results, 128 bots for 120 s, Release, `-Port 27130` (dev machine):

| | without `-Market` | with `-Market` | target |
|---|---|---|---|
| tick avg / p99 | 8.44 / 19.68 ms | 9.71 / 20.43 ms | ≤ 10 / ≤ 25 |
| downstream per player | 16.40 KB/s | 17.04 KB/s | ≤ 32 |
| market search avg / slowest | | 0.30 / 1.35 ms (4 317 searches) | ≤ 1 / ≤ 10 |
| market per player | | 0.71 KB/s, worst second 1.10 | ≤ 1.0, ≤ 8.0 |
| market | | 3 286 searches, 525 listed, 866 bought, 0 slowed down; 6 races, none sold twice | |

The first run, before the flat rows, missed two targets: search 1.21 ms average and the tick
11.20 ms (the market took 3 ms a tick in `messages`; now 1.06).

- **Tests:** `test_economy.cpp` on port 27345 (32 players over 10 000 listings): every listing
  found, pages in order, the price and gear filters, 31 searches at once, both allowances, two buy
  races (a player's listing and an NPC's), and `--market-load`. Still v20; no schema change.
- **Also:** the economy tests' harness crashed under doctest `-s` (its error message read
  `errors.front()` of an empty list); fixed.
- **Changed:** the milestone 6 search test searches back to back, so it raises its own search
  allowance; the allowance is tested on its own.

**Art (for the art agent):** the new town parts start as copies of existing ones to restyle:
`pawn_shop`, `stall_alchemist`, `warehouse`, `broker_office`, `stall_steward`, and `bazaar_stall` (keep its
`stall_display` and `stall_sign` markers on the counter and under the awning), plus npc looks for the pawnbroker, alchemist, wholesaler, Broker, Bazaar
Steward, Consigner and stall merchants.

**Tests:** specialty versus pawn shop rates; the wholesaler's bulk rates; listing, cancelling
and buying on each channel; two buyers racing for one item (one wins); expiry and lapsed rent
returning goods by mail; fees and cuts adding up; the NPC tick staying within its limits; and a
restart with listings, stalls and history in place.

## Milestone 14: wrap-up

**Play test:** [STAGE_13_PLAYTEST.md](STAGE_13_PLAYTEST.md) checks the Definition of Done by hand
with two new characters. It covers:
- **Merchants:** the narrowed general store, the pawn shop and its shelf, the specialty stores'
  rates and the "pays more" hint, the wholesaler's bulk rates and bundles, and the Artificer by
  standing.
- **The market:** listing, the fee, search filters, recent prices, buying, cancelling, "Already
  sold" and the search allowance at a Broker; Brokers in towns; renting, stocking, buying at and
  giving up a Bazaar stall; consignment.
- **The Merchant Guild** with `/market tick`, and `/economy`.
- **Mail:** proceeds and purchases by mail.
- **Scripts:** a script that posts goods.
- **Saves:** a restart, a refused `#` name, and an old save upgrading.
- **The Editor.**

**Wire and save versions:** protocol v20 covers the whole stage, as planned. The schema went to
v16 as planned: v14 `vendor_resale`, v15 `market_listings` and `market_sales`, v16
`bazaar_stalls`. A copy of a Stage 12 world (schema v13) loads and upgrades to v16. Old clients
are refused with `VersionMismatch`.

**Found while wrapping up:**
- **No market near spawn.** Every market step needed a walk to a town's broker's office.
  `--dev-broker` (Dev servers, on in `play_test.bat`) puts a Broker past the Temple Priest. It is
  its own flag, because many tests wait for the three dev merchants. `test_economy` checks it
  (port 27346).
- Milestone 13 found the economy tests' harness crashing under doctest `-s`; it was fixed there.

**`play_test.bat`:** passes `--dev-broker`, and its notes say where the Broker and the towns'
new merchants are, and name `/market tick` and `/economy`.

**The open questions were settled as proposed:**
- **Stall and consigned goods show in Broker search**, marked with where they're sold, and are
  bought there.
- **The Merchant Guild makes gold** when it buys, at most 5 000 a server day.
- **Specialty stores pay 0.5** for their own kind, against 0.2 at the pawn shop.

## Notes for Stage 14

**Stage 14: Classes** ([STAGE_14.md](STAGE_14.md)); content (mounts, fishing, dungeons, bosses,
group loot) is Stage 15 and Online Readiness Stage 16. Left from this stage:
- **Art:** the new town parts and npcs are copies for the art agent to restyle (listed under
  milestone 12): `pawn_shop`, `stall_alchemist`, `warehouse`, `broker_office`, `stall_steward`
  and `bazaar_stall`, and the new merchants' looks.
- **Bazaars stand in a quarter**, not round the market square as planned: the squares are full
  (milestone 7).
- **Pathing:** a city farm worker could get stuck in its field at night with the broker's office
  in the north-east quarter (milestone 6). The office moved; the weakness is still there.
- **In memory only:** the Merchant Guild's day totals and the gold ledger start again with the
  server (milestones 10-11).
- **The Editor's Vendors tab** saves `vendors.json` in its own layout, one line per vendor
  (milestone 12).
- **Content will add goods:** new classes and content will bring new items. Each needs a `value`,
  and its `tags` if a store should prefer it. Add basket entries in
  `assets/data/market/npc_market.json` for goods the Merchant Guild should trade.
