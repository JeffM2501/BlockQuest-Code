"""SQLite persistence layer for the BlockQuest Master Server."""

from __future__ import annotations

import hashlib
import re
import secrets
import sqlite3
import time
import uuid
from contextlib import contextmanager
from typing import Any, Iterator

SCHEMA_SQL = """
CREATE TABLE IF NOT EXISTS players (
    player_id     TEXT PRIMARY KEY,
    display_name  TEXT NOT NULL,
    created_at    INTEGER NOT NULL,
    last_login_at INTEGER NOT NULL,
    banned        INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS player_identities (
    provider          TEXT NOT NULL,
    provider_user_id  TEXT NOT NULL,
    player_id         TEXT NOT NULL REFERENCES players(player_id) ON DELETE CASCADE,
    email             TEXT,
    PRIMARY KEY (provider, provider_user_id)
);

CREATE TABLE IF NOT EXISTS sessions (
    token_hash TEXT PRIMARY KEY,
    player_id  TEXT NOT NULL REFERENCES players(player_id) ON DELETE CASCADE,
    created_at INTEGER NOT NULL,
    expires_at INTEGER NOT NULL
);

-- A game client's sign-in: it starts one, the player signs in in a browser, and the client
-- polls with its poll key until the session token is there (then the row goes).
CREATE TABLE IF NOT EXISTS login_codes (
    code             TEXT PRIMARY KEY,
    poll_hash        TEXT NOT NULL,
    provider         TEXT NOT NULL,
    created_at       INTEGER NOT NULL,
    expires_at       INTEGER NOT NULL,
    status           TEXT NOT NULL DEFAULT 'pending',  -- pending, done, failed
    token            TEXT,
    player_id        TEXT,
    display_name     TEXT,
    token_expires_at INTEGER,
    error            TEXT
);

-- A provider round trip in flight (the OAuth state), for one login code.
CREATE TABLE IF NOT EXISTS oauth_logins (
    oauth_state TEXT PRIMARY KEY,
    provider    TEXT NOT NULL,
    login_code  TEXT NOT NULL,
    expires_at  INTEGER NOT NULL
);

DROP TABLE IF EXISTS oauth_states;

CREATE TABLE IF NOT EXISTS server_keys (
    server_id   TEXT PRIMARY KEY,
    label       TEXT NOT NULL,
    secret_hash TEXT NOT NULL UNIQUE,
    created_at  INTEGER NOT NULL,
    revoked     INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS servers (
    server_id      TEXT PRIMARY KEY REFERENCES server_keys(server_id) ON DELETE CASCADE,
    name           TEXT NOT NULL,
    host           TEXT NOT NULL,
    port           INTEGER NOT NULL,
    region         TEXT NOT NULL DEFAULT 'Unknown',
    max_players    INTEGER NOT NULL DEFAULT 128,
    online_players INTEGER NOT NULL DEFAULT 0,
    max_characters INTEGER NOT NULL DEFAULT 4,
    last_heartbeat INTEGER NOT NULL,
    public_key     TEXT NOT NULL DEFAULT '',
    version        TEXT NOT NULL DEFAULT '',
    protocol       INTEGER NOT NULL DEFAULT 0,
    content_hash   TEXT NOT NULL DEFAULT ''
);

-- Testing keys (manage_keys.py): who may play before the game is open to everyone. A key is good for one
-- account, for ever: revoked, it's used up too.
CREATE TABLE IF NOT EXISTS testing_keys (
    block      INTEGER NOT NULL,
    number     INTEGER NOT NULL,
    key_hash   TEXT NOT NULL UNIQUE,
    label      TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL,
    player_id  TEXT REFERENCES players(player_id) ON DELETE SET NULL,
    used_at    INTEGER,
    revoked_at INTEGER,
    PRIMARY KEY (block, number)
);
CREATE INDEX IF NOT EXISTS testing_keys_player ON testing_keys(player_id);

-- Somebody signed in with their provider who has no key yet: the page is asking for it. No account so far.
CREATE TABLE IF NOT EXISTS key_tickets (
    ticket_hash      TEXT PRIMARY KEY,
    login_code       TEXT NOT NULL UNIQUE REFERENCES login_codes(code) ON DELETE CASCADE,
    provider         TEXT NOT NULL,
    provider_user_id TEXT NOT NULL,
    display_name     TEXT NOT NULL,
    email            TEXT
);

-- The newest version of the game (manage_release.py): one row, or none before the first.
CREATE TABLE IF NOT EXISTS client_release (
    id           INTEGER PRIMARY KEY CHECK (id = 1),
    version      TEXT NOT NULL,
    page         TEXT NOT NULL,
    notes        TEXT NOT NULL DEFAULT '',
    published_at INTEGER NOT NULL
);
"""


MAX_LOGIN_CODES = 20_000  # sign-ins waiting at once, from everybody together


def hash_secret(raw: str) -> str:
    """Hash a session token or server secret with SHA-256 before storing."""
    return hashlib.sha256(raw.encode("utf-8")).hexdigest()


KEY_LETTERS = "ABCDEFGHJKMNPQRSTVWXYZ23456789"  # none that look alike: no 0 O, 1 I L or U


def new_testing_key() -> str:
    """BQ-XXXXX-XXXXX-XXXXX: about 73 bits, so nobody finds one by guessing."""
    return "BQ-" + "-".join("".join(secrets.choice(KEY_LETTERS) for _ in range(5)) for _ in range(3))


def clean_testing_key(typed: str) -> str:
    """The key as it was made, however it was typed or pasted. "" when it can't be one."""
    text = "".join(c for c in typed.upper() if c.isascii() and c.isalnum())
    if len(text) != 17 or not text.startswith("BQ"):
        return ""
    return f"BQ-{text[2:7]}-{text[7:12]}-{text[12:]}"


HAS_KEY_SQL = "EXISTS (SELECT 1 FROM testing_keys k WHERE k.player_id = p.player_id AND k.revoked_at IS NULL)"


def now_unix() -> int:
    return int(time.time())


class Database:
    def __init__(self, path: str) -> None:
        self.path = path
        self.init_schema()

    @contextmanager
    def connect(self) -> Iterator[sqlite3.Connection]:
        conn = sqlite3.connect(self.path, timeout=10.0)
        conn.row_factory = sqlite3.Row
        conn.execute("PRAGMA foreign_keys = ON;")
        conn.execute("PRAGMA journal_mode = WAL;")
        try:
            yield conn
            conn.commit()
        except Exception:
            conn.rollback()
            raise
        finally:
            conn.close()

    def init_schema(self) -> None:
        with self.connect() as conn:
            conn.executescript(SCHEMA_SQL)
            # Older files: the servers' identity keys (Stage 16 milestone 5) and versions (Stage 17 milestone 11).
            columns = {r["name"] for r in conn.execute("PRAGMA table_info(servers)").fetchall()}
            if "public_key" not in columns:
                conn.execute("ALTER TABLE servers ADD COLUMN public_key TEXT NOT NULL DEFAULT ''")
            if "version" not in columns:
                conn.execute("ALTER TABLE servers ADD COLUMN version TEXT NOT NULL DEFAULT ''")
            if "protocol" not in columns:
                conn.execute("ALTER TABLE servers ADD COLUMN protocol INTEGER NOT NULL DEFAULT 0")
            if "content_hash" not in columns:
                conn.execute("ALTER TABLE servers ADD COLUMN content_hash TEXT NOT NULL DEFAULT ''")

    # ---- Players & OAuth Identities ----

    def find_or_create_player(
        self,
        provider: str,
        provider_user_id: str,
        display_name: str,
        email: str | None = None,
    ) -> dict[str, Any]:
        with self.connect() as conn:
            return self._find_or_create_player(conn, provider, provider_user_id, display_name, email)

    def find_player(self, provider: str, provider_user_id: str) -> dict[str, Any] | None:
        """The account, if there is one, and whether it has a testing key that is still good."""
        with self.connect() as conn:
            row = conn.execute(
                f"""
                SELECT p.player_id, p.display_name, p.banned, {HAS_KEY_SQL} AS has_key
                FROM player_identities i
                JOIN players p ON p.player_id = i.player_id
                WHERE i.provider = ? AND i.provider_user_id = ?
                """,
                (provider, provider_user_id),
            ).fetchone()
            return dict(row) if row else None

    def _find_or_create_player(
        self, conn: sqlite3.Connection, provider: str, provider_user_id: str, display_name: str, email: str | None
    ) -> dict[str, Any]:
        ts = now_unix()
        clean_name = (display_name or "Player").strip()[:32] or "Player"
        row = conn.execute(
            """
            SELECT p.player_id, p.display_name, p.banned
            FROM player_identities i
            JOIN players p ON p.player_id = i.player_id
            WHERE i.provider = ? AND i.provider_user_id = ?
            """,
            (provider, provider_user_id),
        ).fetchone()

        if row:
            conn.execute(
                "UPDATE players SET last_login_at = ? WHERE player_id = ?",
                (ts, row["player_id"]),
            )
            if email:
                conn.execute(
                    "UPDATE player_identities SET email = ? WHERE provider = ? AND provider_user_id = ?",
                    (email, provider, provider_user_id),
                )
            return {
                "player_id": row["player_id"],
                "display_name": row["display_name"],
                "banned": bool(row["banned"]),
            }

        player_id = f"p_{uuid.uuid4().hex}"
        conn.execute(
            """
            INSERT INTO players (player_id, display_name, created_at, last_login_at, banned)
            VALUES (?, ?, ?, ?, 0)
            """,
            (player_id, clean_name, ts, ts),
        )
        conn.execute(
            """
            INSERT INTO player_identities (provider, provider_user_id, player_id, email)
            VALUES (?, ?, ?, ?)
            """,
            (provider, provider_user_id, player_id, email),
        )
        return {
            "player_id": player_id,
            "display_name": clean_name,
            "banned": False,
        }

    # ---- Sessions ----

    def create_session(self, player_id: str, ttl_days: int) -> tuple[str, int]:
        ts = now_unix()
        expires_at = ts + ttl_days * 86400
        raw_token = secrets.token_hex(32)
        with self.connect() as conn:
            conn.execute("DELETE FROM sessions WHERE expires_at <= ?", (ts,))
            conn.execute(
                """
                INSERT INTO sessions (token_hash, player_id, created_at, expires_at)
                VALUES (?, ?, ?, ?)
                """,
                (hash_secret(raw_token), player_id, ts, expires_at),
            )
        return raw_token, expires_at

    def validate_session(self, raw_token: str) -> dict[str, Any] | None:
        result = self.check_session(raw_token)
        return result if result.get("valid") else None

    def check_session(self, raw_token: str, need_key: bool = False) -> dict[str, Any]:
        """Like validate_session, but says why a token is refused (Stage 16): reason is
        "expired", "banned" or "invalid". need_key: only accounts with a testing key count."""
        if not raw_token:
            return {"valid": False, "reason": "invalid"}
        ts = now_unix()
        with self.connect() as conn:
            row = conn.execute(
                f"""
                SELECT s.player_id, s.expires_at, p.display_name, p.banned, {HAS_KEY_SQL} AS has_key
                FROM sessions s
                JOIN players p ON p.player_id = s.player_id
                WHERE s.token_hash = ?
                """,
                (hash_secret(raw_token),),
            ).fetchone()
            if not row:
                return {"valid": False, "reason": "invalid"}
            if row["expires_at"] <= ts:
                conn.execute("DELETE FROM sessions WHERE token_hash = ?", (hash_secret(raw_token),))
                return {"valid": False, "reason": "expired"}
            if row["banned"]:
                return {"valid": False, "reason": "banned"}
            if need_key and not row["has_key"]:
                return {"valid": False, "reason": "invalid"}
            return {
                "valid": True,
                "player_id": row["player_id"],
                "display_name": row["display_name"],
                "expires_at": row["expires_at"],
            }

    def revoke_session(self, raw_token: str) -> bool:
        if not raw_token:
            return False
        with self.connect() as conn:
            cur = conn.execute(
                "DELETE FROM sessions WHERE token_hash = ?",
                (hash_secret(raw_token),),
            )
            return cur.rowcount > 0

    # ---- Client Sign-ins (login codes) ----

    def start_login(self, provider: str, ttl_seconds: int) -> tuple[str, str, int] | None:
        """A new login code and the poll key only its client knows: (code, poll_key, expires_at). None when
        too many are waiting: the table must not grow without end."""
        ts = now_unix()
        code = secrets.token_urlsafe(16)
        poll_key = secrets.token_urlsafe(32)
        with self.connect() as conn:
            conn.execute("DELETE FROM login_codes WHERE expires_at <= ?", (ts,))
            conn.execute("DELETE FROM oauth_logins WHERE expires_at <= ?", (ts,))
            if conn.execute("SELECT COUNT(*) FROM login_codes").fetchone()[0] >= MAX_LOGIN_CODES:
                return None
            conn.execute(
                """
                INSERT INTO login_codes (code, poll_hash, provider, created_at, expires_at)
                VALUES (?, ?, ?, ?, ?)
                """,
                (code, hash_secret(poll_key), provider, ts, ts + ttl_seconds),
            )
        return code, poll_key, ts + ttl_seconds

    def pending_login(self, code: str, provider: str) -> bool:
        with self.connect() as conn:
            row = conn.execute(
                "SELECT expires_at FROM login_codes WHERE code = ? AND provider = ? AND status = 'pending'",
                (code, provider),
            ).fetchone()
            return bool(row) and row["expires_at"] > now_unix()

    def finish_login(self, code: str, player: dict[str, Any], ttl_days: int) -> bool:
        """Signed in: a session for the player, kept on the code until the client polls."""
        if not self.pending_login_any(code):
            return False
        token, expires_at = self.create_session(player["player_id"], ttl_days)
        with self.connect() as conn:
            conn.execute(
                """
                UPDATE login_codes
                SET status = 'done', token = ?, player_id = ?, display_name = ?, token_expires_at = ?
                WHERE code = ? AND status = 'pending'
                """,
                (token, player["player_id"], player["display_name"], expires_at, code),
            )
        return True

    def fail_login(self, code: str, error: str) -> None:
        with self.connect() as conn:
            conn.execute(
                "UPDATE login_codes SET status = 'failed', error = ? WHERE code = ? AND status = 'pending'",
                (error[:200], code),
            )

    def pending_login_any(self, code: str) -> bool:
        with self.connect() as conn:
            return self._waiting(conn, code)

    @staticmethod
    def _waiting(conn: sqlite3.Connection, code: str) -> bool:
        row = conn.execute("SELECT expires_at FROM login_codes WHERE code = ? AND status = 'pending'", (code,)).fetchone()
        return bool(row) and row["expires_at"] > now_unix()

    def poll_login(self, code: str, poll_key: str) -> dict[str, Any] | None:
        """None for an unknown code or the wrong key. A finished or failed sign-in is handed over
        once, then forgotten."""
        ts = now_unix()
        with self.connect() as conn:
            row = conn.execute("SELECT * FROM login_codes WHERE code = ?", (code,)).fetchone()
            if not row or not secrets.compare_digest(row["poll_hash"], hash_secret(poll_key)):
                return None
            if row["status"] == "done":
                conn.execute("DELETE FROM login_codes WHERE code = ?", (code,))
                return {
                    "status": "done",
                    "token": row["token"],
                    "playerId": row["player_id"],
                    "displayName": row["display_name"],
                    "expiresAt": row["token_expires_at"],
                }
            if row["status"] == "failed":
                conn.execute("DELETE FROM login_codes WHERE code = ?", (code,))
                return {"status": "failed", "error": row["error"] or "Sign-in failed"}
            if row["expires_at"] <= ts:
                conn.execute("DELETE FROM login_codes WHERE code = ?", (code,))
                return {"status": "expired"}
            return {"status": "pending"}

    def create_oauth_login(self, provider: str, login_code: str, ttl_seconds: int = 300) -> str:
        oauth_state = secrets.token_urlsafe(24)
        with self.connect() as conn:
            conn.execute("DELETE FROM oauth_logins WHERE login_code = ?", (login_code,))  # one try at a time
            conn.execute(
                "INSERT INTO oauth_logins (oauth_state, provider, login_code, expires_at) VALUES (?, ?, ?, ?)",
                (oauth_state, provider, login_code, now_unix() + ttl_seconds),
            )
        return oauth_state

    def consume_oauth_login(self, oauth_state: str, provider: str) -> str | None:
        """The login code a provider's callback belongs to (once), or None."""
        with self.connect() as conn:
            row = conn.execute(
                "SELECT login_code, expires_at FROM oauth_logins WHERE oauth_state = ? AND provider = ?",
                (oauth_state, provider),
            ).fetchone()
            if not row:
                return None
            conn.execute("DELETE FROM oauth_logins WHERE oauth_state = ?", (oauth_state,))
            return row["login_code"] if row["expires_at"] > now_unix() else None

    # ---- Testing Keys ----

    def add_testing_keys(self, count: int, label: str = "") -> list[tuple[str, str]]:
        """A new block of keys: (name such as "3-042", key). Only their hashes are kept."""
        ts = now_unix()
        with self.connect() as conn:
            conn.execute("BEGIN IMMEDIATE")
            block = conn.execute("SELECT COALESCE(MAX(block), 0) + 1 FROM testing_keys").fetchone()[0]
            keys = [(number, new_testing_key()) for number in range(1, count + 1)]
            conn.executemany(
                "INSERT INTO testing_keys (block, number, key_hash, label, created_at) VALUES (?, ?, ?, ?, ?)",
                [(block, number, hash_secret(key), label, ts) for number, key in keys],
            )
            return [(f"{block}-{number:03}", key) for number, key in keys]

    def list_testing_keys(self) -> list[dict[str, Any]]:
        with self.connect() as conn:
            rows = conn.execute(
                """
                SELECT k.block, k.number, k.label, k.created_at, k.used_at, k.revoked_at, p.display_name,
                       (SELECT GROUP_CONCAT(i.provider, ', ') FROM player_identities i WHERE i.player_id = k.player_id) AS provider
                FROM testing_keys k
                LEFT JOIN players p ON p.player_id = k.player_id
                ORDER BY k.block, k.number
                """
            ).fetchall()
            return [dict(r) for r in rows]

    def revoke_testing_key(self, key_or_name: str) -> dict[str, Any] | None:
        """Takes a key back and signs its account out. The account and its characters stay. None for one that
        isn't there; "already" when it was revoked before."""
        name = re.fullmatch(r"(\d{1,6})-(\d{1,6})", key_or_name.strip())
        where, args = ("block = ? AND number = ?", (int(name[1]), int(name[2]))) if name else (
            "key_hash = ?", (hash_secret(clean_testing_key(key_or_name)),))
        with self.connect() as conn:
            conn.execute("BEGIN IMMEDIATE")
            row = conn.execute(
                f"""
                SELECT k.block, k.number, k.player_id, k.revoked_at, p.display_name
                FROM testing_keys k LEFT JOIN players p ON p.player_id = k.player_id WHERE {where}
                """,
                args,
            ).fetchone()
            if not row:
                return None
            if row["revoked_at"] is None:
                conn.execute(
                    "UPDATE testing_keys SET revoked_at = ? WHERE block = ? AND number = ?",
                    (now_unix(), row["block"], row["number"]),
                )
                if row["player_id"]:
                    conn.execute("DELETE FROM sessions WHERE player_id = ?", (row["player_id"],))
            return {
                "name": f"{row['block']}-{row['number']:03}",
                "account": row["display_name"],
                "already": row["revoked_at"] is not None,
            }

    def create_key_ticket(self, login_code: str, provider: str, provider_user_id: str, display_name: str, email: str | None) -> str | None:
        """What the browser holds while its page asks for the key. None when the sign-in has expired."""
        ticket = secrets.token_urlsafe(24)
        with self.connect() as conn:
            if not self._waiting(conn, login_code):
                return None
            conn.execute(
                """
                INSERT OR REPLACE INTO key_tickets (ticket_hash, login_code, provider, provider_user_id, display_name, email)
                VALUES (?, ?, ?, ?, ?, ?)
                """,
                (hash_secret(ticket), login_code, provider, provider_user_id, display_name, email),
            )
        return ticket

    def redeem_testing_key(self, ticket: str, typed: str) -> tuple[str, str, dict[str, Any] | None]:
        """The key typed for a ticket: (result, login code, player). The result is "ok"; "expired"; or "refused", for a
        key that is wrong, used or revoked: the page doesn't say which."""
        with self.connect() as conn:
            conn.execute("BEGIN IMMEDIATE")  # two people with one key: the first gets it
            row = conn.execute("SELECT * FROM key_tickets WHERE ticket_hash = ?", (hash_secret(ticket),)).fetchone()
            if not row or not self._waiting(conn, row["login_code"]):
                return "expired", "", None
            key_hash = hash_secret(clean_testing_key(typed))
            free = conn.execute(
                "SELECT 1 FROM testing_keys WHERE key_hash = ? AND player_id IS NULL AND used_at IS NULL AND revoked_at IS NULL",
                (key_hash,),
            ).fetchone()
            if not free:
                return "refused", row["login_code"], None
            player = self._find_or_create_player(conn, row["provider"], row["provider_user_id"], row["display_name"], row["email"])
            # One key at a time, so that revoking it is enough. Two tabs open? The second key stays free.
            has_key = conn.execute(
                "SELECT 1 FROM testing_keys WHERE player_id = ? AND revoked_at IS NULL", (player["player_id"],)
            ).fetchone()
            if not has_key:
                conn.execute(
                    "UPDATE testing_keys SET player_id = ?, used_at = ? WHERE key_hash = ?",
                    (player["player_id"], now_unix(), key_hash),
                )
            conn.execute("DELETE FROM key_tickets WHERE ticket_hash = ?", (hash_secret(ticket),))
            return "ok", row["login_code"], player

    # ---- Approved Server Keys ----

    def add_server_key(self, server_id: str, label: str) -> str:
        raw_secret = f"bqs_{secrets.token_urlsafe(32)}"
        ts = now_unix()
        with self.connect() as conn:
            conn.execute(
                """
                INSERT INTO server_keys (server_id, label, secret_hash, created_at, revoked)
                VALUES (?, ?, ?, ?, 0)
                """,
                (server_id, label, hash_secret(raw_secret), ts),
            )
        return raw_secret

    def list_server_keys(self) -> list[dict[str, Any]]:
        with self.connect() as conn:
            rows = conn.execute(
                """
                SELECT server_id, label, created_at, revoked
                FROM server_keys
                ORDER BY created_at DESC
                """
            ).fetchall()
            return [dict(r) for r in rows]

    def revoke_server_key(self, server_id: str) -> bool:
        with self.connect() as conn:
            cur = conn.execute(
                "UPDATE server_keys SET revoked = 1 WHERE server_id = ? AND revoked = 0",
                (server_id,),
            )
            conn.execute("DELETE FROM servers WHERE server_id = ?", (server_id,))
            return cur.rowcount > 0

    def verify_server_secret(self, raw_secret: str) -> str | None:
        """Return server_id if raw_secret matches an active approved key, else None."""
        if not raw_secret:
            return None
        with self.connect() as conn:
            row = conn.execute(
                """
                SELECT server_id, revoked
                FROM server_keys
                WHERE secret_hash = ?
                """,
                (hash_secret(raw_secret),),
            ).fetchone()
            if not row or row["revoked"]:
                return None
            return str(row["server_id"])

    # ---- The newest version of the game (Stage 17 milestone 11) ----

    def publish_release(self, version: str, page: str, notes: str) -> None:
        with self.connect() as conn:
            conn.execute(
                "INSERT OR REPLACE INTO client_release (id, version, page, notes, published_at) VALUES (1, ?, ?, ?, ?)",
                (version, page, notes, now_unix()),
            )

    def withdraw_release(self) -> bool:
        with self.connect() as conn:
            return conn.execute("DELETE FROM client_release").rowcount > 0

    def latest_release(self) -> dict[str, Any] | None:
        with self.connect() as conn:
            row = conn.execute("SELECT version, page, notes, published_at FROM client_release").fetchone()
            if not row:
                return None
            return {
                "version": row["version"],
                "page": row["page"],
                "notes": row["notes"],
                "publishedAt": row["published_at"],
            }

    # ---- Live Game Servers ----

    def upsert_server(
        self,
        server_id: str,
        name: str,
        host: str,
        port: int,
        region: str,
        max_players: int,
        online_players: int,
        max_characters: int,
        public_key: str = "",
        version: str = "",
        protocol: int = 0,
        content_hash: str = "",
    ) -> None:
        ts = now_unix()
        with self.connect() as conn:
            conn.execute(
                """
                INSERT INTO servers (
                    server_id, name, host, port, region,
                    max_players, online_players, max_characters, last_heartbeat, public_key,
                    version, protocol, content_hash
                )
                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                ON CONFLICT(server_id) DO UPDATE SET
                    name = excluded.name,
                    host = excluded.host,
                    port = excluded.port,
                    region = excluded.region,
                    max_players = excluded.max_players,
                    online_players = excluded.online_players,
                    max_characters = excluded.max_characters,
                    last_heartbeat = excluded.last_heartbeat,
                    public_key = excluded.public_key,
                    version = excluded.version,
                    protocol = excluded.protocol,
                    content_hash = excluded.content_hash
                """,
                (
                    server_id,
                    name,
                    host,
                    port,
                    region,
                    max_players,
                    online_players,
                    max_characters,
                    ts,
                    public_key,
                    version,
                    protocol,
                    content_hash,
                ),
            )

    def heartbeat_server(self, server_id: str, online_players: int) -> bool:
        ts = now_unix()
        with self.connect() as conn:
            cur = conn.execute(
                """
                UPDATE servers
                SET online_players = ?, last_heartbeat = ?
                WHERE server_id = ?
                """,
                (max(0, online_players), ts, server_id),
            )
            return cur.rowcount > 0

    def delete_server(self, server_id: str) -> bool:
        with self.connect() as conn:
            cur = conn.execute("DELETE FROM servers WHERE server_id = ?", (server_id,))
            return cur.rowcount > 0

    def list_live_servers(self, timeout_seconds: int) -> list[dict[str, Any]]:
        cutoff = now_unix() - timeout_seconds
        with self.connect() as conn:
            rows = conn.execute(
                """
                SELECT s.server_id, s.name, s.host, s.port, s.region,
                       s.max_players, s.online_players, s.max_characters, s.last_heartbeat,
                       s.public_key, s.version, s.protocol, s.content_hash
                FROM servers s
                JOIN server_keys k ON k.server_id = s.server_id
                WHERE k.revoked = 0 AND s.last_heartbeat >= ?
                ORDER BY s.name ASC
                """,
                (cutoff,),
            ).fetchall()
            return [
                {
                    "id": r["server_id"],
                    "name": r["name"],
                    "host": r["host"],
                    "port": r["port"],
                    "region": r["region"],
                    "players": r["online_players"],
                    "maxPlayers": r["max_players"],
                    "maxCharacters": r["max_characters"],
                    "publicKey": r["public_key"],
                    "version": r["version"],
                    "protocol": r["protocol"],
                    "contentHash": r["content_hash"],
                    "status": "Online",
                }
                for r in rows
            ]
