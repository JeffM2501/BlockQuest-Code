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

Open `http://127.0.0.1:8080/docs` in your browser to see and test every endpoint interactively.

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

## Enabling Google & GitHub OAuth

1. Add your `GOOGLE_CLIENT_ID` / `GOOGLE_CLIENT_SECRET` and/or `GITHUB_CLIENT_ID` / `GITHUB_CLIENT_SECRET` to `.env`.
2. Set `BASE_URL=https://auth.yourdomain.com` and `ALLOW_DEV_LOGIN=false` on your Linux VPS.
3. Restart the service — `GET /auth/providers` will automatically list the enabled providers.
