# BlockQuest Master Server

Central login (OAuth 2.0), token validation, and approved game-server directory for BlockQuest.

Built with **Python + FastAPI + SQLite**.

## Quick Start (Local Development)

From `code/master_server/`:

```powershell
# 1. Create a virtual environment and install dependencies
python -m venv .venv
.venv\Scripts\Activate.ps1
pip install -r requirements.txt

# 2. Copy the example config (has ALLOW_DEV_LOGIN=true for local testing)
copy .env.example .env

# 3. Issue an approved secret key for a game server
python manage_servers.py add --id srv_local --label "Local Dev Server"

# 4. Run the Master Server
uvicorn main:app --host 127.0.0.1 --port 8080 --reload
```

Open `http://127.0.0.1:8080/docs` in your browser to see and test every endpoint interactively. Only with `ALLOW_DEV_LOGIN=true`: a public server has no such page.

## Running Tests

```powershell
pytest
```

## Managing Approved Game Servers

Only game servers with an active secret key issued by `manage_servers.py` can register, send heartbeats, or validate player tokens:

```powershell
python manage_servers.py add --id srv_main_us --label "Official US-West"
python manage_servers.py list
python manage_servers.py revoke --id srv_main_us
```

When you run `add`, the raw `BQ_SERVER_SECRET=...` is printed **once** (only its SHA-256 hash is stored in `master.db`). Give that secret to the game server via its environment variable / config.

A game server run with `--master-url` (and `--auth master`, its default then) holds each player's hello until `POST /auth/validate` answers. A refused token comes back as `{"valid": false, "reason": ...}` with `expired`, `banned` or `invalid`, so the player is told which (see `code/docs/PERSISTENCE.md`, Master Server logins).

Registration (`POST /servers/register`) may carry the game server's identity key as `public_key` (64 lowercase hex digits); `GET /servers` lists it as `publicKey`, and the game refuses a listed server whose key doesn't match (`code/docs/PERSISTENCE.md`, Master Server logins).

It may also carry `version`, `protocol` and `content_hash` (16 hex digits), listed as `version`, `protocol` and `contentHash`: the game marks servers it can't join.

## The Newest Version of the Game

`GET /client/latest` answers `{version, page, notes, publishedAt}`, or 404 when nothing was published. An older game shows a notice with a button for the page (`code/docs/UPDATES.md`).

```powershell
python manage_release.py publish latest.json   # package.ps1 writes the file; - reads standard input
python manage_release.py show
python manage_release.py withdraw
```

## Signing In from the Game

The game signs players in with a login code, so it never handles a provider password and needs no local port:

1. `POST /auth/login/start` with `{"provider": "github"}` returns `{code, userCode, pollKey, url, expiresAt, pollSeconds}`. The game shows `userCode`. A provider that isn't enabled gets 404.
2. The game opens `url` (`BASE_URL/auth/{provider}/start?login=CODE`) in the browser. That page shows the same `userCode` and asks whether the game does too. Its button sends the player on to the provider; the provider comes back to `BASE_URL/auth/{provider}/callback`, and the page says the player can return to the game.
3. The game sends `POST /auth/login/poll` with `{code, pollKey}` every `pollSeconds` (2). It answers `pending`, `expired`, `failed` (with `error`, such as a ban) or `done` (with `token`, `playerId`, `displayName`, `expiresAt`). A finished result is handed over once, then forgotten. A wrong poll key or an unknown code gets 404.

**Why it asks:** anyone can start a sign-in and send somebody its link; whoever finished it would sign the sender in as themselves. So the page asks first, a provider's answer counts only in the browser where the button was pressed (a cookie), and no other site can press it or put the page in a frame.

**Limits** (`guard.py`), per address and minute: 20 sign-ins started, 60 pages, 240 polls; then 429. At most 20,000 sign-ins wait at once; then 503.

A code lasts `LOGIN_CODE_TTL_SECONDS` (300); a session lasts `SESSION_TTL_DAYS` (30). With `ALLOW_DEV_LOGIN=true`, the `dev` provider's page is a form asking for a name: handy for local testing, never for a public server.

## Enabling Google, GitHub & Discord

1. Make an OAuth app with each provider, with the redirect (callback) URL `BASE_URL/auth/{provider}/callback`:
   - Google: Cloud Console, Credentials, OAuth 2.0 Client ID (web application).
   - GitHub: Settings, Developer Settings, OAuth Apps.
   - Discord: Developer Portal, Applications, OAuth2 (scope `identify`).
2. Put each app's ID and secret in `.env`: `GOOGLE_CLIENT_ID` / `GOOGLE_CLIENT_SECRET`, `GITHUB_CLIENT_ID` / `GITHUB_CLIENT_SECRET`, `DISCORD_CLIENT_ID` / `DISCORD_CLIENT_SECRET`.
3. Set `BASE_URL=https://auth.yourdomain.com` (exactly what the providers have) and `ALLOW_DEV_LOGIN=false` on your Linux VPS.
4. Restart the service: `GET /auth/providers` lists the enabled providers, and the game shows a button for each.
