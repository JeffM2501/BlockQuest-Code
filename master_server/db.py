"""SQLite persistence layer for the BlockQuest Master Server."""

from __future__ import annotations

import hashlib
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

CREATE TABLE IF NOT EXISTS oauth_states (
    oauth_state   TEXT PRIMARY KEY,
    provider      TEXT NOT NULL,
    client_port   INTEGER NOT NULL,
    client_state  TEXT NOT NULL,
    created_at    INTEGER NOT NULL,
    expires_at    INTEGER NOT NULL
);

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
    last_heartbeat INTEGER NOT NULL
);
"""


def hash_secret(raw: str) -> str:
    """Hash a session token or server secret with SHA-256 before storing."""
    return hashlib.sha256(raw.encode("utf-8")).hexdigest()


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

    # ---- Players & OAuth Identities ----

    def find_or_create_player(
        self,
        provider: str,
        provider_user_id: str,
        display_name: str,
        email: str | None = None,
    ) -> dict[str, Any]:
        ts = now_unix()
        clean_name = (display_name or "Player").strip()[:32] or "Player"
        with self.connect() as conn:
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

    def check_session(self, raw_token: str) -> dict[str, Any]:
        """Like validate_session, but says why a token is refused (Stage 16): reason is
        "expired", "banned" or "invalid"."""
        if not raw_token:
            return {"valid": False, "reason": "invalid"}
        ts = now_unix()
        with self.connect() as conn:
            row = conn.execute(
                """
                SELECT s.player_id, s.expires_at, p.display_name, p.banned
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

    # ---- Pending OAuth States ----

    def create_oauth_state(
        self,
        provider: str,
        client_port: int,
        client_state: str,
        ttl_seconds: int = 300,
    ) -> str:
        ts = now_unix()
        oauth_state = secrets.token_urlsafe(24)
        with self.connect() as conn:
            conn.execute("DELETE FROM oauth_states WHERE expires_at <= ?", (ts,))
            conn.execute(
                """
                INSERT INTO oauth_states (oauth_state, provider, client_port, client_state, created_at, expires_at)
                VALUES (?, ?, ?, ?, ?, ?)
                """,
                (oauth_state, provider, client_port, client_state, ts, ts + ttl_seconds),
            )
        return oauth_state

    def consume_oauth_state(self, oauth_state: str, provider: str) -> dict[str, Any] | None:
        ts = now_unix()
        with self.connect() as conn:
            row = conn.execute(
                """
                SELECT oauth_state, provider, client_port, client_state, expires_at
                FROM oauth_states
                WHERE oauth_state = ? AND provider = ?
                """,
                (oauth_state, provider),
            ).fetchone()
            if not row:
                return None
            conn.execute("DELETE FROM oauth_states WHERE oauth_state = ?", (oauth_state,))
            if row["expires_at"] <= ts:
                return None
            return {
                "client_port": row["client_port"],
                "client_state": row["client_state"],
            }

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
    ) -> None:
        ts = now_unix()
        with self.connect() as conn:
            conn.execute(
                """
                INSERT INTO servers (
                    server_id, name, host, port, region,
                    max_players, online_players, max_characters, last_heartbeat
                )
                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
                ON CONFLICT(server_id) DO UPDATE SET
                    name = excluded.name,
                    host = excluded.host,
                    port = excluded.port,
                    region = excluded.region,
                    max_players = excluded.max_players,
                    online_players = excluded.online_players,
                    max_characters = excluded.max_characters,
                    last_heartbeat = excluded.last_heartbeat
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
                       s.max_players, s.online_players, s.max_characters, s.last_heartbeat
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
                    "status": "Online",
                }
                for r in rows
            ]
