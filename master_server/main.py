"""BlockQuest Master Server (FastAPI + SQLite).

Run locally:
    uvicorn main:app --host 127.0.0.1 --port 8080 --reload
"""

from __future__ import annotations

import html
from urllib.parse import urlencode

from fastapi import Depends, FastAPI, Header, HTTPException, Query, status
from fastapi.responses import HTMLResponse, RedirectResponse
from pydantic import BaseModel, Field

from config import Settings, load_settings
from db import Database
from oauth import build_authorize_url, exchange_code_for_user


# ---- Request / Response Models ----


class DevLoginRequest(BaseModel):
    user_id: str = Field(..., min_length=1, max_length=64)
    display_name: str = Field(default="DevPlayer", min_length=1, max_length=32)


class LoginStartRequest(BaseModel):
    provider: str = Field(..., min_length=1, max_length=16)


class LoginPollRequest(BaseModel):
    code: str = Field(..., min_length=8, max_length=64)
    poll_key: str = Field(..., alias="pollKey", min_length=16, max_length=128)


class ValidateTokenRequest(BaseModel):
    token: str = Field(..., min_length=1, max_length=256)


class RegisterServerRequest(BaseModel):
    name: str = Field(..., min_length=1, max_length=64)
    host: str = Field(..., min_length=1, max_length=255)
    port: int = Field(default=27015, ge=1, le=65535)
    region: str = Field(default="Unknown", min_length=1, max_length=32)
    max_players: int = Field(default=128, ge=1, le=4096)
    online_players: int = Field(default=0, ge=0, le=4096)
    max_characters: int | None = Field(default=None, ge=1, le=32)
    # Stage 16 milestone 5: the server's identity key (X25519/Ed25519 public key, 64 hex digits),
    # listed so clients can check the server they reach is the one listed.
    public_key: str = Field(default="", pattern=r"^([0-9a-f]{64})?$")
    # Stage 17 milestone 11: what a game must have in common with it, so that games of another
    # version can tell from the list.
    version: str = Field(default="", max_length=32, pattern=r"^[0-9A-Za-z.\-]*$")
    protocol: int = Field(default=0, ge=0, le=1_000_000)
    content_hash: str = Field(default="", pattern=r"^([0-9a-f]{16})?$")


class HeartbeatRequest(BaseModel):
    online_players: int = Field(default=0, ge=0, le=4096)


def _extract_bearer(authorization: str | None) -> str:
    if not authorization:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Missing Authorization header",
        )
    parts = authorization.split(" ", 1)
    if len(parts) != 2 or parts[0].lower() != "bearer" or not parts[1].strip():
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Authorization header must be 'Bearer <token>'",
        )
    return parts[1].strip()


def _page(title: str, message: str, status_code: int = 200) -> HTMLResponse:
    """A small page for the browser tab the game opened."""
    body = (
        "<!DOCTYPE html><html><head><meta charset='utf-8'><title>BlockQuest</title>"
        "<style>body{font-family:sans-serif;background:#2a2620;color:#eee;display:flex;"
        "justify-content:center;padding-top:15vh}main{max-width:32em}h1{color:#e0b64a}"
        "input,button{font-size:1em;padding:.4em}</style></head><body><main>"
        f"<h1>{html.escape(title)}</h1>{message}</main></body></html>"
    )
    return HTMLResponse(body, status_code=status_code)


def create_app(settings: Settings | None = None, db: Database | None = None) -> FastAPI:
    cfg = settings or load_settings()
    database = db or Database(cfg.db_path)

    app = FastAPI(title="BlockQuest Master Server", version="0.1.0")
    app.state.settings = cfg
    app.state.db = database

    def require_server(authorization: str | None = Header(default=None)) -> str:
        secret = _extract_bearer(authorization)
        server_id = database.verify_server_secret(secret)
        if not server_id:
            raise HTTPException(
                status_code=status.HTTP_401_UNAUTHORIZED,
                detail="Invalid or revoked server secret",
            )
        return server_id

    # ---- Health & Metadata ----

    @app.get("/health")
    def health() -> dict[str, str]:
        return {"status": "ok"}

    @app.get("/auth/providers")
    def auth_providers() -> dict[str, list[str]]:
        return {"providers": cfg.enabled_providers()}

    # ---- The newest version of the game (Stage 17 milestone 11; manage_release.py sets it) ----

    @app.get("/client/latest")
    def client_latest() -> dict[str, object]:
        release = database.latest_release()
        if release is None:
            raise HTTPException(status_code=404, detail="No version has been published")
        return release

    # ---- Client Sign-in (login code + browser + polling; Stage 16 milestone 5) ----
    # The game asks for a login code, opens the browser at its URL, and polls with its poll key
    # (which never leaves the game) until the sign-in is done, failed or expired.

    @app.post("/auth/login/start")
    def login_start(body: LoginStartRequest) -> dict[str, object]:
        if body.provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{body.provider}' is not enabled")
        code, poll_key, expires_at = database.start_login(body.provider, cfg.login_code_ttl_seconds)
        return {
            "code": code,
            "pollKey": poll_key,
            "url": f"{cfg.base_url}/auth/{body.provider}/start?{urlencode({'login': code})}",
            "expiresAt": expires_at,
            "pollSeconds": 2,
        }

    @app.post("/auth/login/poll")
    def login_poll(body: LoginPollRequest) -> dict[str, object]:
        result = database.poll_login(body.code, body.poll_key)
        if result is None:
            raise HTTPException(status_code=404, detail="Unknown login code")
        return result

    def finish(code: str, provider: str, provider_user_id: str, display_name: str, email: str | None = None) -> HTMLResponse:
        player = database.find_or_create_player(provider, provider_user_id, display_name, email)
        if player["banned"]:
            database.fail_login(code, "This account can't sign in.")
            return _page("Sign-in refused", "<p>This account can't sign in.</p>", 403)
        if not database.finish_login(code, player, cfg.session_ttl_days):
            return _page("Sign-in expired", "<p>This sign-in has expired. Start again from the game.</p>", 400)
        name = html.escape(player["display_name"])
        return _page("Signed in", f"<p>You're signed in as <b>{name}</b>. Close this tab and return to BlockQuest.</p>")

    @app.get("/auth/{provider}/start", response_model=None)
    def auth_start(
        provider: str,
        login: str = Query(..., min_length=8, max_length=64),
        dev_user: str | None = Query(default=None, min_length=1, max_length=64),
        dev_name: str | None = Query(default=None, min_length=1, max_length=32),
    ) -> RedirectResponse | HTMLResponse:
        if provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{provider}' is not enabled")
        if not database.pending_login(login, provider):
            return _page("Sign-in expired", "<p>This sign-in has expired. Start again from the game.</p>", 400)

        if provider == "dev":
            # Dev servers: a name is enough (ALLOW_DEV_LOGIN).
            if not dev_user:
                form = (
                    "<p>Development sign-in: choose an account name.</p>"
                    f"<form method='get'><input type='hidden' name='login' value='{html.escape(login)}'>"
                    "<input name='dev_user' required maxlength='64' placeholder='account'> "
                    "<input name='dev_name' maxlength='32' placeholder='display name'> "
                    "<button>Sign in</button></form>"
                )
                return _page("Sign in", form)
            return finish(login, "dev", dev_user, dev_name or dev_user)

        oauth_state = database.create_oauth_login(provider, login)
        return RedirectResponse(url=build_authorize_url(provider, oauth_state, cfg), status_code=302)

    @app.get("/auth/{provider}/callback")
    async def auth_callback(
        provider: str,
        code: str = Query(..., min_length=1),
        state: str = Query(..., min_length=1),
    ) -> HTMLResponse:
        if provider not in ("google", "github", "discord") or provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{provider}' is not enabled")
        login = database.consume_oauth_login(state, provider)
        if not login:
            return _page("Sign-in expired", "<p>This sign-in has expired. Start again from the game.</p>", 400)
        try:
            user = await exchange_code_for_user(provider, code, cfg)
        except Exception:  # the provider refused the code, or couldn't be reached
            database.fail_login(login, f"{provider.title()} sign-in didn't complete.")
            return _page("Sign-in failed", f"<p>{provider.title()} sign-in didn't complete. Try again from the game.</p>", 502)
        return finish(login, user.provider, user.provider_user_id, user.display_name, user.email)

    # ---- Dev-only Direct Login (for automated / local testing) ----

    @app.post("/auth/dev/login")
    def dev_login(body: DevLoginRequest) -> dict[str, object]:
        if not cfg.allow_dev_login:
            raise HTTPException(status_code=404, detail="Dev login is disabled")
        player = database.find_or_create_player("dev", body.user_id, body.display_name)
        if player["banned"]:
            raise HTTPException(status_code=403, detail="Account is banned")
        token, expires_at = database.create_session(player["player_id"], cfg.session_ttl_days)
        return {
            "token": token,
            "playerId": player["player_id"],
            "displayName": player["display_name"],
            "expiresAt": expires_at,
        }

    @app.post("/auth/logout")
    def logout(authorization: str | None = Header(default=None)) -> dict[str, bool]:
        token = _extract_bearer(authorization)
        revoked = database.revoke_session(token)
        return {"ok": revoked}

    # ---- Server Directory (public for clients) ----

    @app.get("/servers")
    def list_servers() -> dict[str, list[dict[str, object]]]:
        return {"servers": database.list_live_servers(cfg.heartbeat_timeout_seconds)}

    # ---- Game Server Endpoints (require approved server secret) ----

    @app.post("/servers/register")
    def register_server(
        body: RegisterServerRequest,
        server_id: str = Depends(require_server),
    ) -> dict[str, object]:
        max_chars = body.max_characters or cfg.default_max_characters
        database.upsert_server(
            server_id=server_id,
            name=body.name,
            host=body.host,
            port=body.port,
            region=body.region,
            max_players=body.max_players,
            online_players=body.online_players,
            max_characters=max_chars,
            public_key=body.public_key,
            version=body.version,
            protocol=body.protocol,
            content_hash=body.content_hash,
        )
        return {"ok": True, "serverId": server_id, "maxCharacters": max_chars}

    @app.post("/servers/heartbeat")
    def heartbeat(
        body: HeartbeatRequest,
        server_id: str = Depends(require_server),
    ) -> dict[str, bool]:
        updated = database.heartbeat_server(server_id, body.online_players)
        if not updated:
            raise HTTPException(
                status_code=status.HTTP_404_NOT_FOUND,
                detail="Server is not registered yet; call /servers/register first",
            )
        return {"ok": True}

    @app.delete("/servers/{server_id}")
    def unregister_server(
        server_id: str,
        auth_server_id: str = Depends(require_server),
    ) -> dict[str, bool]:
        if server_id != auth_server_id:
            raise HTTPException(
                status_code=status.HTTP_403_FORBIDDEN,
                detail="You can only unregister your own server",
            )
        database.delete_server(server_id)
        return {"ok": True}

    @app.post("/auth/validate")
    def validate_token(
        body: ValidateTokenRequest,
        _server_id: str = Depends(require_server),
    ) -> dict[str, object]:
        session = database.check_session(body.token)
        if not session["valid"]:
            return {"valid": False, "reason": session["reason"]}
        return {
            "valid": True,
            "playerId": session["player_id"],
            "displayName": session["display_name"],
            "expiresAt": session["expires_at"],
        }

    return app


app = create_app()
