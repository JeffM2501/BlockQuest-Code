"""Automated tests for the BlockQuest Master Server MVP."""

from __future__ import annotations

from pathlib import Path
from urllib.parse import parse_qs, urlparse

from fastapi.testclient import TestClient

from config import Settings
from db import Database, now_unix
from main import create_app


def make_test_client(tmp_path: Path, allow_dev_login: bool = True) -> tuple[TestClient, Database]:
    db = Database(str(tmp_path / "test_master.db"))
    settings = Settings(
        base_url="http://127.0.0.1:8080",
        db_path=str(tmp_path / "test_master.db"),
        session_ttl_days=7,
        heartbeat_timeout_seconds=90,
        default_max_characters=4,
        allow_dev_login=allow_dev_login,
        google_client_id="",
        google_client_secret="",
        github_client_id="",
        github_client_secret="",
    )
    app = create_app(settings=settings, db=db)
    return TestClient(app), db


def test_health_and_providers(tmp_path: Path) -> None:
    client, _ = make_test_client(tmp_path, allow_dev_login=True)
    assert client.get("/health").json() == {"status": "ok"}
    assert client.get("/auth/providers").json() == {"providers": ["dev"]}


def test_dev_login_disabled_in_production_mode(tmp_path: Path) -> None:
    client, _ = make_test_client(tmp_path, allow_dev_login=False)
    assert client.get("/auth/providers").json() == {"providers": []}
    resp = client.post("/auth/dev/login", json={"user_id": "alice", "display_name": "Alice"})
    assert resp.status_code == 404


def start_login(client: TestClient, provider: str = "dev") -> dict:
    resp = client.post("/auth/login/start", json={"provider": provider})
    assert resp.status_code == 200
    return resp.json()


def poll(client: TestClient, code: str, poll_key: str):
    return client.post("/auth/login/poll", json={"code": code, "pollKey": poll_key})


def test_login_code_sign_in(tmp_path: Path) -> None:
    """Stage 16 milestone 5: the game starts a login, the browser signs in, the game polls."""
    client, db = make_test_client(tmp_path)
    login = start_login(client)
    assert login["pollSeconds"] == 2
    url = urlparse(login["url"])
    assert url.path == "/auth/dev/start"
    assert parse_qs(url.query) == {"login": [login["code"]]}
    assert login["pollKey"] not in login["url"]  # the browser never sees the poll key

    # Waiting for the browser.
    assert poll(client, login["code"], login["pollKey"]).json() == {"status": "pending"}
    # The poll key is needed: the code alone (it's in the browser's address bar) gets nothing.
    assert poll(client, login["code"], "x" * 40).status_code == 404

    # The dev provider asks for a name, then signs in.
    form = client.get(f"/auth/dev/start?login={login['code']}")
    assert form.status_code == 200
    assert "<form" in form.text
    done_page = client.get(f"/auth/dev/start?login={login['code']}&dev_user=u1&dev_name=Hero")
    assert done_page.status_code == 200
    assert "Hero" in done_page.text

    result = poll(client, login["code"], login["pollKey"]).json()
    assert result["status"] == "done"
    assert result["displayName"] == "Hero"
    session = db.validate_session(result["token"])
    assert session is not None
    assert session["player_id"] == result["playerId"]
    # Handed over once.
    assert poll(client, login["code"], login["pollKey"]).status_code == 404
    # The browser page can't be used again.
    assert client.get(f"/auth/dev/start?login={login['code']}&dev_user=u2").status_code == 400


def test_login_code_refusals(tmp_path: Path) -> None:
    client, db = make_test_client(tmp_path)
    # Providers that aren't set up.
    assert client.post("/auth/login/start", json={"provider": "google"}).status_code == 404
    assert client.post("/auth/login/start", json={"provider": "discord"}).status_code == 404

    # Expired.
    login = start_login(client)
    with db.connect() as conn:
        conn.execute("UPDATE login_codes SET expires_at = ?", (now_unix() - 1,))
    assert client.get(f"/auth/dev/start?login={login['code']}&dev_user=u1").status_code == 400
    assert poll(client, login["code"], login["pollKey"]).json() == {"status": "expired"}

    # Banned.
    banned = db.find_or_create_player("dev", "badguy", "Bad Guy")
    with db.connect() as conn:
        conn.execute("UPDATE players SET banned = 1 WHERE player_id = ?", (banned["player_id"],))
    login = start_login(client)
    assert client.get(f"/auth/dev/start?login={login['code']}&dev_user=badguy").status_code == 403
    result = poll(client, login["code"], login["pollKey"]).json()
    assert result["status"] == "failed"
    assert "can't sign in" in result["error"]

    # A provider callback with a state nobody started.
    assert client.get("/auth/github/callback?code=abc&state=nope").status_code == 404  # not enabled here


def test_discord_is_a_provider_when_configured(tmp_path: Path) -> None:
    db = Database(str(tmp_path / "d.db"))
    settings = Settings(
        base_url="http://127.0.0.1:8080",
        db_path=str(tmp_path / "d.db"),
        session_ttl_days=30,
        heartbeat_timeout_seconds=90,
        default_max_characters=4,
        allow_dev_login=False,
        google_client_id="",
        google_client_secret="",
        github_client_id="",
        github_client_secret="",
        discord_client_id="123",
        discord_client_secret="shh",
    )
    client = TestClient(create_app(settings=settings, db=db))
    assert client.get("/auth/providers").json() == {"providers": ["discord"]}
    login = start_login(client, "discord")
    resp = client.get(f"/auth/discord/start?login={login['code']}", follow_redirects=False)
    assert resp.status_code == 302
    target = urlparse(resp.headers["location"])
    assert target.hostname == "discord.com"
    qs = parse_qs(target.query)
    assert qs["client_id"] == ["123"]
    assert qs["scope"] == ["identify"]
    assert qs["redirect_uri"] == ["http://127.0.0.1:8080/auth/discord/callback"]
    # The state is good once, and names this login.
    assert db.consume_oauth_login(qs["state"][0], "discord") == login["code"]
    assert db.consume_oauth_login(qs["state"][0], "discord") is None


def test_server_registration_and_token_validation(tmp_path: Path) -> None:
    client, db = make_test_client(tmp_path)
    secret = db.add_server_key("srv_local", "Local Test Server")
    headers = {"Authorization": f"Bearer {secret}"}

    # Unauthenticated server endpoints fail
    assert client.post("/servers/register", json={"name": "Rogue", "host": "1.2.3.4"}).status_code == 401
    assert client.post("/auth/validate", json={"token": "abc"}).status_code == 401

    # Register approved server (omitting max_characters -> defaults to 4)
    reg = client.post(
        "/servers/register",
        headers=headers,
        json={
            "name": "Ashenvale",
            "host": "127.0.0.1",
            "port": 27015,
            "region": "US-West",
            "max_players": 64,
            "online_players": 3,
            "public_key": "ab" * 32,
        },
    )
    assert reg.status_code == 200
    assert reg.json() == {"ok": True, "serverId": "srv_local", "maxCharacters": 4}

    servers = client.get("/servers").json()["servers"]
    assert len(servers) == 1
    assert servers[0]["id"] == "srv_local"
    assert servers[0]["players"] == 3
    assert servers[0]["maxCharacters"] == 4
    assert servers[0]["publicKey"] == "ab" * 32  # Stage 16 milestone 5
    bad_key = client.post("/servers/register", headers=headers, json={"name": "X", "host": "h", "public_key": "zz"})
    assert bad_key.status_code == 422

    # Heartbeat updates player count
    hb = client.post("/servers/heartbeat", headers=headers, json={"online_players": 12})
    assert hb.status_code == 200
    assert client.get("/servers").json()["servers"][0]["players"] == 12

    # Login creates a stable player_id across repeated logins
    login1 = client.post("/auth/dev/login", json={"user_id": "g_42", "display_name": "Alice"}).json()
    login2 = client.post("/auth/dev/login", json={"user_id": "g_42", "display_name": "Alice"}).json()
    assert login1["playerId"] == login2["playerId"]
    assert login1["token"] != login2["token"]

    # Game server validates token
    val = client.post("/auth/validate", headers=headers, json={"token": login1["token"]}).json()
    assert val["valid"] is True
    assert val["playerId"] == login1["playerId"]
    assert val["displayName"] == "Alice"

    # Logout revokes that specific token
    logout = client.post("/auth/logout", headers={"Authorization": f"Bearer {login1['token']}"})
    assert logout.status_code == 200
    assert logout.json() == {"ok": True}
    assert client.post("/auth/validate", headers=headers, json={"token": login1["token"]}).json() == {
        "valid": False,
        "reason": "invalid",
    }
    assert client.post("/auth/validate", headers=headers, json={"token": login2["token"]}).json()["valid"] is True

    # Cannot unregister someone else's server_id
    assert client.delete("/servers/other_srv", headers=headers).status_code == 403

    # Clean unregister removes server from directory
    assert client.delete("/servers/srv_local", headers=headers).status_code == 200
    assert client.get("/servers").json()["servers"] == []


def test_revoked_server_key_and_stale_heartbeat(tmp_path: Path) -> None:
    client, db = make_test_client(tmp_path)
    secret = db.add_server_key("srv_1", "Server 1")
    headers = {"Authorization": f"Bearer {secret}"}

    client.post(
        "/servers/register",
        headers=headers,
        json={"name": "Realm 1", "host": "127.0.0.1", "port": 27015},
    )
    # Simulate stale heartbeat older than 90s timeout
    with db.connect() as conn:
        conn.execute("UPDATE servers SET last_heartbeat = ? WHERE server_id = 'srv_1'", (now_unix() - 120,))
    assert client.get("/servers").json()["servers"] == []

    # Revoking key prevents future heartbeats/validation
    assert db.revoke_server_key("srv_1") is True
    assert client.post("/servers/heartbeat", headers=headers, json={"online_players": 1}).status_code == 401
    assert client.post("/auth/validate", headers=headers, json={"token": "x"}).status_code == 401


def test_validate_says_why_a_token_is_refused(tmp_path: Path) -> None:
    """Stage 16 milestone 2: game servers tell players an expired login from a bad one."""
    client, db = make_test_client(tmp_path)
    secret = db.add_server_key("srv_1", "Server 1")
    headers = {"Authorization": f"Bearer {secret}"}
    login = client.post("/auth/dev/login", json={"user_id": "g_7", "display_name": "Bea"}).json()

    assert client.post("/auth/validate", headers=headers, json={"token": "nonsense"}).json() == {
        "valid": False,
        "reason": "invalid",
    }
    with db.connect() as conn:
        conn.execute("UPDATE sessions SET expires_at = ?", (now_unix() - 1,))
    assert client.post("/auth/validate", headers=headers, json={"token": login["token"]}).json() == {
        "valid": False,
        "reason": "expired",
    }
