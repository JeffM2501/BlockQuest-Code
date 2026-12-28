# Versions and updates

How a player's game learns that it is old, and what happens between games and servers of different versions
(Stage 17 milestone 11). Making the packages: [PACKAGING.md](PACKAGING.md).

## What the player sees

- **The version** is on the sign-in screen (`Version 0.17.0`).
- **A new version is out:** a window over the start screens names it, says what is new, and has a button for
  the download page. **Later** closes it until the next start. The game never replaces itself, and never
  stops anyone from going on with the old one.
- **The server list** shows `Version 0.18.0` in red for a server this game can't join, or `Other build` when
  both have the same number but other content. It can't be picked, by address either.
- **A server that isn't listed** refuses as it always did, and its message names its version.

**The Master Server not answering never holds a player up.** The game asks it in the background: the sign-in
screen is there at once, and says what it is waiting for. No answer about a new version means no notice. A
list that doesn't come leaves Direct Connect. Only **Select Server** waits for the list, since it has the
servers' identity keys.

## What decides

| Question | Decided by |
|---|---|
| Is there a new version? | `GET /client/latest` has a later number than the game's `BQ_VERSION` |
| Can this game join that server? | the same protocol number and the same content hash, as the server itself checks; the version number is only shown |

A game server sends its version, protocol and content hash when it registers. One from before that sends
nothing, and can be tried. Tests and code: `test_master_client.cpp` ("Updates"), `VersionNumber.h`,
`MasterClient.cpp` (`fetchLatestRelease`, `runsOtherVersion`), `StartupUi.cpp` (`pumpMasterAnswers`).

The page must start with `https://`, checked when it is published and again in the game: a click opens it.

## Publishing a version

1. Raise the version in `src/shared/bq/core/Version.h`.
2. Write what is new for players in `packaging/notes/VERSION.txt`, at most 600 characters. Without the file
   `package.ps1` and `check_docs.py` fail.
3. `page` in `packaging/release.json` is where players download it. `{version}` in it is filled in.
4. `scripts\package.ps1 -Linux`. It also writes `latest.json` with the version, the page and the notes. While
   `page` is empty there is none, and it says so.
5. Put the packages on the page, and [update the servers](SERVER_OPERATIONS.md#6-updates).
6. Tell the games, from `releases\VERSION`:

```powershell
Get-Content latest.json | ssh root@YOUR_VPS_IP "sudo -u bqmaster /opt/bq-master/venv/bin/python /opt/bq-master/manage_release.py publish -"
```

It takes effect at once, without a restart. `manage_release.py show` prints what games are told, and
`withdraw` ends the notice. Publishing an older `latest.json` again takes a version back: nobody is offered
the bad one any more, but those who have it keep it.
