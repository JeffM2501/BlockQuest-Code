# Moderation (Stage 16)

Roles, moderators' commands, mutes and bans on a game server. The server checks every command
against the sender's role; the client only decides what to show.
Code: `sim/GameServerModeration.cpp`, `persist/ModerationStore.*`.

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
  flag once. Admins then use `/role` in game.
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
| `/inspect name` | mod | role, account, address, mute or ban, level, class, gold, what they wear, bags, bank and mail; online or not |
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
- Every command that works is logged with who gave it (`[mod]`).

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

## Saved

In `game.db` (schema v22): `roles` (holder, role, who granted it), `punishments` (kind, holder,
name, address, from, until, reason, who gave it) and `last_addresses` (each holder's last address,
for bans given while they're offline). The holder is the Master Server player id, or `c:` and the
character's name on a key-file server. Mutes and bans that have ended are removed at the next start.

On the wire (protocol v34): `ModCommand` carries the line as typed; the answer is an
`ActionResult`, with longer ones as System chat lines.

## Tests

`test_moderation.cpp`: the roles and their limits, announcements, the `[GM]` tag, mutes and bans
over a restart, bans by address, moving players and `/inspect`. `test_lobby.cpp`: bans while
choosing a character and at sign-in.
