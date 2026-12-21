"""Admin CLI to issue, list, and revoke approved BlockQuest game server keys.

Usage:
    python manage_servers.py add --id srv_main_us --label "Official US-West"
    python manage_servers.py list
    python manage_servers.py revoke --id srv_main_us
"""

from __future__ import annotations

import argparse
import sqlite3
import sys
from datetime import datetime, timezone

from config import load_settings
from db import Database


def cmd_add(db: Database, server_id: str, label: str) -> int:
    try:
        secret = db.add_server_key(server_id, label)
    except sqlite3.IntegrityError:
        print(f"Error: server_id '{server_id}' already exists.", file=sys.stderr)
        return 1

    print(f"Issued key for server '{server_id}' ({label}).")
    print("Copy this secret NOW — it will not be shown again (only its hash is stored):")
    print(f"\n  BQ_SERVER_SECRET={secret}\n")
    return 0


def cmd_list(db: Database) -> int:
    rows = db.list_server_keys()
    if not rows:
        print("No server keys issued yet.")
        return 0

    for row in rows:
        dt = datetime.fromtimestamp(row["created_at"], tz=timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
        status = "REVOKED" if row["revoked"] else "ACTIVE"
        print(f"{row['server_id']:<20} {status:<8} {dt}  {row['label']}")
    return 0


def cmd_revoke(db: Database, server_id: str) -> int:
    ok = db.revoke_server_key(server_id)
    if not ok:
        print(f"Error: active server_id '{server_id}' not found.", file=sys.stderr)
        return 1
    print(f"Revoked server key '{server_id}' and removed it from the live server list.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Manage approved BlockQuest game server keys.")
    sub = parser.add_subparsers(dest="command", required=True)

    p_add = sub.add_parser("add", help="Issue a new secret key for a game server.")
    p_add.add_argument("--id", required=True, help="Unique server id, e.g. srv_main_us")
    p_add.add_argument("--label", required=True, help="Human-readable description")

    sub.add_parser("list", help="List all issued server keys.")

    p_revoke = sub.add_parser("revoke", help="Revoke a game server key.")
    p_revoke.add_argument("--id", required=True, help="Server id to revoke")

    args = parser.parse_args()
    settings = load_settings()
    db = Database(settings.db_path)

    if args.command == "add":
        return cmd_add(db, args.id, args.label)
    if args.command == "list":
        return cmd_list(db)
    if args.command == "revoke":
        return cmd_revoke(db, args.id)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
