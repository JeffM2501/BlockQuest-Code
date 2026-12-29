"""Automated tests for the BlockQuest Master Server MVP."""

from __future__ import annotations

import io
import json
import re
import sqlite3
from pathlib import Path
from urllib.parse import parse_qs, urlparse

import pytest
from fastapi.testclient import TestClient

import main
import manage_release
from config import Settings
from db import Database, now_unix
from guard import RateLimit, address_key
from main import create_app
from oauth import OAuthUser
from release_info import check_release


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


def make_provider_client(tmp_path: Path, base_url: str = "https://auth.test") -> tuple[TestClient, Database]:
    db = Database(str(tmp_path / "d.db"))
    settings = Settings(
        base_url=base_url,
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
    return TestClient(create_app(settings=settings, db=db), base_url=base_url, follow_redirects=False), db


def confirm(client: TestClient, login: dict):
    """The player presses the button of the page."""
    page = client.get(f"/auth/discord/start?login={login['code']}")
    assert page.status_code == 200
    key = re.search(r"name='key' value='([^']+)'", page.text)[1]
    return client.post("/auth/discord/start", data={"login": login["code"], "key": key})


def test_discord_is_a_provider_when_configured(tmp_path: Path) -> None:
    client, db = make_provider_client(tmp_path)
    assert client.get("/auth/providers").json() == {"providers": ["discord"]}
    login = start_login(client, "discord")
    resp = confirm(client, login)
    assert resp.status_code == 303
    target = urlparse(resp.headers["location"])
    assert target.hostname == "discord.com"
    qs = parse_qs(target.query)
    assert qs["client_id"] == ["123"]
    assert qs["scope"] == ["identify"]
    assert qs["redirect_uri"] == ["https://auth.test/auth/discord/callback"]
    # The state is good once, and names this login.
    assert db.consume_oauth_login(qs["state"][0], "discord") == login["code"]
    assert db.consume_oauth_login(qs["state"][0], "discord") is None


def test_a_sign_in_link_cannot_steal_an_account(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """Someone starts a sign-in and sends its link to a player, hoping to be signed in as them."""

    async def exchange(provider: str, code: str, cfg: Settings) -> OAuthUser:
        return OAuthUser(provider, "42", "Victim")

    monkeypatch.setattr(main, "exchange_code_for_user", exchange)
    attacker, db = make_provider_client(tmp_path)
    victim = TestClient(attacker.app, base_url="https://auth.test", follow_redirects=False)
    login = start_login(attacker, "discord")

    # The game's own link asks first, showing the game's code, and leads nowhere by itself.
    page = victim.get(f"/auth/discord/start?login={login['code']}")
    assert page.status_code == 200
    assert re.fullmatch(r"[A-Z2-7]{4}-[A-Z2-7]{4}", login["userCode"])
    assert login["userCode"] in page.text
    assert page.headers["x-frame-options"] == "DENY"
    cookie = page.headers["set-cookie"]
    assert cookie.startswith("__Host-bq_confirm=")
    assert all(word in cookie for word in ("HttpOnly", "Secure", "SameSite=lax", "Path=/"))
    # Another site can't press the button: it doesn't know the key.
    for key in ("", "x" * 32):
        assert victim.post("/auth/discord/start", data={"login": login["code"], "key": key}).status_code == 400
    assert victim.post("/auth/discord/start", content=b"x" * 5000).status_code == 413

    # The attacker presses it themself and sends the provider's link instead: another browser can't finish it.
    state = parse_qs(urlparse(confirm(attacker, login).headers["location"]).query)["state"][0]
    stopped = victim.get(f"/auth/discord/callback?code=abc&state={state}")
    assert stopped.status_code == 400
    assert "wasn't started in this browser" in stopped.text
    assert poll(attacker, login["code"], login["pollKey"]).json() == {"status": "pending"}

    # The browser that agreed can.
    assert attacker.get(f"/auth/discord/callback?code=abc&state={state}").status_code == 200
    assert poll(attacker, login["code"], login["pollKey"]).json()["status"] == "done"


def test_public_requests_are_limited(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    client, _ = make_provider_client(tmp_path)
    codes = [client.post("/auth/login/start", json={"provider": "discord"}).status_code for _ in range(25)]
    assert codes == [200] * 20 + [429] * 5
    # A game that polls as often as it's told to never meets the limit.
    assert client.app.state.limits[2].limit >= 4 * 60 / 2

    client, _ = make_provider_client(tmp_path)
    monkeypatch.setattr("db.MAX_LOGIN_CODES", 20)
    assert client.post("/auth/login/start", json={"provider": "discord"}).status_code == 503

    now = [0.0]
    limit = RateLimit(2, window=60, max_keys=3, clock=lambda: now[0])
    assert [limit.allow("a") for _ in range(3)] == [True, True, False]
    assert limit.allow("b") and limit.allow("c") and not limit.allow("d")  # full: strangers wait
    now[0] = 60.0
    assert limit.allow("d") and limit.allow("a")
    assert address_key("2001:db8::1") == address_key("2001:db8::ffff") != address_key("2001:db8:0:1::1")
    assert address_key("::ffff:1.2.3.4") == address_key("1.2.3.4") != address_key("1.2.3.5")


def test_documentation_is_for_development(tmp_path: Path) -> None:
    client, _ = make_provider_client(tmp_path)
    assert [client.get(p).status_code for p in ("/docs", "/redoc", "/openapi.json")] == [404] * 3
    dev, _ = make_test_client(tmp_path)
    assert dev.get("/docs").status_code == 200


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


def test_servers_list_what_they_run(tmp_path: Path) -> None:
    """Stage 17 milestone 11: games tell a server of another version from the list."""
    client, db = make_test_client(tmp_path)
    headers = {"Authorization": f"Bearer {db.add_server_key('srv_1', 'Server 1')}"}
    body = {"name": "Realm", "host": "127.0.0.1", "port": 27015}

    # A server from before says nothing.
    assert client.post("/servers/register", headers=headers, json=body).status_code == 200
    listed = client.get("/servers").json()["servers"][0]
    assert (listed["version"], listed["protocol"], listed["contentHash"]) == ("", 0, "")

    # Updated and registered again.
    body |= {"version": "0.17.0", "protocol": 38, "content_hash": "00ab00cd00ef0011"}
    assert client.post("/servers/register", headers=headers, json=body).status_code == 200
    listed = client.get("/servers").json()["servers"][0]
    assert (listed["version"], listed["protocol"], listed["contentHash"]) == ("0.17.0", 38, "00ab00cd00ef0011")

    for bad in ({"version": "<b>"}, {"protocol": -1}, {"content_hash": "xyz"}):
        assert client.post("/servers/register", headers=headers, json=body | bad).status_code == 422


def test_a_database_from_before_gains_the_new_columns(tmp_path: Path) -> None:
    path = str(tmp_path / "old.db")
    with sqlite3.connect(path) as conn:
        conn.execute(
            "CREATE TABLE servers (server_id TEXT PRIMARY KEY, name TEXT NOT NULL, host TEXT NOT NULL, port INTEGER NOT NULL,"
            " region TEXT NOT NULL, max_players INTEGER NOT NULL, online_players INTEGER NOT NULL,"
            " max_characters INTEGER NOT NULL, last_heartbeat INTEGER NOT NULL)"
        )
        conn.execute("INSERT INTO servers VALUES ('srv_1', 'Old', 'h', 1, 'EU', 8, 0, 4, ?)", (now_unix(),))
    conn.close()
    db = Database(path)
    db.add_server_key("srv_1", "Server 1")
    listed = db.list_live_servers(90)[0]
    assert (listed["name"], listed["publicKey"], listed["version"], listed["protocol"]) == ("Old", "", "", 0)


def test_publishing_a_version(tmp_path: Path, monkeypatch, capsys) -> None:
    client, _ = make_test_client(tmp_path)
    monkeypatch.setenv("DB_PATH", str(tmp_path / "test_master.db"))
    assert client.get("/client/latest").status_code == 404

    file = tmp_path / "latest.json"
    release = {"version": "0.18.0", "page": "https://example.com/v0.18.0", "notes": "Boats.\r\nCaf\u00e9s.\r\n"}
    file.write_text(json.dumps(release, ensure_ascii=False), encoding="utf-8-sig")  # Windows editors add the mark
    assert manage_release.main(["publish", str(file)]) == 0
    latest = client.get("/client/latest").json()
    assert (latest["version"], latest["page"], latest["notes"]) == ("0.18.0", "https://example.com/v0.18.0", "Boats.\nCaf\u00e9s.")

    # From standard input, and an older one again.
    pipe = io.TextIOWrapper(io.BytesIO(json.dumps(release | {"version": "0.17.0"}).encode()))
    monkeypatch.setattr("sys.stdin", pipe)
    assert manage_release.main(["publish", "-"]) == 0
    assert client.get("/client/latest").json()["version"] == "0.17.0"

    # Nothing wrong gets out.
    file.write_text("{", encoding="utf-8")
    assert manage_release.main(["publish", str(file)]) == 1
    assert manage_release.main(["publish", str(tmp_path / "missing.json")]) == 1
    assert client.get("/client/latest").json()["version"] == "0.17.0"
    assert "Nothing published" in capsys.readouterr().err

    assert manage_release.main(["withdraw"]) == 0
    assert client.get("/client/latest").status_code == 404


@pytest.mark.parametrize(
    "bad",
    [
        {"version": "0.18"},
        {"version": "v0.18.0"},
        {"version": 18},
        {"page": ""},
        {"page": "http://example.com"},
        {"page": "file:///C:/x.exe"},
        {"page": "https://example.com/a b"},
        {"notes": "x" * 601},
    ],
)
def test_a_wrong_release_is_refused(bad: dict) -> None:
    good = {"version": "0.18.0", "page": "https://example.com", "notes": ""}
    assert check_release(good) == ("0.18.0", "https://example.com", "")
    with pytest.raises(ValueError):
        check_release(good | bad)
