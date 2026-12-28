#!/usr/bin/env python3
"""Writes latest.json: what the Master Server tells older games about this version (docs/UPDATES.md).

    python scripts/latest.py OUT.json    writes it, unless packaging/release.json has no "page" yet
    python scripts/latest.py --check     only looks for mistakes (also part of check_docs.py)

The version is Version.h's, the page is packaging/release.json's ({version} is filled in), the notes
are packaging/notes/VERSION.txt: every version needs that file.
"""
import json
import pathlib
import re
import sys

CODE = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(CODE / "master_server"))
sys.dont_write_bytecode = True
from release_info import check_release  # noqa: E402


def latest() -> tuple[dict[str, str], bool]:
    """The file's content, and whether it has a page to send players to."""
    header = (CODE / "src/shared/bq/core/Version.h").read_text(encoding="utf-8")
    version = ".".join(re.search(rf"#define BQ_VERSION_{part} (\d+)", header)[1] for part in ("MAJOR", "MINOR", "PATCH"))
    file = CODE / "packaging/notes" / f"{version}.txt"
    if not file.is_file():
        raise ValueError(f"packaging/notes/{version}.txt is missing: say what is new for players, in a few lines")
    page = json.loads((CODE / "packaging/release.json").read_text(encoding="utf-8-sig")).get("page", "")
    data = {
        "version": version,
        "page": page.replace("{version}", version) or "https://example.com",
        "notes": file.read_text(encoding="utf-8-sig"),
    }
    version, address, notes = check_release(data)
    return {"version": version, "page": address, "notes": notes}, bool(page)


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        data, has_page = latest()
    except ValueError as e:
        print(f"latest.json: {e}", file=sys.stderr)
        return 1
    if sys.argv[1] == "--check":
        return 0
    if not has_page:
        print('No latest.json: packaging/release.json has no "page" to download from yet, so older games can\'t be told of this version.')
        return 0
    # Letters outside ASCII are escaped, so the file survives any way of copying it.
    pathlib.Path(sys.argv[1]).write_text(json.dumps(data, indent=2) + "\n", encoding="ascii")
    return 0


if __name__ == "__main__":
    sys.exit(main())
