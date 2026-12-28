"""Admin CLI for the newest version of the game, which GET /client/latest answers.

Usage:
    python manage_release.py publish latest.json     (scripts/package.ps1 writes the file; - reads standard input)
    python manage_release.py show
    python manage_release.py withdraw                (games are told of no new version)

An older version can be published again, to take one back. Players who have the newer one keep it.
"""

from __future__ import annotations

import argparse
import json
import sys

from config import load_settings
from db import Database
from release_info import check_release


def cmd_publish(db: Database, file: str) -> int:
    try:
        raw = sys.stdin.buffer.read() if file == "-" else open(file, "rb").read()
        version, page, notes = check_release(json.loads(raw.decode("utf-8-sig")))
    except (OSError, ValueError) as e:
        print(f"Nothing published: {e}", file=sys.stderr)
        return 1
    before = db.latest_release()
    db.publish_release(version, page, notes)
    print(f"Published {version} (before: {before['version'] if before else 'none'}). Older games now offer {page}")
    return 0


def cmd_show(db: Database) -> int:
    release = db.latest_release()
    print(json.dumps(release, indent=2) if release else "No version has been published.")
    return 0


def cmd_withdraw(db: Database) -> int:
    print("Withdrawn: games are told of no new version." if db.withdraw_release() else "No version was published.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="The newest version of the game, as players' games are told.")
    sub = parser.add_subparsers(dest="command", required=True)
    p_publish = sub.add_parser("publish", help="Tell games about a new version.")
    p_publish.add_argument("file", help="the latest.json of the release, or - for standard input")
    sub.add_parser("show", help="Show what games are told.")
    sub.add_parser("withdraw", help="Tell games of no version.")
    args = parser.parse_args(argv)
    db = Database(load_settings().db_path)
    if args.command == "publish":
        return cmd_publish(db, args.file)
    return cmd_show(db) if args.command == "show" else cmd_withdraw(db)


if __name__ == "__main__":
    raise SystemExit(main())
