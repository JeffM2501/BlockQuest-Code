#!/usr/bin/env python3
"""Writes LICENSES.txt for a package: the licence of every part made by others (docs/PACKAGING.md).

    python scripts/licences.py client|server OUT.txt [--system windows|linux]
    python scripts/licences.py --check

Every folder of external/ and every font must be named here, so a new library can't be shipped
without its licence: --check (also run by check_docs.py) fails until it is.
"""
import pathlib
import re
import sys

CODE = pathlib.Path(__file__).resolve().parent.parent
EXT = CODE / "external"
FONTS = CODE.parent / "assets" / "fonts"

MIT = """Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE."""


def read(path):
    return path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").strip()


def whole(rel):
    return lambda: read(EXT / rel)


def lua():
    text = read(EXT / "lua/src/lua.h")
    m = re.search(r"/\*{20,}\n(\* Copyright \(C\).*?)\n\*{20,}/", text, re.S)
    if not m:
        raise ValueError("lua.h: no copyright notice found")
    return "\n".join(line[2:] if line.startswith("* ") else line.lstrip("*") for line in m.group(1).split("\n"))


def stb():
    text = read(EXT / "stb/stb_truetype.h")
    m = re.search(r"ALTERNATIVE A - (MIT License.*?)\n-{20,}", text, re.S)
    if not m:
        raise ValueError("stb_truetype.h: no licence found")
    return m.group(1)


def json():
    text = read(EXT / "nlohmann/include/nlohmann/json.hpp")
    owners = sorted({c.strip() for c in re.findall(r"SPDX-FileCopyrightText: (.+)", text)})
    if not owners:
        raise ValueError("json.hpp: no copyright lines found")
    return "MIT License\n\n" + "\n".join("Copyright (c) " + o for o in owners) + "\n\n" + MIT


def font(name):
    return lambda: read(FONTS / name)


def rpg_awesome():
    # The font itself names MIT and this address as its licence and source; the project's page names
    # the OFL for the font. The OFL's text is the same in every copy.
    ofl = read(FONTS / "Cinzel-OFL.txt")
    return ("RPG Awesome, https://github.com/nagoshiashumari/Rpg-Awesome/\n"
            "The font is under the SIL Open Font License 1.1, its style sheet under the MIT License.\n\n"
            + ofl[ofl.index("SIL OPEN FONT LICENSE"):])


SQLITE = lambda: "SQLite is in the public domain: https://sqlite.org/copyright.html"

# folder of external/ -> (name, who ships it, text)
LIBRARIES = {
    "SDL3": ("SDL 3", "client", whole("SDL3/LICENSE.txt")),
    "imgui": ("Dear ImGui", "client", whole("imgui/LICENSE.txt")),
    "enet": ("ENet", "both", whole("enet/LICENSE")),
    "entt": ("EnTT", "both", whole("entt/LICENSE")),
    "glm": ("OpenGL Mathematics (GLM)", "both", whole("glm/copying.txt")),
    "lua": ("Lua", "both", lua),
    "monocypher": ("Monocypher", "both", whole("monocypher/LICENCE.md")),
    "nlohmann": ("JSON for Modern C++", "both", json),
    "sol2": ("sol2", "both", whole("sol2/LICENSE.txt")),
    "sqlite": ("SQLite", "both", SQLITE),
    "stb": ("stb_image, stb_truetype, stb_vorbis", "both", stb),
    # Not in any package:
    "doctest": ("doctest", "nobody", None),       # Tests only
    "imguizmo": ("ImGuizmo", "nobody", None),     # Editor only
    "raylib": ("raylib", "nobody", None),         # not built
}
# The fonts are in game.bqpak, which both packages hold.
FONT_FILES = {
    "AlegreyaSans-Regular.ttf": ("Alegreya Sans (font)", font("AlegreyaSans-OFL.txt")),
    "AlegreyaSans-Bold.ttf": ("Alegreya Sans (font)", font("AlegreyaSans-OFL.txt")),
    "Cinzel.ttf": ("Cinzel (font)", font("Cinzel-OFL.txt")),
    "rpgawesome.ttf": ("RPG Awesome (icon font)", rpg_awesome),
}
MSVC = ("Microsoft Visual C++ runtime (msvcp140.dll, vcruntime140*.dll)",
        "Copyright (c) Microsoft Corporation. All rights reserved.\n"
        "Distributed unchanged, as the Visual Studio licence terms for \"Distributable Code\" allow.")


def sections(who, system):
    out = [(name, text()) for name, ships, text in LIBRARIES.values() if ships in ("both", who)]
    seen = set()
    for name, text in FONT_FILES.values():
        if name not in seen:
            out.append((name, text()))
        seen.add(name)
    if system == "windows":
        out.append(MSVC)
    return out


def problems():
    """What stops a package: a library or font without a licence here, or a licence that can't be read."""
    out = []
    for d in sorted(p.name for p in EXT.iterdir() if p.is_dir()):
        if d not in LIBRARIES:
            out.append(f"external/{d}: not in scripts/licences.py")
    if FONTS.is_dir():
        for f in sorted(p.name for p in FONTS.iterdir() if p.suffix.lower() in (".ttf", ".otf", ".woff", ".woff2")):
            if f not in FONT_FILES:
                out.append(f"assets/fonts/{f}: not in scripts/licences.py")
        for who in ("client", "server"):
            try:
                out += [f"{name}: its licence text is empty" for name, text in sections(who, "windows") if len(text) < 40]
            except (OSError, ValueError) as e:
                out.append(f"licences for the {who}: {e}")
    return out


def main():
    args = sys.argv[1:]
    bad = problems()
    for b in bad:
        print(b)
    if bad:
        return 1
    if args == ["--check"]:
        print("licences: every library and font has one")
        return 0
    if len(args) not in (2, 4) or args[0] not in ("client", "server"):
        print(__doc__)
        return 2
    system = args[3] if len(args) == 4 else "windows"
    line = "=" * 78
    parts = ["BlockQuest contains these parts made by others. Each has its own licence."]
    parts += [f"{line}\n{name}\n{line}\n\n{text}" for name, text in sections(args[0], system)]
    text = "\n\n".join(parts) + "\n"
    newline = "\r\n" if system == "windows" else "\n"
    pathlib.Path(args[1]).write_text(text, encoding="utf-8", newline=newline)
    return 0


if __name__ == "__main__":
    sys.exit(main())
