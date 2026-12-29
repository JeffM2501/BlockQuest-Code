# Running BlockQuest servers

Stage 16 milestone 6. How to run BlockQuest for players on the internet: the Master Server
(sign-in and the server list) and one or more game servers, on Ubuntu 24.04 LTS.

```
players' games ──HTTPS──> Caddy :443 ──> Master Server (uvicorn, 127.0.0.1:8080)
      │                                        ^
      └──UDP 27015──> game server ──HTTPS──────┘  register, heartbeat, check sign-ins
```

- **The Master Server** signs players in (Google, GitHub, Discord) and lists the game servers it
  approved. It runs once, behind Caddy, which gets its HTTPS certificate.
- **A game server** holds a world. It registers with the Master Server using a secret, sends a
  heartbeat every 30 s, and asks the Master Server about each player's sign-in before letting them
  in. Its traffic with players is encrypted (ADR-0031).
- Both can share one machine, or a game server can run on its own.

## 1. The Master Server

Follow `code/master_server/deploy/DEPLOY.md`: DNS, the OAuth apps (Google, GitHub, Discord), the
setup script (Python, Caddy, the firewall, the `bq-master` service) and the secrets in
`/opt/bq-master/.env`. The endpoints and the provider setup are in `code/master_server/README.md`.

Check it from anywhere:

```bash
curl https://auth.yourdomain.com/health          # {"status":"ok"}
curl https://auth.yourdomain.com/auth/providers  # the providers players will see
```

`ALLOW_DEV_LOGIN` must be `false`: with it on, anyone can sign in as anyone.

## 2. Getting a game server

**From a release** (the simplest): unpack the archive ([PACKAGING.md](PACKAGING.md)). Ubuntu 24.04 or newer:

```bash
sudo apt install libcurl4t64 ca-certificates
sudo mkdir -p /opt/blockquest
sudo tar -xzf BlockQuest-Server-0.17.0-linux.tar.gz -C /opt/blockquest --strip-components=1
```

`/opt/blockquest` then has the server, its assets, the service files and the backup script.

**From the source:**

### Building it on Linux

On Ubuntu 24.04 (GCC 13 is its default compiler):

```bash
sudo apt install build-essential libcurl4-openssl-dev ca-certificates git git-lfs
git lfs install
sudo mkdir -p /opt/blockquest && sudo chown $USER /opt/blockquest && cd /opt/blockquest
git clone https://github.com/JeffM2501/BlockQuest-Code.git code
git clone https://github.com/JeffM2501/BlockQuest-Assets.git assets
code/scripts/build.sh release
```

`build.sh release` builds `Server`, `Tests` and `Cooker` into `cache/build/bin/Release-x64/` and
cooks the assets into `cache/packs/game.bqpak`, which a Release server reads. Run the tests once
on a new machine: `code/scripts/build.sh release --run-tests`.

It goes in `/opt/blockquest`, not your home folder: Ubuntu keeps home folders private, so the
service's user couldn't read it there.

The folders must stay side by side (`code/`, `assets/`, `cache/`); the server finds them from
where its program is. Or pass `--assets DIR` and `--cache DIR`.

## 3. Running a game server

**The secret.** The Master Server approves a game server by a secret. With both on one machine, this makes it and
puts it in a file that only the game server's user can read, without showing it:

```bash
sudo useradd -r -m -d /var/lib/blockquest -s /usr/sbin/nologin blockquest
sudo install -m 640 -o root -g blockquest /dev/null /etc/blockquest.env
cd /opt/bq-master
sudo -u bqmaster venv/bin/python manage_servers.py add --id srv_main --label "Main" | grep -o 'BQ_SERVER_SECRET=.*' | sudo tee /etc/blockquest.env >/dev/null
sudo grep -c '^BQ_SERVER_SECRET=bqs_' /etc/blockquest.env      # 1
```

On two machines, run the `add` on the Master Server without the `grep`, and write the line it prints into
`/etc/blockquest.env` on the other one with `sudo nano`. Never put it on a command line: other users can read those.

**The flags** that matter on the internet (all of them: [BUILD.md](BUILD.md#command-line-options)):

| Flag | Why |
|---|---|
| `--master-url https://auth.yourdomain.com` | registers, heartbeats and checks sign-ins (`--auth master` follows) |
| `--public-host play.yourdomain.com` | the address players are given: your DNS name or public IP, never `127.0.0.1` |
| `--port 27015` | UDP; open it in the firewall (`sudo ufw allow 27015/udp`) |
| `--name "Name"` `--region US-West` | what the server list shows |
| `--max-players N` `--max-characters N` | players at once; characters per player (default 4) |
| `--max-per-address N` `--connects-per-minute N` | connections from one address: at once (default 4) and a minute (default 10), 0 = no limit ([MODERATION.md](MODERATION.md#limits)) |
| `--audit-days N` | how long the audit log is kept (default 90): who traded, mailed, sold, came and went, addresses included ([MODERATION.md](MODERATION.md#the-audit-log)) |
| `--data-dir /var/lib/blockquest/world` | the world and the server's identity key: keep it out of the build folder |

Never use the Dev and test flags (`--allow-debug-spawn`, `--dev-commands`, `--demo-gear`, the
`--dev-*` ones) on a public server.

**As a service:** copy both files, and change the addresses, name and region in `ExecStart`:

```bash
sudo cp /opt/blockquest/bq-game.service /opt/blockquest/bq-game.socket /etc/systemd/system/
sudo nano /etc/systemd/system/bq-game.service
sudo systemctl daemon-reload && sudo systemctl enable --now bq-game
```

Built from the source, the files are in `code/packaging/`, and `ExecStart` starts with
`/opt/blockquest/cache/build/bin/Release-x64/Server/Server`.

The service can write only in `/var/lib/blockquest`: the world, the logs and the crash reports. The log also goes
to the journal. systemd holds it to that, and keeps from it the Master Server's files, people's folders, devices and
the rights of root (`systemd-analyze security bq-game` lists it all). A `--data-dir` elsewhere needs a
`ReadWritePaths=` line in the service.

`KillSignal=SIGINT` (or SIGTERM) lets the server save everyone and close the database before it
exits; give it the 60 s.

#### The console of a service

On a terminal you type commands into the server's window
([MODERATION.md](MODERATION.md#the-server-console)). A service has no window; `bq-game.socket` gives it a named
pipe instead. Root can send lines, and the answers are in the journal:

```bash
echo "players" | sudo tee /run/bq-game.console
journalctl -u bq-game -f
```

A line sent while the server is stopped starts it.

**It's working when** the log (`journalctl -u bq-game -f`) shows:

```
INFO  [server] made a new server identity key .../server_identity.key (fingerprint 8850-0eb4-96f8-efc7)
INFO  [master] registered with https://auth.yourdomain.com as 'srv_main' (maxCharacters=4)
```

and `curl https://auth.yourdomain.com/servers` lists it with its `publicKey`.

**An existing world** made in key mode (LAN, no `--master-url`) can go online: give its folder as
`--data-dir`. Its players sign in and use Claim an Old Character on the select screen, once per
character, from the computer they played on
([PERSISTENCE.md](PERSISTENCE.md#claiming-a-key-files-character)).

**Your first admin.** Join, create your character and leave. Add `--grant-admin "Your Name"` to
`ExecStart`, then `sudo systemctl daemon-reload && sudo systemctl restart bq-game`. The log shows
`now has the role admin`. The role is saved, so take the flag out again. In game, `/help` lists
your commands and `/role name mod` makes moderators ([MODERATION.md](MODERATION.md)).

## 4. The identity key

`server_identity.key` in the data folder is the server's identity: the games check it on every
connection (ADR-0031), and the Master Server lists it with the server, so a game refuses an
impostor at that address.

- **Back it up** with the world, and keep it private: whoever has it can pass for your server.
- **Losing it** makes a new key at the next start. Players who find the server through the list
  don't notice (the list has the new key), but those who connect by address are refused until they
  remove the old entry from `cache/client/identity/known_servers.txt`.
- Moving the server to another machine: move the whole data folder, key included.

## 5. Backups

| What | Where |
|---|---|
| A game world | the data folder: `game.db` (+ `-wal`), `regions/`, `server_identity.key` |
| The Master Server | `/var/lib/bq-master/master.db`, and `/opt/bq-master/.env` with the OAuth secrets |

`bq-backup.sh` (in the package; from the source in `code/packaging/`) copies whichever of them the machine has,
while they run, into `/var/backups/blockquest/DATE_TIME`. Only root can read it, and copies older than a week are
deleted. Needs `sudo apt install sqlite3`. Run it once by hand, then every night with `sudo crontab -e`:

```cron
0 4 * * * bash /opt/blockquest/bq-backup.sh
```

**Copy them off the machine too,** now and then: a lost machine takes its own backups with it. From a Windows PC,
this makes a new one, fetches it into `backups\` beside `code\`, compares the checksums and removes it from your
folder on the server:

```powershell
scripts\get_backup.ps1 you@play.yourdomain.com
```

They hold secrets, so keep them private: not in a shared folder.

**To restore a world,** move the whole folder aside rather than copying over it: a `game.db-wal` left from the old
world would damage the restored one.

```bash
sudo systemctl stop bq-game
sudo mv /var/lib/blockquest/world /var/lib/blockquest/world.old
sudo cp -r /var/backups/blockquest/DATE_TIME/world /var/lib/blockquest/world
sudo chown -R blockquest:blockquest /var/lib/blockquest/world
sudo systemctl start bq-game
```

The Master Server the same way in `/var/lib/bq-master`: stop `bq-master`, move `master.db`, `master.db-wal` and `master.db-shm` aside, copy
`master.db` back, `chown bqmaster:bqmaster`, start it.

## 6. Updates

The game and the server must speak the same protocol version: a game that doesn't is refused
with `VersionMismatch`, and the server list marks the server so that it can't be picked. So update the
servers and publish the game together, then tell the games
([UPDATES.md](UPDATES.md#publishing-a-version)).

**A game server from a release:**

```bash
tar -xzf BlockQuest-Server-NEW-linux.tar.gz --strip-components=1 --wildcards '*/bq-update.sh'
sudo bash bq-update.sh BlockQuest-Server-NEW-linux.tar.gz 10
```

It backs up, tells the players that the server stops in 10 minutes (0: at once), waits until it has saved and
stopped, swaps the program and the service files (your `ExecStart` line stays), and starts it. If the new one
doesn't start, the old one comes back. The one before stays in `/opt/blockquest.old`.

**A game server built from the source:**

```bash
cd /opt/blockquest && git -C code pull && git -C assets pull
code/scripts/build.sh release      # while the old one still runs
sudo bash /opt/blockquest/code/packaging/bq-backup.sh
echo "shutdown 10" | sudo tee /run/bq-game.console      # tells the players: 10 minutes, then saves and stops
while systemctl is-active -q bq-game; do sleep 5; done   # it stops by itself after the 10 minutes
sudo systemctl start bq-game
```

`shutdown` needs [the console](#the-console-of-a-service). Without it, `sudo systemctl restart
bq-game` saves and restarts at once, unannounced.

The world database is brought up to the new schema on start (`store::migrate`); a database from a
newer build is refused, so keep a backup before an update you might roll back.

Don't start it before it has stopped: that does nothing, and ten minutes later the server stops and stays down.

**The Master Server:** copy the files and run the setup script again, both as in DEPLOY.md, step 3. `.env` and the
database stay, and so does a Caddyfile you changed. Signing in is off for about half a minute; those playing notice nothing.

Its tables gain new columns by themselves when it starts. Players stay signed in.

**The system** updates itself: Ubuntu's security fixes and Caddy every day, with a restart at 05:00 when one needs
it. The players aren't told beforehand, so change the time in `/etc/apt/apt.conf.d/52blockquest` if people play then.
**The Python packages** don't: `master_server/requirements.lock` names exact versions and their checksums, so a
new one is a change in the source: write the versions and the `sha256` of their wheels (pypi.org, "Download files"),
run the tests, and update the Master Server. Look a few times a year, and when FastAPI, Starlette or uvicorn
publish a security notice.

## 7. What to watch

| Look at | Healthy | When it isn't |
|---|---|---|
| `curl https://auth.yourdomain.com/health` | `{"status":"ok"}` | `journalctl -u bq-master`; `systemctl status caddy` for certificate trouble |
| `curl https://auth.yourdomain.com/servers` | each game server listed | a server drops out 90 s after its last heartbeat |
| `journalctl -u bq-game` | no `[master]` warnings | `heartbeat failed`: the Master Server is down or unreachable, players can't sign in to this server until it's back (those playing stay in); `register failed (status 401)`: the secret is wrong or was revoked |
| players refused | rare | `AuthFailed` for everyone means the game server can't reach the Master Server; `TokenExpired` is a player whose 30 days are up (they sign in again) |
| disk | room to spare | the world grows as players build; the journal is trimmed by `journald` |

**A leaked secret:** `manage_servers.py revoke --id srv_main`, then `add` a new one and put it in
`/etc/blockquest.env`. **A leaked OAuth secret:** make a new one with the provider and update
`.env`. Signing everyone out: delete the `sessions` rows in `master.db` with the Master Server
stopped.

## 8. Who may play: testing keys

Until you open the game to everyone, a new player needs a testing key: the page in their browser asks for it, once,
the first time they sign in. Each key works for one account. From a Windows PC, in `code`:

```powershell
scripts\testing_keys.ps1 you@play.yourdomain.com new -Label "First testers"
scripts\testing_keys.ps1 you@play.yourdomain.com list -Only used
scripts\testing_keys.ps1 you@play.yourdomain.com revoke 3-042
```

- `new` makes a block of 100 (`-Count N` for another number) and saves it in `testing_keys\` beside `code\`, a line
  for each: its number and the key. **That file is the only place they are written down:** the server keeps hashes.
  Give each person one line, and note who got which number.
- `list` shows each key's number, whether it's free, used or revoked, and whose account it is.
- `revoke` takes the numbers, or the keys themselves, several with commas. The account is signed out and can't come
  back without a new key; its characters stay. Somebody playing at that moment stays until they leave: `/kick` them
  ([MODERATION.md](MODERATION.md)).
- Somebody who signs in with Discord one day and Google the next has two accounts, so they need two keys.

To open the game to everyone, put `REQUIRE_TESTING_KEY=false` into `/opt/bq-master/.env` and restart `bq-master`.
