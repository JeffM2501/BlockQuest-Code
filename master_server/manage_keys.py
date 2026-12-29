"""Testing keys: who may play before BlockQuest is open to everyone. One key lets in one account.

Usage, on the machine of the Master Server (scripts/testing_keys.ps1 does it from a PC):
    python manage_keys.py new [--count 100] [--label "First testers"]    prints the new keys, once
    python manage_keys.py list [--block 3] [--used | --free | --revoked]
    python manage_keys.py revoke 3-042 [BQ-XXXXX-XXXXX-XXXXX ...]        by number or by the key itself
"""

from __future__ import annotations

import argparse
import sys
from datetime import datetime, timezone

from config import load_settings
from db import Database


def day(ts: int | None) -> str:
    return datetime.fromtimestamp(ts, tz=timezone.utc).strftime("%Y-%m-%d") if ts else ""


def printable(text: str) -> str:
    """Names come from strangers: nothing that a terminal would obey."""
    return "".join(c if c.isprintable() else "?" for c in text)


def cmd_new(db: Database, count: int, label: str) -> int:
    if not 1 <= count <= 1000:
        print("Error: 1 to 1000 keys at a time.", file=sys.stderr)
        return 1
    keys = db.add_testing_keys(count, label.strip()[:64])
    for name, key in keys:
        print(f"{name}\t{key}")
    # Not in the output, so that it can go into a file.
    print(f"{count} keys, {keys[0][0]} to {keys[-1][0]}. They can't be shown again: only their hashes are kept.", file=sys.stderr)
    return 0


def cmd_list(db: Database, block: int | None, only: str | None) -> int:
    counts = {"free": 0, "used": 0, "revoked": 0}
    for row in db.list_testing_keys():
        if block is not None and row["block"] != block:
            continue
        state = "revoked" if row["revoked_at"] else "used" if row["used_at"] else "free"
        counts[state] += 1
        if only and state != only:
            continue
        who = f"{printable(row['display_name'])} ({row['provider']}), since {day(row['used_at'])}" if row["display_name"] else ""
        name = f"{row['block']}-{row['number']:03}"
        print(f"{name:<9} {state:<8} {day(row['created_at'])}  {printable(row['label'])}{'  ' if row['label'] and who else ''}{who}".rstrip())
    print(f"{counts['free']} free, {counts['used']} used, {counts['revoked']} revoked")
    return 0


def cmd_revoke(db: Database, keys: list[str]) -> int:
    failed = 0
    for key in keys:
        result = db.revoke_testing_key(key)
        if result is None:
            print(f"Error: there is no key '{printable(key)}'.", file=sys.stderr)
            failed = 1
        elif result["already"]:
            print(f"{result['name']} was revoked before.")
        elif result["account"]:
            print(f"Revoked {result['name']}: {printable(result['account'])} is signed out and can't come back without a new key.")
            print("  If they are playing right now, they stay until they leave: /kick them in the game.")
        else:
            print(f"Revoked {result['name']}: nobody had used it.")
    return failed


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Manage BlockQuest testing keys.")
    sub = parser.add_subparsers(dest="command", required=True)
    p_new = sub.add_parser("new", help="Make a block of keys.")
    p_new.add_argument("--count", type=int, default=100)
    p_new.add_argument("--label", default="", help="who the block is for")
    p_list = sub.add_parser("list", help="All keys and who uses them.")
    p_list.add_argument("--block", type=int)
    group = p_list.add_mutually_exclusive_group()
    for state in ("free", "used", "revoked"):
        group.add_argument(f"--{state}", dest="only", action="store_const", const=state)
    p_revoke = sub.add_parser("revoke", help="Take keys back.")
    p_revoke.add_argument("keys", nargs="+", metavar="KEY", help="a number such as 3-042, or the key")
    args = parser.parse_args(argv)

    settings = load_settings()
    db = Database(settings.db_path)
    if args.command == "new":
        return cmd_new(db, args.count, args.label)
    if args.command == "list":
        if not settings.require_testing_key:
            print("NOTE: this server lets everyone in (REQUIRE_TESTING_KEY).", file=sys.stderr)
        return cmd_list(db, args.block, args.only)
    return cmd_revoke(db, args.keys)


if __name__ == "__main__":
    raise SystemExit(main())
