# Logs and crash reports

The game and the server write a log file, and leave a report when they crash (Stage 17 milestone 9).
Nothing is ever sent by itself.

| | Game | Server |
|---|---|---|
| Logs, the last 5 | `cache/client/logs` | `cache/server/logs` |
| Crash reports, the last 5 | `cache/client/crashes` | `cache/server/crashes` |

In a package ([PACKAGING.md](PACKAGING.md)) the game's are in `%LOCALAPPDATA%\BlockQuest\client`, the server's in
`data/server` beside it.

`--log-dir DIR` puts both in `DIR/logs` and `DIR/crashes`. Two servers on one machine should each have
their own. If a folder can't be written, the program says so and runs on.

## Logs

- A file is named by its start in UTC, a number and the process: `client_20261227_210512_001_4711.log`.
- It has the same lines as the console. Each is written through at once, so the last ones survive a
  crash.
- After 10 MB the log goes on in a new file, which counts as one of the five.

**Secrets stay out.** Code that gets hold of a token or key calls `log::hide(secret)`. From then on the
logger writes `[hidden]` wherever it appears. Registered today: the sign-in session, the key for waiting
on a browser sign-in, and the server's secret. **New code that handles a secret must do the same.** Still,
never log one on purpose.

## A crash report

A folder such as `crash_20261227_210512_4711`, with:

| File | What it is |
|---|---|
| `report.txt` | The build, the time, what happened, the last error line, and the calls that led there |
| `last.log` | A copy of the log |
| `crash.dmp` | Windows: a small memory dump for a debugger. **It can hold anything the program had in memory, a sign-in too** |
| `unseen` | Empty; gone once the player has closed the window about it |

The next start of the game shows a window with the folder's path, what is in it, and a button to open it.
The server writes a warning in its log. `report.txt` and `last.log` have no tokens, but they do have
folder names, and those can have the user's name.

**Caught:** bad pointers, stack overflow, division by zero, uncaught exceptions (with their text),
`abort()`, failed `BQ_ASSERT`s, on any thread. **Not caught:** a killed process, or a damaged heap that
Windows stops at once. A freeze isn't a crash: the log names what the frame was stuck in.

Afterwards the process ends with an error code. On Linux it ends by the same signal, so systemd's
restart and core dumps work as before.

## Reading one

- **Function names** come from the `.pdb` beside the program. A build made here has them. On a
  player's computer there is no `.pdb`, so the report has addresses such as `Client.exe+0x4a31be`.
- **The quickest way** for a crash you can repeat: put the release's `Client.pdb` beside `BlockQuest.exe`. Its
  reports have names from then on.
- **To turn those into names:** open `crash.dmp` in Visual Studio with the `.exe` and `.pdb` of that same
  build, and choose *Debug with Native Only*. `package.ps1` keeps both files in the release's `symbols` folder;
  the report's first line has the version.
- **On Linux** names are in the program itself. `c++filt < report.txt` makes them readable. A function
  private to its file has only an address.

## Code

- `bq/vfs/AppLogs.h`: `startAppLogs(cli, "client")`, the one call at the top of `main()`.
- `bq/core/Log.h`: `openFile`, `hide`. `bq/core/Crash.h`: `install`, `unseenReport`, `markSeen`.
- The handler uses only fixed buffers made ready beforehand. The likeliest parts come first: the
  report's head, the log's copy, the dump, then the names. On Windows a waiting thread does it, since the
  crashed one may have no stack left. After 20 seconds the process ends anyway.
- The window is `assets/ui/screens/crash_notice.json`, wired in `StartupUi.cpp`.

## Tests

`test_crash.cpp` runs the test program again and crashes it for real: a null pointer (also on another
thread), `abort`, an exception and a stack overflow. Each report must name the right function and hold no
secret. By hand: `Client --crash-test null --crash-after 8`, or `abort`, `throw`, `overflow`, `thread`.
