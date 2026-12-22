"""BlockQuest Master Server (FastAPI + SQLite).

Run locally:
    uvicorn main:app --host 127.0.0.1 --port 8080 --reload
"""

from __future__ import annotations

from urllib.parse import urlencode

from fastapi import Depends, FastAPI, Header, HTTPException, Query, status
from fastapi.responses import RedirectResponse
from pydantic import BaseModel, Field

from config import Settings, load_settings
from db import Database
from oauth import build_authorize_url, exchange_code_for_user


# ---- Request / Response Models ----


class DevLoginRequest(BaseModel):
    user_id: str = Field(..., min_length=1, max_length=64)
    display_name: str = Field(default="DevPlayer", min_length=1, max_length=32)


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

    # ---- OAuth Login Flow (Browser + Client Loopback) ----

    @app.get("/auth/{provider}/start")
    def auth_start(
        provider: str,
        port: int = Query(..., ge=1024, le=65535),
        state: str = Query(..., min_length=8, max_length=128),
        dev_user: str = Query(default="local_tester", min_length=1, max_length=64),
        dev_name: str = Query(default="Tester", min_length=1, max_length=32),
    ) -> RedirectResponse:
        if provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{provider}' is not enabled")

        if provider == "dev":
            player = database.find_or_create_player("dev", dev_user, dev_name)
            if player["banned"]:
                raise HTTPException(status_code=403, detail="Account is banned")
            token, _ = database.create_session(player["player_id"], cfg.session_ttl_days)
            callback = f"http://127.0.0.1:{port}/callback?{urlencode({'token': token, 'state': state})}"
            return RedirectResponse(url=callback, status_code=302)

        oauth_state = database.create_oauth_state(provider, port, state)
        authorize_url = build_authorize_url(provider, oauth_state, cfg)
        return RedirectResponse(url=authorize_url, status_code=302)

    @app.get("/auth/{provider}/callback")
    async def auth_callback(
        provider: str,
        code: str = Query(..., min_length=1),
        state: str = Query(..., min_length=1),
    ) -> RedirectResponse:
        if provider not in ("google", "github") or provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{provider}' is not enabled")

        pending = database.consume_oauth_state(state, provider)
        if not pending:
            raise HTTPException(status_code=400, detail="Invalid or expired login state")

        oauth_user = await exchange_code_for_user(provider, code, cfg)
        player = database.find_or_create_player(
            provider=oauth_user.provider,
            provider_user_id=oauth_user.provider_user_id,
            display_name=oauth_user.display_name,
            email=oauth_user.email,
        )
        if player["banned"]:
            raise HTTPException(status_code=403, detail="Account is banned")

        token, _ = database.create_session(player["player_id"], cfg.session_ttl_days)
        query = urlencode({"token": token, "state": pending["client_state"]})
        return RedirectResponse(
            url=f"http://127.0.0.1:{pending['client_port']}/callback?{query}",
            status_code=302,
        )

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
