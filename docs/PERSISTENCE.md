# Persistence (Stage 6A)

Players keep their progress across server restarts. Everything a server saves lives in one data
folder per world:

```
cache/server/world_<seed>/
    game.db        SQLite: accounts, characters, inventories, gear, world timers and props
    game.db-wal    SQLite's write-ahead log (part of the database while the server runs)
    regions/       binary region files: the overworld's edited columns
        r.<rx>.<rz>.bqr
```

**Server flags:**
- `--data-dir DIR` picks another folder.
- `--no-save` runs with nothing read or written (the old in-memory behaviour).

**Code:**
- `bq/persist/`: `Database`, `IoThread`, `CharacterStore`, `RegionFile`;
- `GameServerCharacter.cpp` (characters);
- `GameServerWorld.cpp` (world).

## The database (ADR-0022)

SQLite 3.54.1, vendored as `external/sqlite`. Schema version in `PRAGMA user_version`;
`store::migrate` brings older files up step by step and refuses a newer file.

| Table | Holds |
|---|---|
| `accounts` | `name` (folded, the key), `display`, `key_hash`, `salt`, `created`, `last_login` |
| `characters` | per account: class, spec, level, xp, gold, position + yaw, action bar (JSON), `inventory_saved`, `look` (JSON, schema v3), `quests` (the quest log as JSON, schema v4; [QUESTS.md](QUESTS.md#saving)), `bank_tabs` (2-4, schema v5), `has_bind`, `bind_x`, `bind_y`, `bind_z`, `bind_name` (the respawn point), `recall_ready_at` (unix seconds), `explored` (fog-of-war cells, BLOB), `towns_visited` (schema v6; [WORLD_MAP_AND_TRAVEL.md](WORLD_MAP_AND_TRAVEL.md#bind-points)), `talents` (JSON `{"t": {talent: rank}, "resets": n, "since": unix seconds}`, schema v17; [CLASSES_AND_ABILITIES.md](CLASSES_AND_ABILITIES.md#talents)), `title` (the title worn, schema v20; [ACHIEVEMENTS.md](ACHIEVEMENTS.md)) |
| `character_skills` | per account and skill (schema v6): total `xp` (rows with XP only; [SKILLS.md](SKILLS.md)). A database an earlier Stage 10 build took to v6 gets the table when it opens |
| `character_reputation` | per account and faction (schema v7): `standing` (non-zero only; [FACTIONS.md](FACTIONS.md#reputation)) |
| `character_recipes` | per account (schema v6): the recipes learned from scrolls (basic ones aren't stored; [SKILLS.md](SKILLS.md#known-recipes)). Made like `character_skills` |
| `inventory` | per account and slot (0-35 bag, 100-108 equipment, 1000-1143 bank, Stage 9): a stack (`item`, `variant`, `count`) or gear (`gear_uid`, `gear`, `parts` JSON, `affixes` JSON, `upgrade`, `durability` 0-100 (schema v5)) |
| `world_timers` | overworld regrowing nodes, refilling chests and shared nodes running out (Stage 10; [SKILLS.md](SKILLS.md#shared-nodes)): cell, from / to voxel, seconds left |
| `world_props` | placed props: cell, owner, item, the voxel they replaced |
| `meta` | `next_gear_uid`, `imported_stage4` |
| `parties`, `party_members` | Stage 6B (schema v2): each party's leader, and its members' accounts and names in join order |
| `raids`, `raid_parties`, `raid_assistants` | Stage 16 (schema v24): each raid's leader (account), its parties in order (`ord`, the forming one first) and its assistants. Saved with the parties |
| `creature_timers` | Stage 16 (schema v24): per rare and world boss, `at` (unix seconds: when it may next appear or rises), `place` (which of a world boss's places) and `up` (it was out). Every 5 s if changed, and at shutdown ([COMBAT.md](COMBAT.md#rare-creatures)) |
| `friends`, `ignores` | per account (schema v8, Stage 12): the friends and ignored accounts (folded names) and `seq`, the order they were added ([SOCIAL.md](SOCIAL.md#friends-and-ignore)). Saved with the character |
| `mail`, `mail_items` | Stage 12 (schema v9): each letter (`recipient`, `sender` account or "" for a system letter, `sender_name`, `subject`, `body`, `gold`, `sent_at` unix seconds, `read`, `returned`) and what it carries in order (`seq`; a stack or gear, as in `inventory`). Written in the same transaction as the character rows, so a letter and the gold and items it moved are saved together ([SOCIAL.md](SOCIAL.md#mail)). The next gear uid counts gear in the mail too |
| `companies`, `company_members` | Stage 12 (schema v10): each company (`name`, `tag`, `founded` unix seconds, `motd`) and its members (`account` (one company each), `company`, display `name`, `rank` 0 Leader .. 3 Initiate, `joined` unix seconds, `seq` join order, `note` from schema v11). Schema v12 adds the company's `gold` (its purse), `hall` (the leased hall: its clerk's post as "x,y,z", "" for none), `hall_leased` and `hall_paid_until` (unix seconds). Schema v13 adds `company_bank` (the vault: `company`, `slot`, then a stack or gear as in `inventory`), `company_log` (`company`, `seq`, `at` unix seconds, `text`; the newest 100) and, on `company_members`, `out_day`, `gold_out` and `items_out` (what they took out that real day). The next gear uid counts gear in vaults too. Names and tags are kept unique by the server. Written in the same transaction as the character rows, so a charter and its fee are saved together ([SOCIAL.md](SOCIAL.md#companies)) |
| `vendor_resale` | Stage 13 (schema v14): each pawn shop's resale shelf: `place` (the shop's vendor id and post, "pawnbroker@x,y,z"), `seq` (oldest first), a stack or gear as in `inventory`, `price`, `on_from` and `on_until` (unix seconds). A shop takes its shelf back when it spawns, less what ran out while the server was down. The next gear uid counts gear on shelves too. Written in the same transaction as the character rows, so a sale and the shelf it lands on are saved together ([SOCIAL.md](SOCIAL.md#merchants)) |
| `market_listings`, `market_sales` | Stage 13 (schema v15): each listing (`id`, `seller` account and `seller_name`, `channel` 0 a Broker, `place`, a stack or gear as in `inventory`, `price` for the lot, `fee` paid, `listed` and `expires` unix seconds) and each sale (`item_key`: an item, "item:variant" for a part, a gear template; `count`, `price`, `at`, `channel`; the newest 20 per key are kept). Written in the same transaction as the character rows and the mail, so a sale, the buyer's gold and goods and the seller's letter are saved together. The next gear uid counts listed gear too. Channel 1 is a Bazaar stall's goods (`place` the stall, `expires` 0: they last while the rent is paid) ([SOCIAL.md](SOCIAL.md#the-market)) |
| `bazaar_stalls` | Stage 13 (schema v16): each rented stall: `place` (its merchant's post, "stall@x,y,z"), `town`, `number` there, `renter` account and `renter_name`, `rented` and `paid_until` unix seconds. Written in the character flush's transaction with the rent paid ([SOCIAL.md](SOCIAL.md#bazaar-stalls)) |
| `heroic_lockouts` | Stage 15 (schema v18): per account and `dungeon`, the UTC `day` (unix days) its Heroic rewards were last taken. Only today's are kept; saved with the character ([DUNGEONS.md](DUNGEONS.md#heroic)) |
| `character_achievements` | Stage 15 (schema v20): per account and `achievement`, its `progress` and when it was `completed` (unix seconds, 0 = not yet); only rows with progress. Saved with the character ([ACHIEVEMENTS.md](ACHIEVEMENTS.md)) |
| `player_accounts` | Stage 16 (schema v19): each Master Server player (`player_id`, `display_name`, `created`, `last_login` unix seconds); `accounts.owner_player_id` says whose a character is ([Master Server logins](#master-server-logins)) |
| `deleted_characters` | Stage 16 (schema v21): deleted characters of level 10 or more (`name`, `display`, `owner_player_id`, `class`, `level`, `deleted_at`, `purge_at` unix seconds, `data`: every row of theirs as JSON), kept 30 days ([the character lobby](#the-character-lobby)) |
| `roles`, `punishments`, `last_addresses` | Stage 16 (schema v22): moderators and admins, mutes and bans, and the last address each account used ([MODERATION.md](MODERATION.md#saved)) |
| `audit_log` | Stage 16 (schema v23): `at` (unix seconds), `kind`, `actor` and `target` (character names, folded; "" for none) and `detail` (JSON), kept 90 days ([MODERATION.md](MODERATION.md#the-audit-log)) |

**Who touches it:**
- **Writes** go through one `IoThread`, which owns its own connection and runs jobs in order. The
  tick never waits on disk.
- **Reads** happen at join, on the tick thread, through a second connection: one character and its
  inventory is a few indexed queries, well under a millisecond. WAL mode lets them run while the
  I/O thread writes.
- **The newest copy** of every character touched this session stays in memory
  (`m_characters`). A player who reconnects before their last save is written still gets their
  newest state.

**When characters are saved:**
- Changed characters are flushed together in one transaction every `saveInterval` (5 s).
  - Inventory rows are rewritten only when the inventory changed.
  - Every online character, position included, at least every 30 s.
- **Right away:**
  - logout (in a fight: then, and again when the character is gone, [COMBAT.md](COMBAT.md#leaving-during-a-fight));
  - a level up;
  - a completed trade (both traders in one transaction);
  - shutdown: Ctrl+C and `--run-seconds` both save everything before exiting.

**What a character keeps:** class, specialization, level, XP, gold, inventory and equipment
(gear uids included), action bar, and where they stood.
- In a dungeon, the overworld spot in front of the portal is saved instead: instances don't
  outlive the server.
- Health, mana and statuses aren't kept: you come back at full health.

**Gear uids** come from one server-wide counter. It's saved as `meta.next_gear_uid` with every
flush, and restored as at least one more than the largest uid stored, so a uid is never reused.

**Parties** (Stage 6B) and raids (Stage 16) are saved whenever one changes. After a restart everyone in them is offline.
- They have 30 minutes (`kRestoredPartyKeep`) to log back in before their slot expires.
- Logging in puts you straight back in your party.
- A party with nobody online also waits for its members' slots to run out before it disbands.

**Re-validation.** Saved data is checked against today's content on load:
- items, parts and gear templates the data no longer has are dropped (with a log line);
- unknown classes are cleared;
- levels are clamped.

**Stage 4 character files.** `cache/server/characters/*.json` (ADR-0018) are imported once:
- each becomes an unclaimed account;
- the first key that connects with that name claims it;
- an imported character has no inventory saved yet, so it gets the starter kit.

## Accounts and keys (ADR-0023)

There are no passwords. A name belongs to the first client key that used it.
- **The client** makes 32 random bytes the first time it connects to a host and port, and keeps
  them in `cache/client/identity/<host>_<port>.key`. `--key-file` overrides the path.
- **The server** stores `SHA-256(salt + key)` with a random salt.
- **Refusals:**
  - a different key for a claimed name is refused with `NameTaken`;
  - a second connection for a character already in the world is refused with `AlreadyOnline`.
- Names compare without case (`Keeper` and `KEEPER` are one account).
- **This is not authentication:** anyone who copies the key file is that player. Since protocol
  v29 the key travels inside the encrypted session (ADR-0031), so it can't be read on the wire.
  Servers on the internet use [Master Server logins](#master-server-logins) instead.

## Master Server logins

Stage 16 milestone 2. A server run with `--auth master` (the default with `--master-url`) knows
players by their Master Server account instead of key files.

- **The hello carries the session token** (v30), sent only inside the encrypted session
  (ADR-0031). The host holds the client (no welcome, nothing read) and the server asks the Master
  Server (`POST /auth/validate`) on `MasterClient`'s thread, so the tick never waits.
- **Answers:**

  | Master Server | The player |
  |---|---|
  | valid | let in; `player_accounts` gets the player id and name |
  | `reason: expired` | `TokenExpired`: "Your sign-in has expired" |
  | `reason: banned` or `invalid`, or no token | `AuthFailed` |
  | no answer (error) or none within 10 s | `AuthFailed`: try again |

- **Characters belong to the player:** `accounts.owner_player_id` (v19), chosen and made in
  [the character lobby](#the-character-lobby).
- **Key mode** (`--auth key`, LAN and Dev) is unchanged, but a key file can't take a name a Master
  Server player owns. An old key-file character can be
  [claimed](#claiming-a-key-files-character).
- **Signing in from the game** (milestone 5): the login screen shows a button for each provider
  `GET /auth/providers` lists (Google, GitHub, Discord; `dev` on development Master Servers). A
  button calls `POST /auth/login/start`, opens the page it returns in the browser and polls
  `POST /auth/login/poll` every 2 s off the frame loop, for up to 5 minutes (Cancel stops it). The
  poll key never goes to the browser. See `master_server/README.md` for the endpoints and the
  provider setup.
- **The session is kept** in `cache/client/identity/session.json` (token, player id, name, expiry,
  and which Master Server) for its 30 days, so the next start goes straight to the server list.
  Sign Out revokes it (`POST /auth/logout`) and deletes the file; a server answering `AuthFailed`
  or `TokenExpired` does the same and sends the player back to the login screen with the reason.
- **Listed servers carry their identity key** (`public_key` on register, `publicKey` in
  `GET /servers`). The client refuses a listed server whose key isn't the listed one
  (`UntrustedServer`), before it sends the token; a server the directory lists without a key falls
  back to the known-servers check (ADR-0031).
- **Asked in the background** (Stage 17): the start screens never wait for the Master Server
  ([UPDATES.md](UPDATES.md)).
- **Dev options:** `--sign-in PROVIDER` starts signing in at launch; `--no-browser` writes the sign-in
  page's address to the log instead of opening it, so a test can finish it with an HTTP request.

## The character lobby

Stage 16 milestone 3, on `--auth master` servers (key mode has none: the hello's name is the
character). After the token check the player waits in the lobby: the host reads its messages but
nobody is in the world until it selects a character.

| Client sends | Server |
|---|---|
| (signed in) | `CharacterList`: the player's characters in the order made, with class, level and appearance (v32: the look and the gear worn, as an `EntityAppearance` with id 1), and `--max-characters` |
| `CharacterCreate` | a name of 3-16 letters, digits, spaces, `-` or `_`, starting with a letter, and not a kept or blocked one ([MODERATION.md](MODERATION.md#names)). Refused: a bad name (`BadMessage`), a taken one (`NameTaken`), past the limit (`CharacterLimit`). A name only an unclaimed import has (Stage 4 files: no key, no owner) is claimed, as the first key file claims it in key mode. v32: a starter class (another id is `BadMessage`) and a look, tidied to what players may choose. Then the new list |
| `CharacterClaim` (v33) | [a key file's character](#claiming-a-key-files-character) becomes the player's |
| `CharacterDelete` | the player's own, not in the world. Refused while it's in a company or a party, has market listings, rents a Bazaar stall, or has mail holding gold or items: the player settles those first. Its name is free at once |
| `CharacterSelect` | the player's own, not in the world (`AlreadyOnline`) unless it was left there during a fight: the welcome follows and it enters the world |

- Each answer is a `CharacterActionResult` with a reason (v31); a success is followed by the new
  list.
- **Kept after deleting:** a character of level 10 or more is copied whole (its account row,
  character, inventory and bank, skills, recipes, reputation, achievements and lockouts) into
  `deleted_characters` (schema v21) for 30 days, for an admin to restore
  with `/restore name` ([MODERATION.md](MODERATION.md#restoring-a-character); the name must be free). Friends, mail and parties aren't
  kept. The server drops copies past their 30 days when it starts.
- **Idle:** 15 minutes in the lobby and the player is let go (`Timeout`).
- **The class and look chosen** are kept in the `meta` table (`start_choices`, by character)
  until the character first enters: then it gets the class as the in-world picker gives it
  (`GameServer::giveClass`) and the look, over the one a new character gets from its name. The
  list shows them before then. A character made without a class picks one in the world.
- **The client's screens** (Stage 16 milestone 4, `src/client/ui/StartupUi.cpp`): signed in
  through the Master Server, picking a server connects and lists the lobby's characters, each drawn
  standing in its look and gear. Create New Character opens a screen with the name, the starter
  classes and the look editor; Delete asks for the name typed; Enter World selects. Leaving the
  world (Characters in the game menu, or `/logout` in chat) returns to the lobby. Without a sign-in (key-mode servers) the list is kept locally and a
  new character's class and look are sent once it's in (`ChooseClass`, `SetLook`).
- **`--connect`** (Dev) and bots pick by name (`ClientConnection::setAutoCharacter`): the
  character with their name, made first if missing.

## Region files (ADR-0024)

**What's saved.** Only edited overworld columns are saved, and only their edited chunks, as the
standard chunk blob (SCHEMAS.md). Everything else regenerates from the seed.

**Format** (`r.<rx>.<rz>.bqr`, 32 × 32 columns each):

```
"BQRG" u16 version (1) u16 flags i32 rx i32 rz u32 columnCount
column[columnCount] { u16 local (x + z*32), u32 version, u8 chunkCount,
                      chunk[chunkCount] { u8 row (0 = bottom), u32 size, u8 blob[size] } }
```

**Writing:**
- `ServerWorld::setVoxel` marks the column dirty.
- Every 5 s, `flushWorld` hands the dirty columns' edited chunks to the I/O thread. The timers and
  props go with them.
- The I/O thread reads each affected region file, replaces those columns, and writes the whole
  region to a temporary file, then renames it over the old one. A crash leaves the old file or
  the new one, never half of one.
- A corrupt region file is renamed to `.corrupt` and rebuilt from what the server has.

**Loading:**
- At startup the server reads every region file's columns.
- When `require` first needs one of them, the job worker generates the column as usual, then lays
  the saved chunks over it. It keeps the saved version and stays pinned (edited).
- Clients already get edited columns as full data (ADR-0009), so nothing changes for them.

**Timers and props** are saved with the world:
- loaded timers count down from the server's first tick;
- props keep their owner, so only they can pick them up.

**Dungeon instances** are never saved.

## Backups and restore

- Stop the server (Ctrl+C) before copying the data folder. It saves and closes the database on
  the way out.
- To back up a running server, use SQLite's online backup (`sqlite3 game.db ".backup copy.db"`)
  and copy `regions/`. Region files are only ever replaced whole, so copying them is safe.
- To restore, put the folder back. To start a world over, delete it.

## Claiming a key file's character

Stage 16 milestone 7. A world played in key mode (ADR-0023) and then run with `--auth master` keeps
its characters; each player moves theirs to their account once, with **Claim an Old Character** on
the select screen.

- **The game sends** the character's name and the key file's 32 bytes (`CharacterClaim`), inside
  the encrypted session.
- **The server checks** the key against the account's `key_hash`. Refused: no such character, or
  already the player's (`BadMessage`); another player's, or the wrong key (`NameTaken`); past
  `--max-characters` (`CharacterLimit`).
- **The account moves:** `owner_player_id` is set, and `key_hash` and `salt` are cleared. The key
  no longer opens the character, in key mode either. Everything else (level, items, bank, company,
  mail, friends) is kept by the character's name, so it stays as it was.
- **Imported characters nobody claimed** (no key) have nothing to check: creating a character with
  that name takes them, as before.
- **Which key file:** they're kept per server address (`cache/client/identity/<host>_<port>.key`),
  so a world that moved to a new address has its key under the old one. The box starts with this
  server's key and lets the player pick another, with a warning: a server that is sent a key can
  play that key's characters elsewhere. The game never tries them all by itself.

## Tests

| File | Covers |
|---|---|
| `test_database.cpp` | SHA-256 vectors; schema create / migrate, a newer schema refused, a corrupt file refused; characters with stacks and gear round-trip; inventory rewritten only when asked; a failing batch rolls back entirely; meta; timers and props; Stage 4 import; `IoThread` ordering and flush |
| `test_region_file.cpp` | encode / decode with negative regions; truncated, foreign and padded files refused; merging into existing regions; a corrupt region replaced; `ServerWorld` saves edited chunks and loads them back over generated terrain, keeps the version, stays pinned |
| `test_persistence_loopback.cpp` | over ENet: class, level, inventory, equipped gear (same uids), position, a placed prop (still the owner's) and world edits survive a server restart; another key is `NameTaken`, a second login `AlreadyOnline`; new gear never reuses a saved uid |
| `test_action_bar.cpp`, `test_combat_loopback.cpp` | the action bar and class progress restored after a restart |
| `test_raids.cpp`, `test_world_bosses.cpp` | a raid with its leader and assistants over a restart; rares' and world bosses' timers over one, due while the server was down, or out when it stopped |
| `test_lobby.cpp` | v33: a key file's character is claimed with its key only, once, within the limit, keeps its level and gold, and its key is refused afterwards; v31 lobby: names refused (bad, taken, past the limit), another player's characters out of reach, select into the world, a character in the world can't be deleted or selected twice; deleting level 1 (gone, name free) and level 12 (kept, restored, plays again; also restored by an admin while the server runs); a party member can't be deleted; old copies purged; an unclaimed import claimed by the first player, a key file's refused; v32 messages round trip; a class and look chosen on create are listed, survive a restart and are the character's after its first entry, other classes refused |
| `test_login.cpp`, `test_character_slots.cpp` | Master Server logins: tokens checked, characters owned per player and limited; v19 slots in the store |

**Load:** `run_load_test.ps1 -Restart` restarts the server halfway through a 128-bot run. The bots
reconnect and check their level, gold and items (LOAD_TESTING.md).
