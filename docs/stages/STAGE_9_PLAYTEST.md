# Stage 9 play test: sustain and storage

**Goal:** check the [Definition of Done](STAGE_9.md) by hand. A solo player carries potions and
food, cooks at a campfire and brews at an alchemy table, and uses either from the bag or the
action bar with a visible cooldown. They keep spare things in a personal bank, and see their gear
wear down on death until a smith repairs it. Everything survives a server restart. About an hour.

**Setup:**
- `play_test.bat` (Dev build, starter kit, stations, dev merchants and Dev commands).
- **A character made before Stage 9 keeps its saved bag**, so it doesn't get the new starter items.
  Use a new name for sections A-E: with the server from `play_test.bat` running, start a second
  client yourself:
  `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Stage9`.
  Keep the old `Tester` for section G.
- Near spawn: a workbench, forge, runeforge, campfire and alchemy table a few metres north. South-west
  of spawn stand the Outpost Trader (sells food and potions, repairs) at (-6.5, 4.5), the Shrine
  Keeper, and the **Banker** at (-12.5, 4.5).
- F3 opens the Debug window (Dev commands: spawn creatures, levels).

Record each step as Pass / Fail / Notes.

## A. Consumables

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | Open the bag (I); hover a Minor Healing Potion, a Linen Bandage and Cooked Meat | Tooltips say what each restores or grants, the cast time, the combat rule and the cooldown (potions share one) | |
| A2 | Drag the potion onto an empty action-bar button | The button shows the potion and the bag count (5) | |
| A3 | Get hurt (spawn a brute with F3, let it hit you), press the potion's key | Health jumps by 60, the count drops to 4, and a 30 s sweep runs on the button. The mana potion and stamina tonic are on the same cooldown | |
| A4 | Press it again during the sweep | "isn't ready yet (Ns)", and nothing is used | |
| A5 | In the fight, double-click Cooked Meat | Refused: it can't be eaten in combat | |
| A6 | Out of combat, eat Cooked Meat and stand still for 2 s | "Using Cooked Meat..."; then Well Fed shows among your effects (more max health, mana regen) | |
| A7 | Start a bandage and walk away; start another and take a hit | Both are interrupted, with nothing used and no cooldown. Left alone, the third heals 45 | |

## B. Cooking and alchemy

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | Away from the stations, open crafting (C), Refine tab | Cooked Meat says "Needs a campfire nearby"; the potions say "Needs an alchemy table nearby" | |
| B2 | Stand by the campfire; cook Raw Meat and bake two Apples | Cooked Meat and a Baked Apple appear in the bag | |
| B3 | At the forge, make Clay Vials (2 clay + 1 coal gives 3) | 3 vials | |
| B4 | At the alchemy table, brew a healing potion, mana potions (makes 2) and a stamina tonic | Each brews from vials, wildflowers and amethyst or flax | |
| B5 | Craft an Alchemy Table at the workbench (planks, clay, wildflowers) and place it | It places like the other stations and brews | |
| B6 | Kill a wolf; open the Outpost Trader | Wolves sometimes drop Raw Meat; the trader sells food, bandages and potions | |

## C. The bank

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | Walk to the Banker and press E on them | The Bank window opens on the left, with the bag next to it: Tab 1 and Tab 2, then **Buy tab (500 g)** | |
| C2 | Double-click a bag stack | It goes into the bank (topping up a stack of the same kind first) | |
| C3 | Double-click a bank stack; drag one with shift held | The first comes back to the bag; shift moves half | |
| C4 | Drag between bank slots, and to Tab 2 | It moves; the "used" count stays right | |
| C5 | Right-click in the bag and in the bank | **Deposit in bank**, and **Withdraw** / **Withdraw half** | |
| C6 | Buy a tab without enough gold, then with enough (Dev: earn or trade gold) | Greyed out first. Then it asks before buying, Tab 3 opens and the button shows 2500 | |
| C7 | Walk more than 7 m away; open it again and press Esc | It closes both times | |
| C8 | Visit a town's adventurers' guild (or a mountain hold's hall) | A Banker stands there, with the same bank | |

## D. Durability

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | Wear some gear: run `play_test.bat gear` and join with another new name (as in Setup), or assemble a piece; hover it | "Durability 100 / 100" | |
| D2 | Die (spawn brutes); respawn | Every worn piece shows 90% in its slot corner; your stats are unchanged | |
| D3 | Keep dying until a piece reaches 0 | "Your ... broke. A smith can repair it." The slot says Broken, it still shows on your character, and its stats leave the Character window | |
| D4 | Open the Outpost Trader | **Repair all (N g)** in the header; right-click a worn piece in the bag: **Repair (N g)** | |
| D5 | Repair all | The gold goes, everything is back to 100, and the stats return | |
| D6 | Set `"durability": { "enabled": false }` in `assets/data/game.json`; restart the server and rejoin | Gear loads whole, tooltips say nothing about durability, and dying doesn't wear it. Put it back afterwards | |

## E. A restart keeps everything

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | With things in the bank, a bought tab, a worn piece and a potion on cooldown: close the server window and run `play_test.bat` again | The bank, its tabs and the worn piece's durability are as you left them. The potion cooldown is gone (not saved, by design) | |

## F. Upgrading an old save

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Join as `Tester` (the character from earlier stages) | It loads (database schema v4 → v5 in the server log), its gear is at 100 and its bank is empty with two tabs | |

## Issues found

| Section | What happened | Fixed? |
|---|---|---|
| | | |
