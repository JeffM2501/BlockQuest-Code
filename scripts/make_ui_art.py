"""Generate the starting game UI art (Stage 6B, docs/GAME_UI.md) into assets/ui/images/.

Stone and parchment frames, slots, buttons and bars, drawn procedurally (value noise for grain,
bevels, gold trim) with the standard library only. These are placeholders in the final style: an
artist can replace any PNG (keep the 9-slice margins in assets/ui/theme.json in step).

    python scripts/make_ui_art.py
"""
import math
import os
import random
import struct
import zlib

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'ui', 'images')


def write_png(path, w, h, px):
    raw = b''.join(b'\x00' + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(tag, data):
        c = struct.pack('>I', len(data)) + tag + data
        return c + struct.pack('>I', zlib.crc32(tag + data) & 0xFFFFFFFF)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(png)


class Noise:
    def __init__(self, seed, cell):
        self.r = random.Random(seed)
        self.cell = cell
        self.g = {}

    def v(self, ix, iy):
        k = (ix, iy)
        if k not in self.g:
            self.g[k] = self.r.random()
        return self.g[k]

    def at(self, x, y):
        fx, fy = x / self.cell, y / self.cell
        ix, iy = int(math.floor(fx)), int(math.floor(fy))
        tx, ty = fx - ix, fy - iy
        tx, ty = tx * tx * (3 - 2 * tx), ty * ty * (3 - 2 * ty)
        a = self.v(ix, iy) * (1 - tx) + self.v(ix + 1, iy) * tx
        b = self.v(ix, iy + 1) * (1 - tx) + self.v(ix + 1, iy + 1) * tx
        return a * (1 - ty) + b * ty


def clamp(v):
    return max(0, min(255, int(round(v))))


def image(w, h, fn):
    px = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            r, g, b, a = fn(x, y)
            i = (y * w + x) * 4
            px[i:i + 4] = bytes((clamp(r), clamp(g), clamp(b), clamp(a)))
    return px


def framed(w, h, base, border, trim, seed, inner_alpha=255, grain=18, bevel=True, corner=3):
    """A panel: `base` texture inside a dark `border`, a gold `trim` line, bevelled edges."""
    n1, n2 = Noise(seed, 6), Noise(seed + 7, 2)
    def fn(x, y):
        dx, dy = min(x, w - 1 - x), min(y, h - 1 - y)
        d = min(dx, dy)
        # Rounded outer corners.
        if dx < corner and dy < corner and (corner - dx) ** 2 + (corner - dy) ** 2 > corner * corner:
            return 0, 0, 0, 0
        g = (n1.at(x, y) - 0.5) * grain + (n2.at(x, y) - 0.5) * grain * 0.5
        if d < 2:
            c = [v * 0.55 + g * 0.3 for v in border]
            return c[0], c[1], c[2], 255
        if d < 4:
            c = [v + g * 0.4 for v in border]
            return c[0], c[1], c[2], 255
        if trim and d == 4:
            shine = 1.0 + 0.25 * math.sin((x + y) * 0.35)
            return trim[0] * shine, trim[1] * shine, trim[2] * shine, 255
        if d < 7:
            c = [v * 0.9 + g * 0.5 for v in border]
            return c[0], c[1], c[2], 255
        c = [v + g for v in base]
        if bevel:  # a soft inner shadow along the edges
            s = max(0.0, 1.0 - (d - 7) / 8.0) * 0.35
            c = [v * (1 - s) for v in c]
        return c[0], c[1], c[2], inner_alpha
    return image(w, h, fn)


def main():
    os.makedirs(OUT, exist_ok=True)
    stone = (78, 74, 70)
    dark = (40, 34, 30)
    wood = (92, 64, 40)
    parchment = (222, 204, 164)
    gold = (212, 175, 55)

    art = {
        # name: (w, h, pixels)
        'window': (64, 64, framed(64, 64, (48, 44, 40), dark, gold, 1, inner_alpha=252)),
        'parchment': (64, 64, framed(64, 64, parchment, wood, gold, 2, grain=26)),
        'panel': (32, 32, framed(32, 32, (38, 34, 31), dark, None, 3, inner_alpha=215, corner=2)),
        'hud_panel': (32, 32, framed(32, 32, (26, 23, 21), dark, None, 4, inner_alpha=190, corner=2)),
        'button': (32, 32, framed(32, 32, stone, dark, None, 5, corner=2)),
        'button_hover': (32, 32, framed(32, 32, tuple(v + 22 for v in stone), dark, gold, 5, corner=2)),
        'button_down': (32, 32, framed(32, 32, tuple(v - 18 for v in stone), dark, gold, 5, corner=2)),
        'button_disabled': (32, 32, framed(32, 32, (60, 58, 56), (34, 32, 30), None, 5, corner=2, grain=8)),
        'slot': (40, 40, framed(40, 40, (30, 27, 25), (60, 52, 44), None, 6, inner_alpha=230, corner=2)),
        'slot_hover': (40, 40, framed(40, 40, (44, 40, 36), (90, 76, 56), gold, 6, inner_alpha=240, corner=2)),
        'input': (32, 32, framed(32, 32, (20, 18, 16), (70, 62, 52), None, 7, inner_alpha=235, corner=2, grain=6)),
        'tooltip': (32, 32, framed(32, 32, (22, 20, 18), (90, 76, 56), gold, 8, inner_alpha=245, corner=2, grain=6)),
        'bar_back': (32, 16, framed(32, 16, (18, 16, 14), dark, None, 9, corner=2, grain=6, bevel=False)),
    }
    # A white bar fill with a soft vertical highlight (tinted per bar).
    def bar_fill(x, y):
        t = y / 11.0
        v = 210 + 45 * math.cos((t - 0.3) * 2.2)
        return v, v, v, 255
    art['bar_fill'] = (8, 12, image(8, 12, bar_fill))
    # Checkbox, empty and ticked.
    art['checkbox'] = (16, 16, framed(16, 16, (20, 18, 16), (90, 76, 56), None, 10, corner=1, grain=4, bevel=False))
    on = bytearray(art['checkbox'][2])
    for y in range(16):
        for x in range(16):
            if 5 <= x <= 10 and 5 <= y <= 10:
                on[(y * 16 + x) * 4:(y * 16 + x) * 4 + 4] = bytes((*gold, 255))
    art['checkbox_on'] = (16, 16, on)
    for name, (w, h, px) in art.items():
        write_png(os.path.join(OUT, name + '.png'), w, h, px)
    print(f'{len(art)} images in {OUT}')


if __name__ == '__main__':
    main()
