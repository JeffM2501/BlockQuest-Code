"""Checks the docs' links (Stage 8 drift guard; run by scripts/run_tests.ps1).

Every relative link in code/README.md and code/docs/**/*.md must name a file that exists, and a
`#anchor` must name a heading of that Markdown file (GitHub's rules: lower case, punctuation
dropped, spaces to hyphens, -1/-2 for repeats). Links inside code blocks and inline code are
skipped; http(s) and mailto links aren't checked. A carriage return in the middle of a line (a
backslash-r that a script turned into a control character) is reported too.

  python scripts/check_docs.py            exit code 0 = every link resolves
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)

LINK = re.compile(r"!?\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")
HEADING = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
FENCE = re.compile(r"^\s*(```|~~~)")


def strip_code(lines):
    """The lines with fenced blocks blanked and inline code removed (line numbers kept)."""
    out, fenced = [], False
    for line in lines:
        if FENCE.match(line):
            fenced = not fenced
            out.append("")
            continue
        out.append("" if fenced else re.sub(r"`[^`]*`", "", line))
    return out


def slug(text):
    text = re.sub(r"`([^`]*)`", r"\1", text)                 # inline code keeps its text
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)      # links keep their text
    text = text.strip().lower()
    text = re.sub(r"[^\w\- ]", "", text)
    return text.replace(" ", "-")


_anchor_cache = {}


def anchors(path):
    if path not in _anchor_cache:
        seen, out = {}, set()
        with open(path, encoding="utf-8") as f:
            lines = f.read().splitlines()
        fenced = False
        for line in lines:
            if FENCE.match(line):
                fenced = not fenced
                continue
            m = None if fenced else HEADING.match(line)
            if not m:
                continue
            s = slug(m.group(2))
            n = seen.get(s, 0)
            seen[s] = n + 1
            out.add(s if n == 0 else f"{s}-{n}")
        # Explicit HTML anchors.
        for line in lines:
            for a in re.findall(r"<a\s+(?:name|id)=\"([^\"]+)\"", line):
                out.add(a)
        _anchor_cache[path] = out
    return _anchor_cache[path]


def doc_files():
    files = [os.path.join(CODE, "README.md")]
    for root, _, names in os.walk(os.path.join(CODE, "docs")):
        files += [os.path.join(root, n) for n in sorted(names) if n.endswith(".md")]
    return [f for f in files if os.path.exists(f)]


def main():
    bad = 0
    files = doc_files()
    for path in files:
        # A lone carriage return is a backslash-r a script ate (`scripts\run_...` → "scripts" CR "un_...").
        raw = open(path, "rb").read()
        for m in re.finditer(rb"\r(?!\n)", raw):
            print(f"{os.path.relpath(path, CODE)}:{raw[:m.start()].count(b'\n') + 1}: stray carriage return (a lost backslash?)")
            bad += 1
        with open(path, encoding="utf-8") as f:
            lines = strip_code(f.read().splitlines())
        for no, line in enumerate(lines, 1):
            for target in LINK.findall(line):
                if re.match(r"^[a-z]+:", target):  # http:, https:, mailto:
                    continue
                file_part, _, anchor = target.partition("#")
                dest = os.path.normpath(os.path.join(os.path.dirname(path), file_part)) if file_part else path
                rel = os.path.relpath(path, CODE)
                if not os.path.exists(dest):
                    print(f"{rel}:{no}: missing file: {target}")
                    bad += 1
                elif anchor and dest.endswith(".md") and anchor not in anchors(dest):
                    print(f"{rel}:{no}: missing anchor: {target}")
                    bad += 1
    # Every vendored library and font needs its licence for the packages (docs/PACKAGING.md).
    sys.dont_write_bytecode = True
    import latest  # the notes for players (docs/UPDATES.md)
    try:
        latest.latest()
    except ValueError as e:
        print(f"packaging: {e}")
        bad += 1
    import licences
    for problem in licences.problems():
        print(problem)
        bad += 1
    print(f"check_docs: {len(files)} files, {bad} problem(s)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
