# Stage 12 play test: community

**Goal:** check the [Definition of Done](STAGE_12.md) by hand. Players keep friends and ignore
lists, see who is online, and send letters with gold and items, online or not. They charter a
company at a registrar, with ranks, a tag, company chat, a message of the day and the company
window. A company leases a hall in a town and keeps a shared vault there. The world guilds show
what each standing opens. Everything survives a server restart. About ninety minutes; most of it
needs **two clients**.

**Setup:**
- `play_test.bat` (Dev build, starter kit, stations, dev merchants and Dev commands). It starts a
  client called `Tester`; keep it for section M.
- **Use two new characters for sections A-L**, so their lists, mailboxes and companies start
  empty. With the server from `play_test.bat` running, start two more clients yourself:
  `..\cache\build\bin\Dev-x64\Client\Client.exe --connect 127.0.0.1:27015 --name Ada` and the same
  with `--name Bram`. Close `Tester` meanwhile, or leave it standing.
- Near spawn: the stations a few metres north now include a **mailbox**. South-west stand the
  Outpost Trader, the Shrine Keeper (Temple), the Banker and the Temple Priest.
- Towns: use F3, **World**, **Next POI >** until a walled town or city. Its **adventurers' guild**
  has the **Guildmaster** (the registrar); the **company hall** stands in the guild quarter, with
  a **Hall Clerk** and the **company vault** inside. Its plaza has a mailbox.
- F3 opens the Debug window. Its Dev panel now has **+1000 gold** (charters, the hall and postage
  cost gold), next to **+1 level / Level 10 / Level 20** and **Rep Hostile ... Rep Exalted**.
- Keys: **O** Social window, **G** company window, **P** character window (World Guilds tab),
  **E** talk, open a mailbox or the vault, **Enter** chat.

Record each step as Pass / Fail / Notes.

## A. Friends and ignore

| # | Do | Expect | Result |
|---|---|---|---|
| A1 | As Ada: `/friend bram` | "Bram is now your friend (online)"; `/friends` lists Bram with their level | |
| A2 | Close Bram's client; start it again | Ada sees "Bram has gone offline." then "Bram is online."; her Friends tab (O) greys Bram out, then lights him up | |
| A3 | As Ada: `/friend Nobody`, `/friend ada` | "Nobody called Nobody plays here"; "You can't add yourself" | |
| A4 | As Bram: `/ignore ada`. As Ada: say something, whisper Bram, invite him to a party and a trade | Bram sees none of it; the whisper says "Bram isn't accepting whispers"; the invites come back as declined | |
| A5 | As Bram: `/unignore ada`; Ada whispers again | It arrives | |

## B. Who and the Social window

| # | Do | Expect | Result |
|---|---|---|---|
| B1 | `/who` | Every player online: name, level, class, where (a biome, a town or a dungeon) and company tag | |
| B2 | `/who 1-5`, `/who fighter`, `/who ad` | Each filters: a level range, a class, part of a name | |
| B3 | `/who` twice quickly | The second says "Wait a moment before asking again" | |
| B4 | Press O | The Social window: Who, Friends and Ignore tabs; Who fills when it opens; its box filters | |
| B5 | Right-click a row in Who | Whisper, invite to party, add friend, ignore | |

## C. Mail

| # | Do | Expect | Result |
|---|---|---|---|
| C1 | As Ada, away from any mailbox: `/mail` | The mailbox listed in chat (empty) | |
| C2 | At the mailbox by spawn, press E | The mail window: Inbox and Send | |
| C3 | Dev **+1000 gold**. Send: To Bram, a subject, a message, 50 gold and two bag stacks (right click a stack for one or half) | Postage (2 + 1 per attachment) and the total show under the bag; Send sends; the form clears but keeps To | |
| C4 | As Bram (online) | "New mail ..." at once; at the mailbox the letter is starred with a `+`; opening it shows the gold, the items and when it goes back | |
| C5 | Take all | Gold and items move to the bag; Delete now works | |
| C6 | Close Bram's client. As Ada, send another letter. Start Bram again | At login: "You have 1 unread letter at the mailbox." | |
| C7 | As Bram: Return that letter unread | Ada gets it back as "Came back from Bram, unclaimed" | |
| C8 | Send 11 letters quickly | The eleventh says "You're sending those too fast: wait a moment"; a few seconds later sending works again | |

## D. Chartering a company

| # | Do | Expect | Result |
|---|---|---|---|
| D1 | As Ada (with gold), at a town's Guildmaster: talk, ask about a company | The charter form: name, tag and the price (100 gold) | |
| D2 | Try a tag of 1 letter, a name with digits, then "Iron Lanterns" `LAMP` | The first two are refused with the rule; the third founds it: "You founded The Iron Lanterns <LAMP>", 100 gold gone | |
| D3 | Look at Ada's nameplate (from Bram) and `/who` | `<LAMP>` before her name | |
| D4 | Walk more than a few metres from the Guildmaster with the form open | It closes | |

## E. Members and ranks

| # | Do | Expect | Result |
|---|---|---|---|
| E1 | As Ada: `/company invite Bram` | Bram gets Join / Decline; Join makes him an Initiate; Ada's roster (G) shows him | |
| E2 | `/company promote Bram` twice | Initiate → Member → Officer; the company hears each. A third says to use `/company lead` | |
| E3 | `/company note Founder.`; as Ada set Bram's note (`/company setnote Bram Quartermaster`) | Both notes in the roster | |
| E4 | `/company motd Raid at dusk.`; Bram logs out and in | Bram sees "<LAMP> Message of the day: Raid at dusk." | |
| E5 | `/c hello` | Company chat reaches Bram (green, with the tag) and nobody else | |
| E6 | As Bram (Officer): demote Ada | Refused: only a lower rank | |
| E7 | `/company lead Bram` (asks first) | Bram leads; Ada is an Officer | |

## F. The company window (G)

| # | Do | Expect | Result |
|---|---|---|---|
| F1 | Press G | The roster (online first, "Show offline"), ranks, levels, days, notes; the MOTD on parchment; the purse and hall row | |
| F2 | Manage on a row | Whisper, promote, demote, note, remove, as the rank allows | |
| F3 | Pay in 700 gold | The purse shows it; the company hears it | |
| F4 | Type a name in the invite box; Invite | The invite goes out, as with `/company invite` | |

## G. The company hall

| # | Do | Expect | Result |
|---|---|---|---|
| G1 | In the same town, find the company hall; talk to the Hall Clerk, "Show me the ledger" | The ledger: the hall's name, to let, the terms (500 down, 100 a week), the purse | |
| G2 | As an Officer (not the Leader): Lease it | Refused: the rank can't | |
| G3 | As the Leader: Lease it | 500 gold leaves the purse; members hear it; the company window shows "Company hall, <town>" and when rent is due | |
| G4 | As another company's member (charter a second company with `Tester` or a third client) | The ledger says it's let to The Iron Lanterns | |

## H. The company vault

| # | Do | Expect | Result |
|---|---|---|---|
| H1 | At the vault in the hall, press E | The vault: two tabs of 36, the purse with Take and Pay in, what's left today, the log | |
| H2 | Drag items in; double-click one out; right click a bag slot, "Put in the company vault" | Each moves, and the other member with the vault open sees it | |
| H3 | Demote Bram to Member; as Bram take 6 things and 250 gold | The sixth thing and gold past 200 are refused: the day's limit | |
| H4 | The log | Puts, takes, gold, the lease, newest first, with how long ago | |
| H5 | As a non-member, press E at the vault | "Only the hall's company can open it" | |
| H6 | Walk 8 m away | It closes | |

## I. Leaving and disbanding

| # | Do | Expect | Result |
|---|---|---|---|
| I1 | As the Leader: Give up hall | The hall is free again; the vault keeps its things (they're the company's) | |
| I2 | As a member: `/company leave` | Gone from the roster; the tag leaves their nameplate | |
| I3 | As the Leader of a company with others: `/company leave` | The longest-serving Officer leads now, and everyone hears it | |
| I4 | Put things and gold in the vault; as the last member: `/company disband` (asks first) | The company ends; "The purse and vault of ... wait at the mailbox"; the letters from the company carry it all | |

## J. World guilds

| # | Do | Expect | Result |
|---|---|---|---|
| J1 | Press P, World Guilds tab | Temple, Mages Guild, Bounty Hunters and Artificers: what each is, where its halls are, its staff, its quests and bounties, and what each tier opens | |
| J2 | Dev **Rep Friendly**, then **Rep Hostile** | The tiers you've reached light up; "Hostile: won't deal" shows red only at Hostile | |
| J3 | At a town's Guildmaster, ask about the world guilds | A node for each guild, saying where it stands | |
| J4 | The Shrine Keeper and the Enchanter trainer | They price by the Temple and the Mages Guild now | |

## K. Scripts

| # | Do | Expect | Result |
|---|---|---|---|
| K1 | Save the example from [SOCIAL.md, Scripting](../SOCIAL.md#scripting) as `assets/scripts/temple_thanks.lua`; with `rest_for_the_restless` near done, finish it | The server reloads the script; a letter "With our thanks" from The Temple with 20 gold arrives, with no postage. Delete the file afterwards | |

## L. A restart

| # | Do | Expect | Result |
|---|---|---|---|
| L1 | With friends, ignores, letters (one unclaimed), a company with ranks, notes, a MOTD, a hall and vault stock: close the server window and run `play_test.bat` again | All of it is as you left it; the hall's rent date is the same | |

## M. Upgrading an old save

| # | Do | Expect | Result |
|---|---|---|---|
| M1 | Join as `Tester` (the character from earlier stages) | It loads (schema v7 → v13 in the server log): no friends, empty mailbox, no company; quests, standing and items as before | |

## N. The Editor

| # | Do | Expect | Result |
|---|---|---|---|
| N1 | `Editor.exe --selftest` | The Stage 12 checks pass: the mailbox and vault blocks, the hall part, clerk and guildmaster dialogue, the rank table, the world guilds and the Community screens | |
| N2 | Town tab, open `walled_town`, lay it out | A company hall in the guild quarter and a mailbox in the plaza, with no "overlaps another part" in the script log | |

## Issues found

| Section | What happened | Fixed? |
|---|---|---|
| | | |
