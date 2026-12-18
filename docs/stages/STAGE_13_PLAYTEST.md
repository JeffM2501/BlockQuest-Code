# Stage 13 play test: economy

**Goal:** check the [Definition of Done](STAGE_13.md) by hand.
- **Merchants:** where loot is sold matters. A pawn shop buys anything cheaply, specialty stores
  pay more for their own goods, a wholesaler pays more for full stacks, and the Artificer trades
  in magic.
- **The player market:** players sell to each other at Brokers, on rented Bazaar stalls and
  through a Consigner, all one market searchable at any Broker.
- **The Merchant Guild** keeps the market stocked and priced.
- **Mail** brings proceeds and unsold goods back.
- **Restarts:** everything survives one.

About ninety minutes; the market sections need **two clients**.

**Setup:**
- `play_test.bat` (Dev build, starter kit, stations, dev merchants, a Broker and Dev commands).
  It starts a client called `Tester`; keep it for section M.
- **Use two new characters for sections A-L**, so their listings, stalls and mailboxes start
  empty. With the server from `play_test.bat` running, start two more clients yourself:
  `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Cora` and the
  same with `--name Dain`. Close `Tester` meanwhile, or leave it standing.
- **Near spawn:** south-west of spawn stand the Outpost Trader, the Shrine Keeper (Temple), the
  Banker and the Temple Priest. The **Broker** is just past the Priest (`--dev-broker`, new).
  The stations a few metres north include a mailbox.
- **Towns:** use F3, **World**, **Next POI >** until a walled town or city. Merchants stand in its
  **market square**: General Goods, Ore and Ingots, Tailor and Tanner, Jeweler, and in cities
  the Pawnbroker and Alchemist. In walled towns those two are in a quarter. The rest are in the
  quarters:
  - the smithy (Master Smith);
  - the **warehouse** (Wholesaler);
  - the **broker's office** (Broker);
  - the **Bazaar**: 4 stalls in walled towns, 8 in cities, with the Steward's booth, where the
    Bazaar Steward and the Consigner stand;
  - the adventurers' guild (the Artificer's bench).
- **F3 Dev panel:** **+1000 gold** and **Rep Hostile ... Rep Exalted**. **Dev commands** in
  chat: `/market tick` runs the Merchant Guild at once; `/economy` shows gold made and sunk.
- **Keys:** **E** talk or open, **I** bag, **Enter** chat. Right-click a bag stack for one or half.

Record each step as Pass / Fail / Notes.

## A. Selling where it pays

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | As Cora, at a town's General Goods: open Sell | Only consumables, props and misc are listed; the hide and ores are not ("Nothing in your bag that this merchant buys" if that's all you carry) | |
| A2 | At the Pawnbroker: Sell | Everything is listed, at 0.2 of its value; under the hide, "Tailor and Tanner pays ... g"; under the ores, Ore and Ingots or the Wholesaler | |
| A3 | Sell one hide (shift) at the Pawnbroker, then one at the Tailor and Tanner | The tailor pays about two and a half times as much | |
| A4 | At the Alchemist: Sell | Wildflower, potions and the clay vial at 0.5; the Buy tab has potions, vials, wildflowers, the two potion recipes and the alchemy table | |
| A5 | At the Master Smith: Sell an iron sword (Dev **Level 10** and craft one, or `play_test.bat gear`) and an ore | Both at 0.5; something it buys but doesn't prefer (a plank) at 0.35 | |

## B. The pawn shop's shelf

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Sell something at the Pawnbroker; open Buy back | It's there at what you got for it | |
| B2 | Buy it back | It returns to the bag for that price | |
| B3 | Optional (an hour): sell a thing and wait an hour | It appears in the Pawnbroker's Buy tab, after the shop's own stock, at twice what was paid, for 24 hours; buying it takes it off for everyone | |

## C. The wholesaler

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | At the Wholesaler: Sell with 24 iron ore | The stack is priced above 0.3 each (the rate rises toward 0.45 for a full stack); one ore (shift) sells at 0.3 | |
| C2 | Buy tab | Bundles of 20 to 100, each with its discount (10% off per 20 past the first, at most 30%), and the bulk terms | |
| C3 | Dev **+1000 gold**; buy the 100 bundle | Charged the discounted price | |
| C4 | Sell what you bought back | You get less than you paid (no gold from buying and selling back) | |

## D. The Artificer's Trade tab

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | At the Artificer's bench (adventurers' guild): talk | Trade beside Commission | |
| D2 | Trade, Sell with a rune and a gem | 0.55 of their value at Neutral (the Artificer prefers both) | |
| D3 | Dev **Rep Exalted** (Artificers), Sell again | More: 0.70 at Exalted. The Buy tab shows the Friendly and Honored goods unlocked | |
| D4 | Dev **Rep Neutral**; P, World Guilds tab, Artificers | Each tier lists its sell bonus | |

## E. The Broker (at spawn)

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | As Cora, E on the Broker past the Priest | The Broker window, My Listings (empty); "0 of 20 listings" | |
| E2 | Sell tab: pick the hide; 4 of them, 40 gold, 3 days | The fee (1% a day, at least 1 gold) and what you'd get after the 5% cut; List it lists it, and the fee leaves your gold | |
| E3 | Try a price of 0, then 11000000 | At 0, List it stays greyed; at 11000000 it's refused: "Price it from 1 to 10000000 gold" | |
| E4 | List 3 more things (coal, clay, an apple) | My Listings shows all four, soonest to run out first | |
| E5 | As Dain at the same Broker: Browse, search `hide` | Cora's hide: seller, time left, 40 for the lot and 10 each, Buy | |
| E6 | Kind: Materials; Sort: Cheapest each; Highest price 20 | The filters narrow it; the coal and clay show, the hide (40) doesn't | |
| E7 | Dain buys the hide | 40 gold leaves Dain; the hide is in his bag. Cora sees "Sold: Hide x4 for 38 gold" in chat; her mailbox has the letter from The Broker with 38 gold | |
| E8 | Cora lists coal; Dain searches it. Cora cancels it, then Dain presses Buy | Cora gets the coal back (not the fee); Dain is told "Already sold" | |
| E9 | Dain, Sell tab: pick hide | Recent prices: Cora's sale (40 for 4) with when | |
| E10 | Press Search 7 times quickly | The sixth or seventh says "You're sending those too fast: wait a moment"; a second later searching works again | |
| E11 | Walk 8 m away | The window closes | |

## F. Brokers in towns

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | In a town, find the broker's office (the hold: its great hall) and talk to the Broker | The same window | |
| F2 | Search for Cora's coal and clay | Found: the market is one, server-wide | |

## G. Bazaar stalls

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | As Cora (Dev **+1000 gold**), in a walled town or city, find the Bazaar; talk to the Bazaar Steward | The town's stalls (free ones with Rent), the days to rent for (1-7), 40 gold a day | |
| G2 | Rent one for 2 days | 80 gold gone; a Stall Merchant appears behind it; the sign shows "Cora" (others still read "For Rent") | |
| G3 | Stock it from the bag: a sword or a part, and a potion | They stand on the counter: the gear as its model turning slowly, the potion as its icon on a card | |
| G4 | As Dain: E on the Stall Merchant | The stall's goods with Buy; buy the potion | |
| G5 | | Dain has it; Cora gets the price less 2% by mail from The Bazaar; the counter loses it | |
| G6 | Dain at a Broker searches for the sword | Found, marked "at Stall n, <town>"; its button reads "At stall"; buying there says to buy it at the stall | |
| G7 | Cora: Renew 3 days, then 3 more | The first works; the second is refused: "Rent is paid at most 7 days ahead" | |
| G8 | Give up | The stall is free, the merchant leaves, the sign reads "For Rent", and its goods come by mail ("Closed: ..." from The Bazaar) | |

## H. Consignment

| # | Do | Expect | Result |
|---|---|---|---|
| H1 | As Cora at the Consigner (beside the Steward): Your Goods, leave the clay for 30 | No fee; it's listed | |
| H2 | As Dain: For Sale | The clay, cheapest each first; buy it. Cora gets 30 less 15% by mail from The Consigner | |
| H3 | Cora leaves 10 things, then an eleventh | The eleventh is refused: the most allowed is 10 | |
| H4 | At a Broker, search one of them | Marked "at the Consigner, <town>"; Cancel there says to take it back from the Consigner | |
| H5 | Take one back at the Consigner | It returns to the bag | |

## I. The Merchant Guild and the gold ledger

| # | Do | Expect | Result |
|---|---|---|---|
| I1 | `/market tick` | It says what it did: lots posted and bought. A Broker search now finds "Merchant Guild" lots of ores, logs, ingots, potions and more, near their value × 1.5 | |
| I2 | Dain buys a Guild lot | The gold leaves Dain; no letter goes anywhere (the Guild's takings leave the game) | |
| I3 | Cora lists 10 iron ore at a bargain (well under the Guild's own price); `/market tick` | The Guild buys it: "Sold: Iron Ore x10 ..." from The Broker, the price less the cut | |
| I4 | `/economy` | Gold made and sunk since the start and this hour, by source: dev, market_fees, market_cuts, stall_rent, npc_market, vendors; the online purses; what the Guild spent today | |

## J. Mail

| # | Do | Expect | Result |
|---|---|---|---|
| J1 | Fill Dain's bag; buy something at the Broker | "Bought ...: it went to your mailbox, your bag is full"; the item waits in a letter | |
| J2 | Close Cora's client. Dain buys one of her listings. Start Cora again | At login: an unread letter; the gold is in it | |

## K. Scripts

| # | Do | Expect | Result |
|---|---|---|---|
| K1 | Save the script below as `assets/scripts/temple_stores.lua`. Say `!stock` in chat | The server reloads it; a Broker search finds "Temple Stores" selling 5 healing potions under the Guild's price. Buying them posts another lot. Delete the file afterwards | |

```lua
-- Play test K1: the temple keeps potions on the market (docs/SOCIAL.md#scripting-the-market).
local function stock()
  local ref = bq.market.reference("minor_healing_potion") or 20
  bq.market.post("Temple Stores", "minor_healing_potion", 5, math.floor(ref * 5 * 0.9))
end
bq.events.on("OnChat", function(e) if e.text == "!stock" then stock() end end)
bq.events.on("OnMarketSale", function(e) if e.seller == "Temple Stores" then stock() end end)
```

## L. A restart

| # | Do | Expect | Result |
|---|---|---|---|
| L1 | With Broker listings, a rented stall with goods, consigned goods, an unclaimed letter and some sales: close the server window and run `play_test.bat` again | The listings, the stall (its merchant, sign and counter when you come near), the consigned goods, the letter and the recent prices are as you left them | |
| L2 | Try to join as `#merchant_guild` | Refused: the name is kept for the market | |

## M. Upgrading an old save

| # | Do | Expect | Result |
|---|---|---|---|
| M1 | Join as `Tester` (the character from earlier stages) | It loads (schema v13 → v16 in the server log): no listings or stall; items, gold, companies and mail as before | |

## N. The Editor

| # | Do | Expect | Result |
|---|---|---|---|
| N1 | `Editor.exe --selftest` | The Stage 13 checks pass: the Market and Vendors tabs open, save and reopen the shipped files, and refuse bad data. (`playtest.json` fails on a quest the art agent is writing; that's known) | |
| N2 | Market tab (`data/market/npc_market.json`) | The basket: each item's lot, daily amount, value, starting price and a lot's price; add, remove, reorder | |
| N3 | Vendors tab, the Tailor and Tanner | Sell rate, markup, prefers (cloth and hide ticked) and the prefer rate 0.50; "The game loads this file" | |
| N4 | Town tab, open `city`, lay it out | A pawn shop, an alchemist stall, a warehouse, a broker's office and a Bazaar of 8 stalls with the Steward's booth, with no "overlaps another part" in the script log | |

## Issues found

| Section | What happened | Fixed? |
|---|---|---|
| | | |
