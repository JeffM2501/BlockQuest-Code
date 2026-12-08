#!/usr/bin/env python3
"""Derive block texture variants (docs/TEXTURES.md, "Variants").

A block texture "<id>.png" may have variants "<id>~2.png", "<id>~3.png", ... next to it; the game
picks one per block cell so large areas of one block don't repeat a single tile. Variants can be
painted by hand. For natural, noise-like textures this script derives them from the base tile:

  - a symmetry the texture allows: rotations and mirrors for "any"; mirrors and a half turn for
    "flip" (textures with a grain, such as strata or ripples, which must stay horizontal); the
    horizontal mirror only for "sides" (a top edge, such as grass sides); none for "fixed",
  - a wrap-around shift (keeps a seamless tile seamless),
  - a light reshuffle: a few pixels take a neighbour's colour, so variants differ in detail and
    are not just rotated copies.

Deterministic: the same base tile always gives the same variants. Re-run it after a base texture
changes. Standard library only (PNG decode / encode with zlib).

  python code/tools/texvariants/make_variants.py              # the default list below
  python code/tools/texvariants/make_variants.py dirt:any:3   # id:symmetry:count
  python code/tools/texvariants/make_variants.py --clean      # delete derived variants first
"""

import argparse
import hashlib
import random
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
BLOCKS = ROOT / "assets" / "textures" / "blocks"

# id: (symmetry, extra variants). Natural surfaces seen in large areas.
DEFAULTS = {
    "stone_generic": ("flip", 3),
    "dirt": ("any", 3),
    "grass_top": ("any", 3),
    "grass_side": ("sides", 2),
    "sand": ("flip", 3),
    "gravel": ("any", 3),
    "snow": ("any", 2),
    "cobblestone": ("any", 2),
    "mud": ("any", 2),
    "limestone": ("any", 2),
    "granite": ("any", 2),
    "basalt": ("any", 2),
    "farmland": ("sides", 1),
}

MARK = b"bq-variant"  # tEXt keyword on derived files, so --clean never deletes hand-painted ones


# ---- PNG ------------------------------------------------------------------------------------

def read_png(path):
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, idat, w = 8, b"", 0
    while pos + 8 <= len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or ctype not in (2, 6) or interlace:
                raise ValueError("only 8-bit RGB/RGBA non-interlaced PNGs are supported")
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    bpp = 4 if ctype == 6 else 3
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev, p = [], bytearray(stride), 0
    for _ in range(h):
        f, line = raw[p], bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    px = [[tuple(r[x * bpp:x * bpp + bpp]) + ((255,) if bpp == 3 else ()) for x in range(w)] for r in rows]
    return px


def write_png(path, px):
    h, w = len(px), len(px[0])
    raw = b"".join(b"\x00" + bytes(c for p in row for c in p) for row in px)

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                     chunk(b"tEXt", MARK + b"\x00derived by code/tools/texvariants/make_variants.py") +
                     chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def is_derived(path):
    return MARK + b"\x00" in path.read_bytes()


# ---- transforms -----------------------------------------------------------------------------

def rot90(px):
    n = len(px)
    return [[px[n - 1 - x][y] for x in range(n)] for y in range(n)]


def mirror(px):
    return [list(reversed(r)) for r in px]


def symmetries(px, kind):
    if kind == "fixed":
        return [px]
    if kind == "sides":
        return [px, mirror(px)]
    if kind == "flip":
        half = rot90(rot90(px))
        return [px, mirror(px), half, mirror(half)]
    out, cur = [], px
    for _ in range(4):
        out += [cur, mirror(cur)]
        cur = rot90(cur)
    return out


def derive(px, kind, index, rng):
    h, w = len(px), len(px[0])
    options = symmetries(px, kind)
    # Never the identity for the first few, so each variant is visibly different.
    base = options[1 + (index - 2) % (len(options) - 1)] if len(options) > 1 else px
    sx = rng.randrange(w)
    sy = rng.randrange(h) if kind != "sides" else 0  # "sides" keep their top edge in place
    out = [[base[(y + sy) % h][(x + sx) % w] for x in range(w)] for y in range(h)]
    # Light reshuffle: ~1 pixel in 8 copies a neighbour (keeps the palette and the look).
    src = [row[:] for row in out]
    for y in range(h):
        for x in range(w):
            if rng.random() < 0.125:
                dx, dy = rng.choice(((1, 0), (-1, 0), (0, 1), (0, -1)))
                ny = y + dy
                if kind == "sides" and not 0 <= ny < h:
                    ny = y
                out[y][x] = src[ny % h][(x + dx) % w]
    return out


# ---- main -----------------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("specs", nargs="*", help="id:symmetry:count (symmetry any|flip|sides|fixed)")
    ap.add_argument("--clean", action="store_true", help="delete derived variants (tEXt-marked) first")
    args = ap.parse_args()

    specs = dict(DEFAULTS)
    if args.specs:
        specs = {}
        for s in args.specs:
            tid, kind, count = s.split(":")
            specs[tid] = (kind, int(count))

    if args.clean:
        for p in BLOCKS.rglob("*~*.png"):
            if is_derived(p):
                p.unlink()

    for tid, (kind, count) in specs.items():
        src = BLOCKS / (tid + ".png")
        if not src.exists():
            print(f"skip {tid}: no {src.relative_to(ROOT)}", file=sys.stderr)
            continue
        px = read_png(src)
        if len(px) != len(px[0]):
            print(f"skip {tid}: not square", file=sys.stderr)
            continue
        seed = int.from_bytes(hashlib.sha256(src.read_bytes()).digest()[:8], "little")
        rng = random.Random(seed)
        for i in range(2, 2 + count):
            dst = src.with_name(f"{tid}~{i}.png")
            if dst.exists() and not is_derived(dst):
                print(f"keep {dst.name}: hand-painted")
                continue
            write_png(dst, derive(px, kind, i, rng))
        print(f"{tid}: {count} variant(s) ({kind})")


if __name__ == "__main__":
    main()
