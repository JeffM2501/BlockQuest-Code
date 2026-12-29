# Packages

What people download, and how it is made (Stage 17 milestone 10).

| File | For |
|---|---|
| `BlockQuest-0.17.0.zip` | players, Windows |
| `BlockQuest-Server-0.17.0-windows.zip` | running a server on Windows |
| `BlockQuest-Server-0.17.0-linux.tar.gz` | running a server on Ubuntu 24.04 or newer (glibc 2.39). Not a zip, so that `Server` stays executable, and since Ubuntu's servers come without `unzip` |
| `SHA256SUMS.txt` | checking a download |
| `latest.json` | the Master Server: what older games are told ([UPDATES.md](UPDATES.md#publishing-a-version)). Only once `packaging/release.json` has a `page` |
| `symbols (keep, do not publish)/` | **you, not players:** each program with its `.pdb`, to read crash reports with, and `build.txt` with the commits |

## Making them

```powershell
scripts\package.ps1 -Linux
```

They land in `releases\0.17.0`, beside `code\`. That folder is outside `cache\`, so `clean_cache.ps1` leaves
the symbols alone. **Back it up:** a crash report from a player can't be read without the exact files.

What the script does, stopping at the first thing wrong:

1. Checks that the version has its notes for players, and every library and font its licence.
2. Builds Release and packs the assets.
3. Runs every test, the Editor self-test and the docs check on the Dev build (`-SkipTests` leaves them out).
4. Puts the folders together, and checks that each program finds every DLL it needs there or in Windows,
   and that no file names the computer or the user it was built on.
5. Unpacks each package into a folder with a space and letters from other alphabets, starts it from
   somewhere else, and reads its log.
6. With `-Linux`, does the same in WSL with `package.sh`, on the same asset pack.

| Option | |
|---|---|
| `-MasterUrl URL` | the Master Server the game signs in with. Default: `packaging/release.json`. With neither, the game has no sign-in: only direct connections and servers in key mode |
| `-Force` | replaces the packages of this version. Only while nobody has them: old crash reports need the old symbols |
| `-Distro NAME` | another WSL installation |

It warns when a repository has uncommitted changes, and `build.txt` says so too.

**Before a release:** raise the version in `src/shared/bq/core/Version.h` (the only place it is written), write
its notes, and set `master` and `page` in `packaging/release.json`
([all the steps](UPDATES.md#publishing-a-version)). The game and the servers must come from the same release: another
protocol or other content is refused.

## What is inside

```
BlockQuest-0.17.0/
  BlockQuest.exe                         Client.exe under the name players see
  SDL3.dll
  msvcp140.dll, vcruntime140.dll, vcruntime140_1.dll    Microsoft's C++ runtime, so nothing needs installing
  game.bqpak                             all assets
  bq.config.json                         where things are, below
  README.txt, LICENSES.txt
```

The server's has `Server.exe` (or `Server` with `bq-game.service`, `bq-game.socket`, `bq-backup.sh` and `bq-update.sh`) and no `SDL3.dll`.

`bq.config.json` is what makes it a package ([VFS_AND_ASSETS.md](VFS_AND_ASSETS.md#root-resolution-pathconfig)):

| Key | Game | Server | |
|---|---|---|---|
| `packs` | `.` | `.` | the folder with `game.bqpak`. Its presence means "packaged": no `assets/` is needed, and no workspace is looked for |
| `cache` | `{user}/BlockQuest` | `data` | the program's own files. `{user}` is `%LOCALAPPDATA%`, on Linux `$XDG_DATA_HOME` or `~/.local/share` |
| `master` | the address | | the game's Master Server. `--master-url` wins; an empty one (`--master-url=`) plays without |

**The game writes nothing beside itself,** so its folder can be read-only, and a new version is a new folder.
Players' files are in `%LOCALAPPDATA%\BlockQuest\client`: `settings.json`, `identity/` (the sign-in and key
files), `logs/`, `crashes/`. The server keeps its world, logs and reports in `data` beside it, or wherever
`--cache` and `--data-dir` say.

**File names in any language** work because every Windows program has `src/windows.manifest`, which makes UTF-8
the process's code page. It needs Windows 10 1903. Older ones aren't supported.

**A game that can't start** shows a window with the reason and the log's path (Release only, and not with
`--hidden`, `--quit-after` or `--ui-screenshot`).

## Licences

`scripts/licences.py` writes `LICENSES.txt` from the licence files in `external/` and `assets/fonts/`. **A new
library or font must be added to its table:** `check_docs.py`, so also `run_tests.ps1`, fails until it is.

## Not signed

The programs have no code-signing certificate, so Windows warns about an unknown publisher the first time
([decision](stages/STAGE_17.md#decisions)). `README.txt` says what to click.
