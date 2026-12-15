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
| System | from the server: joins, invites, duel results | — |

- **Opening chat:** Enter opens the box, `/` opens it with a slash. `/help` lists the commands.
  While you type, game keys are off.
- **Cleaning.** The server cleans every message (`sanitizeChat`):
  - it keeps valid UTF-8 only and drops control and bidi-override characters;
  - it trims the text and cuts it to 200 bytes, never mid-character.
- **Rate limit.** 5 messages per 5 s. A 6th mutes the sender for 10 s.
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
(within 64 m of its centre), or else the biome. A company tag will show before the name
(milestone 7).

- **Filters:** each word of `/who` is a level (`12`), a level range (`10-15`), a class (its id or
  name: `mage`, `Guardian`) or else part of a name (any case). `/who` alone lists everyone.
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
- `/kick name` removes a member.
- `/leave` leaves the party.

**Disbanding.** A party disbands when it's down to one member. A party with nobody online keeps
everyone's slot until it expires.

**Disconnects.** A member who disconnects keeps their slot for 5 minutes and is back in the party
on return. If the leader drops, the lead passes to the next online member.

**The party frame** lists members with level, class, a health bar, a crown for the leader, and
`(dungeon)` / `(offline)`.

**XP.** When a creature dies, party members within 40 m of anyone who earned XP from it get the
same XP, whether or not they hit it. Loot stays personal.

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

## Gold

- **Storage.** Gold is a per-character counter, not an item. It's saved with the character and
  shown beside the action bar and in trade and vendor windows (`CharacterState.gold`).
- **Sources:**
  - Loot tables pay `"gold": [min, max]` on top of their item rolls: creatures, chests and the
    Bone Warden's spoils.
  - Selling to merchants.
  - Trades.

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
  merchant, tailor and jeweler, and the craft halls' smith, carpenter and enchanter trainers.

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
  `value × sell_rate`.
- **Buy back:** your last 10 sales, for what you were paid.

Walking more than 7 m away closes the window.

**Values** (`itemValue`):
- **Stack items:** `"value"` in the item data. Defaults by category: material 2, refined 8, rune 60,
  prop 20, misc 4.
- **A part:** its material units at the material's item value, plus 5.
- **Gear:** 10, plus its parts, plus 25 per upgrade and 40 per affix.
- **Buy prices** are `price`, or `value × count × markup`.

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

`test_community.cpp` (Stage 12): `FriendsState` round trips and garbage; the `friends` and
`ignores` tables (order kept, rewritten, a v7 file upgraded); over ENet (port 27316): every
refusal, adding by any case, the online list with levels, logout and login notices, ignore
filtering of say, world, whispers and party chat, party, duel and trade invites refused as if
declined, the lists excluding each other, adding an offline player, and a restart. Milestone
2: `WhoList` round trips, garbage and the 50-row cap; over ENet (port 27317) everyone by name
with level and place, filters by part of a name, level, range and class, and the rate limit.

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
