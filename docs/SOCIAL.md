# Social and economy (Stage 6A)

Chat, parties, gold, trades, merchants and opt-in duels; friends and ignore lists, `/who` and
the Social window (Stage 12).

**Code:**
- server: `GameServerSocial.cpp` (chat, parties, duels, the hostility rule) and
  `GameServerEconomy.cpp` (gold, trades, vendors);
- client: `src/client/ui/SocialScreens.cpp` (the game UI) and `src/client/ClientSocial.cpp` (messages, chat commands, the duel ring);
- messages: `bq/net/SocialMessages.h`.

## Chat

| Channel | Who hears it | Typed as |
|---|---|---|
| Say | players within 30 m in the same realm (also a speech bubble over the speaker) | plain text with Say picked, or `/s text` |
| Party | your party | `/p text` |
| Whisper | one player, by name (the sender gets an echo) | `/w name text`, `/r text` replies to the last whisper |
| World | everyone on the server | `/y text` |
| Company | your company's members online (Stage 12; members' login notices too) | `/c text`, or Company picked (`/g` stays free for Stage 13) |
| Raid | everyone in your raid (Stage 15; [Raids](#raids)) | `/ra text`, or Raid picked (offered while you're in a raid) |
| System | from the server: joins, invites, duel results | — |

- **Company tags:** a player in a company shows as `<TAG> Name` in every channel (the server sends
  the tag with each line), on their nameplate and in `/who`.
- **Opening chat:** Enter opens the box, `/` opens it with a slash. `/help` lists the commands.
  While you type, game keys are off.
- **Cleaning.** The server cleans every message (`sanitizeChat`):
  - it keeps valid UTF-8 only and drops control and bidi-override characters;
  - it trims the text and cuts it to 200 bytes, never mid-character.
- **Rate limit.** 5 messages per 5 s. A 6th mutes the sender for 10 s. Moderators can mute for longer ([MODERATION.md](MODERATION.md#mutes)).
- **`OnChat` (Lua).**
  - It runs at once, before the message goes out, with `{player, channel, text, drop}`.
  - A handler may rewrite `text` or set `drop = true`. That's the place for a word filter:

  ```lua
  bq.events.on("OnChat", function(e)
      e.text = e.text:gsub("darn", "d**n")
      if e.text:find("spoiler") then e.drop = true end
  end)
  ```

## Friends and ignore

Stage 12 ([STAGE_12.md](stages/STAGE_12.md), milestone 1). Each account keeps a friends list and
an ignore list, up to 100 names each (`kMaxFriends`, `kMaxIgnores`), saved in the `friends` and
`ignores` tables (schema v8, [PERSISTENCE.md](PERSISTENCE.md)).

| Command | Does |
|---|---|
| `/friend name` | adds a player (online or not; any case) to your friends |
| `/unfriend name` | takes them off |
| `/friends` | lists your friends, online ones with their level |
| `/ignore name` | ignores a player |
| `/unignore name` | stops ignoring them |
| `/ignores` | lists who you ignore |

- **Friends are a watch list.** Adding someone doesn't ask them or change their list. You hear
  "Bob is online." and "Bob has gone offline." when a friend logs in or out.
- **Ignoring someone** (refused for yourself and for a name nobody has played as):
  - their say, world and party lines don't reach you (the rest of the party still hears them);
  - their whispers are refused, and they're told "Alice isn't accepting whispers.";
  - their party invites, duel challenges and trade requests are refused as if you'd declined
    ("Alice declined your invite.", "Alice declined the duel.", "Alice declined."). You see
    nothing.
  - It works one way: you can still whisper them.
- **One list or the other:** friending someone you ignore stops ignoring them, and the other way
  round.
- **The lists on the wire:** `FriendsState` (protocol v19) carries both lists, with each friend's
  display name, online flag and level, at login and after any change, including a friend logging
  in or out ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)). The actions are `FriendAdd`,
  `FriendRemove`, `IgnoreAdd` and `IgnoreRemove` (128-131).
- A name whose account is gone (a fresh database) drops off the lists at the next login.

## Who

Stage 12 (milestone 2). `/who` lists the players online, by name, at most 50 lines (and how many
matched): name, level, class and **where** they are: a dungeon's name, the town they're in
(within 64 m of its centre), or else the biome. A company tag shows before the name.

- **Filters:** each word of `/who` is a level (`12`), a level range (`10-15`), a class (its id or
  name: `mage`, `Guardian`), a company tag in angle brackets (`<lamp>`, any case) or else part
  of a name (any case). `/who` alone lists everyone.
- **The wire:** action `WhoQuery` (132; strs: name part, class id, company tag; ints: lowest and
  highest level, 0 = any) and the answer `WhoList` (80).
- **Rate limit:** one query a second per player; sooner is refused ("Wait a moment before asking
  again").

## The Social window

**O** opens it (O is still the Dev "previous POI" key when the client isn't connected). Three
tabs (`screens/social.json`, `ui/SocialUi.cpp`):

- **Who:** asks who is online when the tab opens; the box filters like `/who` (Search). Each row
  has **Whisper** (opens chat with `/w name `) and **Invite** (to your party).
- **Friends:** online first, with their level, and where they are when the last Who list had
  them; Whisper, Invite and **Remove**. The box adds a friend.
- **Ignore:** **Unignore** on each; the box ignores a name.

Esc or the close button closes it. `social_who.png` and `social_friends.png` show it
([GAME_UI.md](GAME_UI.md)).

## Mail

Stage 12 (milestone 3: the server; milestone 4: mailboxes and the mail window). A letter goes
to any player, online or not, by name.

- **Mailboxes:** the `mailbox` block, on a post beside where visitors arrive in every town: by
  the market square's centrepiece in walled towns and cities, by the gate road in a mountain
  hold ([TOWNS.md](TOWNS.md#mailboxes)). Dev servers with `--spawn-stations` put one at spawn.
  Sending, taking and returning need one within 6 blocks ("Find a mailbox: every town has
  one"); reading and deleting work anywhere.

- **A letter:** a subject (60 bytes; empty becomes "(no subject)"), a body (500 bytes), up to
  100 000 gold and up to 6 attachments: whole bag slots, or part of a stack.
- **Postage:** 2 gold a letter plus 1 per attachment, paid by the sender (a gold sink).
- **Refused, with nothing taken:** nobody by that name, yourself, more gold than allowed or
  than you have with postage, an empty or repeated slot, more than a stack holds, a full
  mailbox (50 letters), and a recipient who ignores you ("X isn't accepting your mail").
- **Arrival:** at once. Online, the recipient hears "New mail from X: subject"; at login,
  "You have N unread letters at the mailbox" and "N letters came back to you unclaimed".
- **Taking:** everything a letter carries at once (gold and items), or nothing if the bag can't
  hold it all ("Make room in your bag first"). A letter is deleted only once it carries nothing.
- **Returning:** the recipient can send a letter back to its sender, unread and marked
  returned, with what it carries. A returned letter can't go back again; system letters (no
  sender) can't be returned.
- **Expiry:** 30 real days after it arrives, a letter that still carries something goes back
  to its sender; one that carries nothing is deleted. A returned letter is deleted 30 days
  after it came back, with what it carries. The server checks once a minute.
- **One transaction:** sending (the letter, the sender's gold and bag) and taking (the letter,
  the claimer's gold and bag) are each written in one SQLite transaction, with the character
  rows ([PERSISTENCE.md](PERSISTENCE.md)). Gear in the mail keeps its uid.
- **The wire:** `MailSend` (81, C->S, answered by an `ActionResult`), `MailState` (82, the
  whole mailbox, newest first, sent at login and on each change), and actions `MailTake`,
  `MailRead`, `MailDelete`, `MailReturn` (133-136; ints: the letter's id).
- **Client:** `/mail` lists the mailbox in chat (unread ones starred); the mail window below.

### The mail window

**E** on a mailbox opens it ("E: open mailbox"); walking more than 6 blocks away, or the
mailbox going, closes it, as do Esc and the close button (`screens/mail.json`,
`ui/MailUi.cpp`). Two tabs:

- **Inbox:** letters newest first, unread ones starred and in bold, a `+` on those carrying
  something. The open one is shown on parchment: subject, sender (or "Came back from X,
  unclaimed"), the message, its gold and items, and when it will be returned or deleted.
  Opening an unread letter marks it read. **Take all**, **Return** (once, and not system
  letters) and **Delete** (only when it carries nothing).
- **Send:** To, Subject, Message (one line, 500 bytes) and Gold, and up to 6 attachments: click a
  bag item to attach the whole slot, right click for 1, half or all of a stack; `x` takes one
  off. Postage and the total show under the bag, in red when you can't pay. A sent letter
  clears the form (the To box stays, for another letter to the same player).

`mail_inbox.png` and `mail_send.png` show it ([GAME_UI.md](GAME_UI.md)).

## Companies

Stage 12 (milestone 5: chartering, invites, leaving, removing and disbanding; milestone 6: ranks
and their permissions, promotion, leadership and notes; milestone 7: company chat, tags and the
message of the day; the company window, halls and the vault follow in milestones 8-10). A company is a lasting player organisation (`GameServerCompany.cpp`, `ui/CompanyUi.cpp`).

- **Chartering:** at a registrar: a guildmaster (adventurers' guilds and hold halls). "I'd like
  to charter a company", then "Let me fill in the charter" (the dialogue's `charter` action,
  [DIALOGUE.md](DIALOGUE.md)) opens the **charter form**: a name, a tag and the fee
  (`game.json` `companies.charter_cost`, 100 gold). It closes when you walk more than 8 m from the
  registrar, or with Esc or its close button.
- **Names and tags:** a name is 3-24 letters, single spaces and apostrophes, starting and ending
  with a letter ("Smith's Hammer"); a tag is 2-4 letters, kept in capitals. Both are unique
  without regard to case ("There is already a company called ...", "... already uses the tag
  ...").
- **Membership:** one company per account, up to `companies.max_members` (100). The founder is its
  **Leader**; newcomers join as **Initiates**.
- **Invites:** a rank with `invite` (Officers and the Leader) invites someone online with no
  company (`/company invite name`); the invite prompt (Join / Decline, or `/company accept`, `/company decline`) lasts 60
  seconds. Someone who ignores you declines at once, as for parties. Members hear "X joined the
  company."
- **Leaving and removing:** anyone may `/company leave`; a rank with `kick` removes a lower
  rank (`/company kick name`; they hear "You were removed from ..."). When the Leader leaves,
  the longest-serving Officer leads, else the longest-serving member; the last one out ends the
  company, and its name and tag are free again.
- **Disbanding:** the Leader's `/company disband` (asks first) ends it for everyone. The last
  member leaving disbands it too. Either way the purse and the vault go to that last leader by
  mail, from the company's name: six things and up to 100,000 gold a letter, past the inbox's
  limit, so nothing is lost.
- **In chat:** `/company` (or `/co`) lists the roster: rank, level for those online, notes.
- **Company chat:** `/c text` reaches the members online (those who ignore you excepted), in
  green with `[Company]`. When a member logs in, the others online hear "X is online." there
  (friends already heard it as a friend).
- **Tags:** `<TAG>` before the name in chat, on nameplates (it rides on the player's appearance,
  resent to everyone nearby when they join or leave a company) and in `/who`.
- **The message of the day:** up to 200 bytes, set by a rank with `motd` (`/company motd text`;
  no text clears it). Members online hear it when it changes ("<TAG> Message of the day (X):
  ..."), everyone hears it at login, and the roster shows it. It is saved with the company.
  An action's strings hold 64 bytes, so the client sends it in up to four pieces, joined in
  order by the server.

### Ranks and permissions

Leader, Officer, Member, Initiate, highest first. `game.json` `companies.ranks` says what Officers,
Members and Initiates may do; the Leader may do everything (its row is refused):

| Permission | Officer | Member | Initiate | Means |
|---|---|---|---|---|
| `invite` | yes | | | invite players in |
| `kick` | yes | | | remove a lower rank |
| `promote` | yes | | | promote or demote a lower rank, never to your own rank |
| `motd` | yes | | | set the message of the day (milestone 7) |
| `notes` | yes | | | set a lower rank's note |
| `hall` | | | | lease or give up the hall (milestone 9; the Leader only, by default) |
| `withdraw_gold`, `withdraw_items` | -1 | 200, 5 | 0, 0 | from the vault, per real day; -1 = no limit (milestone 10) |

- **Promoting and demoting:** one rank at a time (`/company promote name`, `/company demote
  name`), only for a lower rank than yours, and never up to your own. Officer is as high as a
  promotion goes. Everyone online hears "X promoted Y to Member."
- **Handing on leadership:** the Leader's `/company lead name` (asks first) makes them the
  Leader; the old one becomes an Officer.
- **Succession:** when the Leader leaves, the longest-serving Officer leads, else the
  longest-serving member.
- **Notes:** a line (60 bytes) on each member: your own (`/company note text`; empty clears it),
  or a lower rank's with `notes` (`/company setnote name text`). Shown in the roster.
- **The wire:** `CompanyState` (83: your company and roster, or the charter form), `CompanyInvite`
  (84), actions `CompanyCharter` .. `CompanyMotd` (137-147)
  ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)). Saved in `companies` and `company_members`
  (schema v10) with the character rows in one transaction, so a charter and its fee go together.

### The company window

Stage 12 milestone 8 (`company.json`, `ui/CompanyUi.cpp`). **G** opens it (Esc or its close button
shuts it).

- **Top:** the company's name and tag, and the message of the day on parchment.
- **Roster:** online members first, then by rank and time served: name (grey offline), rank (the
  Leader in gold), level or "offline", days since joining ("new" on the first day), note. **Show
  offline** lists those offline too.
- **Manage** (or right click a row) opens a menu of what you may do to that member, from the rank
  table: Whisper and Invite to party (online), Promote and Demote (a lower rank, with `promote`),
  Set note (yours always; a lower rank's with `notes`), Make leader (the Leader; asks first) and
  Remove (a lower rank, with `kick`; asks first).
- **The text box** invites a name (with `invite`). Set note and **Set message** (with `motd`)
  reuse it: the button becomes Save note or Set message, with Cancel; an empty message clears it.
- **Leave** (asks first) and **Disband** (the Leader; asks first).
- Outside a company it says how to get into one: a guildmaster's charter, or an invite.

The client only offers what the rank table allows; the server checks every action again.

`company_charter.png`, `company_invite.png` and `company.png` show the form, the prompt and the
window ([GAME_UI.md](GAME_UI.md)).

### Company halls

Stage 12 milestone 9 (`GameServerCompany.cpp`, `ui/CompanyUi.cpp`, `company_hall.json`).

- **The purse.** Every company has one. Any member pays gold in: **Pay in** in the company
  window, or `/company deposit 250`. It comes out of their own gold in the same save. Gold is
  taken out at the vault, within the rank's daily limit ([the company vault](#the-company-vault)). A purse holds up to 2,000,000,000 gold.
- **Halls.** A `company_hall` town part stands in the guild quarter: one in every walled town,
  two in every city. Inside are a **Hall Clerk** (`hall_clerk`), the long table and the
  `company_vault` block that milestone 10 opens. A hall is named by its clerk's post, so the
  day and night clerks let the same hall. It shows as "Company hall, <town>".
- **The ledger.** Ask the clerk to "Show me the ledger" (the dialogue's `hall` answer). Its
  window shows the hall's name, whether it is to let, yours, or let to another company, the
  terms, your company's purse, and **Lease it** with what stops you if anything does. Walk more
  than 8 m away, or press Esc, to close it.
- **Leasing.** A rank with `hall` in the rank table leases a free hall. In the shipped table that
  is only the Leader. One hall per company. `game.json` `companies.hall_down` (500 gold) comes out of the
  purse and pays the first `rent_days` (7 real days).
- **Rent.** Then `hall_rent` (100 gold) comes out of the purse every `rent_days`. The server
  checks once a minute and catches up on any periods it missed while down, and members online
  hear about each payment. When the purse can't pay, the lease lapses: the hall is free again
  and members are told. A rank with `hall` can also **Give up hall** (or `/company release`);
  nothing is refunded.
- **The company window** shows the purse, the hall and when rent is next due. `/company` lists
  them too.

Anyone can walk into a hall, but only its company can open the vault in it.

`company_hall.png` shows the ledger at a hall to let, and `company.png` the purse and hall row.

### The company vault

Stage 12 milestone 10 (`GameServerVault.cpp`, `ui/VaultUi.cpp`, `vault.json`).

- **Opening it.** Press **E** at the `company_vault` block in your company's hall. A vault belongs
  to the hall whose clerk's post is within 16 m of it. Anyone else is told whose it is, or that
  only the hall's company can open it. It closes when you walk more than 7 m away or press Esc,
  and it also closes if you leave the company or the hall is lost.
- **Storage.** Tabs of 36 slots (`game.json` `companies.vault_tabs`, 2 by default, at most 4),
  shared by the whole company. It works like the personal bank: drag between vault and bag (shift
  for half a stack), double click to move a slot across, or right click for Take and Take one.
  Right click a bag slot for "Put in the company vault". Everyone with the vault open sees each
  change.
- **The purse.** Shown with **Take** and **Pay in** and a box for the amount. Paying in works
  from the company window too.
- **Rank limits, per real day:** the rank table's `withdraw_items` (things taken out: one per move
  out, whatever the count) and `withdraw_gold`. -1 means no limit, and the Leader has none. The
  shipped table: Officers have no limit, Members may take 200 gold and 5 things, Initiates
  nothing. Putting things in is never limited. A swap that sends something back out of the vault
  counts as taking it. The window shows what you may still take today, and the counts start
  again each day (UTC).
- **The log.** It records what was put in and taken out, gold paid in and taken out, leases, rent
  paid, a lapsed lease and giving a hall up. The newest 100 lines are kept, and the window shows
  the newest 50 with how long ago each happened.
- **Saving.** Every move writes the bag (or your gold) and the vault in one transaction with the
  character rows, so nothing can be duplicated or lost between them.

`vault.png` shows a Member's view: two tabs, some stock, what's left today and the log.

## Scripting

Stage 12 milestone 12 (`GameServerCommunityApi.cpp`). The functions and events are listed with
the rest in [ENGINEERING_GUIDE.md, section 4](ENGINEERING_GUIDE.md#4-lua-scripting-reference).

- **`bq.mail.send(to, subject, body [, opts])`** puts a system letter in a player's mailbox:
  `to` is an entity id or a character name, online or not. `opts`: `from` (the sender shown,
  1..32 bytes; default "The Postmaster"), `gold` (0..100,000) and `items`
  (`{ {item, count, variant}, ... }`, at most six stacks, each within its stack size). It costs no
  postage, can't be returned, and its gold and items come from nowhere, so a quest can pay out by
  mail. Bad arguments are errors; a player who doesn't exist or a full mailbox returns
  `false, why`.
- **`bq.company.of(player)`** and **`bq.company.find(name or tag)`** give a company as a table:
  `id, name, tag, motd, gold, hall` (its name, or ""), `leader` and `members`
  (`{name, rank, player}`, `player` 0 when offline); `of` adds the player's `rank`. `nil` when there's none.
- **`bq.company.log(company, text)`** adds a line to the company's log (the vault window shows it).
- **Events:** `OnMailReceived` when a letter arrives (sent, returned or from a script; `player` is
  0 if the recipient is offline), `OnCompanyChanged` for each change (`chartered`, `joined`,
  `left`, `removed`, `disbanded`, `promoted`, `demoted`, `leader`, `motd`, `hall_leased`,
  `hall_released`, `hall_lapsed`) with the `member` it was about and `by` whom, and
  `OnFriendOnline` to each player told that a friend came online.

```lua
-- assets/scripts/temple_thanks.lua: a reward by mail
bq.events.on("OnQuestCompleted", function(e)
  if e.quest == "rest_for_the_restless" then
    bq.mail.send(e.player, "With our thanks", "The dead sleep easier.", {from = "The Temple", gold = 20})
  end
end)
```

## Scripting the market

Stage 13 milestone 12 (`GameServerMarketApi.cpp`); listed with the rest in
[ENGINEERING_GUIDE.md, section 4](ENGINEERING_GUIDE.md#4-lua-scripting-reference).

- **`bq.market.reference(item [, variant])`**: the Merchant Guild's reference price for a unit,
  or `nil` for an item outside its basket. **`bq.market.sales(item [, variant])`**: its newest
  sales (`{count, price, at, channel}`, at most 20, oldest first).
- **`bq.market.post(seller, item, count, price [, {variant, days}])`** puts goods up at the
  Brokers as a named NPC seller ("Temple Stores"): no fee; when a player buys, the whole price
  sinks (`npc_market` in the gold ledger); unsold, it just goes. Bad arguments are errors.
  **`bq.market.cancel(id)`** takes an NPC's listing down; **`bq.market.listings([seller])`**
  lists them.
- **NPC sellers' accounts** start with `#` (the Guild's is `#merchant_guild`), so nobody can
  join with a name that starts with `#`.
- **Events:** `OnMarketSale` for every sale (Broker, stall, Consigner, and the Guild buying),
  with the item, price, the `cut` that sank, the seller's name and the buyer; `OnListingExpired`
  when a listing runs out.

```lua
-- The temple keeps a few potions on the market, a little under the going price.
bq.events.on("OnMarketSale", function(e)
  if e.seller == "Temple Stores" then
    local ref = bq.market.reference("minor_healing_potion") or 20
    bq.market.post("Temple Stores", "minor_healing_potion", 5, math.floor(ref * 5 * 0.9))
  end
end)
```

## Limits and scale

Stage 12 milestone 13 (`GameServerSocial.cpp`):
- **The allowance:** party, duel, company and trade invites and letters draw on one allowance of
  10 that refills one every 3 s. A request when it's spent is refused with "You're sending those
  too fast: wait a moment", and costs nothing; a refused invite or letter costs nothing either.
  Friend and ignore changes aren't rationed. `/who` keeps its own limit, one a second.
- **Presence:** when a friend or a company member logs in or out, the notice goes at once, but
  the friend list and roster that change because of it go out at most every 2 s. A login burst
  in a 100-member company sends each member a few rosters instead of one per login. Changes
  someone makes (a join, a promotion, a deposit) still go out on the next tick.
- **Lookups:** online players are indexed by account, so a roster of 100 and a list of 100 friends
  cost a lookup each, not a walk over every player.
- **Measured:** the server counts the bytes of friend lists, rosters, mailboxes and `/who`
  answers each second (`social_bytes` in the load test CSV; [LOAD_TESTING.md](LOAD_TESTING.md#community)).

## Parties

**Size and lifetime:**
- Up to 5 members.
- Parties are saved (Stage 6B): after a server restart, members are back in theirs when they log in
  (PERSISTENCE.md).

**Invites:**
- **Inviting.** Use `/invite name`, or select the player (click them) and press Invite in the
  Player panel. The invitee gets an Accept / Decline window.
- **Who can invite.** Only the leader can invite once there's a party. Someone already in a party
  can't be invited.
- **Timeout.** Invites expire after 60 s.

**The leader:**
- `/promote name` passes the lead; right-click a member in the party frame for the same.
- `/kick name` removes a member (`/partykick name` for moderators, whose `/kick` is the server's: [MODERATION.md](MODERATION.md#commands)).
- `/leave` leaves the party.

**Disbanding.** A party disbands when it's down to one member. A party with nobody online keeps
everyone's slot until it expires.

**Disconnects.** A member who disconnects keeps their slot for 5 minutes and is back in the party
on return. If the leader drops, the lead passes to the next online member.

**The party frame** lists members with level, class, a health bar, a crown for the leader, and
`(dungeon)` / `(offline)`.

**XP.** When a creature dies, party members within 40 m of anyone who earned XP from it get the
same XP, whether or not they hit it. Loot follows the party's loot mode (below).

**Quests.** Party members within 40 m share quest progress for objectives marked `party` (by
default kills, visits, talks and uses; [QUESTS.md](QUESTS.md#party-progress)).

**Dungeons:**
- **The leader** steps into a portal: party members within 25 m of the portal go into the
  leader's portal group with them, and the group launches as usual.
- **Party members** stepping into a portal join the group their party is in.
- **A latecomer** steps into the portal while their party is inside that dungeon (with room): they
  go straight to the party's instance.
- **From the overworld,** **Join in dungeon** on the party frame (`/join name`, `JoinInstance`)
  takes a member straight to a party mate's instance.
- Players with no party still share instances through the 10 s portal window (DUNGEONS.md).

### Raids

Stage 15 (protocol v25). A raid joins up to 4 parties: 20 players.

- **Forming.** A party leader turns their party into a raid (`/raidform`, `RaidForm`), or just
  invites another party (`/rinvite name`), which forms it first.
- **Inviting.** The raid leader or an assistant invites another party's **leader**; on Accept
  their whole party joins. A player in no party can't be invited to a raid: a party leader in the
  raid invites them into their party (`/invite`), which brings them into the raid.
- **Each party keeps** its own members, leader, party chat, loot mode and markers. Party chat
  stays in the party; **raid chat** (`/ra`) reaches everyone.
- **The raid leader** is the leader of the party that formed it, until they pass it on
  (`/raidpromote name`, or right-click a member in the raid window). If they leave or go offline,
  the first party's leader takes over.
- **Assistants.** The raid leader names them (`/raidassist name`, `/raidassist name off`, or the
  right-click menu). Assistants invite parties, start ready checks and place the raid's markers.
- **Leaving.** A party leader takes their party out (`/raidleave`, or Leave in the raid window). A
  party that breaks up leaves with it. A raid down to one party disbands.
- **The raid window** (right side of the screen) shows each party in a column: names, levels,
  health, the raid leader (`*`) and `(assist)`, with a Ready check button.
- **Saved** (Stage 16, schema v24) with the parties: after a server restart the raid is back, with its
  leader and assistants. The leader has 5 minutes from the first member's return before another
  party's leader takes over. Markers and ready checks aren't saved.
- **World bosses** (milestone 8) will count a raid as one group for credit and loot.

### Ready checks

- **Who starts one.** A party leader for their party (the **Ready?** button in the party frame,
  or `/rc`). In a raid, the raid leader or an assistant, for the whole raid.
- **Answering.** Everyone online in it gets a window: **Ready** or **Not ready**, within 30 s. The
  one who started it counts as ready.
- **The answers** show beside the names in the party frame (ready, not ready, `...`).
- **The end.** It ends when everyone has answered or after 30 s. Everyone gets a line, e.g.
  "Ready check: not ready: Abner; no answer: Cass." The answers stay in the party frame for 6 s.
- One at a time per party or raid.

### Target markers

- **Six symbols:** skull, cross, star, moon, square and diamond, drawn over the creature.
  Until the art agent's marker icons come, star and square use stand-in glyphs (a sun and a cube).
- **Placing.** Select a creature and right-click the target frame, or `/mark skull` (`/mark clear`
  removes it). Only living creatures, not players.
- **Who places them, and who sees them:**
  - Not in a raid: the party leader; the party sees them.
  - In a raid: the raid leader and assistants place the **raid's** markers, seen by the whole
    raid. Each party leader can still place their **party's** markers, seen by their party.
  - Where both put a symbol on the same creature, the raid's shows.
- **One each.** A symbol is on one creature at a time (placing it again moves it), and a creature
  has one symbol.
- **Gone** when the creature dies or leaves, or the party or raid breaks up.

### Loot modes

Stage 15 (protocol v24). The leader picks how the party's kills are looted, with the **Loot**
button under the party frame (it cycles Group, Personal, Free for all), or the `PartyLootMode`
action. Changes are announced in party chat.

**Who counts.** The kill's credit goes to a party member (the killer, or the top damager). The
members **near the kill** are those online in the same realm within 60 m of it, the credited one
first. A party with nobody else near loots as free for all.

| Mode | What happens |
|---|---|
| **Group** (new parties) | Only the designated looter may loot the corpse. The kill's gold is split evenly at once among the members near (the looter gets the odd coins). The better items go to the **group loot box**; the rest stay in the corpse for the looter. |
| **Personal** | Each member near gets their own roll of the creature's loot table, in a pool on the corpse only they can loot. The credited member's pool is the one rolled at the kill, so a rare's unique stays there. |
| **Free for all** | As before: the killer's party loots the corpse, first come first served. |

**The looter** is the leader unless the leader names another member: right-click them in the party
frame and choose **Make looter** (`PartyLootMode` with their name). The party frame marks them
`(looter)`. A looter who leaves or goes offline hands it back to the leader. If the looter isn't
near the kill, the credited member loots it instead.

**Better items** go to the box: all gear, runes, recipe scrolls, and stacks worth 25 gold or more
each. Items have no rarity tiers, so this stands in for "uncommon or better".

**Not saved.** The loot mode and looter aren't saved with the party: after a server restart a
restored party loots as a Group again, with the leader looting.

### The group loot box

- **Who votes.** A box opens for every member near the kill (60 m): a window lists each item with
  **Need**, **Greed** and **Pass**, how many have voted, and the seconds left. Party chat says what
  dropped.
- **Voting.** Each voter votes on each item. A vote may change until the box closes.
- **Closing.** A box closes when every voter has voted on every item, or after 60 s
  (`groupLootSeconds`).
- **Rolling.** Per item, the server rolls 1-100 for each Need voter. If there are none, it rolls
  for the Greed voters. The highest roll wins; a tie goes to whoever rolled it first (voters in
  order: the credited member first). The rolls and the winner are posted to party chat.
- **Everyone passes** (or nobody votes): the item goes to the looter.
- **Mail when full.** The winner gets it in their bag, or by mail ("Group loot") if their bag is
  full or they're offline.
- **Late or away.** Voters who leave the party or log out still win what they rolled for. A voter
  who logs back in sees their open boxes again.
- **Limits.** A party has at most 8 boxes open; a ninth rolls the oldest early.
- **Sitting.** Opening the box and voting don't move you or end any state. Sitting, resting and
  meditating don't exist yet; when they come, voting must not end them.

## Gold

- **Storage.** Gold is a per-character counter, not an item. It's saved with the character and
  shown beside the action bar and in trade and vendor windows (`CharacterState.gold`).
- **Sources:**
  - Loot tables pay `"gold": [min, max]` on top of their item rolls: creatures, chests and the
    Bone Warden's spoils.
  - Selling to merchants.
  - Trades.
  - Letters (Stage 12), and the company vault for its members.
  - **Dev servers:** the F3 Debug window's **+1000 gold** (`DevGold`, refused without
    `--dev-commands`), for play tests of charters, halls and postage.

## Trades

1. `/trade name` (within 5 m) or the Player panel's **Trade** button.
2. The other player accepts.
3. Both see the same window. Each side offers gold and up to 8 bag slots: gear, whole stacks, or
   part of a stack (v9: a count per slot; in the window, right click a bag item → 1 / Half / All, or
   use the - / + buttons).
4. **Any change to either offer clears both accepts.**
5. When both have accepted, the server checks everything again. Then it swaps the items and gold
   all at once and saves both characters in one transaction.
   - If an offered slot changed, or either side's bag can't take what it gets, the trade is
     cancelled and nothing moves.

**A trade is cancelled when:**
- the traders move more than 8 m apart;
- either dies or goes into combat (once open);
- either leaves the realm or logs out;
- the request isn't answered in 60 s.

`OnTrade` fires with `{a, b, gold_a, gold_b, items_a, items_b}`.

## Merchants

**Where they are.** Merchants are NPC creatures standing at `npc_anchor` markers whose `tag` is a
vendor id:
- the outpost's trader;
- the shrine's keeper;
- in towns ([TOWNS.md](TOWNS.md#districts-and-parts)): the market stalls' general store, metal
  merchant, tailor and jeweler, and the craft halls' smith, carpenter and enchanter trainers;
- Stage 13: a **pawnbroker** in every town (a `pawn_shop` stall; in a mountain hold, the great
  hall), and an **alchemist** (`stall_alchemist`) and a **wholesaler** (`warehouse`) in walled
  towns and cities;
- Stage 13: the **Artificer** at its bench in every adventurers' guild and hold guildhall (its
  dialog has Trade beside Commission).

An `npc_anchor` whose tag names an NPC creature rather than a vendor (`town_guard`, `priest_npc`,
`guildmaster_npc`) spawns that creature standing there, facing a direction hashed from its
position; it has no window.

`--dev-vendors` (Dev servers, on in `play_test.bat`) also puts both, and a banker (Stage 9), a
few metres south-west of world spawn. Bankers stand in every adventurers' guild and mountain
hold hall ([ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#bank)).

**What an NPC is:**
- creatures with `"npc": true` have no AI;
- they are nobody's enemy, so they can't be hurt;
- they never aggro.

**Using them.** Press E on one within 5 m to open its window (`Talk`, then `VendorOpen`; a merchant with quests for you shows its quest dialog first, with a Trade button: [QUESTS.md](QUESTS.md)). The window has three
tabs:
- **Buy:** price per purchase, stock (`-1` = unlimited; restocks every `restock_seconds`).
- **Sell:** the categories it `buys` (material, refined, rune, prop, misc, part, gear), at
  `value × sell_rate`, and its own kinds of goods (`prefers`) at `value × prefer_rate`. Under an
  item's name the tab says which merchant would pay more for it ("Tailor and Tanner pays 14 g").
- **Buy back:** your last 10 sales, for what you were paid.

Walking more than 7 m away closes the window.

**Values** (`itemValue`):
- **Stack items:** `"value"` in the item data. Defaults by category: material 2, refined 8, rune 60,
  prop 20, misc 4.
- **A part:** its material units at the material's item value, plus 5.
- **Gear:** 10, plus its parts, plus 25 per upgrade and 40 per affix.
- **Buy prices** are `price`, or `value × count × markup`.

**Specialty stores** (Stage 13). A merchant pays more for its own kind of goods. An item's
**trade kinds** (`tradeKinds`) are its trade category, then:
- **gear:** its slot kind (`weapon`; `armour` for head, chest, legs, feet and shields; `tool` for
  picks and axes; `jewellery` for rings and amulets) and the material category most of it is made
  of, by part cost (`metal`, `wood`, `hide`, `cloth`, `gem`, `relic`; the first part wins a tie),
  and `affixed` when it has affixes;
- **a part:** its material's category;
- **a stack:** the category of the material it supplies (iron ingot: `metal`) and its `tags`
  (`herb`, `food`, `potion`, `alchemy`, `magic`; ores carry `metal`, logs `wood`, pelts `hide`;
  bone dust, the Warden's Core and the Artificer's Voucher `magic`).

A merchant buys anything whose category is in `buys` at `sell_rate`, and anything with a kind in
`prefers` at `prefer_rate`, even outside `buys`: the tailor buys leather boots, though not gear.

| Merchant | Prefers | Pays for those | Pays for the rest it buys |
|---|---|---|---|
| Master Smith | weapons, tools, metal (so metal armour) | 0.5 | 0.35 |
| Ore and Ingots | metal | 0.45 | 0.35 |
| Tailor and Tanner | cloth, hide (so leather and cloth armour) | 0.5 | 0.35 |
| Jeweler | gems, jewellery | 0.5 | 0.4 |
| Master Carpenter | wood | 0.5 | 0.35 |
| Master Enchanter | runes | 0.5 | 0.4 |
| Innkeeper | food | 0.45 | 0.3 |
| Alchemist | herbs, potions, vials | 0.5 | 0.3 (other consumables) |
| Pawnbroker | | | 0.2, for anything |
| Wholesaler | | | 0.3 for raw and refined materials, rising to 0.45 for a full stack |
| Artificer | runes, gems, magical materials, gear with affixes | 0.55, plus its standing bonus | 0.3 (nothing else) |
| General Goods (consumables, props, misc), Outpost Trader (nearly anything), Shrine Keeper | | | 0.3, 0.3, 0.4 |

**The pawn shop** buys anything at 0.2, and puts what it buys back on sale (`resale` in its
data): an hour after the sale, for a day, at the item's value × 2, at most 24 things (the oldest
go first). Resale stock shows in the Buy tab after the shop's own, one of each. The buyer's
`VendorBuy` carries the price they saw, so a shelf that changed under them refuses ("That's no
longer for sale"). Buying back a pawned thing takes it off the shelf (or keeps it from getting
there), and once someone buys it from the shelf it leaves its seller's buy back. The shelf is
saved (schema v14 `vendor_resale`, with the characters) and survives a restart, less what ran
out while the server was down; buy back lists are not saved.

**The wholesaler** deals in bulk (`bulk` in its data). Selling, it pays its `sell_rate` rising
evenly to `bulk.sell_rate` for a full stack, for the stack as sold (shift-selling one gets the
base rate). Buying, it sells bundles of 20 to 100 and takes `step` off for each `per` units
bought at once past the first, at most `most`: one bundle of 60 ore is 20% off, five bundles of
20 (shift) are 30% off the lot. Listed prices include the discount for one purchase. Its deepest
price stays above what it pays, so buying in bulk and selling back never makes gold (checked at
load).

**The Artificer** trades in magic: runes, gems, bone dust, cores and gear with affixes, at 0.55,
so an affixed piece fetches more there than at the smith. It pays more as your standing with the
Artificers Guild rises (`standing_pays`): the tier's discount is added to its rate, 0.60 at
Friendly up to 0.70 at Exalted, and the Sell tab's hint says so. It sells runes and gems; the
woodsman and prospector runes and a sapphire focus gem wait for Friendly, the Lifedrinker rune
and a Warden's Core for Honored. Its best rate plus the largest discount stays below its
cheapest price, so buying and selling back never makes gold (checked at load).

`assets/data/vendors/<file>.json`:

```json
{ "vendors": [
  { "id": "outpost_trader", "name": "Outpost Trader", "creature": "trader_npc",
    "sell_rate": 0.3, "markup": 1.5, "restock_seconds": 300,
    "buys": ["material", "refined", "part", "gear", "prop", "misc"],
    "sells": [ { "item": "coal", "count": 8 },
               { "item": "pick_head", "variant": "copper" },
               { "item": "forge", "price": 90, "stock": 3 } ] } ] }
```

Loading checks that the items and categories exist, and that the creature exists with `npc: true`.
A specialty store adds `"prefers": ["cloth", "hide"], "prefer_rate": 0.5`; loading checks that each
kind is a category, a gear slot kind, a material category or some item's tag.

## The market

Stage 13 (milestone 5: the server; milestone 6: the Broker window and the shipped Brokers).
Players sell to each other through **Brokers**: a vendor with `"broker": true`. Every town has
one, in a `broker_office` in one of its quarters; in a mountain hold, in the great hall beside
the pawnbroker. Talking to one
opens the market instead of a shop (`VendorOpen` opens it like `MarketOpen`). A listing is seen
and bought at any Broker on the server.

- **Listing** (`MarketList`): a bag slot, how many of a stack (0 = all), a price for the lot
  (1 to `max_price`, 10 000 000) and how long: 1, 3 or 7 days (`game.json` `market.days`).
  The fee is 1% of the price for each day (`fee_per_day`), at least 1 gold (`fee_min`), paid up
  front and never refunded. At most 20 listings each (`max_listings`). The item leaves the bag at
  once; the market holds it.
- **Searching** (`MarketSearch`): listings whose item name holds the search (any case), 50 a
  page, with the seller's name and time left. Filters (milestone 6): a trade category (`gear`,
  `part`, `material`, ...) or kind (`weapon`, `armour`, `affixed`, ...), the slot gear is worn in,
  a material tier range (gear: its best part's material; parts and materials: their own; things
  with no material never match a tier), and a price range for the lot. Sorted cheapest each
  first, newest first, or soonest to run out. A page past the end shows the last one.
  `MarketOpen` shows your own listings, the soonest to run out first.
- **Recent prices** (`MarketPrices`, milestone 6): a bag slot; the next `MarketState` carries the
  newest 10 sales of what it holds (same item, part variant or gear template): the price for
  the lot, how many, and how long ago.
- **Buying** (`MarketBuy`): the listing's id and the price you saw. The price comes out of your
  gold, and the item goes to your bag, or by mail when it doesn't fit. Two buyers for one
  listing: the first wins, and the second is told "Already sold". You can't buy your own.
- **Proceeds:** the seller gets the price less the Broker's cut (5%, `cut`, rounded down) by
  mail from The Broker ("Sold: Hide x2"), and a chat line if online. Letters over 100 000 gold
  are split.
- **Cancelling** (`MarketCancel`): your listing comes back to your bag (by mail if the bag is
  full); the fee doesn't.
- **Expiry:** an unsold listing comes back by mail ("Expired: ..."), checked every 10 seconds.
- **Saving:** listings and sales are saved (schema v15) in the same transaction as the gold,
  bags and letters they moved, so a sale is all or nothing; they survive a restart. The newest 20
  sales of each item (by item, part variant or gear template) are kept for price history.
- Walking more than 7 m from the Broker closes the window; the market needs a saved character.

### The Broker window

`ui/BrokerUi.cpp`, `assets/ui/screens/broker.json` (milestone 6). E on a Broker opens it; Esc,
the close button or walking away closes it. Three tabs:
- **Browse:** a name box, menus for what kind (weapons, armour, tools, jewellery, gear with
  affixes, any gear, parts, materials, refined goods, runes, consumables, props, other), the
  slot, the tier and the order, a highest price box, and Search. Each row shows the item, the
  seller and time left, the price for the lot and each, and Buy (greyed when it is yours or you
  can't afford it). Pages with < and >.
- **My Listings:** your listings with time left and Cancel (the fee is not refunded).
- **Sell:** pick a bag slot (that asks for its recent prices), how many, the price for the lot
  and 1, 3 or 7 days. It shows the fee and what you get if it sells, and the recent sales: the
  middle price each, the range, and the last few. List it is greyed until there is a price and
  you can pay the fee.

### Bazaar stalls

Stage 13 milestone 7. Walled towns have a Bazaar of 4 stalls and cities one of 8 (`bazaar_stall`
parts, with the `stall_steward` booth, in a quarter: the market squares are full). A rented
stall sells its renter's goods to whoever walks up to it, and only there; Brokers find its goods
but don't sell them.

- **The Bazaar Steward** (`bazaar_steward`) rents its town's stalls: 40 gold a day
  (`game.json` `market.stall_rent`), paid 1 to 7 days ahead (`stall_max_days`), one stall per
  character. **Renew** adds days, up to 7 ahead. **Give up** frees the stall at once; the rent
  isn't refunded.
- **The stall merchant** (`stall_merchant`) stands at a rented stall, and only then.
- **Stocking:** at the Steward or your stall's merchant, put up to 12 things (`stall_slots`)
  from your bag, each with a price for the lot (1 to `max_price`). No fee. **Take back** returns
  one to the bag (or by mail when the bag is full).
- **Buying:** at the stall, the price you saw. The goods go to your bag (or by mail), and the
  renter gets the price less 2% (`stall_cut`, rounded down) by mail from The Bazaar, with a chat
  line if online. You can't buy your own. Two buyers: the first wins. Sales count in the price
  history with Broker sales.
- **Rent running out:** the stall closes ("Closed: Stall 2, Ashford" from The Bazaar, with its
  goods), the merchant leaves, and the stall is free. Checked every 10 seconds.
- **Saving:** stalls are saved (schema v16 `bazaar_stalls`), their goods as market listings on
  channel 1, in the character flush's transaction. A restarted server brings a rented stall's
  merchant back when the stall wakes.
- **The window** (`ui/BazaarUi.cpp`, `assets/ui/screens/bazaar.json`): at a Steward, the days to
  rent for, the town's stalls (free ones with Rent; yours with Renew and Give up), and your goods
  with Take back and stocking from the bag. At a stall, its goods with Buy (Take back and
  stocking if it's yours). Esc, the close button or walking 7 m away closes it.
- **In the world** (milestone 8): a rented stall's **sign** shows its renter's name; a free one
  reads "For Rent". Its **goods stand on the counter**, in the order they were stocked and spread
  evenly along it: gear and parts as their own models (slowly turning), anything else as its icon
  on a card (a colour swatch when it has no icon), smaller the more there are. Every second the
  server sends each player in the overworld the rented stalls within 160 m, their renters and
  goods (`StallShow`), when that changed. The client finds each stall's sign and counter in its
  own town plan, from the part's `stall_sign` and `stall_display` markers (see
  [TOWNS.md](TOWNS.md#bazaar-stalls-in-the-world)); signs are drawn within 96 m, goods within 64 m.
- **At a Broker** (milestone 8): a search finds stall goods too, marked "at Stall 2, Ashford",
  with the time the stall's rent has left. They can't be bought there ("Buy it at Stall 2,
  Ashford"). They are not in My Listings, and don't count against the 20-listing limit.

### Consignment

Stage 13 milestone 9. Every Bazaar has a **Consigner** (`consigner`, in the Steward's booth,
`stall_steward`): leave goods with it and it sells them to whoever comes by, with nothing paid up
front and no stall to rent. It is local to its town, like a stall.

- **Leaving goods:** from your bag, with a price for the lot (1 to `max_price`). Free. At most 10
  things per character with one town's Consigner (`game.json` `market.consign_max`).
- **Buying:** at that town's Consigner, the price you saw. The goods go to your bag (or by mail),
  and the seller gets the price less 15% (`consign_cut`, rounded down) by mail from The
  Consigner, with a chat line if online. You can't buy your own. Two buyers: the first wins.
  Sales count in the price history.
- **Taking back:** at the same town's Consigner, to the bag (or by mail when it's full).
- **Unsold** after 7 days (`consign_days`), goods come back by mail ("Unsold: Hide x4" from The
  Consigner), in the market's 10-second sweep.
- **At a Broker:** a search finds consigned goods, marked "at the Consigner, Ashford", to buy
  there; Cancel on one says to take it back from the Consigner. They aren't in My Listings and
  don't count against the Broker's limit.
- **Saving:** consigned goods are market listings on channel 2 with the place
  `consign@<town>`, saved like the rest (no schema change).
- **The window** (`ui/ConsignUi.cpp`, `assets/ui/screens/consign.json`): **For Sale**, everything
  left here, cheapest each first, 50 a page, with Buy; **Your Goods**, yours here with Take back,
  and leaving more from the bag. Esc, the close button or walking 7 m away closes it.

### The NPC market

Stage 13 milestone 10. A small server has few traders, so the **Merchant Guild** keeps the
Brokers stocked and puts a floor under prices. It only deals at Brokers, never at stalls or the
Consigner, and only in the goods of its basket.

- **The basket** (`assets/data/market/npc_market.json`): materials, refined goods, consumables
  and a few parts (`"variant"` makes an entry a part of that material). Each has a `lot` (how
  many it posts at once) and a `daily_volume` (the most it posts, and the most it buys, in a
  server day). No file: an empty basket, and the Guild does nothing.
- **The reference price** of a basket item, a unit: its `value` x 1.5 until it has sold; then the
  median of its newest 20 sales (`ref_sales`), kept within 0.5x and 3x its value (`ref_min`,
  `ref_max`). Sales to the Guild don't count, so it can't drag a price down.
- **Every 10 minutes** (`interval`; the first an interval after the server starts):
  - **It buys** player Broker listings of basket goods priced at or below 0.8x the reference
    (`buy_max`), the best bargains first, until the day's 5 000 gold (`daily_gold`) or an item's
    volume runs out. The seller gets the price less the Broker's cut by mail ("The Merchant Guild
    bought your Hide x4..."). That gold is new to the economy, which is why the day is capped.
  - **It posts** a lot of each basket item at 0.9x to 1.3x the reference (`sell_min`,
    `sell_max`), for 3 days (`list_days`), while fewer than 3 lots of it are up (`max_lots`).
    Its listings show "Merchant Guild" as the seller (account `#merchant_guild`); players buy
    them like any other, and the sale counts in the history. The gold paid leaves the economy.
- **Unsold** Guild goods vanish when they expire; there is nobody to mail them to.
- **Server days** are unix days. The day's totals start again with the server.
- **Off:** `game.json` `market.npc.enabled: false`. **Dev servers:** `/market tick` runs it at
  once and says what it did (`DevMarketTick`).
- The server log has a line per run: lots posted and bought, and the gold spent today.

### Gold in and out

Stage 13 milestone 11. The server keeps a ledger of the gold it **makes** and **sinks**, so a
balance problem shows (`bq/sim/GoldLedger`).

| Made | Sunk |
|---|---|
| `loot` (creatures' gold) | `vendors` (buying from stores, resale and buyback) |
| `quests` (rewards) | `repairs` |
| `vendors` (selling to stores) | `bank_tabs` |
| `npc_market` (the Merchant Guild buying, less the cut) | `companies` (charters, hall rent) |
| `scripts` (gold in a script's letter) | `postage` |
| `dev` (Dev gold) | `market_fees`, `market_cuts` (Broker, stall and Consigner cuts) |
| | `stall_rent`, `travel` (caravans) |
| | `npc_market` (players buying the Guild's goods) |
| | `mounts` (Bridles bought from a store; Stage 15, [ITEMS_AND_CRAFTING.md](ITEMS_AND_CRAFTING.md#mounts)) |

Gold moving between players isn't counted: trades, gold in letters, company purses, and market
sales (the buyer's gold reaches the seller; only the cut is sunk).

- **Every hour** the server logs `gold this hour: made 1200 (loot 800, quests 400), sunk 300
  (vendors 300), net +900` (category `economy`).
- **The stats CSV** (`--stats-csv`) has `gold_made` and `gold_sunk` each second
  ([LOAD_TESTING.md](LOAD_TESTING.md#reading-the-server-csv)).
- **Dev servers:** `/economy` (`DevEconomy`) shows the same since the server started, this hour
  and the last hour, then the gold in online purses and what the Guild has spent today.
- The ledger is in memory: a restart starts it again.

### Market limits

Stage 13 milestone 13 (`GameServerMarket.cpp`). The load test:
[LOAD_TESTING.md](LOAD_TESTING.md#market).
- **Allowances:** searches (`MarketSearch`, and `MarketPrices`) draw on an allowance of 5 that
  refills one a second (`game.json` `market.search_burst`, `search_every`). Listings (at a Broker,
  on a stall or with a Consigner) draw on one of 10 that refills one every 2 s (`list_burst`,
  `list_every`). When it's spent the request is refused with "You're sending those too fast: wait
  a moment". A request refused for any other reason spends nothing. Opening the market (your own
  listings), buying and cancelling aren't rationed.
- **Search cost:** every listing is added and removed through `putListing` and `dropListing`,
  which keep a flat array of search rows: the price, times and channel, and the item's name in
  lower case, trade kinds, tier, gear slot, units and market key, worked out once (a listing's
  item never changes). A search walks that array side by side instead of the listings' tree,
  and puts in order only the rows up to the page asked for. Each seller's Broker listing count is
  kept as listings come and go, so the limit check and "your listings" don't walk the market.
  The NPC market reads the same keys.
- **The buy race:** the server is one thread, so the first `MarketBuy` to arrive takes the listing
  and every later one in the same tick is told "Already sold". The buyer's gold, their goods,
  the seller's letter and the sale are written in one transaction.
- **Measured:** the stats CSV has `market_searches`, `market_search_ms`, `market_search_max_ms`
  and `market_bytes` (the `MarketState`s sent) each second
  ([LOAD_TESTING.md](LOAD_TESTING.md#reading-the-server-csv)).

## Duels

1. `/duel name` (within 30 m, overworld only) or the Player panel's **Duel** button.
2. The other player presses Fight.
3. A 3 s countdown starts.
4. The two can hurt each other, and only each other. A 40 m ring is drawn on the ground around the
   spot between them.

**A duel ends when:**
- **One drops to 1 health.** Nobody dies in a duel: the blow that would kill leaves them at 1
  health, and the other player wins.
- **One forfeits** (`/forfeit`).
- **One leaves the ring** or the overworld.
- **3 minutes pass** (no winner).
- **One logs out.**

Harmful statuses are cleared from both players at the end. `OnDuelEnd` fires with
`{winner, reason, a, b}`.

**The hostility rule** (`GameServer::hostile`) is used by every hit, AoE, projectile, soft lock,
heal and Lua entity query:
- NPCs are nobody's enemy, except guards (Stage 11, [FACTIONS.md](FACTIONS.md#guards));
- two players are enemies only while dueling each other;
- a creature and a player: its faction's attitude to players; a guard: only players Hostile to its faction (Stage 11, [FACTIONS.md](FACTIONS.md));
- two creatures: the faction matrix.

Bystanders can still heal duellists.

## Tests

`test_economy.cpp` (Stage 13 milestone 12, scripting the market): over ENet (port 27344)
`bq.market.reference` in and outside the basket, `post` and its refusals, `listings`, a player
buying a script's listing (`OnMarketSale` with the whole price as the cut, sunk), `sales`, a sale
between players, `cancel` (an NPC's, not a player's), `OnListingExpired` for an NPC's and a
player's listing, and a `#` name refused. The Editor's self-test covers the Market and Vendors tabs.

`test_economy.cpp` (Stage 13 milestone 11, gold in and out): the ledger's sums, its text and its
hours; over ENet (port 27343) Dev gold made, a listing fee and a sale's cut sunk (the rest of the
sale not counted), players buying from the Guild sunk, `/economy`, and an hour ending.

`test_economy.cpp` (Stage 13 milestone 10, the NPC market): the reference price (start, median,
window and bounds), the basket and its refusals, the `game.json` terms and refusals; over ENet
(port 27342) a run posting a lot of everything in the basket within its price band, the 3-lot
limit, a player buying a Guild lot (a sale in the history), the Guild buying a bargain and not a
dearer listing (the seller paid by mail, no history), the day's gold cap, Guild goods vanishing
unsold, and `/market tick`.

`test_economy.cpp` (Stage 13 milestone 9, consignment): the `game.json` terms and refusals, the
`consign` flag, `ConsignState` round trips and garbage; over ENet (port 27341) a Consigner with no
Bazaar, leaving goods and its refusals, the 10-thing limit, Broker search and its refusals,
buying with the cut by mail, another town's Consigner, taking back, and unsold goods by mail.
`test_towns.cpp`: a Consigner in walled towns and cities, none elsewhere.

`test_economy.cpp` (Stage 13 milestone 8, stalls in the world): `StallShow` and a market row's
`where` round trip, and a stall with no renter is refused; over ENet (port 27340) nothing sent
before a stall is rented, then the renter and goods in stocking order to everyone near, stall
goods found at a Broker with their stall and time left and refused there, not in the renter's
listings, the counter after a sale, out of range and back, and a stall given up.
`test_towns.cpp`: every stall part has counter cells and one sign.

`test_economy.cpp` (Stage 13 milestone 7, Bazaar stalls): the v16 table, the `game.json` stall
terms and refusals, the `bazaar` and `stall` flags, `BazaarState` round trips and garbage; over
ENet (port 27338) renting and its refusals, renewing up to the limit, stocking, buying with the
cut by mail, taking back, the rent running out (goods by mail, merchant gone, window closed),
giving up, and walking away; (port 27339) a rented stall and its goods over a restart.
`test_towns.cpp`: a Steward and 4 stalls in walled towns, 8 in cities, none elsewhere.

`test_economy.cpp` (Stage 13 milestone 6, the Broker window): `tradeTier`; `MarketState`'s
order and recent prices round trip; over ENet (port 27337) every filter, the three orders, a
page past the end, refused searches, and recent prices before and after a sale.
`test_towns.cpp`: every town has a Broker.

`test_economy.cpp` (Stage 13 milestone 5, the market): the v15 tables (listings with stacks and
gear, the 20 newest sales per item), `game.json` `market` and its refusals, the `broker` flag,
`MarketState` round trips and garbage; over ENet (port 27335) listing and its refusals, the
fee, searching by any case, buying with the cut by mail, two buyers for one listing, cancelling
and walking away; (port 27336) listings and price history kept over a restart, and a listing
running out and coming back by mail.

`test_community.cpp` (Stage 12): `FriendsState` round trips and garbage; the `friends` and
`ignores` tables (order kept, rewritten, a v7 file upgraded); over ENet (port 27316): every
refusal, adding by any case, the online list with levels, logout and login notices, ignore
filtering of say, world, whispers and party chat, party, duel and trade invites refused as if
declined, the lists excluding each other, adding an offline player, and a restart. Milestone
2: `WhoList` round trips, garbage and the 50-row cap; over ENet (port 27317) everyone by name
with level and place, filters by part of a name, level, range and class, and the rate limit.
Milestone 3: `MailSend` and `MailState` round trips and garbage; the `mail` tables (stacks and
gear, the gear uid, taking and erasing); over ENet (port 27318) every refusal, postage, part of a
stack, arrival and its notice, reading, taking, deleting, returning, ignored senders, a letter
waiting for an offline player, a restart with the login notices, and both 30-day expiries.
Milestone 5: `CompanyState` and `CompanyInvite` round trips and garbage, the name and tag rules,
the `companies` tables; over ENet (port 27319) a charter through the guildmaster's dialogue and
its refusals (no form, bad names, the fee, taken names and tags), invites declined and accepted,
rank checks, removing, a restart, succession, the last member leaving, disbanding, and the form
closing when you walk off.
Milestone 13: 32 players over ENet (port 27325) in one company with full friend lists: each roster
arrives a few times in the login burst; 16 logging out and in send Load01 two lists and two
rosters; ten letters at once go and two are refused, an invite shares the allowance and it refills;
31 letters reach one mailbox; the social bytes stay under 2 KB/s per player.
Milestone 12: over ENet (port 27324) `bq.mail.send` by name and by id with gold and an item, its
refusals, `OnMailReceived`; `OnCompanyChanged` for a charter, a join, a promotion, leaving and
disbanding; `bq.company.of`, `find` and `log`; `OnFriendOnline` when a friend logs back in. The
Editor self-test checks the Stage 12 data ([TOOLS_EDITOR.md](TOOLS_EDITOR.md)).
Milestone 10: the `CompanyVault` codec (slots past the tabs refused), `vault_tabs` out of range
refused; over ENet (port 27323) opening refused before the lease and to a stranger, a move
before opening, putting the bag's logs in, a Member's five things a day and the sixth refused,
another member's open window seeing it, putting back and moving within the vault (neither
limited), the 200 gold a day, a restart keeping the vault, the log and the day's counts, and
giving up the hall closing the vault.
Milestone 9: `CompanyState`'s purse, hall and ledger fields (a round trip; a purse or hall
without a company refused), `rent_days` out of range refused; over ENet (port 27322) the clerk's
ledger and its terms, paying in (none, too much, outside a company), the rank table refusing an
Initiate, leasing (an empty purse, a second hall, a stranger seeing whose it is), a restart
keeping the purse and lease, rent paid and then a lapse when the purse is short, and giving a
hall up. `test_towns` checks for a hall in every walled town and two in every city, each with
its clerk, and that the vault block exists.
Milestone 8: the window is client UI over milestones 5-7's actions (no new wire or server
code); `company.png` shows it, and the screen tests load `company.json`.
Milestone 7: the `Company` channel, the tag in `ChatMessage`, `EntityAppearance` and
`CompanyState`'s message of the day (round trips, a client refused on System); over ENet (port
27321) company chat reaching members only, the refusal outside a company, tags in say, on
nameplates (and off again after leaving) and in `/who` filtered by tag, the message of the day
(the rank table, too long, one in pieces, heard by members), and after a restart the message at
login and a member's login notice.
Milestone 6: the rank table from `game.json` (defaults, a change, a refused leader row and limit);
over ENet (port 27320) promoting and demoting within the rules, the table refusing an Initiate,
notes (own, a lower rank's, too long), handing on leadership, a restart keeping ranks and notes,
and an Officer succeeding ahead of an Initiate.
Milestone 4: sending refused with no mailbox near, taking refused when it's gone (reading still
works); `test_towns.cpp` finds one mailbox near the arrival spot in every town type.

`test_social_loopback.cpp`:
- **Messages:** chat cleaning; v8 round trips and truncated packets.
- **Chat:** say range; world; whispers and their echo; whispering someone offline; party chat
  without a party; the `OnChat` rewrite and drop; the spam mute.
- **Parties:**
  - invites, and invite rules;
  - party chat;
  - shared XP;
  - the leader taking the party into the crypt, and a latecomer joining them inside;
  - promote, kick and disbanding.
- **Trades:** offers; gold limits; accepts cleared by a change; the atomic swap; cancelled by
  distance.
- **Merchants:**
  - an npc can't be hurt;
  - buying without gold is refused;
  - selling, and refusing categories it doesn't buy;
  - buy back;
  - buying uses stock and gold;
  - the window closes at a distance.
- **Duels:**
  - no damage between players outside a duel;
  - damage only between duellists;
  - ending at 1 health;
  - forfeit;
  - leaving the ring.

`test_economy.cpp` (Stage 13): milestone 1, the trade kinds of gear, parts and stacks with the
shipped data; each specialty store's rate for its own kinds and the rest; who pays most (the
Sell tab's hint); `prefers` and `tags` checked at load; `VendorStock` carrying `prefers`. Milestone 2: the pawn
shop's and alchemist's rates, the narrowed general store, `resale` checked at load; over ENet
(port 27330) the resale shelf: its delay, price, a stale price refused, buy back and resale taking
the thing from each other, the limit and expiry; the shelf saved over two restarts (ports
27331-27332). Milestone 3: the wholesaler's rate and discount curves, `bulk` checked at load;
over ENet (port 27333) bulk selling and buying. Milestone 4: the Artificer's kinds, rates and
locks, `standing_pays` checked at load; over ENet (port 27334) selling an affixed sword at
Neutral and at Exalted.
