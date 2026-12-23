# Moderation (Stage 16)

Roles, moderators' commands, mutes, bans and the audit log on a game server. The server checks every command
against the sender's role; the client only decides what to show.
Code: `sim/GameServerModeration.cpp`, `persist/ModerationStore.*`; the audit log is
`sim/GameServerAudit.cpp`, `persist/AuditStore.*`, and the console `sim/GameServerConsole.cpp`,
`core/ConsoleInput.*`.

## Roles

| Role | Can |
|---|---|
| `player` | nothing here (the default) |
| `mod` | everything below but `/role` and `/reload`; bans of up to 3 days |
| `admin` | everything |

- **Who has one:** a role belongs to the Master Server player, so it covers every character they
  have on this server. On a key-file server (`--auth key`) it belongs to the one character.
- **The first admin** comes from the command line: `--grant-admin "Name"`. The character must
  exist already, or anyone could take the name first: create it, then restart the server with the
  flag once, or type `role "Name" admin` in [the console](#the-server-console). Admins then use
  `/role` in game.
- **Nobody acts upwards:** kicks, mutes and bans work only on someone with a lower role than
  yours. Nobody changes their own role.

## Commands

Typed in chat. `/help` lists the ones you have.

| Command | Who | Does |
|---|---|---|
| `/kick name [reason]` | mod | disconnects them; they may come back |
| `/mute name minutes [reason]` | mod | no chat, mail or trade requests (a year at most) |
| `/unmute name` | mod | |
| `/ban name days [reason]` | mod: up to 3 days; admin: up to 3650 | turned away at login ([Bans](#bans)) |
| `/ban name perm [reason]` | admin | the same, for good |
| `/unban name` | mod: bans of up to 3 days; admin: any | lifts the account's ban and its address |
| `/announce text` | mod | a banner and a chat line for everyone in the world |
| `/tp name` | mod | go to them, into a dungeon too |
| `/summon name` | mod | bring them to you |
| `/inspect name` | mod | role, account, address, mute or ban, level, class, gold, what they wear, bags, bank and mail; online or not; then their 10 newest audit rows |
| `/audit name [kind] [days]` | mod | searches [the audit log](#the-audit-log) |
| `/gm on`, `/gm off` | mod | `[GM]` before your name, on the nameplate and in chat; off again at the next login |
| `/role name player\|mod\|admin` | admin | |
| `/reload` | admin | runs every gameplay script again (`assets:/scripts`) |

- **Names** may have spaces and any case: the longest run of words that is a character's name
  counts. Put it in quotes if that picks the wrong one: `/ban "Old Pat" 2 spam`.
- **`/kick` in a party:** for a moderator `/kick` always means the server's. `/partykick name`
  removes someone from the party, for everyone.
- **`/reload` reloads scripts only.** Items, creatures, quests and the other data files need a
  restart. A script that fails to load stays off until it's fixed; the log says why.
- Company tags `GM`, `MOD` and `ADM` can't be chartered.
- Every command that works is logged with who gave it (`[mod]`), and kept in the audit log.

## The server console

Type into the server's window (or pipe lines to its standard input). `help` lists everything.
All the commands above work without the `/`, except those that need someone in the world (`tp`,
`summon`, `gm`), and with the server's own rank, above every admin. Only the console has:

| Command | Does |
|---|---|
| `players` | who is in the world: level, role, account, address, how long |
| `save` | writes every character and the world now; the log says `Saved` once it's on disk |
| `shutdown [minutes]` | tells the players, counts down, saves and stops (1-1440; without minutes, 10 seconds) |
| `shutdown now` | saves and stops at once |
| `shutdown cancel` | calls it off, and tells the players |

- **The countdown** is a banner and a chat line at the start and with 10 minutes, 5 minutes, 1
  minute and 10 seconds left. Anyone who joins meanwhile is told too. A second `shutdown` replaces
  the time.
- **When it stops,** players land on the character select screen with "The server has shut down."
- Answers are in the log, tagged `[console]`; `audit` answers as `[audit]`.
- **Ctrl+C** still stops the server at once, saving first.
- The end of the input does nothing: a server without a window runs on. `--no-console` doesn't
  read it at all. As a Linux service, see
  [SERVER_OPERATIONS.md](SERVER_OPERATIONS.md#the-console-of-a-service).

## Mutes

A mute belongs to the account, like a role, and survives restarts. The muted player is told until
when and why, and again each time they try. Moves with a character that is
[claimed](PERSISTENCE.md#claiming-a-key-files-character).

## Bans

- **A ban covers the account and the last address it used.** The player is told until when and why:
  on the spot if they're online or choosing a character, and at each login.
- **By address,** anyone else who comes from there is refused too, a household or school behind one
  address included. Those already playing stay until they leave. Moderators and admins aren't
  caught by an address, so a ban can't lock out whoever gave it.
- **Loopback** (`127.0.0.1`) is never banned by address: behind a tunnel or proxy on the same
  machine every player has it. The account's ban still holds.
- A banned key-file character can't be claimed.
- A mod can't lift or replace a ban of more than 3 days.

## The audit log

What passed between players, who came and went, and what moderators did, so "my sword is gone" can
be answered. Kept 90 days (`--audit-days N`, 1-3650). Not kept with `--no-save`.

`/audit name [kind] [days]` shows the newest 50 rows the character is in, on either side, newest
last. A kind may be cut short: `mail` finds all three kinds of mail, `log` logins and logouts. The
answer comes as chat lines a moment later. A deleted character's rows can still be found by name;
if someone new has taken the name, theirs are in the same list, after the `created` row.

| Kind | Actor, target | Detail |
|---|---|---|
| `trade` | whoever accepted last, the other | gold and items each way |
| `sale` | seller, buyer | item, price, cut, and where: a Broker, a stall or a Consigner. An NPC side has no character, only a name |
| `mail_sent` | sender, recipient | subject, gold, items |
| `mail_taken` | recipient, sender | the same; a market's letter names the market |
| `mail_returned` | who had it, who gets it back | the same; only letters that carry something |
| `vault_in`, `vault_out` | the member | company, items or gold (the purse too) |
| `created`, `claimed`, `deleted` | the character | name, account; the level when deleted |
| `login`, `logout` | the character | address; the account, or the minutes played |
| `mod` | the moderator (none: the server itself), whom they named | the command as typed, their role, the answer |

- **Mods read it all, addresses included.** Players see nothing of it.
- Items are written with the name they had, their id, and for gear its `uid`: one piece can be
  followed from hand to hand in `game.db`.
- Not in it: letters' text, chat, vendors, refused commands, and a company's hall lease and rent
  (its own log has those).
- Rows are written on the I/O thread, right after the save they belong to; a login or a command
  waits for the next one (seconds). Searches run on that thread too, so they never hold up a tick.

## Saved

In `game.db` (schema v22): `roles` (holder, role, who granted it), `punishments` (kind, holder,
name, address, from, until, reason, who gave it) and `last_addresses` (each holder's last address,
for bans given while they're offline). The holder is the Master Server player id, or `c:` and the
character's name on a key-file server. Mutes and bans that have ended are removed at the next start. Schema v23 adds `audit_log`.

On the wire (protocol v34): `ModCommand` carries the line as typed; the answer is an
`ActionResult`, with longer ones as System chat lines.

## Tests

`test_moderation.cpp`: the roles and their limits, announcements, the `[GM]` tag, mutes and bans
over a restart, bans by address, moving players and `/inspect`; the audit log's
search, pruning, trades, visits and commands; the console and the shutdown countdown. `test_economy.cpp`, `test_community.cpp`: rows for
sales, mail and the vault. `test_lobby.cpp`: bans while
choosing a character and at sign-in.
