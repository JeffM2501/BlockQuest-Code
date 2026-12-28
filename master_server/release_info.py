"""What a latest.json must look like: a new version of the game, as GET /client/latest answers it.

Needs nothing installed: scripts/latest.py makes the file with it, manage_release.py reads it.
"""

from __future__ import annotations

import re

MAX_NOTES = 600  # what the game's window has room for


def check_release(data: object) -> tuple[str, str, str]:
    """The version, page and notes of a latest.json, or a ValueError saying what is wrong."""
    if not isinstance(data, dict):
        raise ValueError("not an object with version, page and notes")
    version, page, notes = data.get("version", ""), data.get("page", ""), data.get("notes", "")
    if not all(isinstance(v, str) for v in (version, page, notes)):
        raise ValueError("version, page and notes must be texts")
    if not re.fullmatch(r"[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}", version):
        raise ValueError(f"version must be three numbers, like 0.17.0, not {version!r}")
    # The game opens it in the player's browser, and takes nothing else.
    if not re.fullmatch(r"https://[^\s\"\\/]+(/[^\s\"\\]*)?", page):
        raise ValueError(f"page must be a web address starting with https://, not {page!r}")
    notes = notes.replace("\r\n", "\n").strip()
    if len(notes) > MAX_NOTES:
        raise ValueError(f"the notes have {len(notes)} characters, the game shows {MAX_NOTES}")
    return version, page, notes
