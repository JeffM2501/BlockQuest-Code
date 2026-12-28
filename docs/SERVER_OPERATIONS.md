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

The archive has a `bq-game.service` for this layout. With it, replace the program in section 3's service by
`/opt/blockquest/Server`, with `--cache /var/lib/blockquest` for the logs and crash reports.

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

**The secret.** On the Master Server, approve the game server and keep the printed secret:

```bash
sudo -u bqmaster /opt/bq-master/venv/bin/python /opt/bq-master/manage_servers.py add --id srv_main --label "Main"
```

Keep it out of the command line (other users can read that). Put it in a file only the server's
user can read:

```bash
sudo useradd -r -m -d /var/lib/blockquest blockquest
echo 'BQ_SERVER_SECRET=bqs_...' | sudo tee /etc/blockquest.env >/dev/null
sudo chown root:blockquest /etc/blockquest.env && sudo chmod 640 /etc/blockquest.env
```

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

**As a service,** `/etc/systemd/system/bq-game.service`:

```ini
[Unit]
Description=BlockQuest game server
After=network-online.target
Wants=network-online.target

[Service]
User=blockquest
EnvironmentFile=/etc/blockquest.env
WorkingDirectory=/opt/blockquest/code
ExecStart=/opt/blockquest/cache/build/bin/Release-x64/Server/Server --master-url https://auth.yourdomain.com --public-host play.yourdomain.com --port 27015 --name "BlockQuest" --region US-West --data-dir /var/lib/blockquest/world
Restart=on-failure
RestartSec=5
KillSignal=SIGINT
TimeoutStopSec=60

[Install]
WantedBy=multi-user.target
```

The `blockquest` user needs read access to `/opt/blockquest` and write access to the data folder
only. The log goes to standard output, so the journal keeps it. Then `sudo systemctl daemon-reload && sudo systemctl enable --now bq-game`.

`KillSignal=SIGINT` (or SIGTERM) lets the server save everyone and close the database before it
exits; give it the 60 s.

#### The console of a service

On a terminal you type commands into the server's window
([MODERATION.md](MODERATION.md#the-server-console)). A service has no window; a named pipe gives it
one. `/etc/systemd/system/bq-game.socket`:

```ini
[Unit]
Description=BlockQuest game server console

[Socket]
ListenFIFO=/run/bq-game.console
SocketMode=0600
RemoveOnStop=true
Service=bq-game.service
```

and in `bq-game.service`, under `[Service]`:

```ini
Sockets=bq-game.socket
StandardInput=socket
StandardOutput=journal
StandardError=journal
```

After `sudo systemctl daemon-reload && sudo systemctl restart bq-game`, root can send lines, and the
answers are in the journal:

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

| What | Where | How |
|---|---|---|
| A game world | the data folder: `game.db` (+ `-wal`), `regions/`, `server_identity.key` | online: `sqlite3 game.db ".backup /backups/game-$(date +%F).db"` and copy `regions/` and the key; or stop the server and copy the folder ([PERSISTENCE.md](PERSISTENCE.md#backups-and-restore)) |
| The Master Server | `/opt/bq-master/master.db`, `/opt/bq-master/.env` | `sqlite3 master.db ".backup ..."` (a cron job: DEPLOY.md, step 7); keep `.env` somewhere safe, it holds the OAuth secrets |

Keep a week of copies off the machine. To restore, stop the service and put the files back.

## 6. Updates

The game and the server must speak the same protocol version: a game that doesn't is refused
with `VersionMismatch`, and the server list marks the server so that it can't be picked. So update the
servers and publish the game together, then tell the games
([UPDATES.md](UPDATES.md#publishing-a-version)).

**A game server from a release:**

```bash
echo "shutdown 10" | sudo tee /run/bq-game.console   # tells the players, saves, stops
sudo tar -xzf BlockQuest-Server-NEW-linux.tar.gz -C /opt/blockquest --strip-components=1
sudo systemctl start bq-game
```

**A game server built from the source:**

```bash
cd /opt/blockquest && git -C code pull && git -C assets pull
code/scripts/build.sh release      # while the old one still runs
echo "shutdown 10" | sudo tee /run/bq-game.console   # tells the players, saves, stops
sudo systemctl start bq-game       # once it has stopped: the new build
```

`shutdown` needs [the console](#the-console-of-a-service). Without it, `sudo systemctl restart
bq-game` saves and restarts at once, unannounced.

The world database is brought up to the new schema on start (`store::migrate`); a database from a
newer build is refused, so keep a backup before an update you might roll back.

**The Master Server:** copy the new `master_server/` files over `/opt/bq-master` (keep `.env` and
`master.db`), then:

```bash
sudo -u bqmaster /opt/bq-master/venv/bin/pip install -r /opt/bq-master/requirements.txt
sudo systemctl restart bq-master
```

Its tables gain new columns by themselves when it starts. Players stay signed in.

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
