"""BlockQuest Master Server (FastAPI + SQLite).

Run locally:
    uvicorn main:app --host 127.0.0.1 --port 8080 --reload
"""

from __future__ import annotations

import html
import secrets
from typing import Any
from urllib.parse import parse_qs, urlencode

from fastapi import Depends, FastAPI, Header, HTTPException, Query, Request, Response, status
from fastapi.responses import HTMLResponse, RedirectResponse
from pydantic import BaseModel, Field

from config import Settings, load_settings
from db import Database
from guard import RateLimit, user_code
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
        "input,button{font-size:1em;padding:.4em}.code{font:bold 2em monospace;letter-spacing:.1em}</style></head><body><main>"
        f"<h1>{html.escape(title)}</h1>{message}</main></body></html>"
    )
    return HTMLResponse(body, status_code=status_code)


def create_app(settings: Settings | None = None, db: Database | None = None) -> FastAPI:
    cfg = settings or load_settings()
    database = db or Database(cfg.db_path)

    # The interactive documentation is for development.
    docs = {} if cfg.allow_dev_login else {"docs_url": None, "redoc_url": None, "openapi_url": None}
    app = FastAPI(title="BlockQuest Master Server", version="0.1.0", **docs)
    app.state.settings = cfg
    # Time to find the e-mail with the key, too: the game waits 15 minutes at most.
    login_ttl = max(cfg.login_code_ttl_seconds, 900) if cfg.require_testing_key else cfg.login_code_ttl_seconds
    app.state.db = database

    # What anyone may call without an account, per address and minute. A game polls 30 times a minute.
    start_limit, page_limit, poll_limit = RateLimit(20), RateLimit(60), RateLimit(240)
    app.state.limits = (start_limit, page_limit, poll_limit)

    # The browser that confirmed a sign-in is the only one that may finish it: these cookies say so. With the
    # __Host- prefix, no other site under the same domain can set them.
    secure = cfg.base_url.startswith("https://")
    confirm_cookie, state_cookie, ticket_cookie = (
        ("__Host-" if secure else "") + name for name in ("bq_confirm", "bq_state", "bq_ticket")
    )

    def set_cookie(response: Response, name: str, value: str) -> None:
        response.set_cookie(name, value, max_age=900, path="/", secure=secure, httponly=True, samesite="lax")

    def same(a: str | None, b: str) -> bool:
        return bool(a) and secrets.compare_digest(a.encode(), b.encode())

    async def read_form(request: Request, *names: str) -> list[str]:
        body = b""
        async for part in request.stream():
            body += part
            if len(body) > 1024:
                raise HTTPException(status_code=413, detail="Too long")
        fields = parse_qs(body.decode("ascii", "replace"))
        return [fields.get(name, [""])[0] for name in names]

    @app.middleware("http")
    async def safe_headers(request: Request, call_next):
        response = await call_next(request)
        response.headers["X-Content-Type-Options"] = "nosniff"
        if request.url.path.startswith("/auth/"):
            response.headers["Cache-Control"] = "no-store"
            response.headers["Referrer-Policy"] = "no-referrer"
            # Nobody can put the pages in a frame, or have them run or load anything.
            response.headers["X-Frame-Options"] = "DENY"
            response.headers["Content-Security-Policy"] = (
                "default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'; frame-ancestors 'none'"
            )
        return response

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
    # Anyone can start a sign-in and send somebody else its URL. So the page asks first, showing the code
    # that only the player's own game shows too, and the provider's answer counts only in the browser that agreed.

    @app.post("/auth/login/start", dependencies=[Depends(start_limit)])
    def login_start(body: LoginStartRequest) -> dict[str, object]:
        if body.provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{body.provider}' is not enabled")
        started = database.start_login(body.provider, login_ttl)
        if started is None:
            raise HTTPException(status_code=503, detail="Too many sign-ins at once", headers={"Retry-After": "60"})
        code, poll_key, expires_at = started
        return {
            "code": code,
            "userCode": user_code(code),
            "pollKey": poll_key,
            "url": f"{cfg.base_url}/auth/{body.provider}/start?{urlencode({'login': code})}",
            "expiresAt": expires_at,
            "pollSeconds": 2,
        }

    @app.post("/auth/login/poll", dependencies=[Depends(poll_limit)])
    def login_poll(body: LoginPollRequest) -> dict[str, object]:
        result = database.poll_login(body.code, body.poll_key)
        if result is None:
            raise HTTPException(status_code=404, detail="Unknown login code")
        return result

    def finish(code: str, provider: str, provider_user_id: str, display_name: str, email: str | None = None) -> HTMLResponse:
        known = database.find_player(provider, provider_user_id)
        if cfg.require_testing_key and not (known and (known["banned"] or known["has_key"])):
            # Nobody gets an account before they have a key.
            ticket = database.create_key_ticket(code, provider, provider_user_id, display_name, email)
            return ask_key(ticket, known is not None) if ticket else _page(*expired)
        return signed_in(code, database.find_or_create_player(provider, provider_user_id, display_name, email))

    def ask_key(ticket: str, known: bool = False, refused: bool = False) -> HTMLResponse:
        why = "Your account has no testing key that is still good." if known else "BlockQuest is open to invited testers only."
        page = _page(
            "Your testing key",
            ("<p><b>That key isn't good.</b> Check it for typing mistakes. Each key works for one account only.</p>" if refused else f"<p>{why}</p>")
            + "<p>Enter the key you were given. You need it only this once.</p><form method='post' action='/auth/key'>"
            f"<input type='hidden' name='ticket' value='{html.escape(ticket)}'>"
            "<input name='key' required autofocus maxlength='40' size='24' autocomplete='off' spellcheck='false' "
            "placeholder='BQ-XXXXX-XXXXX-XXXXX'> <button>Continue</button></form>",
            400 if refused else 200,
        )
        set_cookie(page, ticket_cookie, ticket)
        return page

    def signed_in(code: str, player: dict[str, Any]) -> HTMLResponse:
        if player["banned"]:
            database.fail_login(code, "This account can't sign in.")
            return _page("Sign-in refused", "<p>This account can't sign in.</p>", 403)
        if not database.finish_login(code, player, cfg.session_ttl_days):
            return _page("Sign-in expired", "<p>This sign-in has expired. Start again from the game.</p>", 400)
        name = html.escape(player["display_name"])
        return _page("Signed in", f"<p>You're signed in as <b>{name}</b>. Close this tab and return to BlockQuest.</p>")

    expired = ("Sign-in expired", "<p>This sign-in has expired. Start again from the game.</p>", 400)

    @app.post("/auth/key", response_model=None, dependencies=[Depends(page_limit)])
    async def auth_key(request: Request) -> HTMLResponse:
        ticket, key = await read_form(request, "ticket", "key")
        if not ticket or not same(request.cookies.get(ticket_cookie), ticket):
            return _page("Sign-in stopped", "<p>Your browser must accept cookies for this page. Start again from the game.</p>", 400)
        result, code, player = database.redeem_testing_key(ticket, key)
        if result == "expired" or (result == "ok" and player is None):
            return _page(*expired)
        if result == "refused":
            return ask_key(ticket, refused=True)
        page = signed_in(code, player)
        page.delete_cookie(ticket_cookie, path="/", secure=secure, httponly=True, samesite="lax")
        return page

    @app.get("/auth/{provider}/start", response_model=None, dependencies=[Depends(page_limit)])
    def auth_start(
        provider: str,
        login: str = Query(..., min_length=8, max_length=64),
        dev_user: str | None = Query(default=None, min_length=1, max_length=64),
        dev_name: str | None = Query(default=None, min_length=1, max_length=32),
    ) -> HTMLResponse:
        if provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{provider}' is not enabled")
        if not database.pending_login(login, provider):
            return _page(*expired)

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

        # The form's key is also in a cookie, so another site can't press the button for the player.
        key = secrets.token_urlsafe(24)
        name = {"github": "GitHub"}.get(provider, provider.title())
        page = _page(
            "Is this your game?",
            f"<p>BlockQuest on your computer should show this code:</p><p class='code'>{user_code(login)}</p>"
            f"<form method='post' action='/auth/{html.escape(provider)}/start'>"
            f"<input type='hidden' name='login' value='{html.escape(login)}'><input type='hidden' name='key' value='{key}'>"
            f"<button>Yes, sign in with {html.escape(name)}</button></form>"
            "<p><b>Did someone send you this page, or is the code different? Close it.</b> "
            "Going on would let them play as you.</p>",
        )
        set_cookie(page, confirm_cookie, key)
        return page

    @app.post("/auth/{provider}/start", response_model=None, dependencies=[Depends(page_limit)])
    async def auth_confirmed(provider: str, request: Request) -> RedirectResponse | HTMLResponse:
        if provider not in ("google", "github", "discord") or provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{provider}' is not enabled")
        login, key = await read_form(request, "login", "key")
        if not key or not same(request.cookies.get(confirm_cookie), key):
            return _page("Sign-in stopped", "<p>Your browser must accept cookies for this page. Start again from the game.</p>", 400)
        if not database.pending_login(login, provider):
            return _page(*expired)
        oauth_state = database.create_oauth_login(provider, login)
        response = RedirectResponse(url=build_authorize_url(provider, oauth_state, cfg), status_code=303)
        response.delete_cookie(confirm_cookie, path="/", secure=secure, httponly=True, samesite="lax")
        set_cookie(response, state_cookie, oauth_state)
        return response

    @app.get("/auth/{provider}/callback", dependencies=[Depends(page_limit)])
    async def auth_callback(
        request: Request,
        provider: str,
        code: str = Query(..., min_length=1),
        state: str = Query(..., min_length=1),
    ) -> HTMLResponse:
        if provider not in ("google", "github", "discord") or provider not in cfg.enabled_providers():
            raise HTTPException(status_code=404, detail=f"Provider '{provider}' is not enabled")
        # Another browser than the one that agreed: someone was sent the provider's link.
        if not same(request.cookies.get(state_cookie), state):
            return _page("Sign-in stopped", "<p>This sign-in wasn't started in this browser. Start again from the game.</p>", 400)
        login = database.consume_oauth_login(state, provider)
        if not login:
            return _page(*expired)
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
        known = database.find_player("dev", body.user_id)
        if cfg.require_testing_key and not (known and (known["banned"] or known["has_key"])):
            raise HTTPException(status_code=403, detail="This account needs a testing key: sign in in the browser")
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
        session = database.check_session(body.token, need_key=cfg.require_testing_key)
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
