# Stage 12: Community

**Definition of Done:** players keep friends and ignore lists: friends hear when each other log in
and out, and an ignored player's chat, whispers and invites never arrive. `/who` and the Social
window list who is online, where, and in which company. Mailboxes in every town send notes, gold
and items to any character, online or not; unclaimed mail goes back to the sender. Players found
companies at a town registrar, with a name, a tag on their nameplates, ranks with permissions,
a company chat channel, a message of the day and a company window (G). A company can lease a hall
in a walled town or city; its vault holds the company's shared bank and gold, limited by rank and
logged. The world guilds (Temple, Mages Guild, Bounty Hunters, Artificers) show what they hold,
where they stand, and what each standing tier opens. Everything survives a server restart.

> **Done** (code and tests). All fourteen milestones landed; the hand check of the Definition of
> Done is [STAGE_12_PLAYTEST.md](STAGE_12_PLAYTEST.md), not yet played.

Source: `working _docs/mmorpg-features-plan.md` (in the workspace, outside this repo) §4.1
(companies and world guilds) and §4.3 (friends, ignore, `/who`, mail).

**Decisions with the project owner:**
- **Split from the economy:** the plan's Stage 12 is split. This stage is community (§4.1, §4.3).
  The layered economy (§4.2) becomes **Stage 13**, and the plan's later stages move down one
  (Classes and Content becomes 14, Online Readiness 15). See [Notes for Stage 13](#notes-for-stage-13).
- **Company halls:** a company's shared bank lives in a vault in a **company hall** it leases in a
  town, not at every banker. That needs new town parts, a lease and rent.
- **For Stage 13** (recorded here so they're not lost): player selling through all three channels
  the plan names (Broker, rented Bazaar stalls and consignment), and NPC buyers and sellers on the
  market within server-set price and volume limits.

**Proposed defaults (change in `game.json` or the data files):**
- **Friends and ignore:** 100 friends and 100 ignored per account. A friend is told when you log
  in or out; adding someone as a friend doesn't need their consent (it's a watch list, as in
  most MMOs). Ignore works per account, so a player's other characters are ignored too, and the
  ignored player isn't told.
- **What ignore drops:** say, world and party chat from them (party chat still reaches the rest of
  the party), whispers (the sender sees "<name> isn't accepting whispers"), and invites to a
  party, trade, duel or company (refused as if declined).
- **`/who`:** name, level, class, where (biome, town or dungeon) and company tag; filter by part of
  a name, a level range, a class or a company tag; at most 50 lines a request.
- **Mail:** a **mailbox** block stands in every town plaza and at spawn on Dev servers. A letter
  has a subject (60 bytes), a body (500 bytes), up to 100 000 gold and up to 6 attachments (stacks
  or gear). Postage is 2 gold a letter plus 1 per attachment (a gold sink). Mail to an online
  player arrives at once; to an offline one, at their next login. The inbox holds 50 letters.
  Unclaimed mail goes back to the sender after 30 real days (returned mail stays 30 more, then
  is deleted with what it carries). Sending, claiming and returning are single transactions.
- **Companies:** chartered at a **registrar** (the guildmaster in each adventurers' guild and
  hold hall) for 100 gold. Names are 3-24 characters (letters, spaces, apostrophes), tags 2-4
  letters, both unique (case-insensitive). One company per character. Up to 100 members.
- **Ranks:** Leader, Officer, Member, Initiate. A table in `game.json` says what each may do:
  invite (Officer+), kick a lower rank (Officer+), promote or demote below their own rank
  (Officer+), set the message of the day (Officer+), deposit (all), withdraw (Officer: any;
  Member: 200 gold and 5 items a day; Initiate: none), lease or give up the hall (Leader). The
  Leader hands leadership on; if they leave, the longest-serving Officer takes over, else the
  longest-serving member. A company with no members is disbanded; its vault goes to the last
  leader by mail.
- **Company chat:** `/c text` (and a Company channel in the chat box). `/g` stays free for
  Stage 13's world guilds or groups.
- **Tags:** `<TAG>` before the name on nameplates, in `/who` and in chat.
- **Company halls:** each walled town has 1 and each city 2 `company_hall` parts in the guild
  quarter (copies of an existing hall for the art agent to restyle), with a **hall clerk** npc
  and a **company vault** block inside. The Leader leases a free hall from its clerk: 500 gold
  down and 100 gold a week (7 real days), paid from the company's gold. One hall per company. If
  rent can't be paid, the lease ends: the hall is free for others, and the vault's contents wait
  (they are the company's, not the hall's) until the company leases a hall again.
- **The vault:** company gold and items, two tabs of 36 slots to start (more tabs bought from
  company gold: 1000 and 5000). Only members use it, within their rank's limits. A log keeps
  the last 100 deposits and withdrawals (who, what, when).
- **World guilds:** the four existing organization factions (Temple, Mages Guild, Bounty Hunters
  Guild, Artificers Guild) gain data: a description, where they hold halls (the town parts their
  staff stand in), and what each standing tier opens (vendor wares, quests, services, already
  set in Stage 11 data, now listed). A **World Guilds** tab in the character window shows them.
  Players don't own or join them; standing is membership. A Thieves Guild waits for the rogue
  class (Classes and Content).
- **Versions:** protocol v19 for the whole stage, as v18 was for Stage 11. The schema steps once
  per milestone that adds tables: v8 friends and ignores, v9 mail, v10 companies, v11 member
  notes.

## Milestones

| # | Milestone | State |
|---|---|---|
| 1 | Friends and ignore: schema v8 `friends` and `ignores`, `/friend`, `/unfriend`, `/ignore`, `/unignore`, login and logout notices, ignore filtering on every channel and invite | done |
| 2 | `/who` and a new Social window: Who, Friends and Ignore tabs, filters, whisper and invite from a row | done |
| 3 | Mail on the server: `mail` and `mail_items` tables, send, claim, delete, return to sender, expiry, postage, single transactions, a notice on login | done |
| 4 | Mailboxes and the mail window: the `mailbox` block in every town plaza, inbox, reading, claiming, composing with gold and attachments | done |
| 5 | Companies: `companies` and `company_members`, chartering at a registrar, name and tag rules, invite, accept, leave, kick, disband | done |
| 6 | Ranks and permissions: the rank table, promote, demote, handing on leadership, succession, member notes | done |
| 7 | Company chat, tags and the message of the day: `/c`, tags on nameplates, chat and `/who`, the MOTD at login, members' login notices | done |
| 8 | The company window (G): roster (online first), ranks, notes, MOTD, invite and manage from it | done |
| 9 | Company halls: the `company_hall` town part, hall clerks, leasing, weekly rent from company gold, a lapsed lease | done |
| 10 | The company vault: `company_bank` and `company_log`, the vault block, tabs, company gold, rank limits, the log, atomic moves between bag and vault | done |
| 11 | World guilds: guild data (description, holdings, tier unlocks), the World Guilds tab, the guildmaster's dialogue about them | done |
| 12 | Lua and the Editor: events (`OnMailReceived`, `OnCompanyChanged`, `OnFriendOnline`), `bq.mail.send` for scripts (quest rewards by mail), `bq.company`; the self-test checks the new data | done |
| 13 | Scale: 128 players over ENet with full friend lists, a 100-member company and busy mail; rate limits on `/who`, mail and invites; bandwidth of roster and online updates | done |
| 14 | Playtest and wrap-up (`STAGE_12_PLAYTEST.md`, docs) | done |

## Milestone 1: Friends and ignore

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#friends-and-ignore).

- **Save:** schema v8 adds `friends` and `ignores` (per account, in the order added), saved with
  the character.
- **Wire:** protocol v19: `FriendsState` (79) and actions `FriendAdd`, `FriendRemove`,
  `IgnoreAdd`, `IgnoreRemove` (128-131).
- **Server** (`GameServerSocial.cpp`): the commands and their refusals; login and logout notices
  to whoever has the player as a friend; ignore drops say, world and party lines, refuses
  whispers (the sender is told), and refuses party, duel and trade invites as if declined. A
  friend is never also ignored.
- **Client:** `/friend`, `/unfriend`, `/friends`, `/ignore`, `/unignore`, `/ignores` (and in
  `/help`); the lists are kept for the Social window (milestone 2).
- **Tests:** `test_community.cpp` (new): the message and the save, and an ENet case (port 27316)
  with a restart.

## Milestone 2: `/who` and the Social window

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#who).

- **Wire:** `WhoList` (80) and action `WhoQuery` (132), still protocol v19.
- **Server:** filters by part of a name, class, level and range; where each player is (dungeon,
  town or biome); one query a second.
- **Client:** `/who` with words for each filter; the Social window (O) with Who, Friends and
  Ignore tabs, Whisper, Invite, Remove and Unignore on the rows; `social_who.png` and
  `social_friends.png`. O stays the Dev "previous POI" key offline.
- **Tests:** a second case in `test_community.cpp` (port 27317).

## Milestone 3: Mail on the server

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#mail).

- **Save:** schema v9 adds `mail` and `mail_items`. Mail changes ride in the same transaction
  as the character rows (`saveCharacters` takes them), so sending and taking are atomic.
- **Wire:** `MailSend` (81) is its own message, since action strings stop at 64 bytes and a body
  holds 500; `MailState` (82); actions 133-136. Still protocol v19.
- **Server:** `GameServerMail.cpp`: postage, refusals before anything moves, part of a stack,
  take all or nothing, delete when empty, return once, the 30-day sweep (a minute apart), the
  login and arrival notices, ignored senders refused.
- **Client:** keeps the mailbox; `/mail` lists it. The window came with milestone 4.
- **Decided here:** a plain letter (nothing attached) is deleted at 30 days rather than
  returned; returned letters may push a mailbox past 50 so nothing is lost; mail works anywhere
  until milestone 4 adds the mailbox check.
- **Tests:** two cases in `test_community.cpp` (port 27318); the harness gives a starter kit of
  20 oak logs.

## Milestone 4: Mailboxes and the mail window

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#the-mail-window),
> [TOWNS.md](../TOWNS.md#mailboxes).

- **Block and part:** `mailbox` (block 89; red cloth and pine textures for now, for the art
  agent to replace) on a post, the `mailbox` town part (`civic`).
- **Towns:** `walled_town.lua` puts it beside the arrival spot by the centrepiece (every walled
  town and city); `mountain_hold.lua` beside the gate road. `--spawn-stations` adds one at spawn.
- **Server:** sending, taking and returning need a mailbox within 6 blocks (`nearStation` takes a
  reach); reading and deleting don't, so `/mail` and the login notices still work anywhere.
- **Client:** `screens/mail.json` and `ui/MailUi.cpp`: E on a mailbox opens it, walking away
  closes it; Inbox (list and the open letter on parchment, Take all, Return, Delete) and Send
  (to, subject, message, gold, attachments from the bag, postage). `mail_inbox.png` and
  `mail_send.png`.
- **Decided here:** the message is one line (the UI has no multi-line input); reading needs no
  mailbox; the client checks the same 6-block reach so the window never offers what the server
  would refuse.
- **Tests:** the mail network test checks both refusals; `test_towns.cpp` checks every town type
  plans one mailbox near its arrival spot.

## Milestone 5: Companies

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#companies).

- **Save:** schema v10 adds `companies` and `company_members`; company changes ride in the
  character rows' transaction (`saveCharacters` takes them), like mail.
- **Wire:** `CompanyState` (83), `CompanyInvite` (84), actions 137-142. Still protocol v19.
- **Data:** `game.json` `companies` (`charter_cost` 100, `max_members` 100); the dialogue action
  `charter`; the guildmaster's dialogue gains "I'd like to charter a company".
- **Server:** `GameServerCompany.cpp`: the charter (the registrar's form, within 8 m), unique
  names and tags, invites (60 s, ignored players decline), leaving with succession, removing a
  lower rank, disbanding, rosters resent on every change and when members log in or out.
- **Client:** the charter form and invite prompt (`company_charter.json`, `company_invite.json`,
  `ui/CompanyUi.cpp`); `/company` and `/co`. `company_charter.png`, `company_invite.png`.
- **Decided here:** ranks exist from the start (Leader, Initiate on joining) so milestone 6 only
  adds the permission table and promotion; the charter text quotes 100 gold, so a changed fee
  means changing the guildmaster's line too; the vault's contents going to the last leader by
  mail waits for the vault (milestone 10).
- **Tests:** two cases in `test_community.cpp` (port 27319); the guildmaster dialogue test in
  `test_factions.cpp` counts the new answer.

## Milestone 6: Ranks and permissions

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#ranks-and-permissions).

- **Data:** `game.json` `companies.ranks` (officer, member, initiate: `invite`, `kick`,
  `promote`, `motd`, `notes`, `hall`, `withdraw_gold`, `withdraw_items`); `motd`, `hall` and the
  withdrawals wait for milestones 7, 9 and 10.
- **Save:** schema v11 adds `company_members.note`.
- **Wire:** members carry their note; actions `CompanyPromote`, `CompanyDemote`, `CompanyLead`,
  `CompanyNote` (143-146). Still protocol v19.
- **Server:** invite and kick read the table; promote and demote one rank, for a lower rank,
  never to your own; the Leader hands on leadership and becomes an Officer; notes.
- **Client:** `/company promote`, `demote`, `lead` (asks first), `note`, `setnote`; notes in the
  roster. The company window (milestone 8) has buttons for them.
- **Decided here:** the Leader's permissions aren't configurable (a company always has someone
  who can do everything); Officer is the highest promotion, leadership is handed on instead;
  anyone may write their own note.
- **Tests:** a third case in `test_community.cpp` (port 27320); the milestone 5 test's
  Initiate-can't-invite message changed with the table.

## Milestone 7: Company chat, tags and the message of the day

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#companies).

- **Wire:** the `Company` chat channel (5); `ChatMessage`, `EntityAppearance` and `CompanyState`
  gain a tag, a tag and the message of the day; action `CompanyMotd` (147). Still protocol v19;
  no schema change (`companies.motd` was there from milestone 5).
- **Server:** company chat to members online; every player's chat line carries their tag; the
  tag joins the appearance, so a membership change resends it to everyone nearby; `/who` rows
  carry tags and filter by one; the message of the day (rank table `motd`) heard on change and
  at login; members hear a member's login in company chat.
- **Client:** `/c`, Company in the chat box's channel button (green), `<TAG>` before names in
  chat and on nameplates, `/who <tag>`, `/company motd`, the message in the roster.
  `hud.png` now shows a tagged say and a company line.
- **Decided here:** the message of the day is 200 bytes, more than an action string holds (64),
  so it travels in up to four pieces; tags go in the appearance rather than the spawn so they
  change without a respawn; a member who is also a friend hears one login notice, not two.
- **Tests:** two cases in `test_community.cpp` (codecs; over ENet on port 27321).

## Milestone 8: The company window

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#the-company-window).

- **Client only:** `company.json` and `updateCompanyWindow` in `ui/CompanyUi.cpp`, over the
  actions of milestones 5-7; G toggles it, Esc closes it. No wire, schema or server change.
- **Roster:** online first, then rank, then time served; Show offline; a Manage menu per member
  built from `game.json`'s rank table (Whisper, Invite to party, Promote, Demote, Set note, Make
  leader, Remove).
- **One text box** for inviting, notes and the message of the day.
- **Decided here:** per-member actions sit in a menu rather than a row of buttons, so a row stays
  readable with a note on it; the window opens where the Social window does (they're alternatives).
- **Screenshot:** `company.png` (an Officer's view of five members, two offline).

## Milestone 9: Company halls

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#company-halls).

- **Data:**
  - The `company_hall` town part (`town_parts.py`), in the guild quarter: one in walled towns
    and two in cities.
  - The `hall_clerk` npc (a copy of the guildmaster) and its dialogue.
  - The `company_vault` block (id 90; it opens in milestone 10).
  - `game.json` `companies.hall_down`, `hall_rent` and `rent_days`.
  - The dialogue answer `hall`.
- **Schema v12:** `companies.gold`, `hall`, `hall_leased`, `hall_paid_until`.
- **Wire (still v19):**
  - `CompanyState` gains the purse, the hall and a clerk's ledger.
  - New actions `CompanyDeposit`, `CompanyLease` and `CompanyRelease` (148-150).
- **Server:**
  - A hall is named by its clerk's post, so both shifts let the same hall.
  - `sweepHallRent` runs every minute and catches up on missed periods. A purse that can't pay
    loses the hall.
- **Client:**
  - The ledger window (`company_hall.json`).
  - In the company window: the purse and hall row, Pay in and Give up hall.
  - `/company deposit` and `/company release`.
- **Decided here:**
  - The purse arrives now, with deposits only: rent needs it, and withdrawals belong to the
    vault's rank limits (milestone 10).
  - In the shipped rank table only the Leader may lease or give up a hall.
  - Nothing is refunded on giving a hall up.
- **Not yet:**
  - The hall is open to anyone; milestone 10 makes the vault the company's.
  - No tag or banner over the door.
  - The art agent can restyle the hall part, the clerk and the vault block (they are copies of
    existing art).
- **Screenshots:** `company_hall.png` (the ledger at a hall to let), and `company.png` now
  shows the purse row.

## Milestone 10: The company vault

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#the-company-vault).

- **Schema v13:**
  - `company_bank`: the vault's slots, stored like `inventory`.
  - `company_log`: the newest 100 lines.
  - `company_members` gains `out_day`, `gold_out` and `items_out`.
- **Wire (still v19):** the `CompanyVault` message (85) and actions `CompanyVaultOpen`,
  `CompanyVaultMove`, `CompanyWithdraw` and `CompanyVaultClose` (152-155). 151 was already
  taken by the Dev `SetNoAggro`.
- **Server (`GameServerVault.cpp`):**
  - E at the vault block in your company's hall opens it: within 16 m of the clerk's post, members
    only. Walking away or losing the hall closes it.
  - Tabs come from `game.json` `companies.vault_tabs`.
  - Daily rank limits from the rank table, which already had `withdraw_gold` and
    `withdraw_items` from milestone 6.
  - Each move writes the bag and the vault in one transaction.
  - The log also records deposits, leases, rent, lapses and giving a hall up.
- **Client:**
  - The vault window (`vault.json`, `ui/VaultUi.cpp`): tabs, drag and double click as with the
    bank, the purse with Take and Pay in, what's left today, and the log.
  - In the bag: "Put in the company vault".
- **Decided here:**
  - A take counts one thing per move, whatever the count.
  - Days are UTC real days.
  - A swap that sends something out counts as a take.
  - Vault tabs are set in `game.json`, not bought.
- **Screenshot:** `vault.png` (a Member's view beside the bag).

## Milestone 11: World guilds

> **Done.** How it works: [FACTIONS.md](../FACTIONS.md#world-guilds).

- **Data:** the four guilds' entries in `factions.json` gain `guild` (`halls`: stamp ids, checked
  at load; `where`: a line for players). The Thieves Guild has none yet.
- **Worked out, not written:** `summarizeGuild` (`game/WorldGuilds.cpp`) finds a guild's people
  (creatures with its `org`), its work (its quests and bounty contracts) and what each tier opens
  from the vendor and quest data, so the tab can't disagree with the game.
- **Client:** the character window's World Guilds tab (`ui/GuildsUi.cpp`). No wire change: the
  client has the content and the player's `RepState`.
- **Dialogue:** the guildmaster's "Tell me about the world guilds." with a line on each.
- **Vendors (the owner's call):** the Shrine Keeper and the Master Enchanter now price and lock by
  their guild (`faction` in `vendors.json`) rather than Townsfolk, so Temple and Mages Guild
  standing bring discounts, and Friendly with the Mages Guild opens the Prospector's and
  Woodsman's recipe scrolls. The Bounty Hunters and Artificers have no vendor, so the tab says
  nothing needs their standing yet.
- **Screenshot:** `guilds.png`.

## Milestone 12: Lua and the Editor

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#scripting).

- **Events:** `OnMailReceived` (every arriving letter), `OnCompanyChanged` (twelve kinds of
  change, with who it was about and who did it) and `OnFriendOnline` (to each player told).
- **Functions (`GameServerCommunityApi.cpp`):** `bq.mail.send` (a system letter with gold and
  items, by entity id or name, online or not), `bq.company.of`, `bq.company.find` and
  `bq.company.log`.
- **Editor self-test:** the Stage 12 blocks, parts, clerk and guildmaster dialogue, the rank
  table and settings, the world guilds and the Community screens.
- **Decided here:** script letters cost no postage and can't be returned; `bq.company` reads
  and logs but doesn't change membership or gold, which stay with players.
- **Tests:** `test_community.cpp` on port 27324; `test_guides` checks the new rows.

## Milestone 13: scale

> **Done.** How it works: [SOCIAL.md](../SOCIAL.md#limits-and-scale); the load test:
> [LOAD_TESTING.md](../LOAD_TESTING.md#community).

- **Rosters and lists:** a friend or member coming or going marks lists stale; stale lists go out
  at most every 2 s. Before, a login burst sent each member of a 100-member company one roster
  per login (32 per player in a 32-player test); now 2-3.
- **The allowance:** party, duel, company and trade invites and letters share 10 that refill one
  every 3 s. `/who` keeps its one a second.
- **Lookups:** online players by account (`m_byAccount`), used by every roster and friend list.
- **Measured:** `social_bytes` per second in the server CSV and a `social per player` target
  line (≤ 1 KB/s average, ≤ 8 KB/s worst second, the join burst included).
- **The first tick:** `--dev-vendors` places its vendors in `start()`; on the first tick it planned
  the roads around spawn for 3 s, and logins on a busy machine timed out.
- **Load test (`--community-load` on the server, `--community` on the bots):** the first 100 join
  one company, everyone befriends the next 100, `/who` and letters (free, from anywhere).

Results, 128 bots for 120 s, Release, `-Social -Port 27120` (dev machine):

| | without `-Community` | with `-Community` | target |
|---|---|---|---|
| social per player | 0.000 KB/s | 0.53 KB/s, worst second 2.15 | ≤ 1.0, ≤ 8.0 |
| downstream per player | 16.56 KB/s | 16.98 KB/s | ≤ 32 |
| tick avg / p99 | 12.30 / 26.66 ms | 12.21 / 25.95 ms | ≤ 10 / ≤ 25 |
| community | | 100 friends each, a company of 100, 965 letters (957 delivered), 2.1 rosters per bot | |

The community load adds no tick time, but both runs missed the tick targets. That regression
came before this stage; it was fixed after milestone 14 ([wrap-up](#milestone-14-wrap-up)).

- **Tests:** `test_community.cpp` on port 27325 (32 players).

## Milestone 14: wrap-up

**Play test:** [STAGE_12_PLAYTEST.md](STAGE_12_PLAYTEST.md) checks the Definition of Done by hand
with two new characters: friends and ignore, `/who` and the Social window, letters online and
offline (returned, and the allowance), chartering, ranks, notes, the MOTD and company chat, the
company window, leasing a hall, the vault and its limits, leaving and disbanding, the world
guilds, a script that pays by mail, a restart, an old save upgrading, and the Editor.

**Wire and save versions:** protocol v19 covers the whole stage. The schema went to v13, not v11
as planned: the purse and hall (v12) and the vault, log and withdrawal counts (v13) needed their
own steps. Old saves migrate; old clients are refused with `VersionMismatch`.

**Found while wrapping up:**
- **Disbanding lost the vault.** The plan said a disbanded company's vault goes to its last leader
  by mail; it was deleted with the company. Now the purse and the vault go to that leader as
  letters from the company (six things and up to 100,000 gold each, past the inbox's limit), for
  `/company disband` and for the last member leaving. `test_community` checks it.
- **No gold for the play test.** Charters, the hall and postage cost about 800 gold, and nothing
  paid that quickly. The F3 Dev panel has **+1000 gold** (`DevGold`, Dev commands only).

**`play_test.bat`:** its notes mention the mailbox by spawn, the Dev gold button and where the
registrar and halls are. The server flags are unchanged.

**Fixed after: the slow server tick.** The 128-bot load test missed its tick targets
([milestone 13](#milestone-13-scale)). A new per-part timing of the simulation step (the
summary's `sim split` line, [LOAD_TESTING.md](../LOAD_TESTING.md#reading-the-server-csv)) put 5 of
its 6.5 ms in creature path searches: wandering mobs and townsfolk searched again every second
toward goals that hadn't moved, a goal on a taken cell (a lamp post on a road node) cost a full
2048-node search, and a walker at the end of a partial path searched again at once. Now a path
to a goal that hasn't moved is kept, a search may stop beside its goal, and walkers wait 3 s
after a partial or failed search ([AI_AND_NAVIGATION.md](../AI_AND_NAVIGATION.md#navigation-bqnavnavgrid-adr-0020)).
Creatures also skip players out of aggro range before looking them up.

| 128 bots, 120 s, Release | tick avg / p99 | sim step |
|---|---|---|
| `-Social`, before | 12.30 / 26.66 ms | 6.5 ms |
| `-Social`, after (two runs) | 9.14 / 21.09 and 9.08 / 18.61 ms | 3.6 ms |
| `-Combat`, after | 8.81 / 16.98 ms | |

Replication is about 1 ms a tick more than at Stage 8 (more creatures in view: townsfolk,
wandering mobs), so the margin under 10 ms is about 1 ms.

## Notes from planning

- **Builds on:** chat channels, parties and trades in `GameServerSocial.cpp` and
  `GameServerEconomy.cpp` ([SOCIAL.md](../SOCIAL.md)); the personal bank (`items/Bank.h`,
  `GameServerBank.cpp`, `BankState`, the bank window) for the vault; the `parties` tables'
  pattern in [PERSISTENCE.md](../PERSISTENCE.md); town parts, `npc_anchor` posts and shifts
  ([TOWNS.md](../TOWNS.md)) for halls, clerks and registrars; organization factions and
  reputation ([FACTIONS.md](../FACTIONS.md)) for world guilds; the dialogue trees
  ([DIALOGUE.md](../DIALOGUE.md)) for the registrar and guildmaster.
- **What exists:** there is no Social window yet, only the Player panel for a targeted player
  (party, trade, duel). G is free; O is the Dev "previous POI" key today, so milestone 2 either
  moves that or gives the Social window another key. Chat commands today are `/s`, `/p`,
  `/w`, `/r`, `/y`, `/trade`, `/invite` and `/help`; `/c` is free. Guildmasters stand in the
  adventurers' guilds and hold halls. The organization factions are the Temple, Mages Guild,
  Bounty Hunters Guild and Artificers Guild.
- **Accounts and characters:** today one account has one character, so "per account" and "per
  character" are the same. Friends, ignores, mail and membership are keyed by account; when
  multi-character select comes (Online Readiness), friends and ignore stay per account and mail
  and membership move to the character.
- **Atomicity:** mail claims, vault moves and rent all change gold or items in two places; each
  is one SQLite transaction, checked again on the server, as trades already are.
- **New art (copies for the art agent):** the mailbox block, the company vault block, the
  company hall town part, and the hall clerk npc (a copy of an existing npc model, or a
  modular humanoid appearance).

## Notes for Stage 13

**Stage 13: Economy** (the plan's §4.2), with the owner's decisions:
- **NPC vendor channels:** a pawn shop (buys anything, low rates), specialty stores (pay more for
  their kind: smiths for weapons and armour, alchemists for herbs, tailors for cloth), a
  wholesaler (bulk raw materials and stacks), and the Artificers Guild as the magic merchant.
- **Player selling, all three channels:** Brokers in every town (list for a fee, a cut on sale;
  search by category, tier, slot, level and name; server-wide), rented **Bazaar stalls** in the
  market district that show a player's priced goods in-world, and **consignment** with a Bazaar
  npc for a cut. One `market_listings` store behind all three.
- **NPC market participation, bounded:** a periodic tick posts and buys goods within price and
  volume limits in `game.json`, so a small server has prices and stock; a server flag turns it
  off.
- **Mail carries it:** sale proceeds and expired listings arrive by mail (milestone 3 here).
