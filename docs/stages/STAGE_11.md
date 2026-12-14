# Stage 11: Living towns and narrative

**Definition of Done:** town NPCs keep daily schedules, with day and night staff swapping at
every service post so shops, inns and guild desks never close. Creatures and NPCs belong to
factions; a player's standing with each (Hostile to Exalted) rises and falls with what they do
and unlocks discounts, items, recipes and quests. Guards fight monsters near town and players
who are Hostile to the town; priests heal and cure. NPCs talk through branching dialogue.
Quests can belong to an organization (any of its staff gives and takes them), be overheard as
rumors, offer a choice of rewards, run on a timer, ask for an escort or a defence, and form
chains. Bounty boards offer rotating contracts paid in coin, reputation and Artificer vouchers,
which an Artificer turns into rolled gear of the type and stat focus the player picks. Each
biome has a quest chain from the starting levels to the cap. Everything survives a server
restart.

> **Done** (code and tests). All sixteen milestones landed; the hand check of the Definition of
> Done is [STAGE_11_PLAYTEST.md](STAGE_11_PLAYTEST.md), not yet played.

Source: `working _docs/mmorpg-features-plan.md` (in the workspace, outside this repo) §3.5, §4.4.

**Decisions with the project owner:**
- **Vouchers now:** bounties pay coin, reputation and Artificer vouchers. This stage builds a gear
  roller and an Artificer NPC who redeems a voucher for a chosen item type and stat focus; the
  Artificers Guild of Stage 12 builds on them.
- **Shifts at the post:** day and night staff swap at each service post (vendors, trainers,
  bankers, innkeepers, priests, Caravan Masters), so services never close. The off-shift NPC
  walks home or to the tavern. Townsfolk follow work, tavern and home routines.
- **Full biome chains:** a 4-6 quest chain for each biome (plains, forest, hills, desert, snow,
  mountains) and lead-in quests for the dungeons, on top of one showcase of each new quest
  feature.
- **Guards** attack monsters near town and players whose standing with the town's faction is
  Hostile; everyone else is left alone.

**Proposed defaults (change in `game.json` or the data files):**
- Standing runs from -3000 to +3000 per faction: Hostile below -1000, Neutral from -1000,
  Friendly from 500, Honored from 1500, Exalted from 2500. Everyone starts Neutral (0).
- Friendly and up get vendor discounts (5 / 10 / 15 %); a vendor item or recipe can require a tier.
- Shifts change at 06:00 and 18:00 game time; the incoming NPC walks to the post before the
  outgoing one leaves, so a post is never empty.
- Rumors: at most one every 3 minutes per player, never the same lead twice, heard within 8 m of
  townsfolk, a tavern or a market.
- Bounty contracts rotate once a game day; each board shows 3-5; each contract can be done once a
  rotation.
- A contract pays 1 voucher; an Artificer makes one piece of gear for 1 voucher, at the player's
  level, of the item type (weapon, armour slot, ring, amulet) and one or two stat categories the
  player picks; the values are rolled.
- Priests heal to full and clear harmful statuses for free, once a minute per player; no
  resurrection (there are no corpses to raise).

## Milestones

| # | Milestone | State |
|---|---|---|
| 1 | Factions: `data/factions/`, creature `faction`, a hostility matrix replacing the `npc` check in `hostile` | done |
| 2 | Reputation: schema v7 `character_reputation`, tiers, gains and losses, `RepState`, a Reputation tab | done |
| 3 | Reputation unlocks: vendor discounts, tier-gated vendor items and recipes, quests that need a tier | done |
| 4 | Active guards: posts and patrols, attacking hostile creatures and Hostile players near town, returning to post | done |
| 5 | Priest services: heal and cure in the priest's dialog, on a cooldown | done |
| 6 | NPC schedules and shifts: day and night staff at service posts, townsfolk work / tavern / home | done |
| 7 | Organization-backed quests: `{"org": id}` givers and turn-ins, NPC `org`, any on-duty member serves | done |
| 8 | Dialogue trees: `data/dialogue/`, conditions and actions, a dialogue window, NPCs that only talk | done |
| 9 | Rumors: overheard lines near townsfolk, taverns and markets that add leads, no repeats | done |
| 10 | Quest extensions: `choose_one` rewards, `time_limit_seconds`, chains with chapters in the log | done |
| 11 | Escort and defend objectives (Lua events), with a showcase quest each | done |
| 12 | Bounty boards: `bounty_board` block, Bounty Hunters, rotating repeatable contracts | done |
| 13 | Gear roller and Artificer vouchers: rolled gear by type, level and stat focus; redemption window | done |
| 14 | Editor: the Quests tab edits the new quest fields; dialogue and factions checked in the self-test | done |
| 15 | Content: a quest chain per biome and dungeon lead-ins | done |
| 16 | Playtest and wrap-up (`STAGE_11_PLAYTEST.md`, docs) | done (play test to run) |

## Milestone 1: factions

> **Done.** How it works: [FACTIONS.md](../FACTIONS.md).

- **Data:** `data/factions/factions.json` with nine factions (townsfolk, wild beasts, bandits,
  undead, training, and four guilds for later milestones); every creature names one.
- **Code:** `bq/combat/Factions` (`FactionDatabase`: a symmetric enemies matrix and each faction's
  attitude to players), loaded by `loadGameContent`, which refuses a creature naming an unknown
  faction. `Combatant::faction` is set at spawn.
- **Hostility:** `GameServer::hostile` asks the factions for a creature and a player, and the
  matrix for two creatures. npcs still stay out of every fight (guards fight in milestone 4), so
  nothing shipped behaves differently yet.
- **Client:** a target's name is green for anything that leaves players alone, by faction.
- **Tests:** `test_factions.cpp` (2 cases).

## Milestone 2: reputation

> **Done.** How it works: [FACTIONS.md](../FACTIONS.md#reputation).

- **Data:** `factions.json` gains `standing` (range and tiers: Hostile, Neutral, Friendly,
  Honored, Exalted), per-faction `reputation` (off for monsters) and `kill_reputation` (wolves,
  bandits and undead pay Townsfolk standing, and some Bounty Hunters or Mages Guild). Quests take
  `rewards.reputation`; the guard's two starter quests and the bandit's orders give Townsfolk
  standing.
- **Server** (`sim/GameServerReputation.cpp`): standings per player, changed by kills (everyone
  sharing the XP) and quest rewards, clamped, with a message on a new tier and
  `OnReputationChanged`. Dev action `SetReputation` (124) and F3 buttons per tier.
- **Wire and save:** protocol v18 (`RepState`, 77); schema v7 (`character_reputation`).
- **Client:** a Reputation tab in the character window; reputation in quest reward lines.
- **Tests:** two more cases in `test_factions.cpp` (port 27304, persistent with a restart).

## Milestone 3: reputation unlocks

> **Done.** How it works: [FACTIONS.md](../FACTIONS.md#what-reputation-unlocks).

- **Data:** standing tiers gain `discount` (Friendly 5 %, Honored 10 %, Exalted 15 %) and
  `service` (off at Hostile). Vendor entries take `requires` (a tier) and vendors an optional
  `faction`; the trainers' rarer recipe scrolls need Friendly with Townsfolk. Quests take
  `requires_standing`; the guard's new **The Guard's Trust** needs Friendly.
- **Server:** prices after the discount, locked wares refused, quests that need a tier neither
  offered nor accepted below it, and npcs of a faction the player is Hostile with refuse every
  service.
- **Wire:** `VendorStock` gains `locked` per item and `discount` (v18, extended in place).
- **Client:** the Buy tab shows the discount and a red "Requires Friendly" (full text in the
  tooltip) with Buy greyed out; npc "!" marks respect the tier.
- **Tests:** two more cases in `test_factions.cpp` (port 27305, with the dev vendors).

## Milestone 4: active guards

> **Done.** How it works: [FACTIONS.md](../FACTIONS.md#guards).

- **Data:** creatures take `guard` (an npc that fights); `town_guard` gets melee stats. Town types
  take `folk` `guards` / `guard_creatures`: 6 in a city, 3 in walled and desert towns, 2 in
  mountain holds and snow villages.
- **Server:** the hostility rule lets guards fight their faction's enemies and Hostile players.
  Creature AI can now target creatures (guards look round for monsters; monsters fight back). A
  creature's swing lands only on enemies. Guard posts at `npc_anchor` markers are spawners;
  patrolling guards walk the town graph and are replaced when they fall.
- **Client:** a guard's name is orange when you're Hostile to its faction.
- **Tests:** one more case in `test_factions.cpp` (port 27306); `test_townsfolk.cpp` counts the
  patrols.

## Milestone 5: priest services

> **Done.** How it works: [FACTIONS.md](../FACTIONS.md#priests).

- **Data:** creatures take `heals` (the Temple Priest has it); `game.json` `priests.cooldown_seconds`
  (60).
- **Server:** action `PriestHeal` (125): full health and mana, harmful statuses lifted, once a
  minute per player; nothing to mend uses no cooldown; Hostile players are refused.
- **Wire:** `QuestOffer` gains `heals` and `healReadyIn` (v18, extended in place).
- **Client:** a Heal button in the dialog, counting down while it waits; `priest.png` shot.
- **Tests:** one more case in `test_factions.cpp` (port 27307).

## Milestone 6: NPC schedules and shifts

> **Done.** How it works: [TOWNS.md](../TOWNS.md#shifts-and-routines).

- **Data:** `game.json` `shifts` (day from 06:00, night from 18:00, tavern until 22:00, a 90 s
  handover limit).
- **Server** (`sim/GameServerShifts.cpp`): every vendor, npc-anchor and Caravan Master post in a
  living town gets day and night staff. At a shift change the incoming one walks in and takes over
  (vendor stock, Caravan Master role, open windows close) before the outgoing one leaves; off-duty
  staff refuse service. Townsfolk walkers gained routines: pedestrians wander by day, go to the
  tavern in the evening and home at night; staff hold their post or go to the tavern or home.
- **Tests:** one more case in `test_townsfolk.cpp` (port 27263).

## Milestone 7: Organization-backed quests

> **Done.** How it works: [QUESTS.md](../QUESTS.md#organizations).

- **Data:** creatures gain `org` (an npc's organization, a faction with reputation). New faction
  `temple`; priests and shrine keepers work for it, enchanters for the Mages Guild. Quests take
  `{"org": id}` as giver or turn-in (planned as `giver_org` / `turnin_org`; one more source kind
  fit the existing format better). Two quests: Ashes to Ashes (Temple) and The Guild's Errand.
- **Server:** the dialog remembers the npc's organization; offers, accepting and handing in count
  its organization's quests. Nothing changed on the wire.
- **Client and Editor:** quest marks count org quests; the log reads "Hand it in to a member of the
  Temple"; the Editor's giver and turn-in pickers offer `org`.
- **Tests:** one more case in `test_factions.cpp` (port 27308).

## Milestone 8: Dialogue trees

> **Done.** How it works: [DIALOGUE.md](../DIALOGUE.md).

- **Data:** `data/dialogue/townsfolk.json`: villagers and farmhands chat (and send you to bed
  after 22:00), innkeepers share news and rent rooms, farmers talk before their quests, and
  guildmasters give The Guild's Errand from level 7.
- **Code:** `bq/quest/Dialogue` (nodes, choices, conditions on level, class, quest state,
  standing, hours and items, and the actions `services`, `shop`, `accept_quest` and `script`);
  `sim/GameServerDialogue.cpp` walks the graph and checks every answer again; event
  `OnDialogueAction`.
- **Wire:** `DialogueState` (78) and action `DialogueChoose` (126), still protocol v18.
- **Client:** a dialogue window (`dialogue.json`) with numbered answers (keys 1-9); `dialogue.png`
  shot.
- **Tests:** two more cases in `test_factions.cpp` (port 27309).

## Milestone 9: Rumors

> **Done.** How it works: [DIALOGUE.md](../DIALOGUE.md#rumors).

- **Data:** `data/rumors/town.json` (six leads to quests and three bits of news);
  `game.json` `rumors` (one every 180 s, within 8 m).
- **Server:** each second, a player near walking townsfolk, a tavern or a merchant may overhear a
  rumor they haven't heard whose condition holds and whose quest isn't taken; it's saved in the
  quest log (`heard`), so never repeated. Event `OnRumorHeard`.
- **Wire and save:** `QuestLogState` gains the rumors heard; the quest log's JSON gains `heard`
  (still protocol v18 and schema v7).
- **Client:** the quest log lists open leads; `quests.png` shows two.
- **Tests:** two more cases in `test_factions.cpp` (port 27310) and a check in `test_townsfolk.cpp`.

## Milestone 10: Quest extensions

> **Done.** How it works: [QUESTS.md](../QUESTS.md#rewards-to-choose) (rewards to choose, time
> limits, chains).

- **Data:** quests gain `rewards.choose_one` (2..6 options, each an item stack or a piece of
  gear) and `time_limit_seconds`; quest files gain `chains`. Showcase: The Guard's Watch (Wolves
  at the Gate, Into the Crypt and the new The Last Watch: kill five skeletons in 15 minutes, then
  pick potions or a rune).
- **Server:** handing in needs a pick where there is a choice. Each second a timed quest's clock
  runs down while its player is online; at zero the quest leaves the log, undone, with a "Quest
  failed" message and `OnQuestFailed`. `bq.quests.complete` takes a pick; `bq.quests.info` tells
  the time limit, the choices and the chain.
- **Wire and save:** `QuestLogState` gains the seconds left per quest and `QuestComplete` the pick;
  the log's JSON gains `time_left` (still protocol v18 and schema v7).
- **Client:** the dialog's "Choose one" buttons, chapter lines in the dialog and the log, the
  chains under way in the log, and clocks in the dialog, the log and the tracker.
  `quest_reward.png` and `quests.png` show them.
- **Tests:** a case in `test_quests.cpp` and one over ENet in `test_factions.cpp` (port 27311).

## Milestone 11: Escort and defend objectives

> **Done.** How it works: [QUESTS.md](../QUESTS.md#escort-and-defend).

- **Engine:** creatures can be `passive` (never fight, but their enemies can hurt them). New Lua
  functions `bq.moveTo`, `bq.attack`, `bq.despawn`, `bq.groundY`, `bq.places` and
  `bq.quests.fail`; `bq.entity` tells a creature's id, summoner and target; `OnQuestFailed` gains
  `why`; overworld yells (`bq.say`) reach players within 60 m; overworld script spawns leave once
  their summoner is gone. Fixed: loading a script cleared every cached `bq.require` module, so
  scripts loaded later got their own copy of a shared library.
- **Lua:** `scripts/lib/quest_events.lua` runs escorts (legs of 20 m, waiting for the player,
  ambushes) and defences (waves), advancing a `script` objective on success and failing the
  quest when the ward dies or the player leaves; `scripts/creatures/quest_ward.lua` is the ward's
  hook module.
- **Data:** the Pilgrim (a passive townsperson; its model a copy of the villager's for the art
  agent to replace) and The Pilgrim's Way chain: The Pilgrim's Road (escort to the nearest shrine
  past two wolf ambushes) and Vigil at the Shrine (three waves of skeletons), from the Temple,
  wired up in `scripts/quests/temple.lua`.
- **Wire and save:** nothing changed (still protocol v18 and schema v7).
- **Tests:** a case over ENet in `test_factions.cpp` (port 27312), the shipped content in
  `test_quests.cpp`, and shared modules in `test_script.cpp`.

## Milestone 12: Bounty boards

> **Done.** How it works: [QUESTS.md](../QUESTS.md#bounty-contracts).

- **Data:** quests gain `"bounty": true` (a contract: given by a block, done once a rotation);
  `game.json` `bounties` (rotation 24 real minutes, 3..5 posted per board). New: the
  `bounty_board` block (textures borrowed from the workbench for the art agent to replace), the
  Bounty Hunter npc (Bounty Hunters Guild; its model a copy of the town guard's), the Artificer's
  Voucher item, `data/quests/bounties.json` (ten contracts, levels 1-7, each paying gold, Bounty
  Hunters Guild standing and a voucher), and a board and a Bounty Hunter's post in the
  `guild_adventurers` and `hold_guildhall` town parts.
- **Server:** `GameServerBounties.cpp`: the rotation (wall clock), the contracts a board posts
  (one per level band, from the world seed, the rotation and the board's cell), and the checks
  when offering and accepting; handing one in records the rotation in the quest log.
- **Wire and save:** no message changed; the quest log's JSON gains `contracts` (still protocol
  v18 and schema v7).
- **Client:** the quest dialog marks contracts; `bounty_board.png`.
- **Tests:** a case over ENet in `test_factions.cpp` (port 27313) and one in `test_quests.cpp`.

## Milestone 13: Gear roller and Artificer vouchers

> **Done.** How it works: [ITEMS_AND_CRAFTING.md](../ITEMS_AND_CRAFTING.md#rolled-gear).

- **Roller:** `bq/items/GearRoller` (pure, seeded): five stat focuses (Might, Guard, Arcane,
  Swift, Craft); for a slot, a level and one or two focuses it picks a template, parts,
  materials under a tier cap set by the level, an upgrade and affixes, preferring what touches
  the focus. A rolled piece is ordinary gear, so no wire or save format changed for it.
- **Data:** affixes gain an optional `focus` list (the scripted ones name theirs) and six new
  stat affixes (Keen, Brutal, Stalwart, Hale, Sage's, Wellspring) so every focus has some;
  creatures gain `artificer`; `game.json` `artificer.voucher`. New: the Artificer npc (Artificers
  Guild; its model a copy of the smith's), standing in the `guild_adventurers` and
  `hold_guildhall` town parts beside the bounty board.
- **Server:** action `Commission` (127): range, voucher, focus and bag checks, then the roll at
  the player's level, seeded from the server's random stream.
- **Wire:** `QuestOffer` gains `artificer` (still protocol v18; schema v7 unchanged).
- **Client:** the dialog's Commission button opens the commission window
  (`ui/ArtificerUi.cpp`, `ui/screens/artificer.json`); `artificer.png`.
- **Tests:** `test_items.cpp` (the roller over every slot, focus pair and many levels) and an ENet
  case in `test_factions.cpp` (port 27314).

## Milestone 14: Editor: the new quest fields

> **Done.** How it works: [TOOLS_EDITOR.md](../TOOLS_EDITOR.md#quests-tab).

- **Quest panel:** Bounty contract; Conditions (time limit, Needs standing: a faction with
  reputation and a tier); org givers and turn-ins; rewards gain **+ Standing** and **Choose one**
  (item stacks or gear, built with the same part, material, affix and upgrade rows as gear rewards).
- **Quest chains panel (new):** the file's chains, their names and chapters in order; renaming a
  quest renames it in the file's chains too (`QuestDocument::chains` / `setChains`); chains save
  one per line.
- **Preview:** the contract mark, the standing needed, the chain and chapter, the time limit, and
  rewards with faction names and the choice.
- **Problems:** also checks the factions and tiers quests name (`QuestDatabase::validateFactions`,
  now shared with `loadGameContent`) and whether the game's dialogue and rumors still find the
  quests they name.
- **Self-test:** 21 new checks: the new fields load, save and reopen; bad factions, tiers, choices,
  contracts and chains are refused; renames follow into chains; renaming a quest a dialogue or
  rumor names is a problem; the game's dialogue trees, rumors and factions check out.
- **Wire and save:** nothing changed.

## Milestone 15: Biome chains and dungeon lead-ins

> **Done.** How it works: [QUESTS.md](../QUESTS.md#biome-chains).

- **Chains:** `data/quests/biomes.json`, six chains of four quests (plains 1-4, forest 4-7, hills
  7-10, desert 10-13, snow 13-16, mountains 16-19), each ending with a named foe and a choice of
  three rewards. `data/quests/crypt_leads.json`: The Warden Below (Whispers of the Warden, The
  Warden's Fall) leads into the crypt. Seven new rumors point at them.
- **Givers:** six new npcs at new market stalls (copies of `stall_general` for the art agent to
  restyle): `stall_wardens` (Village Reeve, Forester, Hill Warden) in walled towns and cities,
  `stall_scout` in desert towns, `stall_trapper` in snow villages; the Thane at an anchor in
  `hold_hall`.
- **Creatures:** 18 new ones on existing models with their own appearance and scale (the modular
  models made copies unnecessary): the six foes, the Dire Wolf, and four each for the desert,
  snow and mountains, which now roam those biomes; their loot tables and three trophy items.
- **Lua:** `scripts/quests/lairs.lua` summons each foe and its followers at the nearest place of
  its kind when the quest is taken, and again from the giver.
- **Wire and save:** nothing changed.
- **Tests:** a content case in `test_quests.cpp` and an ENet case in `test_factions.cpp` (port 27315).

## Milestone 16: wrap-up

**Play test:** [STAGE_11_PLAYTEST.md](STAGE_11_PLAYTEST.md) checks the Definition of Done by hand:
target colours and standing (with the Dev panel's Rep buttons), discounts and locked wares,
guards against monsters and Hostile players, priest heals, shift handovers at 06:00 and 18:00 and
townsfolk routines (with the World panel's Set on server), Temple quests from any member,
dialogue, rumors, The Guard's Watch (timer, choice, chain), The Pilgrim's Way (escort, defence),
bounty boards and the Artificer, the six biome chains and their foes, the crypt's lead-ins, a
restart, an old save upgrading from schema v6, and the Editor. It uses a new character name, so
standing and the quest log start empty.

**Wire and save versions:** protocol v18 and schema v7 cover everything new in this stage, since
neither was released in between. Old saves migrate; old clients are refused with
`VersionMismatch`.

**Found while wrapping up:** the quest-givers' stalls were listed with the market stalls, which
fill the plaza's ring first, so in most towns they found no room ("overlaps another part" in the
Editor's script log) and their chain had nobody to start it. They now stand in the guild quarter
(`quarters.SE`) of each town type that has them, and a new test lays out every town type at
three seeds and checks each giver's part is placed. The extra part shifts the town's random
draws, so the ranch test now samples two seeds instead of one.

**`play_test.bat`:** its notes mention the Stage 11 places and Dev buttons. The server flags are
unchanged.

**Fixed after:** `city.town.json` listed the biome `forrest`, so cities were never founded in
forests. It now says `forest`; worlds made before that may get cities in forests they hadn't
generated yet. The town test now refuses a town type naming a biome that doesn't exist.

## Notes from planning

- **Builds on:** `GameServer::hostile` (today: an `npc` is never hostile, players and creatures
  always are), `GameServerAI.cpp`, the town folk walkers in `GameServerTowns.cpp` (work hours,
  road nodes, a night spot) and `hourOfDay`, `npc_anchor` markers in town stamps (vendors and
  trainers stand at them), `bq/quest/Quests` (`QuestSource`, objectives, rewards, `repeatable`),
  `GameServerQuests.cpp`, the quest dialog and log in `client/ui/QuestUi.cpp`, Lua `script`
  objectives, the Editor's Quests tab, `GearInstance` and gear templates.
- **NPCs that exist:** traders, keepers, merchants, the three trainers, priests, innkeepers,
  Caravan Masters, a guildmaster, `town_guard`, farmers, villagers, farmhands and animals.
  Bounty Hunters and the Artificer are new.
- **Monsters for the biome chains:** wolves, brutes, bandits and the crypt's undead are all there
  is. Chains in the desert, snow and mountains need new creatures, and every creature needs a
  model named after it. Milestone 15 adds them as copies of existing models (as the Innkeeper and
  Caravan Master were), for the art agent to replace.
- **Gear roller:** gear rewards today name fixed parts. The roller picks a gear template for the
  slot, parts and materials for the player's level, and rolls stats within ranges for the chosen
  categories; it should be reusable by loot and Stage 12's Artificers Guild.
- **Wire and save versions:** expected protocol v18 and schema v7 for the whole stage, as v17 and
  v6 did for Stage 10.
