"""Generate painterly voxel-fantasy textures matching BlockQuest's concept art style.

Writes:
  * 16x16 seamless RGBA PNG block textures -> assets/textures/blocks/
  * 32x32 RGBA PNG player face/body textures -> assets/textures/models/player/
  * 32x32 RGBA PNG modular gear/item textures -> assets/textures/models/gear/
  * Optional 8x nearest-neighbor contact sheets when --preview-dir DIR is passed.

Pure Python standard library (zero external dependencies), deterministic output.
Run from workspace root or code/:
  python code/scripts/make_concept_textures.py [--preview-dir PATH]
"""

import argparse
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(CODE)
BLOCKS_DIR = os.path.join(WORKSPACE, "assets", "textures", "blocks")
MODELS_DIR = os.path.join(WORKSPACE, "assets", "textures", "models")


# ---- PNG writer & pixel canvas ------------------------------------------------------------------

def write_png(path, w, h, rgba):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    raw = bytearray()
    stride = w * 4
    for y in range(h):
        raw.append(0)
        raw.extend(rgba[y * stride:(y + 1) * stride])

    def chunk(tag, data):
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b""))


def hex_rgb(s):
    s = s.lstrip("#")
    if len(s) == 6:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), 255)
    return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), int(s[6:8], 16))


def clamp(v, lo=0, hi=255):
    return lo if v < lo else (hi if v > hi else v)


def lerp(a, b, t):
    return a + (b - a) * t


def mix(c1, c2, t):
    return (
        int(clamp(round(lerp(c1[0], c2[0], t)))),
        int(clamp(round(lerp(c1[1], c2[1], t)))),
        int(clamp(round(lerp(c1[2], c2[2], t)))),
        int(clamp(round(lerp(c1[3], c2[3], t)))),
    )


def shift(c, dr=0, dg=0, db=0):
    return (clamp(c[0] + dr), clamp(c[1] + dg), clamp(c[2] + db), c[3])


def shade(c, factor):
    """Hue-shifted painterly shading: shadows shift slightly cooler, highlights slightly warmer."""
    r, g, b, a = c
    if factor < 1.0:
        d = 1.0 - factor
        return (
            int(clamp(round(r * (1.0 - d * 1.08)))),
            int(clamp(round(g * (1.0 - d * 0.98)))),
            int(clamp(round(b * (1.0 - d * 0.85)))),
            a,
        )
    d = factor - 1.0
    return (
        int(clamp(round(r + (255 - r) * d * 0.95))),
        int(clamp(round(g + (255 - g) * d * 0.90))),
        int(clamp(round(b + (255 - b) * d * 0.72))),
        a,
    )


def h2(x, y, seed=0):
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0


def h2_wrap(x, y, w, h, seed=0):
    return h2(x % w, y % h, seed)


def smooth_noise_wrap(x, y, w, h, period, seed=0):
    fx = (x % w) / period
    fy = (y % h) / period
    px = max(1, int(round(w / period)))
    py = max(1, int(round(h / period)))
    ix, iy = int(math.floor(fx)), int(math.floor(fy))
    tx, ty = fx - ix, fy - iy
    tx = tx * tx * (3 - 2 * tx)
    ty = ty * ty * (3 - 2 * ty)
    c00 = h2(ix % px, iy % py, seed)
    c10 = h2((ix + 1) % px, iy % py, seed)
    c01 = h2(ix % px, (iy + 1) % py, seed)
    c11 = h2((ix + 1) % px, (iy + 1) % py, seed)
    return lerp(lerp(c00, c10, tx), lerp(c01, c11, tx), ty)


class Canvas:
    def __init__(self, w, h, fill=(0, 0, 0, 0)):
        self.w = w
        self.h = h
        self.px = [fill] * (w * h)

    def get(self, x, y, wrap=False):
        if wrap:
            return self.px[(y % self.h) * self.w + (x % self.w)]
        if 0 <= x < self.w and 0 <= y < self.h:
            return self.px[y * self.w + x]
        return (0, 0, 0, 0)

    def set(self, x, y, col, wrap=False):
        if wrap:
            self.px[(y % self.h) * self.w + (x % self.w)] = col
        elif 0 <= x < self.w and 0 <= y < self.h:
            self.px[y * self.w + x] = col

    def blend(self, x, y, col, t, wrap=False):
        cur = self.get(x, y, wrap)
        self.set(x, y, mix(cur, col, t), wrap)

    def rect(self, x0, y0, x1, y1, col, wrap=False):
        for y in range(y0, y1):
            for x in range(x0, x1):
                self.set(x, y, col, wrap)

    def hline(self, x0, x1, y, col, wrap=False):
        for x in range(x0, x1):
            self.set(x, y, col, wrap)

    def vline(self, x, y0, y1, col, wrap=False):
        for y in range(y0, y1):
            self.set(x, y, col, wrap)

    def to_bytes(self):
        out = bytearray(self.w * self.h * 4)
        for i, (r, g, b, a) in enumerate(self.px):
            o = i * 4
            out[o] = r
            out[o + 1] = g
            out[o + 2] = b
            out[o + 3] = a
        return bytes(out)

    def save(self, path):
        write_png(path, self.w, self.h, self.to_bytes())


# =================================================================================================
# PART 1: 16x16 PAINTERLY BLOCK TEXTURES
# =================================================================================================

def make_stone_base(palette, seed=10, crack_density=0.22, variant=0):
    """Layered fantasy rock with crisp beveled horizontal rock strata & cool-warm tonal contrast."""
    hi, mid, lo, deep = [hex_rgb(c) for c in palette]
    vseed = seed + variant * 37
    c = Canvas(16, 16, mid)
    # Stratified rock bands with crisp painterly facets and warm-cool contrast
    y_stretch = 1.5 if variant % 2 == 0 else (1.25 if variant == 1 else 1.75)
    for y in range(16):
        for x in range(16):
            n1 = smooth_noise_wrap(x, y * y_stretch, 16, 16, 4.0, vseed)
            n2 = smooth_noise_wrap(x, y, 16, 16, 2.0, vseed + 7)
            v = n1 * 0.6 + n2 * 0.4
            if v > 0.62:
                col = mix(mid, hi, min(1.0, (v - 0.62) / 0.28))
            elif v < 0.40:
                col = mix(lo, mid, max(0.0, (v - 0.10) / 0.30))
            else:
                col = mid
            if h2_wrap(x, y, 16, 16, vseed + 99) > 0.84:
                col = mix(col, hi, 0.45)
            elif h2_wrap(x, y, 16, 16, vseed + 101) < 0.14:
                col = mix(col, lo, 0.55)
            c.set(x, y, col)
    # Six hand-authored seamless rock shelf & fracture compositions so cliff/cave walls never repeat
    crack_sets = [
        # 0: classic balanced horizontal shelves
        [
            [(1, 3), (2, 3), (3, 3), (4, 4), (5, 4), (6, 4)],
            [(10, 2), (11, 2), (12, 3), (13, 3), (14, 3)],
            [(6, 9), (7, 9), (8, 9), (9, 10), (10, 10), (11, 10)],
            [(14, 11), (15, 11), (0, 12), (1, 12), (2, 12)],
            [(2, 14), (3, 14), (4, 15), (5, 15)],
            [(11, 6), (12, 6), (13, 7), (14, 7)],
        ],
        # 1: chunky offset boulders + gentle diagonal fissure
        [
            [(2, 2), (3, 2), (4, 2), (5, 3), (6, 3)],
            [(9, 4), (10, 5), (11, 5), (12, 6), (13, 6)],
            [(0, 8), (1, 8), (2, 9), (3, 9), (4, 9)],
            [(7, 11), (8, 11), (9, 11), (10, 12), (11, 12), (12, 12)],
            [(13, 14), (14, 14), (15, 15), (0, 15)],
        ],
        # 2: stepped vertical-to-horizontal rock seam + broad facet
        [
            [(3, 2), (4, 2), (5, 2), (5, 3), (6, 4), (7, 4), (8, 4)],
            [(12, 3), (13, 3), (14, 4), (15, 4)],
            [(1, 10), (2, 10), (3, 10), (4, 11), (5, 11)],
            [(10, 12), (11, 12), (12, 13), (13, 13), (14, 13)],
            [(7, 7), (8, 7), (9, 8)],
        ],
        # 3: finer layered sedimentary shelves
        [
            [(0, 3), (1, 3), (2, 3), (3, 3)],
            [(8, 2), (9, 2), (10, 3), (11, 3), (12, 3)],
            [(4, 7), (5, 7), (6, 7), (7, 8), (8, 8)],
            [(12, 8), (13, 8), (14, 9), (15, 9)],
            [(2, 13), (3, 13), (4, 13), (5, 14), (6, 14)],
            [(10, 14), (11, 14), (12, 14)],
        ],
        # 4: weathered fracture + embedded pebble nodule
        [
            [(1, 4), (2, 4), (3, 5), (4, 5), (5, 5)],
            [(10, 3), (11, 4), (12, 4), (13, 4)],
            [(5, 10), (6, 10), (7, 11), (8, 11), (9, 11), (10, 12)],
            [(14, 12), (15, 12), (0, 13), (1, 13)],
        ],
        # 5: calmer broad rock face with two crisp ledges (breaks up visual cadence on huge walls)
        [
            [(3, 4), (4, 4), (5, 5), (6, 5), (7, 5), (8, 5)],
            [(11, 10), (12, 10), (13, 11), (14, 11), (15, 11)],
            [(1, 13), (2, 13), (3, 14)],
        ],
    ]
    cracks = crack_sets[variant % len(crack_sets)]
    ox, oy = (seed * 3) % 16, (seed * 5) % 16
    for idx, seg in enumerate(cracks):
        if idx >= 4 and crack_density < 0.18:
            continue
        for (px, py) in seg:
            x, y = (px + ox) % 16, (py + oy) % 16
            c.set(x, y, mix(c.get(x, y, True), deep, 0.80), True)
            c.blend(x, y - 1, hi, 0.60, True)
            c.blend(x, y + 1, lo, 0.38, True)
    # Subtle painterly rock nodule / warm-cool mineral facet on select variants
    if variant == 4:
        nx, ny = (ox + 11) % 16, (oy + 8) % 16
        c.blend(nx, ny, hi, 0.55, True)
        c.blend(nx + 1, ny, hi, 0.35, True)
        c.blend(nx, ny + 1, lo, 0.50, True)
        c.blend(nx + 1, ny + 1, deep, 0.55, True)
    elif variant == 2:
        nx, ny = (ox + 2) % 16, (oy + 6) % 16
        c.blend(nx, ny, hi, 0.45, True)
        c.blend(nx + 1, ny + 1, deep, 0.48, True)
    return c


def make_bricks(palette, rows=4, cols=2, seed=20, mossy=False, cracked=False, variant=0, moss_tint=0.0):
    """Beveled medieval masonry bricks with aligned mortar courses, top-left sunlit rims & variant weathering."""
    hi, mid, lo, mortar = [hex_rgb(c) for c in palette]
    vseed = seed + variant * 53
    c = Canvas(16, 16, mortar)
    rh = 16 // rows
    cw = 16 // cols
    # Optional split-brick (half-brick insert) on variants 2 and 4 for 2-column walls: breaks up strict grid
    # rhythm while keeping outer tile edges and all horizontal mortar courses 100% aligned!
    split_target = None
    if variant == 2 and rows == 4 and cols == 2:
        split_target = ((seed + 1) % rows, seed % cols)
    elif variant == 4 and rows == 4 and cols == 2:
        split_target = ((seed + 3) % rows, (seed + 1) % cols)
    # Keep average luminance balanced across variants by zero-centering brick tint offsets
    raw_tints = []
    for r in range(rows):
        for b in range(cols):
            raw_tints.append((h2(b, r, vseed) - 0.5) * 0.28)
    mean_tint = sum(raw_tints) / max(1, len(raw_tints))
    for r in range(rows):
        y0 = r * rh
        shift_x = (cw // 2) if (r % 2 == 1) else 0
        for b in range(cols):
            x0 = (b * cw + shift_x) % 16
            tint = raw_tints[r * cols + b] - mean_tint
            base = shade(mid, 1.0 + tint)
            # Subtle warm-vs-cool stone hue drift per brick (keeps neutral masonry looking genuinely hand-dressed)
            warmth = (h2(b + 11, r + 7, vseed + 19) - 0.5) * 8.0
            base = shift(base, int(round(warmth)), int(round(warmth * 0.35)), int(round(-warmth * 0.85)))
            b_hi = mix(base, hi, 0.65)
            b_lo = mix(base, lo, 0.65)
            do_split = (split_target == (r, b))
            split_dx = cw // 2 - 1
            for dy in range(rh):
                for dx in range(cw):
                    x = (x0 + dx) % 16
                    y = (y0 + dy) % 16
                    if dy == rh - 1 or dx == cw - 1 or (do_split and dx == split_dx):
                        # Mortar groove with slight texture
                        m_col = shade(mortar, 0.92 + 0.16 * h2_wrap(x, y, 16, 16, vseed + 11))
                        c.set(x, y, m_col)
                    elif dy == 0:
                        # Top lit bevel edge
                        is_left = (dx == 0) or (do_split and dx == split_dx + 1)
                        is_right_near = (dx >= cw - 2) or (do_split and dx == split_dx - 1)
                        col = b_hi if not is_right_near else mix(base, b_hi, 0.4)
                        if is_left:
                            col = mix(b_hi, hi, 0.35)
                        c.set(x, y, col)
                    elif dx == 0 or (do_split and dx == split_dx + 1):
                        # Left lit edge
                        c.set(x, y, mix(base, b_hi, 0.55))
                    elif dy == rh - 2 or dx == cw - 2 or (do_split and dx == split_dx - 1):
                        # Lower/right beveled shadow edge
                        c.set(x, y, b_lo)
                    else:
                        # Brick interior subtle painterly brush texture
                        n = h2_wrap(x, y, 16, 16, vseed + 33)
                        col = mix(base, b_hi, 0.25) if n > 0.72 else (mix(base, b_lo, 0.30) if n < 0.25 else base)
                        c.set(x, y, col)
            # Hand-crafted hairline cracks (base cracked mode, or subtle masonry wear on variants 1, 3, 4)
            has_crack = (cracked and h2(b, r, vseed + 77) < 0.45)
            if not has_crack and variant in (1, 4) and rows == 4 and cols == 2:
                has_crack = (r == (variant + seed) % rows and b == (variant // 2) % cols)
            if has_crack and not do_split and cw >= 6:
                cx = (x0 + 2 + int(h2(b, r, vseed + 79) * (cw - 4))) % 16
                c.blend(cx, (y0 + 1) % 16, mortar, 0.82)
                c.blend((cx + 1) % 16, (y0 + 2) % 16, mortar, 0.78)
                if variant == 4 or cracked:
                    c.blend((cx + 1) % 16, (y0 + 1) % 16, b_hi, 0.35)
            # Subtle chipped brick corner on variants 1, 3, 4
            if variant in (1, 3, 4) and rows == 4 and cw >= 6 and r == ((variant * 2 + seed) % rows) and b == ((r + variant) % cols):
                # Chip the bottom-right or top-left corner of one brick cleanly
                if variant == 3:
                    c.blend((x0 + cw - 2) % 16, (y0 + rh - 2) % 16, mortar, 0.75)
                else:
                    c.blend(x0, y0, mix(lo, mortar, 0.55), 0.75)
                    c.blend((x0 + 1) % 16, y0, hi, 0.35)
    # Subtle tucked mortar moss/lichen wisps on mossy blocks or weathered masonry variants
    if mossy:
        m_hi, m_mid, m_lo = hex_rgb("#7EB442"), hex_rgb("#518530"), hex_rgb("#345C20")
        for y in range(16):
            for x in range(16):
                mv = smooth_noise_wrap(x, y, 16, 16, 4.0, vseed + 88)
                is_mortar = (y % rh == rh - 1)
                if mv > (0.52 if is_mortar else 0.70):
                    c.set(x, y, m_hi if mv > 0.78 else (m_mid if mv > 0.62 else m_lo))
    elif moss_tint > 0.0:
        m_hi, m_lo = hex_rgb("#6A9642"), hex_rgb("#3E622B")
        for y in range(16):
            if y % rh not in (rh - 1, rh - 2, 0):
                continue
            for x in range(16):
                mv = smooth_noise_wrap(x, y, 16, 16, 4.0, vseed + 141)
                thresh = 0.72 - 0.10 * moss_tint
                if y % rh == rh - 1 and mv > thresh:
                    c.blend(x, y, m_lo, 0.65 * moss_tint)
                elif mv > thresh + 0.08:
                    c.blend(x, y, m_hi, 0.45 * moss_tint)
    return c


def make_cobble(palette, seed=30, mossy=False, variant=0):
    """Chunky rounded hand-laid fantasy cobblestones (seamless via Voronoi on torus)."""
    hi, mid, lo, mortar = [hex_rgb(c) for c in palette]
    vseed = seed + variant * 43
    # Five distinct organic cobblestone layouts on the 16x16 torus (varied stone heights to avoid row banding)
    point_sets = [
        [
            (2.5, 2.2), (8.2, 1.8), (13.6, 2.6),
            (5.0, 6.4), (11.1, 6.8), (15.4, 7.2),
            (2.1, 10.8), (7.8, 11.2), (13.2, 11.6),
            (4.8, 14.8), (10.5, 14.9),
        ],
        [
            (1.8, 1.5), (7.1, 3.2), (12.7, 1.6),
            (4.1, 7.5), (9.6, 5.7), (14.8, 6.9),
            (1.6, 12.1), (6.8, 10.2), (12.1, 11.9),
            (4.5, 15.2), (9.9, 14.2), (15.1, 14.9),
        ],
        [
            (3.4, 2.6), (9.0, 1.5), (14.2, 3.1),
            (1.6, 6.8), (6.5, 5.8), (11.9, 7.3),
            (4.3, 10.4), (9.7, 12.0), (14.7, 10.8),
            (1.8, 14.7), (7.2, 15.1), (12.6, 14.4),
        ],
        [
            (2.2, 3.1), (7.8, 1.4), (13.1, 2.5),
            (4.8, 6.9), (10.5, 6.0), (15.2, 7.6),
            (2.7, 11.9), (8.2, 10.3), (13.6, 11.2),
            (5.4, 15.0), (11.1, 14.6),
        ],
        [
            (4.0, 1.8), (9.9, 3.0), (15.0, 2.0),
            (1.8, 6.2), (7.4, 7.2), (12.9, 6.1),
            (3.6, 11.6), (9.0, 10.4), (14.3, 12.1),
            (1.3, 14.6), (6.6, 15.2), (11.9, 14.3),
        ],
    ]
    pts = point_sets[variant % len(point_sets)]
    # Zero-centered per-stone tint so all variants keep identical average brightness
    raw_tints = [(h2(i, vseed, 3) - 0.5) * 0.26 for i in range(len(pts))]
    mean_tint = sum(raw_tints) / len(raw_tints)
    c = Canvas(16, 16, mortar)
    edge_map = [0.0] * 256
    for y in range(16):
        for x in range(16):
            d1, d2, best = 999.0, 999.0, 0
            best_dx, best_dy = 0.0, 0.0
            for idx, (px, py) in enumerate(pts):
                dx = ((x + 0.5 - px + 8.0) % 16.0) - 8.0
                dy = ((y + 0.5 - py + 8.0) % 16.0) - 8.0
                d = math.hypot(dx * 0.92, dy * 1.08)
                if d < d1:
                    d2 = d1
                    d1 = d
                    best = idx
                    best_dx, best_dy = dx, dy
                elif d < d2:
                    d2 = d
            edge = d2 - d1
            edge_map[y * 16 + x] = edge
            if edge < 0.72:
                col = shade(mortar, 0.92 + 0.16 * h2_wrap(x, y, 16, 16, vseed))
            else:
                base = shade(mid, 1.0 + raw_tints[best] - mean_tint)
                # Top-left highlight, bottom-right shadow per cobble
                lit = -(best_dx * 0.45 + best_dy * 0.75)
                if edge < 1.35 and lit < -0.1:
                    col = mix(base, lo, 0.65)
                elif lit > 0.65:
                    col = mix(base, hi, 0.62)
                elif lit < -0.55:
                    col = mix(base, lo, 0.55)
                else:
                    col = base
                if h2_wrap(x, y, 16, 16, vseed + 17) > 0.82:
                    col = mix(col, hi, 0.25)
            c.set(x, y, col)
    if mossy:
        # Tuck lush moss into mortar crevices and organic interior pockets (softly tapering near tile borders
        # so adjacent variants never show abrupt square-cut moss patches!)
        m_hi, m_mid, m_lo = hex_rgb("#7DB242"), hex_rgb("#4E822D"), hex_rgb("#31591E")
        for y in range(16):
            for x in range(16):
                edge = edge_map[y * 16 + x]
                border_dist = min(x, 15 - x, y, 15 - y)
                # Keep moss strongly anchored to mortar lines (edge < 1.25) and interior stone shoulders
                mv = smooth_noise_wrap(x, y, 16, 16, 4.0, vseed + 91)
                crevice_boost = 0.24 if edge < 0.85 else (0.10 if edge < 1.35 else -0.08)
                border_pen = -0.22 if border_dist == 0 else (-0.08 if border_dist == 1 else 0.0)
                score = mv + crevice_boost + border_pen
                if score > 0.62:
                    mcol = m_hi if score > 0.84 else (m_mid if score > 0.71 else m_lo)
                    c.set(x, y, mcol)
                elif score > 0.54 and edge < 1.0:
                    c.blend(x, y, m_lo, 0.60)
    return c


def make_grass_top(variant=0):
    """Lush velvety meadow turf with 6 varied tuft/clover/sunlit-blade layouts (consistent average green)."""
    hi, mid, lo, deep = hex_rgb("#8CC048"), hex_rgb("#659C35"), hex_rgb("#467827"), hex_rgb("#315A1C")
    warm_tip = hex_rgb("#A6CF52")
    clover = hex_rgb("#78B442")
    s1, s2 = 101 + variant * 31, 102 + variant * 37
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            v = smooth_noise_wrap(x, y, 16, 16, 4.0, s1) * 0.65 + h2_wrap(x, y, 16, 16, s2) * 0.35
            if v > 0.68:
                col = mix(mid, hi, (v - 0.68) / 0.32)
            elif v < 0.34:
                col = mix(lo, mid, v / 0.34)
            else:
                col = mid
            c.set(x, y, col)
    tuft_sets = [
        # 0: classic balanced sunlit grass tufts
        [(2, 3), (7, 2), (12, 4), (4, 8), (10, 9), (14, 11), (1, 13), (8, 14)],
        # 1: shifted lush tufts
        [(4, 2), (10, 3), (14, 5), (2, 7), (8, 8), (13, 10), (5, 13), (11, 14)],
        # 2: calmer velvety turf with fewer, softer tufts (breaks repetition across wide meadows)
        [(3, 4), (11, 3), (7, 9), (14, 12), (2, 13)],
        # 3: meadow tufts + subtle clover sprigs
        [(1, 2), (9, 2), (13, 6), (5, 7), (11, 11), (3, 12), (8, 14)],
        # 4: windswept warm-tipped tufts
        [(2, 2), (8, 3), (14, 4), (4, 9), (10, 8), (1, 12), (7, 13), (13, 14)],
        # 5: organic hillside turf with tiny tucked wild-clover / warm speck
        [(5, 2), (12, 3), (2, 6), (9, 7), (14, 9), (4, 11), (10, 13)],
    ]
    tuft_shadow = mix(lo, deep, 0.32)
    tufts = tuft_sets[variant % len(tuft_sets)]
    for idx, (tx, ty) in enumerate(tufts):
        tip_col = warm_tip if (variant == 4 and idx % 3 == 0) else hi
        if variant == 2:
            c.blend(tx, ty, hi, 0.68, True)
            c.blend(tx, ty + 1, tuft_shadow, 0.50, True)
            c.blend(tx + 1, ty, hi, 0.38, True)
        else:
            c.blend(tx, ty, tip_col, 0.85, True)
            c.blend(tx, ty + 1, tuft_shadow, 0.68, True)
            c.blend(tx + 1, ty, tip_col, 0.50, True)
            if variant == 1 and idx % 3 == 0:
                c.blend(tx - 1, ty, hi, 0.42, True)
    if variant == 3:
        # Two tiny clover clusters (still meadow green so never polka-dotted!)
        for cx, cy in [(6, 4), (12, 12)]:
            c.set(cx, cy, clover, True)
            c.set(cx + 1, cy, hi, True)
            c.set(cx, cy + 1, hi, True)
            c.blend(cx + 1, cy + 1, tuft_shadow, 0.60, True)
    elif variant == 5:
        # Whisper-subtle sunlit wildflower bud / warm moss speck
        for fx, fy in [(7, 5), (13, 13)]:
            c.blend(fx, fy, hex_rgb("#D8DA72"), 0.52, True)
            c.blend(fx, fy + 1, tuft_shadow, 0.45, True)
    return c


def make_dirt(variant=0):
    hi, mid, lo, deep, peb = hex_rgb("#9E6D46"), hex_rgb("#7F5334"), hex_rgb("#5F3B24"), hex_rgb("#442818"), hex_rgb("#B58B65")
    s1, s2 = 201 + variant * 29, 202 + variant * 31
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            v = smooth_noise_wrap(x, y, 16, 16, 4.0, s1) * 0.6 + h2_wrap(x, y, 16, 16, s2) * 0.4
            if v > 0.66:
                col = mix(mid, hi, (v - 0.66) / 0.34)
            elif v < 0.36:
                col = mix(lo, mid, v / 0.36)
            else:
                col = mid
            c.set(x, y, col)
    pebble_sets = [
        [(3, 2), (11, 4), (6, 9), (13, 12), (2, 14)],
        [(6, 2), (13, 5), (2, 8), (9, 11), (14, 14)],
        [(1, 3), (9, 3), (4, 10), (12, 11)],
        [(4, 1), (12, 3), (8, 7), (2, 12), (11, 14)],
        [(7, 3), (14, 7), (3, 11), (10, 13)],
    ]
    clump_sets = [
        [(8, 2), (1, 7), (10, 10), (14, 6), (5, 13)],
        [(2, 3), (10, 2), (6, 7), (13, 10), (4, 14)],
        [(5, 2), (13, 4), (8, 9), (1, 13), (11, 14)],
        [(9, 4), (2, 6), (14, 9), (6, 12), (12, 1)],
        [(3, 4), (11, 5), (6, 10), (14, 12), (1, 14)],
    ]
    for px, py in pebble_sets[variant % len(pebble_sets)]:
        c.set(px, py, peb, True)
        c.set(px + 1, py, hi, True)
        c.set(px, py + 1, deep, True)
    for px, py in clump_sets[variant % len(clump_sets)]:
        c.set(px, py, deep, True)
        c.set(px + 1, py + 1, lo, True)
    if variant == 4:
        # Subtle fine buried rootlet wisps
        for rx, ry in [(5, 5), (6, 6), (7, 6), (11, 9), (12, 10)]:
            c.blend(rx, ry, hex_rgb("#9B7A52"), 0.55, True)
    return c


def make_grass_side(snow=False, variant=0):
    """Side texture reads from the top down; x=0 and x=15 overhang depths stay locked so adjacent blocks match seamlessly."""
    c = make_dirt(variant=variant)
    if snow:
        hi, mid, lo, lip = hex_rgb("#F7FAFF"), hex_rgb("#E3ECF6"), hex_rgb("#B8CAE0"), hex_rgb("#8CA4C4")
    else:
        hi, mid, lo, lip = hex_rgb("#8FC44B"), hex_rgb("#659C35"), hex_rgb("#427225"), hex_rgb("#2C4F1A")
    # Every profile starts and ends with depth 4 so horizontal neighbors connect with zero vertical jumps!
    depth_profiles = [
        [4, 5, 6, 4, 3, 5, 6, 5, 4, 3, 5, 6, 5, 4, 5, 4],
        [4, 4, 5, 6, 5, 4, 3, 4, 6, 5, 4, 4, 5, 6, 4, 4],
        [4, 5, 4, 3, 4, 6, 5, 4, 5, 6, 5, 3, 4, 5, 5, 4],
        [4, 3, 4, 5, 6, 5, 4, 5, 4, 3, 4, 5, 6, 5, 4, 4],
    ]
    depths = depth_profiles[variant % len(depth_profiles)]
    s1, s2 = 301 + variant * 19, 302 + variant * 23
    for x in range(16):
        d = depths[x]
        for y in range(d):
            if y == 0:
                col = mix(hi, mid, 0.25 * h2(x, y, s1))
            elif y == d - 1:
                col = lo
            elif y == d - 2:
                col = mix(mid, lo, 0.45)
            else:
                col = mix(hi, mid, 0.55 + 0.35 * h2(x, y, s2))
            c.set(x, y, col)
        # Drop shadow under overhang lip onto dirt
        c.blend(x, d, lip if not snow else hex_rgb("#3C271C"), 0.55)
        if not snow and d < 15:
            c.blend(x, d + 1, hex_rgb("#3C271C"), 0.22)
    return c


def make_snow(variant=0):
    hi, mid, lo = hex_rgb("#FAFCFF"), hex_rgb("#E6EFF8"), hex_rgb("#C4D5E8")
    s1, s2 = 401 + variant * 29, 402 + variant * 31
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            v = smooth_noise_wrap(x, y, 16, 16, 4.0, s1)
            if variant in (1, 3):
                # Subtle gentle wind-drift wave that wraps seamlessly
                drift = math.sin((y + math.sin(x * math.pi / 8.0) * 0.8 + variant * 2.0) * math.pi / 8.0) * 0.5 + 0.5
                v = v * 0.65 + drift * 0.35
            c.set(x, y, mix(lo, hi, v))
            if h2_wrap(x, y, 16, 16, s2) > 0.88:
                c.set(x, y, hi)
    return c


def make_sand(variant=0):
    hi, mid, lo = hex_rgb("#F0D99C"), hex_rgb("#DFC37E"), hex_rgb("#C2A15D")
    s1 = 501 + variant * 29
    # Keep wave frequency & edge phase compatible so desert ripples flow smoothly across blocks!
    amp = [1.1, 0.85, 1.3, 0.95, 1.05][variant % 5]
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            wave = math.sin((y + math.sin(x * math.pi / 8.0) * amp) * math.pi / 4.0) * 0.5 + 0.5
            grain = h2_wrap(x, y, 16, 16, s1)
            drift = smooth_noise_wrap(x, y, 16, 16, 4.0, s1 + 11)
            n = grain * 0.22 + wave * 0.60 + drift * 0.18
            c.set(x, y, mix(lo, hi, n))
            if grain > 0.95:
                c.blend(x, y, hex_rgb("#FAF0CC"), 0.28)
    # Tiny wind-smoothed sand pebble on variant 3 & tiny shell glint on variant 4
    if variant == 3:
        c.set(6, 9, hex_rgb("#B59254"))
        c.set(7, 9, hex_rgb("#C8A666"))
        c.blend(6, 10, hex_rgb("#96753E"), 0.65)
    elif variant == 4:
        c.blend(11, 5, hex_rgb("#F7EDD0"), 0.72)
        c.blend(12, 6, hex_rgb("#A68449"), 0.45)
    return c


def make_planks(palette, seed=60, variant=0):
    """4 horizontal fantasy timber planks with aligned row seams, varied board joints, grain, bevels & knots."""
    hi, mid, lo, seam = [hex_rgb(c) for c in palette]
    vseed = seed + variant * 41
    c = Canvas(16, 16, mid)
    # Distinct interior joint X positions (never 0 or 15 so horizontal planks bridge cleanly across blocks!)
    joint_sets = [
        [4, 11, 2, 13],
        [9, 3, 12, 6],
        [2, 8, 13, 5],
        [11, 5, 3, 9],
    ]
    joints = joint_sets[variant % len(joint_sets)]
    # Zero-centered per-board tint so plank walls never checkerboard
    raw_tints = [(h2(i, vseed, 5) - 0.5) * 0.16 for i in range(8)]
    mean_tint = sum(raw_tints) / len(raw_tints)
    for p in range(4):
        y0 = p * 4
        jx = joints[(p + seed) % 4]
        for dy in range(4):
            y = y0 + dy
            for x in range(16):
                if dy == 3 or x == jx:
                    c.set(x, y, seam)
                else:
                    board_id = p * 2 + (1 if x > jx else 0)
                    base = shade(mid, 1.0 + raw_tints[board_id] - mean_tint)
                    grain = smooth_noise_wrap(x * 0.5, y * 2.0, 16, 16, 4.0, vseed + p * 13)
                    col = mix(lo, hi, grain * 0.75 + 0.15)
                    col = mix(base, col, 0.55)
                    if dy == 0:
                        col = mix(col, hi, 0.45)
                    elif dy == 2:
                        col = mix(col, lo, 0.35)
                    c.set(x, y, col)
        # Single crisp nail head beside each plank joint
        c.set((jx + 1) % 16, y0 + 1, seam)
        c.blend((jx + 2) % 16, y0 + 1, hi, 0.35)
    # Subtle wood knot on variants 1 and 3
    if variant in (1, 3):
        kp = (1 if variant == 1 else 2)
        ky = kp * 4 + 1
        kx = (joints[(kp + seed) % 4] + 7) % 16
        if kx not in (0, 15, joints[(kp + seed) % 4]):
            c.blend(kx, ky, seam, 0.65)
            c.blend((kx + 1) % 16, ky, lo, 0.55)
            c.blend(kx, ky + 1, lo, 0.55)
    return c


def make_log_side(palette, seed=70, variant=0):
    hi, mid, lo, groove = [hex_rgb(c) for c in palette]
    vseed = seed + variant * 31
    c = Canvas(16, 16, mid)
    for x in range(16):
        # Keep ridge X-phase identical across variants so vertical tree trunks align cleanly!
        ridge = math.sin(x * math.pi / 2.0) * 0.5 + 0.5
        for y in range(16):
            wob = smooth_noise_wrap(x, y * 0.6, 16, 16, 4.0, vseed)
            v = ridge * 0.55 + wob * 0.45
            if v < 0.26:
                col = groove
            elif v < 0.48:
                col = lo
            elif v > 0.74:
                col = hi
            else:
                col = mid
            c.set(x, y, col)
    # Subtle bark knot on variant 1, slight bark cleft on variant 2
    if variant == 1:
        kx, ky = 6, 7
        c.set(kx, ky, groove)
        c.set(kx + 1, ky, groove)
        c.blend(kx, ky - 1, hi, 0.55)
        c.blend(kx + 1, ky + 1, lo, 0.65)
    elif variant == 2:
        for dy in range(4):
            c.blend(11, 4 + dy, groove, 0.70)
            c.blend(10, 4 + dy, hi, 0.35)
    return c


def make_log_top(bark_col, ring_hi, ring_mid, ring_lo):
    bk, hi, mid, lo = hex_rgb(bark_col), hex_rgb(ring_hi), hex_rgb(ring_mid), hex_rgb(ring_lo)
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            dx, dy = x - 7.5, y - 7.5
            r = math.hypot(dx, dy)
            if x in (0, 15) or y in (0, 15):
                col = shade(bk, 0.88 + 0.24 * h2(x, y, 71))
            elif x in (1, 14) or y in (1, 14):
                col = mix(bk, lo, 0.45)
            else:
                ring = (int(round(r)) % 2 == 0)
                col = hi if ring else lo
                if r < 1.8:
                    col = mix(lo, bk, 0.35)
                col = shade(col, 0.94 + 0.12 * h2(x, y, 72))
            c.set(x, y, col)
    return c


def make_leaves(palette, seed=80, variant=0):
    """Lush clustered fantasy voxel leaves with sunlit tips and deep inner gaps."""
    hi, mid, lo, deep = [hex_rgb(c) for c in palette]
    vseed = seed + variant * 37
    c = Canvas(16, 16, deep)
    cluster_sets = [
        [
            (2, 2), (6, 1), (11, 2), (14, 4),
            (4, 6), (9, 5), (13, 8), (1, 9),
            (6, 10), (10, 11), (14, 13), (3, 14), (8, 14),
        ],
        [
            (1, 3), (5, 2), (10, 1), (14, 3),
            (3, 7), (8, 6), (12, 7), (0, 10),
            (5, 11), (9, 10), (13, 12), (2, 15), (7, 14),
        ],
        [
            (3, 1), (8, 2), (12, 3), (15, 5),
            (2, 5), (6, 7), (11, 6), (14, 9),
            (4, 10), (9, 12), (13, 14), (1, 13), (6, 15),
        ],
        [
            (2, 3), (7, 2), (12, 1), (15, 4),
            (5, 5), (10, 6), (13, 8), (1, 8),
            (4, 11), (8, 10), (12, 12), (2, 14), (7, 14),
        ],
    ]
    clusters = cluster_sets[variant % len(cluster_sets)]
    for (cx, cy) in clusters:
        for dy in (-1, 0, 1, 2):
            for dx in (-1, 0, 1, 2):
                if abs(dx) + abs(dy) > 2:
                    continue
                x, y = (cx + dx) % 16, (cy + dy) % 16
                if dx <= 0 and dy <= 0:
                    col = hi if (dx == 0 and dy == 0) else mix(hi, mid, 0.45)
                elif dy == 2 or dx == 2:
                    col = lo
                else:
                    col = mid
                c.set(x, y, col)
    # Crisp leaf highlights & shadow speckles
    for y in range(16):
        for x in range(16):
            r = h2_wrap(x, y, 16, 16, vseed)
            if r > 0.88:
                c.blend(x, y, hi, 0.55)
            elif r < 0.12:
                c.blend(x, y, deep, 0.65)
    return c


def make_thatch(side=True, variant=0):
    hi, mid, lo, deep = hex_rgb("#E8CA6E"), hex_rgb("#CAA246"), hex_rgb("#9B752A"), hex_rgb("#6B4D18")
    s1, s2, s3 = 91 + variant * 19, 92 + variant * 23, 93 + variant * 29
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            if side:
                # Overlapping golden straw sheaves running downward (aligned 4px tiers)
                tier = y % 4
                strand = h2_wrap(x, y // 4, 16, 16, s1)
                if tier == 3 and h2_wrap(x, y, 16, 16, s2) < 0.72:
                    col = deep
                elif tier == 0:
                    col = mix(mid, hi, 0.5 + 0.4 * strand)
                else:
                    col = mix(lo, hi, 0.25 + 0.65 * strand)
                if (x + y + variant * 2) % 5 == 0:
                    col = mix(col, lo, 0.35)
            else:
                # Woven golden thatch top: layered overlapping straw wisps
                wisp = smooth_noise_wrap(x * 1.5, y * 0.7, 16, 16, 3.0, s3)
                col = mix(lo, hi, 0.15 + 0.80 * wisp)
                if ((x + variant * 2) // 4 + y // 2) % 2 == 0 and y % 4 == 3:
                    col = mix(col, deep, 0.55)
                elif (x + y * 2 + variant * 3) % 7 == 0:
                    col = mix(col, hi, 0.45)
            c.set(x, y, col)
    if side:
        # Aligned rope binding band across row 6 and 14
        for y in (6, 14):
            for x in range(16):
                c.set(x, y, hex_rgb("#8C5D2E") if (x + variant) % 2 == 0 else hex_rgb("#B58146"))
    return c


def make_slate_tiles(variant=0):
    """Overlapping scalloped cool-blue roof shingles with aligned rows and subtle medieval wear."""
    hi, mid, lo, deep = hex_rgb("#7C889B"), hex_rgb("#586375"), hex_rgb("#3F4858"), hex_rgb("#262D38")
    vseed = 111 + variant * 41
    c = Canvas(16, 16, deep)
    raw_tints = [(h2(col_i, row, vseed) - 0.5) * 0.24 for row in range(4) for col_i in range(4)]
    mean_tint = sum(raw_tints) / len(raw_tints)
    for row in range(4):
        y0 = row * 4
        ox = 2 if (row % 2 == 1) else 0
        for col_i in range(4):
            x0 = (col_i * 4 + ox) % 16
            base = shade(mid, 1.0 + raw_tints[row * 4 + col_i] - mean_tint)
            for dy in range(4):
                for dx in range(4):
                    x, y = (x0 + dx) % 16, (y0 + dy) % 16
                    if dy == 3:
                        c.set(x, y, deep)
                    elif dx == 3:
                        c.set(x, y, lo)
                    elif dy == 0:
                        c.set(x, y, mix(base, hi, 0.65))
                    elif dy == 2:
                        c.set(x, y, mix(base, lo, 0.5))
                    else:
                        c.set(x, y, base)
            # Subtle chipped slate corner on variants 1 and 3
            if variant in (1, 3) and row == variant and col_i == (variant + 1) % 4:
                c.set((x0 + 2) % 16, y0 + 2, deep)
            # Faint weathered roof lichen fleck on variant 2
            if variant == 2 and ((row == 1 and col_i == 2) or (row == 3 and col_i == 0)):
                c.blend((x0 + 1) % 16, y0 + 1, hex_rgb("#6E8872"), 0.55)
                c.blend((x0 + 2) % 16, y0 + 2, hex_rgb("#516A56"), 0.45)
    return c


def make_ore(ore_palette, seed=130):
    """Painterly ore nuggets embedded seamlessly into our new fantasy stone."""
    c = make_stone_base(["#B2B6BE", "#8B909A", "#686E7A", "#464C58"], seed=10, crack_density=0.14)
    o_hi, o_mid, o_lo, o_rim = [hex_rgb(k) for k in ore_palette]
    veins = [
        [(2, 2), (3, 2), (4, 2), (3, 3), (4, 3), (5, 3)],
        [(10, 2), (11, 2), (12, 2), (11, 3), (12, 3)],
        [(5, 7), (6, 7), (7, 7), (6, 8), (7, 8), (8, 8), (7, 9)],
        [(12, 10), (13, 10), (14, 10), (12, 11), (13, 11), (13, 12)],
        [(1, 12), (2, 12), (3, 12), (2, 13), (3, 13)],
    ]
    ox, oy = (seed * 3) % 16, (seed * 5) % 16
    for v in veins:
        # Dark recessed rim around nugget
        for (px, py) in v:
            x, y = (px + ox) % 16, (py + oy) % 16
            c.blend(x + 1, y + 1, o_rim, 0.65, True)
            c.blend(x, y + 1, o_rim, 0.45, True)
        for idx, (px, py) in enumerate(v):
            x, y = (px + ox) % 16, (py + oy) % 16
            if idx == 0:
                c.set(x, y, o_hi, True)
            elif idx == len(v) - 1:
                c.set(x, y, o_lo, True)
            else:
                c.set(x, y, o_mid, True)
    return c


def make_cloth(base_hex, stripe_hex):
    """Woven market stall awning cloth with subtle medieval vertical stripes & linen weave."""
    base, stripe = hex_rgb(base_hex), hex_rgb(stripe_hex)
    c = Canvas(16, 16, base)
    for y in range(16):
        for x in range(16):
            col = stripe if (x // 4) % 2 == 1 else base
            # Crisp woven cloth crosshatch
            weave = 1.05 if ((x + y) % 2 == 0) else 0.94
            if y in (0, 15):
                weave *= 0.92
            c.set(x, y, shade(col, weave))
    return c


def make_workbench_top():
    """Oak tabletop with carved drafting grid, hammer, and leather tool strip."""
    c = make_planks(["#CFA062", "#AE7B42", "#885B2D", "#56371A"], seed=140)
    trim, dark = hex_rgb("#684222"), hex_rgb("#3D2411")
    # Border frame
    for i in range(16):
        c.set(i, 0, trim)
        c.set(i, 15, dark)
        c.set(0, i, trim)
        c.set(15, i, dark)
    # Crafting 3x3 etched grid in top-left/center (rows 2..11, cols 2..11)
    grid = hex_rgb("#704724")
    for k in (2, 5, 8, 11):
        for i in range(2, 12):
            c.set(i, k, grid)
            c.set(k, i, grid)
    # Tiny iron hammer & pliers on right side (cols 12..14)
    steel, sh = hex_rgb("#C9D0DA"), hex_rgb("#6C7480")
    wood = hex_rgb("#966335")
    c.rect(12, 3, 15, 5, steel)
    c.set(14, 4, sh)
    c.vline(13, 5, 11, wood)
    # Red leather strap at bottom
    c.hline(3, 10, 13, hex_rgb("#9A3D2E"))
    c.set(6, 13, hex_rgb("#E5C25C"))  # brass buckle
    return c


def make_workbench_side():
    """Sturdy timber workbench side with framed drawers, pegboard tools, and cross-bracing."""
    c = make_planks(["#C8975A", "#A6733D", "#825529", "#523418"], seed=145)
    frame, dark = hex_rgb("#6A4322"), hex_rgb("#3D2411")
    # Thick oak tabletop lip across rows 0..3
    c.hline(0, 16, 0, hex_rgb("#DBB074"))
    c.hline(0, 16, 1, hex_rgb("#B68248"))
    c.hline(0, 16, 2, frame)
    c.hline(0, 16, 3, dark)
    # Corner legs
    c.rect(0, 3, 2, 16, frame)
    c.rect(14, 3, 16, 16, frame)
    c.vline(1, 3, 16, dark)
    c.vline(14, 3, 16, dark)
    # Tool rack shelf + hanging hammer/saw silhouettes
    c.hline(2, 14, 9, dark)
    c.hline(2, 14, 10, frame)
    # Hanging iron saw & hammer
    c.rect(4, 5, 7, 7, hex_rgb("#BCC4CE"))
    c.vline(5, 7, 9, hex_rgb("#8C5A2C"))
    c.rect(9, 5, 12, 8, hex_rgb("#A6B0BC"))
    c.set(10, 5, hex_rgb("#D8E0EA"))
    return c


def make_forge_front():
    """Dark masonry forge hearth with glowing orange-gold coals and iron grate."""
    c = make_bricks(["#8E929B", "#6A6E78", "#4D515B", "#2D3038"], rows=4, cols=2, seed=150)
    # Dark arched firebox opening (cols 3..13, rows 5..14)
    c.rect(3, 5, 13, 14, hex_rgb("#241C1F"))
    c.hline(4, 12, 4, hex_rgb("#3B3F49"))
    # Glowing molten coal bed & flames
    for y in range(6, 14):
        for x in range(4, 12):
            dist = abs(x - 7.5) / 4.2 + max(0, (9 - y) / 4.5)
            if y >= 11:
                col = hex_rgb("#FFE46B") if (x + y) % 2 == 0 else hex_rgb("#FF8E2B")
            elif dist < 0.85:
                col = hex_rgb("#FFAA38") if y >= 9 else hex_rgb("#E8581E")
            elif dist < 1.2:
                col = hex_rgb("#B83214")
            else:
                col = hex_rgb("#2B1B1E")
            c.set(x, y, col)
    # Iron hearth bars
    iron = hex_rgb("#353942")
    for bx in (5, 8, 10):
        c.vline(bx, 6, 13, iron)
    c.hline(3, 13, 13, iron)
    c.hline(3, 13, 14, hex_rgb("#5A5F6A"))
    return c


def make_forge_top():
    """Dark forged hearth top with warm ember grate in center."""
    c = make_bricks(["#888C95", "#656973", "#494D57", "#2B2E36"], rows=4, cols=2, seed=152)
    c.rect(4, 4, 12, 12, hex_rgb("#282328"))
    for y in range(5, 11):
        for x in range(5, 11):
            d = math.hypot(x - 7.5, y - 7.5)
            if d < 1.8:
                c.set(x, y, hex_rgb("#FFE26A"))
            elif d < 2.8:
                c.set(x, y, hex_rgb("#F27922"))
            else:
                c.set(x, y, hex_rgb("#8F2916"))
    return c


def make_runeforge_side():
    """Carved obsidian-slate altar etched with glowing violet-cyan runes (matching Crafting concept art!)."""
    c = make_bricks(["#6A6880", "#4A485E", "#343245", "#1F1D2B"], rows=4, cols=2, seed=160)
    # Ornate carved stone frame
    rim, dark = hex_rgb("#7C7A96"), hex_rgb("#1E1C2A")
    for i in range(16):
        c.set(i, 0, rim)
        c.set(i, 1, hex_rgb("#56536E"))
        c.set(i, 15, dark)
        c.set(0, i, rim)
        c.set(15, i, dark)
    c.rect(3, 3, 13, 13, hex_rgb("#2A283A"))
    # Glowing arcane diamond & corner runes
    glow, core, cyan = hex_rgb("#A66BFF"), hex_rgb("#E8C8FF"), hex_rgb("#7AE8FF")
    pts = [
        (7, 4), (8, 4), (6, 5), (9, 5), (5, 6), (10, 6),
        (4, 7), (11, 7), (4, 8), (11, 8),
        (5, 9), (10, 9), (6, 10), (9, 10), (7, 11), (8, 11),
    ]
    for (x, y) in pts:
        c.set(x, y, glow)
    c.rect(7, 7, 9, 9, core)
    c.set(7, 6, cyan)
    c.set(8, 9, cyan)
    for (x, y) in [(3, 3), (12, 3), (3, 12), (12, 12)]:
        c.set(x, y, glow)
    return c


def make_runeforge_top():
    """Glowing runic circle inlaid into carved dark altar stone."""
    c = Canvas(16, 16, hex_rgb("#2C2A3D"))
    rim, mid, glow, core, cyan = hex_rgb("#7E7B98"), hex_rgb("#48465C"), hex_rgb("#9E62FF"), hex_rgb("#ECD2FF"), hex_rgb("#7BE8FF")
    for y in range(16):
        for x in range(16):
            if x in (0, 15) or y in (0, 15):
                c.set(x, y, rim if (x == 0 or y == 0) else hex_rgb("#1E1C2B"))
            elif x in (1, 14) or y in (1, 14):
                c.set(x, y, mid)
            else:
                d = math.hypot(x - 7.5, y - 7.5)
                if 4.3 <= d <= 5.4:
                    c.set(x, y, glow)
                elif d < 2.1:
                    c.set(x, y, core if d < 1.1 else cyan)
                elif (x in (7, 8) or y in (7, 8)) and d < 4.5:
                    c.set(x, y, mix(mid, glow, 0.5))
                else:
                    c.set(x, y, shade(hex_rgb("#2C2A3D"), 0.92 + 0.16 * h2(x, y, 165)))
    return c


def make_portal_frame():
    """Obsidian-violet carved dungeon portal stone with glowing arcane corner trim."""
    c = make_bricks(["#5D5278", "#423959", "#2E2742", "#1B1629"], rows=4, cols=2, seed=170)
    glow, core = hex_rgb("#9B64F5"), hex_rgb("#DFBEFF")
    for y in (2, 13):
        for x in range(3, 13):
            if x % 3 != 0:
                c.set(x, y, glow)
    for (x, y) in [(7, 7), (8, 7), (7, 8), (8, 8)]:
        c.set(x, y, core)
    return c


def make_barrier():
    """Shimmering arcane lattice barrier for sealed dungeon doorways."""
    bg, line, hi, core = hex_rgb("#4A268A"), hex_rgb("#9458F5"), hex_rgb("#C99CFF"), hex_rgb("#F2E0FF")
    c = Canvas(16, 16, bg)
    for y in range(16):
        for x in range(16):
            if (x + y) % 4 == 0 or (x - y) % 4 == 0:
                c.set(x, y, hi if (x + y) % 8 == 0 else line)
            elif h2_wrap(x, y, 16, 16, 175) > 0.86:
                c.set(x, y, core)
            else:
                c.set(x, y, shade(bg, 0.85 + 0.3 * smooth_noise_wrap(x, y, 16, 16, 4.0, 176)))
    return c


def make_iron_door():
    """Heavy dark riveted dungeon iron gate with reinforced cross-bars."""
    hi, mid, lo, dark = hex_rgb("#7A7F8A"), hex_rgb("#565B65"), hex_rgb("#3C4048"), hex_rgb("#23262C")
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            if x in (0, 15) or y in (0, 15):
                c.set(x, y, dark)
            elif x in (1, 14) or y in (1, 7, 8, 14):
                c.set(x, y, hi if (y in (1, 7) or x == 1) else lo)
            elif x in (4, 8, 11):
                c.set(x, y, dark)
            else:
                c.set(x, y, shade(mid, 0.92 + 0.16 * h2(x, y, 180)))
    # Rivets
    for rx in (2, 13):
        for ry in (2, 6, 9, 13):
            c.set(rx, ry, hex_rgb("#A6AEBC"))
    return c


def make_amethyst_crystal():
    """Luminous faceted violet amethyst crystal cluster (16x16 alpha cutout cross sprite)."""
    c = Canvas(16, 16, (0, 0, 0, 0))
    core, hi, mid, lo, dark = hex_rgb("#F5DBFF"), hex_rgb("#C98BFF"), hex_rgb("#9B5DE5"), hex_rgb("#6832B0"), hex_rgb("#3D1A6E")

    def spike(cx, y_top, y_bot, half_w):
        for y in range(y_top, y_bot + 1):
            t = (y - y_top) / max(1, y_bot - y_top)
            hw = max(0, int(round(half_w * min(1.0, t * 2.2))))
            for dx in range(-hw, hw + 1):
                x = cx + dx
                if y == y_top:
                    col = core
                elif dx == -hw:
                    col = hi
                elif dx == hw:
                    col = dark
                elif dx < 0:
                    col = mid
                else:
                    col = lo
                c.set(x, y, col)

    spike(4, 6, 15, 2)
    spike(11, 5, 15, 2)
    spike(8, 2, 15, 3)
    # Bright specular facets
    c.set(7, 4, core)
    c.set(7, 5, hi)
    c.set(10, 7, core)
    c.set(4, 8, core)
    return c


def make_glowcap():
    """Bioluminescent cyan-teal cave mushroom cluster (16x16 alpha cutout cross sprite)."""
    c = Canvas(16, 16, (0, 0, 0, 0))
    stem_hi, stem_lo = hex_rgb("#D8E6DF"), hex_rgb("#88A39B")
    cap_core, cap_hi, cap_mid, cap_lo = hex_rgb("#D2FFF6"), hex_rgb("#7AF0D8"), hex_rgb("#3CC2B0"), hex_rgb("#1E7B78")

    def mush(cx, cap_y, cap_r, bot_y):
        for y in range(cap_y + 2, bot_y + 1):
            c.set(cx, y, stem_hi)
            c.set(cx + 1, y, stem_lo)
        for dy in range(-cap_r, 2):
            hw = cap_r if dy >= 0 else max(1, cap_r + dy + 1)
            for dx in range(-hw, hw + 1):
                x, y = cx + dx, cap_y + dy
                if dy == -cap_r:
                    col = cap_core
                elif dx < 0:
                    col = cap_hi
                elif dy == 1:
                    col = cap_lo
                else:
                    col = cap_mid
                c.set(x, y, col)

    mush(4, 9, 2, 15)
    mush(11, 8, 2, 15)
    mush(7, 5, 3, 15)
    c.set(6, 5, cap_core)
    c.set(9, 4, cap_core)
    return c


def make_bone_pile():
    """Painterly ivory skull & crossed bones cutout (16x16 alpha cutout cross sprite)."""
    c = Canvas(16, 16, (0, 0, 0, 0))
    hi, mid, lo, dark = hex_rgb("#F4EFE0"), hex_rgb("#D8D0B8"), hex_rgb("#A69B82"), hex_rgb("#352E2A")
    # Crossed bones along bottom half
    for i in range(9):
        c.set(3 + i, 14 - i // 2, mid)
        c.set(3 + i, 13 - i // 2, hi)
        c.set(12 - i, 14 - i // 2, lo)
    # Bone knobs
    for (x, y) in [(2, 13), (2, 14), (12, 10), (13, 11), (12, 14), (13, 13)]:
        c.set(x, y, hi)
    # Small skull resting in center-top
    c.rect(5, 6, 11, 11, mid)
    c.hline(6, 10, 5, hi)
    c.hline(6, 10, 6, hi)
    c.hline(6, 10, 11, lo)
    c.set(6, 8, dark)
    c.set(9, 8, dark)
    c.set(7, 10, dark)
    c.set(8, 10, dark)
    return c


def make_farmland(variant=0):
    hi, mid, lo, furrow = hex_rgb("#7A5236"), hex_rgb("#5D3C25"), hex_rgb("#452B19"), hex_rgb("#2E1B0F")
    s1 = 190 + variant * 29
    c = Canvas(16, 16, mid)
    for y in range(16):
        row_t = y % 4
        for x in range(16):
            n = h2_wrap(x, y, 16, 16, s1)
            if row_t == 3:
                col = furrow
            elif row_t == 0:
                col = mix(mid, hi, 0.4 + 0.4 * n)
            elif row_t == 2:
                col = lo
            else:
                col = mix(lo, mid, 0.4 + 0.5 * n)
            c.set(x, y, col)
    # Subtle tilled soil clods & tiny pebbles on variants
    if variant == 1:
        for px, py in [(4, 1), (12, 5), (7, 9), (2, 13)]:
            c.set(px, py, hi)
            c.set((px + 1) % 16, py + 1, furrow)
    elif variant == 2:
        for px, py in [(9, 1), (3, 5), (13, 9), (6, 13)]:
            c.blend(px, py, hex_rgb("#966E4E"), 0.55)
            c.set(px, py + 1, lo)
    return c


def make_gravel(variant=0):
    return make_cobble(["#B5B0A6", "#918C83", "#706C64", "#4E4B46"], seed=35, mossy=False, variant=variant)


def make_mud(variant=0):
    hi, mid, lo, deep = hex_rgb("#B8A490"), hex_rgb("#9B8672"), hex_rgb("#7D6957"), hex_rgb("#635243")
    s1 = 210 + variant * 31
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            v = smooth_noise_wrap(x, y, 16, 16, 4.0, s1)
            col = mix(lo, hi, v)
            if h2_wrap(x, y, 16, 16, s1 + 7) > 0.88:
                col = mix(col, hi, 0.35)
            c.set(x, y, col)
    if variant in (1, 3):
        # Soft clay pebble / trowel dimple
        px, py = (5, 4) if variant == 1 else (10, 11)
        c.blend(px, py, hi, 0.55, True)
        c.blend(px + 1, py + 1, deep, 0.55, True)
    if variant == 2:
        # Fine drying clay hairline crack
        for cx, cy in [(4, 6), (5, 7), (6, 7), (7, 8)]:
            c.blend(cx, cy, deep, 0.65, True)
            c.blend(cx, cy - 1, hi, 0.35, True)
    return c


def make_marble(bricks=False, variant=0):
    if bricks:
        return make_bricks(["#FAF8F4", "#E6E1D8", "#C8C2B8", "#9B958C"], rows=4, cols=2, seed=220, variant=variant)
    hi, mid, lo, vein = hex_rgb("#FAF8F4"), hex_rgb("#EAE6DF"), hex_rgb("#D2CDC4"), hex_rgb("#B2ABA0")
    s1, s2 = 221 + variant * 29, 222 + variant * 31
    # Seamless periodic marble veining (integer slope multiples on 16px torus, gradient-normalized thickness!)
    slopes = [(1.0, 1.0, 8.0), (1.0, 2.0, 8.0), (2.0, 1.0, 8.0), (1.0, -1.0, 8.0)]
    sx, sy, per = slopes[variant % len(slopes)]
    vein_half = 0.45 * math.hypot(sx, sy) / math.sqrt(2.0)
    phase = variant * 1.9
    c = Canvas(16, 16, mid)
    for y in range(16):
        for x in range(16):
            v = smooth_noise_wrap(x, y, 16, 16, 4.0, s1)
            col = mix(lo, hi, v)
            w = smooth_noise_wrap(x, y, 16, 16, 4.0, s2) * 1.4 - 0.7
            if abs(((x * sx + y * sy + phase) % per) - per * 0.5 + w) < vein_half:
                col = mix(col, vein, 0.55)
            c.set(x, y, col)
    return c


def make_sandstone_tiles(variant=0):
    return make_bricks(["#F0D89E", "#D6B778", "#B59355", "#866A39"], rows=4, cols=4, seed=230, variant=variant)


def _add_variants(blocks, base_id, count, make_fn):
    """Register base_id (variant=0) plus base_id~2 .. base_id~count."""
    blocks[base_id] = make_fn(0)
    for idx in range(1, count):
        blocks[f"{base_id}~{idx + 1}"] = make_fn(idx)


def generate_block_textures():
    """Return dict of relative block texture id -> Canvas(16, 16), including authored ~2..~N variants."""
    blocks = {}

    # Terrain & Nature (high variant counts on wide-area ground/cliffs/foliage!)
    _add_variants(blocks, "grass_top", 6, lambda v: make_grass_top(variant=v))
    _add_variants(blocks, "grass_side", 4, lambda v: make_grass_side(snow=False, variant=v))
    _add_variants(blocks, "grass_snowy_side", 4, lambda v: make_grass_side(snow=True, variant=v))
    _add_variants(blocks, "dirt", 5, lambda v: make_dirt(variant=v))
    _add_variants(blocks, "stone_generic", 6, lambda v: make_stone_base(["#B2B6BE", "#8B909A", "#686E7A", "#464C58"], seed=10, variant=v))
    _add_variants(blocks, "gravel", 4, lambda v: make_gravel(variant=v))
    _add_variants(blocks, "sand", 5, lambda v: make_sand(variant=v))
    _add_variants(blocks, "sandstone", 4, lambda v: make_stone_base(["#EED69B", "#D3B577", "#B39154", "#846736"], seed=14, crack_density=0.16, variant=v))
    _add_variants(blocks, "sandstone_bricks", 5, lambda v: make_bricks(["#F0D89E", "#D3B474", "#B08F52", "#7E6234"], rows=4, cols=2, seed=15, variant=v))
    _add_variants(blocks, "sandstone_tiles", 4, lambda v: make_sandstone_tiles(variant=v))
    _add_variants(blocks, "snow", 4, lambda v: make_snow(variant=v))
    _add_variants(blocks, "farmland", 3, lambda v: make_farmland(variant=v))
    _add_variants(blocks, "mud", 4, lambda v: make_mud(variant=v))
    _add_variants(blocks, "oak_log_side", 3, lambda v: make_log_side(["#8C6440", "#6B4A2D", "#4F351F", "#342213"], seed=70, variant=v))
    blocks["oak_log_top"] = make_log_top("#593C24", "#D2A772", "#B58752", "#8E6538")
    _add_variants(blocks, "oak_leaves", 4, lambda v: make_leaves(["#7AB63F", "#4F8A2E", "#356620", "#214315"], seed=80, variant=v))
    _add_variants(blocks, "pine_log_side", 3, lambda v: make_log_side(["#70523C", "#543B2A", "#3D291C", "#291A12"], seed=73, variant=v))
    blocks["pine_log_top"] = make_log_top("#463022", "#C9A576", "#A98456", "#82613B")
    _add_variants(blocks, "pine_leaves", 4, lambda v: make_leaves(["#4E8856", "#33643E", "#22482C", "#16301D"], seed=84, variant=v))
    _add_variants(blocks, "beech_log_side", 3, lambda v: make_log_side(["#C8AE86", "#AC9068", "#8A704D", "#665035"], seed=76, variant=v))
    blocks["beech_log_top"] = make_log_top("#9A805A", "#DEC296", "#C4A476", "#9E7E54")

    # Town, City & Camp Masonry / Timber / Roofs / Awnings
    _add_variants(blocks, "cobblestone", 5, lambda v: make_cobble(["#B5B9C0", "#898E98", "#686E79", "#4C515C"], seed=30, mossy=False, variant=v))
    _add_variants(blocks, "cobblestone_mossy", 4, lambda v: make_cobble(["#B0B5BC", "#858A94", "#666C76", "#4A4F59"], seed=31, mossy=True, variant=v))
    _add_variants(blocks, "cobblestone_bricks", 5, lambda v: make_bricks(["#C4C5C2", "#9D9E9B", "#797B7C", "#4B4E54"], rows=4, cols=2, seed=20, variant=v, moss_tint=0.45 if v == 3 else 0.0))
    _add_variants(blocks, "limestone_bricks", 5, lambda v: make_bricks(["#DDD6C2", "#BEB69F", "#9A917B", "#6B6454"], rows=4, cols=2, seed=21, variant=v, moss_tint=0.35 if v == 3 else 0.0))
    _add_variants(blocks, "granite_bricks", 4, lambda v: make_bricks(["#B5948A", "#937269", "#72554E", "#4A3631"], rows=4, cols=2, seed=22, variant=v))
    _add_variants(blocks, "marble", 4, lambda v: make_marble(bricks=False, variant=v))
    _add_variants(blocks, "marble_bricks", 4, lambda v: make_marble(bricks=True, variant=v))
    _add_variants(blocks, "mud_bricks", 4, lambda v: make_bricks(["#B08B66", "#8F6B49", "#6E5035", "#4A3422"], rows=4, cols=2, seed=24, variant=v))
    _add_variants(blocks, "oak_planks", 4, lambda v: make_planks(["#CFA062", "#AE7B42", "#885B2D", "#56371A"], seed=60, variant=v))
    _add_variants(blocks, "pine_planks", 4, lambda v: make_planks(["#8C633E", "#6F4B2C", "#54361E", "#362212"], seed=61, variant=v))
    _add_variants(blocks, "beech_planks", 4, lambda v: make_planks(["#DFBD88", "#C29C65", "#9B7847", "#6B502C"], seed=62, variant=v))
    _add_variants(blocks, "hay_side", 3, lambda v: make_thatch(side=True, variant=v))
    _add_variants(blocks, "hay_top", 3, lambda v: make_thatch(side=False, variant=v))
    _add_variants(blocks, "slate", 4, lambda v: make_bricks(["#7B8696", "#596373", "#404957", "#29303B"], rows=4, cols=2, seed=25, variant=v))
    _add_variants(blocks, "slate_top", 4, lambda v: make_stone_base(["#7A8596", "#586272", "#404856", "#2A303B"], seed=26, variant=v))
    _add_variants(blocks, "slate_tiles", 4, lambda v: make_slate_tiles(variant=v))
    # Dark volcanic basalt masonry (used by basalt_bricks id 82 in core.json)
    _add_variants(blocks, "basalt", 4, lambda v: make_bricks(["#5E606B", "#42444E", "#2E3038", "#1A1C22"], rows=4, cols=2, seed=28, variant=v))
    blocks["cloth_red"] = make_cloth("#BC3D35", "#E8DFC8")
    blocks["cloth_blue"] = make_cloth("#3760A8", "#E8DFC8")
    blocks["cloth_yellow"] = make_cloth("#DDA938", "#F0E6CC")
    blocks["cloth_green"] = make_cloth("#428446", "#E8DFC8")

    # Caves & Ores
    blocks["copper_ore"] = make_ore(["#F5A45B", "#CF7736", "#964E1E", "#3B2820"], seed=130)
    blocks["iron_ore"] = make_ore(["#EDF1F5", "#C2C8D0", "#8E949E", "#3A3E48"], seed=131)
    blocks["coal_ore"] = make_ore(["#5A5C66", "#36373F", "#1F2026", "#141418"], seed=132)
    blocks["plants/amethyst_crystal"] = make_amethyst_crystal()
    blocks["plants/glowcap"] = make_glowcap()

    # Dungeons (The Sunken Crypt)
    _add_variants(blocks, "crypt_stone", 5, lambda v: make_stone_base(["#747287", "#525063", "#3B394A", "#23222F"], seed=41, crack_density=0.28, variant=v))
    _add_variants(blocks, "crypt_bricks", 5, lambda v: make_bricks(["#7F7C92", "#5D5A6E", "#434054", "#262433"], rows=4, cols=2, seed=42, cracked=True, variant=v, moss_tint=0.55 if v == 3 else 0.0))
    blocks["portal_frame"] = make_portal_frame()
    blocks["barrier"] = make_barrier()
    blocks["iron_door"] = make_iron_door()
    blocks["plants/bone_pile"] = make_bone_pile()

    # Crafting Stations
    blocks["workbench_top"] = make_workbench_top()
    blocks["workbench_side"] = make_workbench_side()
    blocks["forge_top"] = make_forge_top()
    blocks["forge_front"] = make_forge_front()
    blocks["forge_side"] = make_bricks(["#8A8E98", "#676B75", "#4B4F59", "#2C2F37"], rows=4, cols=2, seed=155)
    blocks["runeforge_top"] = make_runeforge_top()
    blocks["runeforge_side"] = make_runeforge_side()
    return blocks


# =================================================================================================
# PART 2: 32x32 PAINTERLY PLAYER MODEL TEXTURES
# Note: model.frag.hlsl multiplies pow(slot_color, 2.2) * tex.rgb!
#   * `skin` slot = #E0B48C (warm peach): white (#FFFFFF) keeps exact skin; rich brown (#885028)
#     multiplies with skin into warm sunlit chestnut hair!
#   * `primary` slot = player tunic color (default #5A78B4): near-white luminance maps preserve
#     any player's chosen tunic hue vibrantly!
#   * `accent` slot = trousers/belt base (#4A4A5A): bright luminance maps add cloth & belt detail!
#   * `foot_l/r` uses `fixed` #FFFFFF so our boot texture supplies rich warm leather directly!
# =================================================================================================

def make_player_head_front():
    """Expressive Hytale/concept-art blocky hero face with hair bangs, crisp eyes, and warm shading."""
    # Base skin multiplier: near-white with gentle forehead highlight and cheek/chin shading
    c = Canvas(32, 32, hex_rgb("#F7F3EE"))
    for y in range(32):
        for x in range(32):
            # Subtle face rounding + cheek warmth
            dx = abs(x - 15.5) / 16.0
            dy = (y - 16.0) / 16.0
            v = 1.0 - 0.12 * dx * dx - 0.08 * max(0.0, dy)
            r = clamp(int(round(252 * v)))
            g = clamp(int(round(245 * v)))
            b = clamp(int(round(238 * v)))
            c.set(x, y, (r, g, b, 255))
    # Subtle warm cheeks
    for (cx, cy) in [(8, 21), (23, 21)]:
        for dy in range(-2, 3):
            for dx in range(-2, 3):
                if dx * dx + dy * dy <= 5:
                    c.blend(cx + dx, cy + dy, hex_rgb("#FFD4CC"), 0.35)
    # Nose bridge subtle highlight & shadow
    c.rect(15, 16, 17, 20, hex_rgb("#FFFFFF"))
    c.hline(15, 17, 20, hex_rgb("#D8C4B8"))
    # Determined subtle mouth (matching concept art!)
    c.hline(13, 19, 24, hex_rgb("#A87E70"))
    c.hline(14, 18, 25, hex_rgb("#E8D8CE"))

    # Crisp expressive blocky eyes (rows 13..19, cols 6..12 and 20..26)
    def draw_eye(x0, flip=False):
        # Eyebrow above
        c.rect(x0 - 1, 10, x0 + 6, 12, hex_rgb("#684226"))
        c.hline(x0, x0 + 5, 10, hex_rgb("#8B5A34"))
        # Eye white + dark iris + bright catchlight
        c.rect(x0, 13, x0 + 5, 19, hex_rgb("#FFFFFF"))
        iris_x = x0 + (1 if not flip else 0)
        c.rect(iris_x, 13, iris_x + 4, 19, hex_rgb("#2C221E"))
        c.rect(iris_x + 1, 15, iris_x + 3, 18, hex_rgb("#4E392C"))
        # Dark top lash
        c.hline(x0, x0 + 5, 13, hex_rgb("#1E1614"))
        # Crisp white specular catchlight
        c.rect(iris_x + 1, 14, iris_x + 3, 16, hex_rgb("#FFFFFF"))
        c.set(iris_x + 3, 17, hex_rgb("#D4DCE8"))

    draw_eye(6, flip=False)
    draw_eye(21, flip=True)

    # Layered chestnut hair bangs framing top & temples (multiplied by skin #E0B48C -> warm rich brown!)
    h_hi, h_mid, h_lo, h_dark = hex_rgb("#A66C3E"), hex_rgb("#7C4E2A"), hex_rgb("#5A361C"), hex_rgb("#3C2211")
    bang_y = [
        14, 13, 11, 9, 8, 9, 10, 9, 8, 7, 8, 9, 10, 10, 9, 8,
        8, 9, 10, 9, 8, 7, 8, 9, 9, 8, 9, 10, 11, 12, 13, 14,
    ]
    for x in range(32):
        by = bang_y[x]
        for y in range(by):
            strand = (x // 2) % 3
            if y == by - 1:
                col = h_dark
            elif y <= 2:
                col = h_hi if strand != 2 else h_mid
            elif strand == 0:
                col = mix(h_mid, h_hi, 0.55)
            elif strand == 2:
                col = h_lo
            else:
                col = h_mid
            c.set(x, y, col)
        # Soft hair shadow cast onto forehead
        if by < 31:
            c.blend(x, by, hex_rgb("#B89A88"), 0.45)
    return c


def make_player_head_side(left=False):
    """Layered chestnut hair locks with vertical sunlit strands & ear/cheek reveal near front."""
    c = Canvas(32, 32, hex_rgb("#F4EFEA"))
    h_hi, h_mid, h_lo, h_dark = hex_rgb("#B07444"), hex_rgb("#82522D"), hex_rgb("#5E391E"), hex_rgb("#3C2211")
    # Smooth vertical hair-lock profile from front (fx=0) to back (fx=31)
    lock_bot = [
        14, 14, 13, 14, 15, 16, 16, 17, 16, 17, 19, 20, 22, 23, 24, 24,
        25, 26, 26, 25, 26, 27, 27, 26, 27, 28, 28, 27, 28, 28, 27, 27,
    ]
    # Vertical strand hue variation (purely x-based with soft vertical sheen -> no checkerboard!)
    strand_tone = [
        1, 2, 1, 0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 1, 2, 2,
        1, 0, 1, 2, 1, 0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 1,
    ]
    for y in range(32):
        for x in range(32):
            fx = x if left else (31 - x)  # fx=0 is front (-Z), fx=31 is back (+Z)
            hair_depth = lock_bot[fx]
            if y < hair_depth:
                st = strand_tone[fx]
                # Crown highlight band across rows 3..9, soft deepening toward tips
                crown = max(0.0, 1.0 - abs(y - 5.5) / 5.5)
                if y == hair_depth - 1:
                    col = h_dark
                elif st == 2:
                    col = mix(h_mid, h_hi, 0.35 + 0.55 * crown)
                elif st == 0:
                    col = mix(h_lo, h_mid, 0.35 * crown)
                else:
                    col = mix(h_mid, h_hi, 0.40 * crown)
                if y >= hair_depth - 3 and y < hair_depth - 1:
                    col = mix(col, h_lo, 0.45)
                c.set(x, y, col)
            else:
                col = hex_rgb("#F5EDE6")
                if y == hair_depth:
                    col = hex_rgb("#CBB2A2")  # soft hair shadow on neck/cheek
                elif 7 <= fx <= 12 and 17 <= y <= 23:
                    col = hex_rgb("#DEC8BA") if (9 <= fx <= 10 and 19 <= y <= 21) else hex_rgb("#FFF0E8")
                c.set(x, y, col)
    return c


def make_player_head_back():
    """Organic vertical chestnut hair locks at back of head."""
    h_hi, h_mid, h_lo, h_dark = hex_rgb("#B07444"), hex_rgb("#82522D"), hex_rgb("#5E391E"), hex_rgb("#3C2211")
    c = Canvas(32, 32, hex_rgb("#EFE0D5"))
    lock_bot = [
        27, 28, 28, 27, 26, 27, 28, 29, 28, 27, 28, 29, 29, 28, 27, 28,
        28, 27, 28, 29, 28, 27, 26, 27, 28, 29, 28, 27, 27, 28, 28, 27,
    ]
    strand_tone = [
        1, 2, 1, 0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 1, 2, 1,
        2, 1, 0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 1, 2, 1, 0,
    ]
    for x in range(32):
        bot = lock_bot[x]
        st = strand_tone[x]
        for y in range(bot):
            crown = max(0.0, 1.0 - abs(y - 5.5) / 5.5)
            if y == bot - 1:
                col = h_dark
            elif st == 2:
                col = mix(h_mid, h_hi, 0.35 + 0.55 * crown)
            elif st == 0:
                col = mix(h_lo, h_mid, 0.35 * crown)
            else:
                col = mix(h_mid, h_hi, 0.40 * crown)
            if y >= bot - 3 and y < bot - 1:
                col = mix(col, h_lo, 0.45)
            c.set(x, y, col)
        if bot < 32:
            c.blend(x, bot, hex_rgb("#B89886"), 0.5)
    return c


def make_player_head_top():
    """Tousled painterly hair crown with sweeping layered strands."""
    h_hi, h_mid, h_lo, h_dark = hex_rgb("#B67B4A"), hex_rgb("#82522D"), hex_rgb("#5B371D"), hex_rgb("#432714")
    c = Canvas(32, 32, h_mid)
    for y in range(32):
        for x in range(32):
            # Sweeping diagonal-curved hair locks across the crown (no rigid pinwheel)
            curve = math.sin(y * 0.22) * 2.2 + x
            strand = int(math.floor(curve / 2.6)) % 3
            edge = max(abs(x - 15.5), abs(y - 15.5)) / 15.5
            highlight = max(0.0, 1.0 - math.hypot(x - 13.0, y - 12.0) / 14.0)
            if strand == 0:
                col = mix(h_mid, h_hi, 0.25 + 0.65 * highlight)
            elif strand == 2:
                col = mix(h_lo, h_mid, 0.35 * highlight)
            else:
                col = mix(h_mid, h_hi, 0.35 * highlight)
            if edge > 0.85:
                col = mix(col, h_dark, 0.35)
            c.set(x, y, col)
    return c


def make_player_tunic(front=True):
    """Bright luminance-shaded adventurer tunic (multiplies cleanly with player `primary` slot!)."""
    hi, mid, lo, dark = hex_rgb("#FFFFFF"), hex_rgb("#E6E6EA"), hex_rgb("#B6B8C2"), hex_rgb("#747682")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            # Subtle fabric drape vertical shading
            dx = abs(x - 15.5) / 16.0
            fold = math.sin(x * 0.55) * 0.04
            v = 0.96 - 0.14 * dx * dx + fold - (0.08 if y > 24 else 0.0)
            # Linen weave micro-texture
            if (x + y) % 2 == 0:
                v += 0.02
            col = shade(hi, clamp(v, 0.55, 1.0))
            c.set(x, y, col)
    # Shoulder seam & collar trim
    c.hline(0, 32, 0, hi)
    c.hline(0, 32, 1, hi)
    c.hline(0, 32, 2, lo)
    # Side stitched seams
    c.vline(1, 2, 26, lo)
    c.vline(30, 2, 26, lo)
    if front:
        # Laced medieval V-neck opening at top center (rows 0..10, cols 11..21)
        for y in range(11):
            hw = max(1, 5 - y // 2)
            c.rect(16 - hw, y, 16 + hw, y + 1, hex_rgb("#686A74"))
            c.set(16 - hw - 1, y, hi)
            c.set(16 + hw, y, hi)
        # Cream laces crossing the V-neck
        for y in (3, 6, 9):
            c.hline(14, 18, y, hex_rgb("#F5F0E4"))
        # Diagonal leather adventurer baldric strap across chest (subtle warm-neutral tint)
        for y in range(3, 26):
            sx = 5 + int(y * 0.72)
            for dx in range(4):
                col = hex_rgb("#A8988A") if dx in (1, 2) else hex_rgb("#6E6058")
                c.set(sx + dx, y, col)
    else:
        # Back baldric strap + subtle cloak/pack harness lines
        for y in range(3, 26):
            sx = 23 - int(y * 0.72)
            for dx in range(4):
                col = hex_rgb("#A8988A") if dx in (1, 2) else hex_rgb("#6E6058")
                c.set(sx + dx, y, col)
        c.vline(15, 2, 25, lo)
        c.vline(16, 2, 25, hi)
    # Bottom tunic belt border (rows 26..31)
    c.rect(0, 26, 32, 31, hex_rgb("#887C72"))
    c.hline(0, 32, 26, hex_rgb("#5A5048"))
    c.hline(0, 32, 30, hex_rgb("#5A5048"))
    c.hline(0, 32, 31, hex_rgb("#C4C6CE"))
    if front:
        # Brass-toned belt buckle
        c.rect(13, 26, 19, 31, hex_rgb("#FFF0B8"))
        c.rect(15, 27, 17, 30, hex_rgb("#70645C"))
    return c


def make_player_tunic_side():
    hi, mid, lo = hex_rgb("#FFFFFF"), hex_rgb("#E2E2E8"), hex_rgb("#A6A8B4")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            v = 0.94 - 0.12 * abs(x - 15.5) / 16.0 + (0.02 if (x + y) % 2 == 0 else 0.0)
            c.set(x, y, shade(hi, v))
    c.vline(15, 0, 26, lo)
    c.vline(16, 0, 26, hi)
    c.rect(0, 26, 32, 31, hex_rgb("#887C72"))
    c.hline(0, 32, 26, hex_rgb("#5A5048"))
    c.hline(0, 32, 30, hex_rgb("#5A5048"))
    return c


def make_player_sleeve():
    """Upper arm sleeve with shoulder highlight, cloth drape, and folded cuff (slot: primary)."""
    hi, lo = hex_rgb("#FFFFFF"), hex_rgb("#9EA0AC")
    c = Canvas(32, 32, hex_rgb("#E8E8EE"))
    for y in range(32):
        for x in range(32):
            v = 0.98 - 0.12 * (y / 32.0) - 0.08 * abs(x - 15.5) / 16.0
            if (x + y) % 2 == 0:
                v += 0.02
            c.set(x, y, shade(hi, v))
    # Folded sleeve cuff along bottom 6 rows
    c.rect(0, 25, 32, 31, hex_rgb("#FFFFFF"))
    c.hline(0, 32, 24, lo)
    c.hline(0, 32, 25, hex_rgb("#7C7E88"))
    c.hline(0, 32, 31, lo)
    return c


def make_player_forearm():
    """Forearm (slot: skin) with wrapped leather bracer along lower half."""
    c = Canvas(32, 32, hex_rgb("#FAF6F2"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            if y < 14:
                c.set(x, y, shade(hex_rgb("#FFFFFF"), 0.98 - 0.10 * dx))
            else:
                # Leather adventurer wrist bracer
                strap = (y in (14, 15, 22, 23, 30, 31))
                col = hex_rgb("#926E58") if strap else hex_rgb("#B48C72")
                if x < 5 or x > 26:
                    col = shade(col, 0.85)
                c.set(x, y, col)
    c.hline(0, 32, 14, hex_rgb("#6A4C3C"))
    return c


def make_player_hand():
    """Fingerless leather adventurer glove on hand (slot: skin)."""
    c = Canvas(32, 32, hex_rgb("#FAF4EE"))
    # Upper glove cuff & knuckles
    c.rect(0, 0, 32, 18, hex_rgb("#A6826C"))
    c.hline(0, 32, 0, hex_rgb("#705444"))
    c.hline(0, 32, 17, hex_rgb("#684E3E"))
    for x in (6, 14, 22):
        c.rect(x, 12, x + 4, 15, hex_rgb("#CCA68E"))
    # Finger division lines on lower half
    for x in (8, 16, 24):
        c.vline(x, 19, 32, hex_rgb("#D2BCAE"))
    return c


def make_player_trouser(shin=False):
    """Textured adventurer trousers (slot: accent) with stitched seams & boot-top cuff on shin."""
    hi = hex_rgb("#FFFFFF")
    c = Canvas(32, 32, hex_rgb("#E2E2E8"))
    for y in range(32):
        for x in range(32):
            v = 0.94 - 0.14 * abs(x - 15.5) / 16.0 + (0.025 if (x + y) % 2 == 0 else 0.0)
            c.set(x, y, shade(hi, v))
    c.vline(2, 0, 32, hex_rgb("#9A9CA8"))
    c.vline(29, 0, 32, hex_rgb("#9A9CA8"))
    if shin:
        # Knee patch at top, leather boot cuff along bottom 10 rows
        c.rect(6, 0, 26, 7, hex_rgb("#CFD0DA"))
        c.hline(6, 26, 7, hex_rgb("#8C8E9A"))
        c.rect(0, 22, 32, 32, hex_rgb("#B2927A"))
        c.hline(0, 32, 21, hex_rgb("#6C5648"))
        c.hline(0, 32, 22, hex_rgb("#D4B49A"))
        c.hline(0, 32, 26, hex_rgb("#7A6252"))
    else:
        # Belt loop / pocket trim near top
        c.hline(0, 32, 0, hex_rgb("#8A8C98"))
        c.hline(0, 32, 1, hex_rgb("#FFFFFF"))
    return c


def make_player_boot(front=False):
    """Rich hand-painted rugged leather boot (slot: fixed #FFFFFF -> exact concept art leather!)."""
    hi, mid, lo, sole = hex_rgb("#A66F42"), hex_rgb("#7A4D2B"), hex_rgb("#54331B"), hex_rgb("#2C1B10")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            if y >= 25:
                col = sole if y > 26 else lo
            elif y <= 4:
                col = hi if y <= 2 else lo
            else:
                dx = abs(x - 15.5) / 16.0
                col = mix(hi, mid, min(1.0, dx + y / 38.0))
                if h2(x, y, 310) > 0.85:
                    col = mix(col, lo, 0.35)
            c.set(x, y, col)
    # Stitched toe cap & buckle strap
    if front:
        c.rect(5, 10, 27, 13, lo)
        c.rect(13, 9, 19, 14, hex_rgb("#DFBD60"))
        c.rect(15, 10, 17, 13, lo)
        c.hline(4, 28, 19, hi)
        c.hline(4, 28, 20, lo)
    else:
        c.hline(0, 32, 12, lo)
        c.hline(0, 32, 11, hi)
    return c


# =================================================================================================
# PART 3: 32x32 PAINTERLY GEAR / ITEM MODEL TEXTURES
# High-value luminance maps designed to multiply cleanly with ANY crafting material tier
# (Copper, Iron, Steel, Gravesteel, Warden, Oak, Pine, Leather, Wolf Leather, Ruby, Sapphire, Amethyst)!
# =================================================================================================

def make_gear_metal_blade(runic=False):
    """Beveled honed weapon blade with specular edge highlights and central fuller."""
    c = Canvas(32, 32, hex_rgb("#DFDFE6"))
    for y in range(32):
        for x in range(32):
            # Left/right gleaming sharp edges, darker bevel toward central fuller
            dx = abs(x - 15.5)
            if dx > 12.0:
                v = 1.00  # razor-bright honed edge
            elif dx > 9.0:
                v = 0.90
            elif dx > 3.0:
                v = 0.80 + 0.08 * math.sin(y * 0.45)
            elif dx > 1.2:
                v = 0.56  # crisp fuller shadow ridge
            else:
                v = 0.70  # fuller floor
            # Subtle forged metal grain
            v += (h2(x, y, 401) - 0.5) * 0.06
            # Diagonal metallic sheen
            if abs(((x + y) % 16) - 6) < 2 and dx > 3.5:
                v = min(1.0, v + 0.12)
            col = shade(hex_rgb("#FFFFFF"), clamp(v, 0.45, 1.0))
            c.set(x, y, col)
    if runic:
        # Glowing bright etched arcane runes down the center of Warden's Blade
        rune_core = hex_rgb("#FFFFFF")
        rune_edge = hex_rgb("#B898FF")
        for ry in (5, 12, 19, 25):
            for (dx, dy) in [(0, -2), (-1, -1), (1, -1), (-2, 0), (2, 0), (-1, 1), (1, 1), (0, 2)]:
                c.set(15 + dx, ry + dy, rune_edge)
                c.set(16 + dx, ry + dy, rune_edge)
            c.rect(15, ry - 1, 17, ry + 2, rune_core)
    return c


def make_gear_metal_guard():
    """Forged beveled metal crossguard / pommel / trim with central diamond rivet."""
    c = Canvas(32, 32, hex_rgb("#D8D8E0"))
    for y in range(32):
        for x in range(32):
            if y <= 2 or x <= 2:
                v = 1.0
            elif y >= 29 or x >= 29:
                v = 0.55
            elif y in (3, 28) or x in (3, 28):
                v = 0.72
            else:
                v = 0.86 + (h2(x, y, 410) - 0.5) * 0.08
            c.set(x, y, shade(hex_rgb("#FFFFFF"), v))
    # Central raised diamond ornament
    for dy in range(-5, 6):
        hw = 5 - abs(dy)
        for dx in range(-hw, hw + 1):
            col = hex_rgb("#FFFFFF") if (dx + dy <= 0) else hex_rgb("#9A9AA6")
            c.set(16 + dx, 16 + dy, col)
    return c


def make_gear_leather_grip():
    """Diagonal cross-wrapped leather grip / hide wrap with crisp stitched edges."""
    c = Canvas(32, 32, hex_rgb("#D4D0CC"))
    for y in range(32):
        for x in range(32):
            band = (x + y * 2) % 10
            if band == 0:
                v = 0.48  # deep leather wrap seam
            elif band == 1:
                v = 0.98  # sunlit leather ridge
            elif band == 2:
                v = 0.90
            elif band == 9:
                v = 0.64
            else:
                v = 0.78 + (h2(x, y, 420) - 0.5) * 0.08
            c.set(x, y, shade(hex_rgb("#FFFFFF"), v))
    return c


def make_gear_wood_grain():
    """Painterly wood grain for weapon hafts, bow limbs, and mage staves."""
    c = Canvas(32, 32, hex_rgb("#DCD8D2"))
    for y in range(32):
        for x in range(32):
            wave = math.sin((x + math.sin(y * 0.28) * 1.4) * 0.85) * 0.5 + 0.5
            v = 0.72 + 0.26 * wave + (h2(x, y, 430) - 0.5) * 0.06
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.55, 1.0)))
    # Subtle wood knot
    for dy in range(-3, 4):
        for dx in range(-2, 3):
            d = math.hypot(dx * 1.4, dy)
            if 1.5 < d < 2.8:
                c.blend(14 + dx, 14 + dy, hex_rgb("#84807C"), 0.55)
    return c


def make_gear_shield_face():
    """Reinforced planked fantasy shield face with central boss halo & iron-riveted border."""
    c = Canvas(32, 32, hex_rgb("#DCDCE0"))
    for y in range(32):
        for x in range(32):
            # Vertical shield boards
            if x % 8 == 0:
                v = 0.55
            elif x % 8 == 1:
                v = 0.96
            else:
                v = 0.82 + 0.10 * math.sin(y * 0.35 + x)
            # Outer beveled frame
            if x <= 2 or y <= 2:
                v = 0.98
            elif x >= 29 or y >= 29:
                v = 0.58
            elif x in (3, 28) or y in (3, 28):
                v = 0.50
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.45, 1.0)))
    # Corner rivets & central shield crest ring
    for (rx, ry) in [(5, 5), (26, 5), (5, 26), (26, 26)]:
        c.rect(rx, ry, rx + 2, ry + 2, hex_rgb("#FFFFFF"))
        c.set(rx + 1, ry + 1, hex_rgb("#787A84"))
    for y in range(32):
        for x in range(32):
            d = math.hypot(x - 15.5, y - 15.5)
            if 6.2 <= d <= 7.8:
                c.set(x, y, hex_rgb("#FFFFFF") if y < 16 else hex_rgb("#9496A2"))
    return c


def make_gear_armor_chest(front=True):
    """Stylized knight breastplate matching BlockQuest's Fighter armor in our concept art!"""
    c = Canvas(32, 32, hex_rgb("#E0E2E8"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            v = 0.96 - 0.22 * dx * dx - 0.10 * (y / 32.0)
            if x <= 1 or y <= 1:
                v = 0.98
            elif x >= 30 or y >= 30:
                v = 0.58
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.5, 1.0)))
    # Segmented armor lames & border bevel
    c.hline(2, 30, 2, hex_rgb("#6E707A"))
    c.hline(2, 30, 3, hex_rgb("#FFFFFF"))
    c.hline(2, 30, 21, hex_rgb("#686A74"))
    c.hline(2, 30, 22, hex_rgb("#FFFFFF"))
    c.hline(2, 30, 27, hex_rgb("#686A74"))
    c.hline(2, 30, 28, hex_rgb("#FFFFFF"))
    if front:
        # Raised beveled pectoral plates + central ridge + diamond emblem
        c.vline(15, 4, 21, hex_rgb("#FFFFFF"))
        c.vline(16, 4, 21, hex_rgb("#888C98"))
        # Diagonal chest bevels
        for i in range(9):
            c.set(4 + i, 14 + i // 2, hex_rgb("#808490"))
            c.set(27 - i, 14 + i // 2, hex_rgb("#808490"))
            c.set(4 + i, 13 + i // 2, hex_rgb("#FFFFFF"))
            c.set(27 - i, 13 + i // 2, hex_rgb("#FFFFFF"))
        # Shoulder rivets
        for (rx, ry) in [(4, 5), (26, 5), (4, 18), (26, 18)]:
            c.rect(rx, ry, rx + 2, ry + 2, hex_rgb("#FFFFFF"))
            c.set(rx + 1, ry + 1, hex_rgb("#747884"))
    else:
        # Backplate spine & straps
        c.vline(15, 4, 27, hex_rgb("#787C88"))
        c.vline(16, 4, 27, hex_rgb("#FFFFFF"))
        c.hline(3, 29, 12, hex_rgb("#747884"))
        c.hline(3, 29, 13, hex_rgb("#FFFFFF"))
    return c


def make_gear_armor_plate():
    """Beveled riveted plate panel for pauldrons, fauld, helm dome, greaves, and armored boots."""
    c = Canvas(32, 32, hex_rgb("#DFE1E8"))
    for y in range(32):
        for x in range(32):
            if x <= 1 or y <= 1:
                v = 1.0
            elif x >= 30 or y >= 30:
                v = 0.56
            elif x in (2, 29) or y in (2, 29):
                v = 0.68
            else:
                v = 0.90 - 0.14 * (y / 32.0) + (h2(x, y, 450) - 0.5) * 0.05
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.5, 1.0)))
    # Horizontal plate seam & corner rivets
    c.hline(3, 29, 15, hex_rgb("#747884"))
    c.hline(3, 29, 16, hex_rgb("#FFFFFF"))
    for (rx, ry) in [(4, 4), (26, 4), (4, 26), (26, 26)]:
        c.rect(rx, ry, rx + 2, ry + 2, hex_rgb("#FFFFFF"))
        c.set(rx + 1, ry + 1, hex_rgb("#707480"))
    return c


def make_gear_helm_front():
    """Knight helm brow-plate with cleanly spaced riveted trim & central ridge."""
    c = Canvas(32, 32, hex_rgb("#DFE1E8"))
    for y in range(32):
        for x in range(32):
            if x <= 1 or y <= 1:
                v = 1.0
            elif x >= 30 or y >= 30:
                v = 0.56
            elif x in (2, 29) or y in (2, 29):
                v = 0.68
            else:
                v = 0.90 - 0.14 * (y / 32.0) + (h2(x, y, 450) - 0.5) * 0.05
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.5, 1.0)))
    c.hline(3, 29, 20, hex_rgb("#707480"))
    c.hline(3, 29, 21, hex_rgb("#FFFFFF"))
    c.vline(15, 2, 29, hex_rgb("#FFFFFF"))
    c.vline(16, 2, 29, hex_rgb("#7E828E"))
    # Top corner rivets + clean brow band rivets
    for (rx, ry) in [(4, 4), (26, 4), (5, 24), (10, 24), (20, 24), (25, 24)]:
        c.rect(rx, ry, rx + 2, ry + 2, hex_rgb("#FFFFFF"))
        c.set(rx + 1, ry + 1, hex_rgb("#686C78"))
    return c


def make_gear_gem_facet():
    """Luminous faceted crystal gem texture with high-contrast jewel planes & bright specular gleam."""
    c = Canvas(32, 32, hex_rgb("#B8B8C8"))
    for y in range(32):
        for x in range(32):
            dx, dy = (x - 15.5) / 15.5, (y - 15.5) / 15.5
            d = abs(dx) + abs(dy)
            if d < 0.44:
                v = 0.96 - 0.14 * (dx + dy)  # bright luminous central table facet
            elif dx < 0 and dy < 0:
                v = 0.88  # sunlit top-left facet
            elif dx >= 0 and dy < 0:
                v = 0.72
            elif dx < 0 and dy >= 0:
                v = 0.64
            else:
                v = 0.44  # deep jewel shadow facet
            # Crisp white facet ridges
            if abs(d - 0.44) < 0.07:
                v = 1.00 if (dx + dy < 0.2) else 0.75
            elif abs(abs(dx) - abs(dy)) < 0.055 and d >= 0.44:
                v = min(1.0, v + 0.22)
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.38, 1.0)))
    # Crisp bright specular star glint on upper-left table edge
    c.rect(10, 9, 13, 12, hex_rgb("#FFFFFF"))
    c.hline(8, 15, 10, hex_rgb("#FFFFFF"))
    c.vline(11, 7, 14, hex_rgb("#FFFFFF"))
    c.rect(20, 19, 22, 21, hex_rgb("#E8ECFF"))
    return c


def make_gear_chain():
    """Interlocking rounded metallic chain links for rings, bands, and amulet chains."""
    c = Canvas(32, 32, hex_rgb("#686A74"))
    for y in range(32):
        for x in range(32):
            # Staggered vertical oval links (8px wide x 10px tall, half-offset every column)
            col_i = x // 8
            lx = x % 8
            ly = (y + (5 if col_i % 2 == 1 else 0)) % 10
            on_link = (lx in (2, 5) and 1 <= ly <= 8) or (ly in (1, 8) and 2 <= lx <= 5)
            inner_hi = (lx == 2 and 1 <= ly <= 7) or (ly == 1 and 2 <= lx <= 5)
            if on_link:
                v = 1.00 if inner_hi else 0.78
            elif (lx in (1, 6) and 2 <= ly <= 7):
                v = 0.46  # link shadow rim
            else:
                v = 0.62
            c.set(x, y, shade(hex_rgb("#FFFFFF"), v))
    return c


# =================================================================================================
# PART 4: 32x32 PAINTERLY CREATURE, NPC & DUMMY TEXTURES
# =================================================================================================

def make_bandit_face():
    """Scowling rogue face (slot: skin) with furrowed dark brows and fierce shadowed eyes."""
    c = Canvas(32, 32, hex_rgb("#F4ECE6"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            v = 0.98 - 0.14 * dx * dx - (0.12 if y < 8 else 0.0)
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.72, 1.0)))
    # Hood shadow along top rows
    c.rect(0, 0, 32, 8, hex_rgb("#B8ABA4"))
    c.hline(0, 32, 8, hex_rgb("#D2C4BC"))
    # Fierce angled eyebrows
    for i in range(7):
        y = 10 + i // 3
        c.rect(5 + i, y, 6 + i, y + 2, hex_rgb("#3C281E"))
        c.rect(26 - i, y, 27 - i, y + 2, hex_rgb("#3C281E"))
    # Narrow intense eyes
    for (ex, flip) in [(6, False), (21, True)]:
        c.rect(ex, 13, ex + 5, 17, hex_rgb("#FFFFFF"))
        ix = ex + (1 if not flip else 0)
        c.rect(ix, 13, ix + 4, 17, hex_rgb("#261E1A"))
        c.rect(ix + 1, 14, ix + 2, 15, hex_rgb("#F2F6FF"))
    # Subtle cheek scar
    for i in range(5):
        c.set(22 + i, 19 + i, hex_rgb("#C89688"))
    return c


def make_cloth_fold(stitched=False):
    """Weathered stitched cloth/hood/mask luminance map (works on any slot or fixed color)."""
    c = Canvas(32, 32, hex_rgb("#DCDCE0"))
    for y in range(32):
        for x in range(32):
            fold = math.sin(x * 0.45 + math.sin(y * 0.25)) * 0.08
            v = 0.88 + fold + (0.03 if (x + y) % 2 == 0 else -0.02)
            if y <= 1 or x <= 1:
                v = min(1.0, v + 0.10)
            elif y >= 30 or x >= 30:
                v = max(0.45, v - 0.22)
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.45, 1.0)))
    if stitched:
        for i in range(2, 30, 4):
            c.hline(i, i + 2, 3, hex_rgb("#787A84"))
            c.hline(i, i + 2, 28, hex_rgb("#787A84"))
    return c


def make_brute_face():
    """Fierce broad orc/ogre brute face (slot: skin #7A9A50) with heavy brow, glowing eyes & scar."""
    c = Canvas(32, 32, hex_rgb("#EEF0E8"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            v = 0.96 - 0.16 * dx * dx - 0.10 * (y / 32.0)
            if h2(x, y, 501) > 0.86:
                v -= 0.06
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.60, 1.0)))
    # Heavy protruding brow ridge
    c.rect(2, 6, 30, 11, hex_rgb("#9EA496"))
    c.hline(3, 29, 6, hex_rgb("#FFFFFF"))
    c.hline(2, 30, 11, hex_rgb("#5A6054"))
    # Glowing amber-red beast eyes under deep brow
    for ex in (6, 20):
        c.rect(ex, 12, ex + 6, 17, hex_rgb("#342822"))
        c.rect(ex + 1, 13, ex + 5, 16, hex_rgb("#FFE070"))
        c.rect(ex + 2, 14, ex + 4, 15, hex_rgb("#5A2218"))
    # Broad flat nose nostrils & grimacing mouth
    c.rect(12, 18, 15, 20, hex_rgb("#5C6454"))
    c.rect(17, 18, 20, 20, hex_rgb("#5C6454"))
    c.rect(8, 24, 24, 28, hex_rgb("#483830"))
    for tx in (10, 14, 18, 21):
        c.rect(tx, 25, tx + 2, 27, hex_rgb("#FFF8E0"))
    # Battle scar across left brow & cheek
    for i in range(9):
        c.set(22 - i // 2, 5 + i, hex_rgb("#687060"))
        c.set(23 - i // 2, 5 + i, hex_rgb("#FFFFFF"))
    return c


def make_brute_armor():
    """Rough patched leather & spiked iron brute harness (slot: primary)."""
    c = Canvas(32, 32, hex_rgb("#D4D4D8"))
    for y in range(32):
        for x in range(32):
            v = 0.86 - 0.16 * abs(x - 15.5) / 16.0 + (h2(x, y, 510) - 0.5) * 0.10
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.48, 1.0)))
    # Heavy X-straps across chest
    for i in range(32):
        for w in (-2, -1, 0, 1):
            col = hex_rgb("#FFFFFF") if w == -1 else (hex_rgb("#5A5C64") if w in (-2, 1) else hex_rgb("#9A9CA4"))
            c.set(i + w, i, col)
            c.set(31 - i + w, i, col)
    # Iron studs along straps & hem
    for (rx, ry) in [(6, 6), (24, 6), (15, 15), (6, 24), (24, 24)]:
        c.rect(rx, ry, rx + 3, ry + 3, hex_rgb("#FFFFFF"))
        c.set(rx + 2, ry + 2, hex_rgb("#646670"))
    c.rect(0, 27, 32, 32, hex_rgb("#787A82"))
    c.hline(0, 32, 27, hex_rgb("#FFFFFF"))
    return c


def make_skull_front(glowing=False):
    """Weathered dungeon skeleton skull face (slot: skin) with hollow sockets & grinning teeth."""
    c = Canvas(32, 32, hex_rgb("#F2EFEA"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = abs(y - 12.0) / 18.0
            v = 1.0 - 0.18 * dx * dx - 0.10 * dy + (h2(x, y, 520) - 0.5) * 0.06
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.55, 1.0)))
    # Brow cracks
    for (cx, cy) in [(9, 3), (10, 4), (10, 5), (11, 6), (22, 4), (21, 5), (21, 6)]:
        c.set(cx, cy, hex_rgb("#76727A"))
        c.set(cx + 1, cy, hex_rgb("#FFFFFF"))
    # Deep hollow eye sockets
    for ex in (5, 19):
        c.rect(ex, 10, ex + 8, 18, hex_rgb("#1E1A22"))
        c.hline(ex, ex + 8, 9, hex_rgb("#B2AEB8"))
        c.hline(ex, ex + 8, 18, hex_rgb("#FFFFFF"))
        if glowing:
            # Blazing spectral eye pupil (takes skin tint -> bright violet on Warden/Mage, jade on Acolyte)
            c.rect(ex + 2, 12, ex + 6, 16, hex_rgb("#FFFFFF"))
            c.rect(ex + 1, 13, ex + 7, 15, hex_rgb("#E2D4FF"))
    # Nasal cavity
    c.rect(14, 18, 18, 22, hex_rgb("#26222A"))
    c.hline(15, 17, 17, hex_rgb("#26222A"))
    # Cheekbone hollows
    c.rect(2, 21, 7, 25, hex_rgb("#B0ACB6"))
    c.rect(25, 21, 30, 25, hex_rgb("#B0ACB6"))
    # Grinning upper teeth row (rows 25..31)
    c.rect(7, 25, 25, 31, hex_rgb("#2A262E"))
    for tx in range(8, 24, 3):
        c.rect(tx, 25, tx + 2, 30, hex_rgb("#FFFFFF"))
        c.hline(tx, tx + 2, 29, hex_rgb("#C4C0CA"))
    return c


def make_bone_surface():
    """Aged cracked bone texture for skeletal limbs, ribs, spine, and skull sides."""
    c = Canvas(32, 32, hex_rgb("#EBE8E2"))
    for y in range(32):
        for x in range(32):
            v = 0.94 - 0.14 * abs(x - 15.5) / 16.0 + (h2(x, y, 525) - 0.5) * 0.08
            if y <= 2 or y >= 29:
                v = min(1.0, v + 0.08)  # brighter bone joint ends
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.55, 1.0)))
    for i in range(6):
        c.set(10 + i, 8 + i // 2, hex_rgb("#8C8890"))
        c.set(20 - i, 20 + i // 2, hex_rgb("#8C8890"))
    return c


def make_warden_armor(cape=False):
    """Ornate rune-carved boss gravesteel armor / tattered cape for The Bone Warden."""
    c = Canvas(32, 32, hex_rgb("#CACAE0"))
    for y in range(32):
        for x in range(32):
            if cape:
                fold = math.sin(x * 0.5) * 0.12
                v = 0.84 + fold - 0.12 * (y / 32.0)
            else:
                v = 0.90 - 0.16 * abs(x - 15.5) / 16.0
                if x <= 2 or y <= 2:
                    v = 1.0
                elif x >= 29 or y >= 29:
                    v = 0.50
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.45, 1.0)))
    # Glowing arcane boss runes
    glow = hex_rgb("#FFFFFF")
    if cape:
        # Ornate rune border along bottom cape hem
        c.hline(0, 32, 24, hex_rgb("#605C78"))
        c.hline(0, 32, 25, glow)
        for rx in range(4, 30, 6):
            c.rect(rx, 27, rx + 2, 29, glow)
    else:
        # Bold glowing diamond spectral sigil + corner runes on Bone Warden pauldrons
        for dy in range(-6, 7):
            hw = 6 - abs(dy)
            c.rect(15 - hw, 16 + dy, 17 - hw, 17 + dy, glow)
            c.rect(15 + hw, 16 + dy, 17 + hw, 17 + dy, glow)
        c.rect(14, 14, 18, 18, glow)
        c.rect(15, 15, 17, 17, hex_rgb("#968CE0"))
        for (rx, ry) in [(4, 4), (25, 4), (4, 25), (25, 25)]:
            c.rect(rx, ry, rx + 3, ry + 3, glow)
    return c


def make_wolf_fur(belly=False):
    """Layered painterly silver-white wolf fur texture (slot: fixed coat/belly color)."""
    c = Canvas(32, 32, hex_rgb("#F2F4F8"))
    for y in range(32):
        for x in range(32):
            # Directional jagged fur tufts running down/back
            wave = math.sin(x * 0.85 + (y // 4) * 1.9) * 0.09 + math.sin(x * 1.7 + y * 0.45) * 0.04
            tier = 0.09 if (y % 6 in (0, 1)) else (-0.09 if (y % 6 == 5) else 0.0)
            streak = (h2(x, y // 2, 541) - 0.5) * 0.09
            base = 0.96 if belly else 0.89
            v = base + wave + tier + streak + (h2(x, y, 540) - 0.5) * 0.05
            dark = hex_rgb("#B2B8C4") if belly else hex_rgb("#8C929E")
            light = hex_rgb("#FFFFFF") if belly else hex_rgb("#F2F4F8")
            c.set(x, y, mix(dark, light, clamp((v - 0.65) / 0.35, 0.0, 1.0)))
    return c


def make_wolf_face():
    """Fierce white/silver wolf front face with glowing ice-blue eyes & dark furrowed brows."""
    c = make_wolf_fur(belly=False)
    # Tapered bright white forehead blaze + dark charcoal eye-mask shading
    for y in range(2, 16):
        for x in range(2, 30):
            dist = abs(x - 15.5)
            if dist < max(1.6, 4.4 - (y - 2) * 0.22):
                c.blend(x, y, hex_rgb("#FFFFFF"), 0.82)
            elif y >= 8 + (x % 2) and dist < 13.5:
                c.blend(x, y, hex_rgb("#484E5A"), 0.60)
    # Deep charcoal brow/socket framing + glowing ice-blue predator eyes
    for (ex, flip) in [(4, False), (20, True)]:
        c.rect(ex, 11, ex + 8, 17, hex_rgb("#22252C"))
        c.rect(ex + 1, 12, ex + 7, 16, hex_rgb("#1E6EFF"))
        c.rect(ex + 2, 13, ex + 6, 15, hex_rgb("#5CE1FF"))
        px = ex + (4 if not flip else 3)
        c.rect(px, 13, px + 2, 15, hex_rgb("#14243E"))
        c.set(ex + (3 if not flip else 4), 12, hex_rgb("#FFFFFF"))
    # Pale feathered cheek & muzzle ruff along lower half
    for y in range(18, 32):
        for x in range(32):
            ruff = 18 + ((x * 3) % 3)
            if y >= ruff and 1 <= x <= 30:
                c.blend(x, y, hex_rgb("#F8FAFC"), 0.78)
    return c


def make_wolf_paw():
    """Silver-grey wolf lower leg blending into chunky paw with dark claw divisions."""
    c = make_wolf_fur(belly=False)
    c.rect(0, 21, 32, 32, hex_rgb("#C4C8D0"))
    for y in range(21, 32):
        shade_t = (y - 21) / 10.0
        for x in range(32):
            c.blend(x, y, hex_rgb("#787E8A"), 0.25 + 0.30 * shade_t)
    for cx in (7, 16, 25):
        c.rect(cx - 1, 22, cx + 1, 32, hex_rgb("#242830"))
        c.rect(cx - 3, 28, cx - 1, 32, hex_rgb("#D8DCE2"))  # toe ridge highlight
    return c


def make_npc_face(style="friendly"):
    """Expressive BlockQuest townsfolk, smith, and guard faces (slot: skin)."""
    c = Canvas(32, 32, hex_rgb("#F8F4F0"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 16.0) / 16.0
            v = 1.0 - 0.12 * dx * dx - 0.08 * max(0.0, dy)
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.72, 1.0)))
    # Subtle warm cheeks
    for (cx, cy) in [(7, 21), (24, 21)]:
        for dy in range(-2, 3):
            for dx in range(-2, 3):
                if dx * dx + dy * dy <= 5:
                    c.blend(cx + dx, cy + dy, hex_rgb("#FFD2C8"), 0.35)
    # Nose highlight & shadow
    c.rect(15, 16, 17, 20, hex_rgb("#FFFFFF"))
    c.hline(15, 17, 20, hex_rgb("#D6C0B4"))

    brow_col = hex_rgb("#5A3E28") if style != "bearded" else hex_rgb("#523622")
    for (ex, flip) in [(6, False), (21, True)]:
        if style == "guard":
            # Stern straight brow
            c.rect(ex - 1, 11, ex + 6, 13, brow_col)
        else:
            # Friendly arched brow
            c.rect(ex, 10, ex + 5, 12, brow_col)
        # Eyes
        c.rect(ex, 13, ex + 5, 19, hex_rgb("#FFFFFF"))
        ix = ex + (1 if not flip else 0)
        c.rect(ix, 13, ix + 4, 19, hex_rgb("#2A221E"))
        c.rect(ix + 1, 15, ix + 3, 18, hex_rgb("#4C3C30"))
        c.hline(ex, ex + 5, 13, hex_rgb("#1E1614"))
        c.rect(ix + 1, 14, ix + 3, 16, hex_rgb("#FFFFFF"))

    if style == "bearded":
        # Full sculpted Master Smith / elder beard (rows 21..32)
        b_hi, b_mid, b_lo = hex_rgb("#8C5E3A"), hex_rgb("#684326"), hex_rgb("#482C18")
        for y in range(21, 32):
            for x in range(3, 29):
                if y == 21 and (x < 6 or x > 25):
                    continue
                st = (x // 2) % 3
                col = b_hi if st == 0 else (b_lo if st == 2 else b_mid)
                if y >= 29:
                    col = mix(col, b_lo, 0.5)
                c.set(x, y, col)
        # Mustache & subtle smile peek
        c.rect(10, 21, 22, 23, b_hi)
        c.hline(13, 19, 24, hex_rgb("#B08072"))
    elif style == "guard":
        c.hline(12, 20, 24, hex_rgb("#9A7466"))
    else:
        # Warm friendly smile
        c.hline(12, 20, 24, hex_rgb("#A67A6C"))
        c.set(11, 23, hex_rgb("#B88C7E"))
        c.set(20, 23, hex_rgb("#B88C7E"))
    return c


def make_guard_tabard():
    """Crimson medieval Town Guard tabard with golden trim & shield crest (fixed #FFFFFF!)."""
    hi, mid, lo, dark = hex_rgb("#C9423A"), hex_rgb("#A83232"), hex_rgb("#7C2224"), hex_rgb("#541618")
    gold_hi, gold_mid, gold_lo = hex_rgb("#FFE478"), hex_rgb("#DFAF42"), hex_rgb("#9E7422")
    c = Canvas(32, 32, mid)
    for y in range(32):
        for x in range(32):
            v = 1.0 - 0.12 * abs(x - 15.5) / 16.0 + (0.03 if (x + y) % 2 == 0 else 0.0)
            c.set(x, y, shade(mid, v))
    # Gold border trim
    for i in range(32):
        c.set(0, i, dark)
        c.set(31, i, dark)
        c.set(1, i, gold_mid)
        c.set(30, i, gold_mid)
        c.set(2, i, gold_hi)
        c.set(29, i, gold_lo)
    c.hline(0, 32, 29, gold_hi)
    c.hline(0, 32, 30, gold_mid)
    c.hline(0, 32, 31, dark)
    # Waist belt across row 18..21
    c.rect(0, 18, 32, 22, hex_rgb("#4A3426"))
    c.rect(13, 18, 19, 22, gold_hi)
    c.rect(15, 19, 17, 21, hex_rgb("#4A3426"))
    # Central golden heraldic shield emblem (rows 5..15, cols 10..22)
    for y in range(5, 16):
        hw = 5 if y < 11 else max(0, 5 - (y - 10))
        for dx in range(-hw, hw + 1):
            x = 16 + dx
            if abs(dx) == hw or y == 5:
                col = gold_hi if (dx <= 0 or y == 5) else gold_lo
            else:
                col = gold_mid if (dx + y) % 2 == 0 else gold_hi
            c.set(x, y, col)
    return c


def make_npc_apron():
    """Craftsman/trader apron with stitched hem, waist tie, and front tool pocket."""
    c = make_cloth_fold(stitched=True)
    # Waist strap
    c.rect(0, 10, 32, 13, hex_rgb("#9698A2"))
    c.hline(0, 32, 10, hex_rgb("#686A74"))
    c.hline(0, 32, 12, hex_rgb("#FFFFFF"))
    # Front pocket (rows 17..26, cols 8..24)
    c.rect(8, 17, 24, 26, hex_rgb("#CECED6"))
    c.hline(8, 24, 17, hex_rgb("#686A74"))
    c.hline(8, 24, 18, hex_rgb("#FFFFFF"))
    c.vline(8, 17, 26, hex_rgb("#787A84"))
    c.vline(23, 17, 26, hex_rgb("#787A84"))
    c.hline(8, 24, 25, hex_rgb("#787A84"))
    return c


def make_npc_pack():
    """Strapped traveler's pack with leather flap, twin vertical straps, and buckles."""
    c = make_cloth_fold(stitched=False)
    # Top flap seam
    c.hline(0, 32, 10, hex_rgb("#5A5C66"))
    c.hline(0, 32, 11, hex_rgb("#FFFFFF"))
    # Twin vertical buckle straps
    for sx in (7, 21):
        c.rect(sx, 0, sx + 4, 32, hex_rgb("#90929C"))
        c.vline(sx, 0, 32, hex_rgb("#5A5C66"))
        c.vline(sx + 3, 0, 32, hex_rgb("#5A5C66"))
        c.rect(sx, 11, sx + 4, 15, hex_rgb("#FFF4C2"))
        c.rect(sx + 1, 12, sx + 3, 14, hex_rgb("#686A74"))
    return c


def make_hat_weave():
    """Woven straw/felt hat texture with decorative ribbon band near rim."""
    c = Canvas(32, 32, hex_rgb("#E2E0DC"))
    for y in range(32):
        for x in range(32):
            v = 0.88 + (0.08 if ((x // 2 + y // 2) % 2 == 0) else -0.06)
            if 22 <= y <= 26:
                v = 0.62 if y in (22, 26) else 0.72  # hatband ribbon
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.5, 1.0)))
    return c


def make_robe(front=True):
    """Ornate draped caster/priest/guildmaster robe with vertical pleats & embroidered hem."""
    c = Canvas(32, 32, hex_rgb("#E4E4EC"))
    for y in range(32):
        for x in range(32):
            pleat = math.sin(x * 0.65) * 0.08
            v = 0.90 + pleat - 0.08 * (y / 32.0)
            if (x + y) % 2 == 0:
                v += 0.02
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.55, 1.0)))
    if front:
        # Central vertical ceremonial embroidery strip
        c.rect(13, 0, 19, 32, hex_rgb("#C4C4D2"))
        c.vline(13, 0, 32, hex_rgb("#FFFFFF"))
        c.vline(18, 0, 32, hex_rgb("#FFFFFF"))
        for ry in range(3, 30, 5):
            c.rect(15, ry, 17, ry + 2, hex_rgb("#FFFFFF"))
    # Ornate lower hem trim
    c.hline(0, 32, 27, hex_rgb("#787A88"))
    c.hline(0, 32, 28, hex_rgb("#FFFFFF"))
    c.hline(0, 32, 30, hex_rgb("#FFFFFF"))
    return c


def make_stole():
    """Embroidered ceremonial stole with repeating diamond runes (slot: accent)."""
    c = Canvas(32, 32, hex_rgb("#EAEAEF"))
    for y in range(32):
        for x in range(32):
            if x <= 2 or x >= 29:
                v = 0.65
            elif x in (3, 28):
                v = 1.0
            else:
                v = 0.86
            c.set(x, y, shade(hex_rgb("#FFFFFF"), v))
    for cy in (6, 16, 26):
        for dy in range(-3, 4):
            hw = 3 - abs(dy)
            c.hline(16 - hw, 16 + hw + 1, cy + dy, hex_rgb("#FFFFFF"))
    return c


def make_hair_cap():
    """Smooth layered hair cap luminance texture (works with any villager hair color)."""
    c = Canvas(32, 32, hex_rgb("#DFDFDF"))
    for y in range(32):
        for x in range(32):
            st = (x // 3) % 3
            crown = max(0.0, 1.0 - abs(y - 8.0) / 14.0)
            v = (0.98 if st == 0 else (0.76 if st == 2 else 0.88)) * (0.85 + 0.15 * crown)
            if y >= 29:
                v *= 0.72
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.5, 1.0)))
    return c


def make_dummy_burlap():
    """Coarse stitched burlap sackcloth with patch seams for training dummies."""
    c = Canvas(32, 32, hex_rgb("#DCD8D0"))
    for y in range(32):
        for x in range(32):
            weave = 0.08 if ((x % 2 == 0) ^ (y % 2 == 0)) else -0.05
            v = 0.86 + weave + (h2(x, y, 560) - 0.5) * 0.08
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.52, 1.0)))
    # Cross-stitched seam down center & patch square
    c.vline(15, 0, 32, hex_rgb("#78746C"))
    for sy in range(2, 31, 4):
        c.hline(13, 18, sy, hex_rgb("#5C5850"))
    c.rect(20, 6, 29, 15, hex_rgb("#C4BEB4"))
    c.hline(20, 29, 6, hex_rgb("#68645C"))
    c.hline(20, 29, 14, hex_rgb("#68645C"))
    c.vline(20, 6, 15, hex_rgb("#68645C"))
    c.vline(28, 6, 15, hex_rgb("#68645C"))
    return c


def make_dummy_target():
    """Painted archery bullseye (concentric crimson & warm cream rings; fixed #FFFFFF!)."""
    red, red_lo = hex_rgb("#D8382C"), hex_rgb("#A62620")
    cream, cream_lo = hex_rgb("#F4ECD8"), hex_rgb("#CFC4AC")
    c = Canvas(32, 32, red)
    for y in range(32):
        for x in range(32):
            d = math.hypot(x - 15.5, y - 15.5)
            ring = int(d / 3.4) % 2
            col = (red if ring == 0 else cream)
            if y > 16:
                col = mix(col, red_lo if ring == 0 else cream_lo, 0.25)
            c.set(x, y, col)
    return c


# =================================================================================================
# PART 5: CHARACTER, NPC & MOB TEXTURE VARIATIONS (32x32)
# Gives every town NPC and dungeon/wilderness mob its own distinct personality, plus extra player
# hairstyles, faces, class outfits, and creature variants ready in the Editor's Textures panel.
# =================================================================================================

HAIR_PALETTES = {
    "chestnut": ("#B07444", "#82522D", "#5E391E", "#3C2211"),
    "blonde":   ("#FFE28A", "#DFB552", "#B08430", "#76531A"),
    "silver":   ("#F4F6FA", "#C4CAD6", "#8F97A8", "#586070"),
    "raven":    ("#6A6E7E", "#40434E", "#282A33", "#16171E"),
    "auburn":   ("#DC7644", "#A84A24", "#783016", "#4C1C0C"),
}


def make_styled_head_front(hair="chestnut", glasses=False, scar=False, freckles=False,
                           beard=None, eyelashes=False, smile=False, spiky=False):
    """Parameterised 32x32 painterly hero/NPC face (slot: skin) with rich visual variety."""
    c = Canvas(32, 32, hex_rgb("#F7F3EE"))
    for y in range(32):
        for x in range(32):
            dx = abs(x - 15.5) / 16.0
            dy = (y - 16.0) / 16.0
            v = 1.0 - 0.12 * dx * dx - 0.08 * max(0.0, dy)
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.72, 1.0)))
    # Warm cheeks
    for (cx, cy) in [(8, 21), (23, 21)]:
        for dy in range(-2, 3):
            for dx in range(-2, 3):
                if dx * dx + dy * dy <= 5:
                    c.blend(cx + dx, cy + dy, hex_rgb("#FFD4CC"), 0.35)
    if freckles:
        for (fx, fy) in [(6, 20), (8, 21), (10, 20), (21, 20), (23, 21), (25, 20)]:
            c.set(fx, fy, hex_rgb("#B67B62"))
    # Nose
    c.rect(15, 16, 17, 20, hex_rgb("#FFFFFF"))
    c.hline(15, 17, 20, hex_rgb("#D8C4B8"))
    # Mouth
    if smile:
        c.hline(12, 20, 24, hex_rgb("#A67A6C"))
        c.set(11, 23, hex_rgb("#B88C7E"))
        c.set(20, 23, hex_rgb("#B88C7E"))
    else:
        c.hline(13, 19, 24, hex_rgb("#A87E70"))
        c.hline(14, 18, 25, hex_rgb("#E8D8CE"))

    h_hi, h_mid, h_lo, h_dark = [hex_rgb(k) for k in HAIR_PALETTES[hair]]
    brow_col = h_lo if hair != "silver" else h_mid
    for (ex, flip) in [(6, False), (21, True)]:
        c.rect(ex - (1 if scar else 0), 10, ex + 5 + (1 if scar else 0), 12, brow_col)
        c.rect(ex, 13, ex + 5, 19, hex_rgb("#FFFFFF"))
        ix = ex + (1 if not flip else 0)
        c.rect(ix, 13, ix + 4, 19, hex_rgb("#2C221E"))
        c.rect(ix + 1, 15, ix + 3, 18, hex_rgb("#4E392C"))
        c.hline(ex, ex + 5, 13, hex_rgb("#1E1614"))
        if eyelashes:
            c.set(ex - 1 if not flip else ex + 5, 13, hex_rgb("#1E1614"))
            c.set(ex - 1 if not flip else ex + 5, 14, hex_rgb("#3C2C26"))
        c.rect(ix + 1, 14, ix + 3, 16, hex_rgb("#FFFFFF"))
        c.set(ix + 3, 17, hex_rgb("#D4DCE8"))

    if glasses:
        frame, glint = hex_rgb("#4C443C"), hex_rgb("#E8F6FF")
        for gx in (4, 19):
            c.hline(gx, gx + 9, 12, frame)
            c.hline(gx, gx + 9, 19, frame)
            c.vline(gx, 12, 20, frame)
            c.vline(gx + 8, 12, 20, frame)
            c.set(gx + 1, 13, glint)
        c.hline(13, 19, 15, frame)  # nose bridge

    if scar:
        for i in range(7):
            c.set(22 + i // 2, 16 + i, hex_rgb("#B87064"))
            c.set(23 + i // 2, 16 + i, hex_rgb("#FFF0E8"))

    if beard == "stubble":
        for y in range(23, 31):
            for x in range(4, 28):
                if (x + y) % 2 == 0 and not (12 <= x <= 19 and y == 24):
                    c.blend(x, y, h_lo, 0.32)
    elif beard == "goatee":
        c.rect(11, 21, 21, 23, h_mid)
        c.rect(11, 25, 21, 31, h_mid)
        for x in range(11, 21, 2):
            c.vline(x, 25, 31, h_hi)
        c.hline(12, 20, 30, h_dark)
    elif beard == "mustache":
        c.rect(9, 21, 23, 24, h_mid)
        c.hline(10, 22, 21, h_hi)
        c.set(8, 22, h_lo)
        c.set(23, 22, h_lo)
    elif beard == "elder":
        for y in range(21, 32):
            for x in range(3, 29):
                if y == 21 and (x < 6 or x > 25):
                    continue
                st = (x // 2) % 3
                col = h_hi if st == 0 else (h_lo if st == 2 else h_mid)
                c.set(x, y, col)
        c.rect(10, 21, 22, 23, h_hi)
        c.hline(13, 19, 24, hex_rgb("#B08072"))

    # Hair bangs
    if spiky:
        bang_y = [
            15, 14, 12, 10, 11, 12, 9, 7, 9, 11, 12, 10, 8, 9, 11, 10,
            8, 7, 9, 11, 10, 8, 9, 11, 12, 10, 9, 11, 12, 13, 14, 15,
        ]
    elif eyelashes:
        # Side-swept fringe
        bang_y = [
            16, 15, 14, 13, 12, 11, 10, 10, 9, 9, 8, 8, 7, 7, 6, 7,
            8, 8, 9, 9, 10, 10, 11, 11, 12, 13, 14, 15, 16, 17, 18, 18,
        ]
    else:
        bang_y = [
            14, 13, 11, 9, 8, 9, 10, 9, 8, 7, 8, 9, 10, 10, 9, 8,
            8, 9, 10, 9, 8, 7, 8, 9, 9, 8, 9, 10, 11, 12, 13, 14,
        ]
    for x in range(32):
        by = bang_y[x]
        for y in range(by):
            strand = (x // 2) % 3
            if y == by - 1:
                col = h_dark
            elif y <= 2:
                col = h_hi if strand != 2 else h_mid
            elif strand == 0:
                col = mix(h_mid, h_hi, 0.55)
            elif strand == 2:
                col = h_lo
            else:
                col = h_mid
            c.set(x, y, col)
        if by < 31:
            c.blend(x, by, hex_rgb("#B89A88"), 0.42)
    return c


def make_hair_recolor(hair="blonde", side="back"):
    """Smooth vertical hair locks for side/back/top in blonde, silver, raven, or auburn."""
    h_hi, h_mid, h_lo, h_dark = [hex_rgb(k) for k in HAIR_PALETTES[hair]]
    if side == "top":
        c = Canvas(32, 32, h_mid)
        for y in range(32):
            for x in range(32):
                curve = math.sin(y * 0.22) * 2.2 + x
                strand = int(math.floor(curve / 2.6)) % 3
                edge = max(abs(x - 15.5), abs(y - 15.5)) / 15.5
                hl = max(0.0, 1.0 - math.hypot(x - 13.0, y - 12.0) / 14.0)
                col = mix(h_mid, h_hi, 0.25 + 0.65 * hl) if strand == 0 else (mix(h_lo, h_mid, 0.35 * hl) if strand == 2 else mix(h_mid, h_hi, 0.35 * hl))
                if edge > 0.85:
                    col = mix(col, h_dark, 0.35)
                c.set(x, y, col)
        return c
    c = Canvas(32, 32, hex_rgb("#F4ECE5"))
    lock_bot = [
        14, 14, 13, 14, 15, 16, 16, 17, 16, 17, 19, 20, 22, 23, 24, 24,
        25, 26, 26, 25, 26, 27, 27, 26, 27, 28, 28, 27, 28, 28, 27, 27,
    ] if side != "back" else [
        27, 28, 28, 27, 26, 27, 28, 29, 28, 27, 28, 29, 29, 28, 27, 28,
        28, 27, 28, 29, 28, 27, 26, 27, 28, 29, 28, 27, 27, 28, 28, 27,
    ]
    strand_tone = [1, 2, 1, 0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 1, 2, 1, 2, 1, 0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 1, 2, 1, 0]
    for x in range(32):
        fx = x if side != "right" else (31 - x)
        bot = lock_bot[fx]
        st = strand_tone[fx]
        for y in range(bot):
            crown = max(0.0, 1.0 - abs(y - 5.5) / 5.5)
            if y == bot - 1:
                col = h_dark
            elif st == 2:
                col = mix(h_mid, h_hi, 0.35 + 0.55 * crown)
            elif st == 0:
                col = mix(h_lo, h_mid, 0.35 * crown)
            else:
                col = mix(h_mid, h_hi, 0.40 * crown)
            if y >= bot - 3 and y < bot - 1:
                col = mix(col, h_lo, 0.45)
            c.set(x, y, col)
        if bot < 32:
            c.blend(x, bot, hex_rgb("#B89886"), 0.45)
    return c


def make_gambeson(front=True):
    """Quilted diamond-stitched Fighter gambeson (slot: primary luminance map)."""
    c = Canvas(32, 32, hex_rgb("#E4E4EA"))
    for y in range(32):
        for x in range(32):
            d1 = (x + y) % 8
            d2 = (x - y) % 8
            if d1 == 0 or d2 == 0:
                v = 0.62  # crisp diamond quilting seam
            elif d1 == 1 or d2 == 1:
                v = 1.00  # puffed diamond highlight
            else:
                v = 0.88 - 0.10 * abs(x - 15.5) / 16.0
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.5, 1.0)))
    # Reinforced shoulder yoke & heavy buckled belt
    c.rect(0, 0, 32, 4, hex_rgb("#FFFFFF"))
    c.hline(0, 32, 4, hex_rgb("#686A74"))
    c.rect(0, 25, 32, 31, hex_rgb("#7A7068"))
    c.hline(0, 32, 25, hex_rgb("#4C4642"))
    c.hline(0, 32, 30, hex_rgb("#4C4642"))
    if front:
        c.vline(15, 4, 25, hex_rgb("#5A5C66"))
        c.vline(16, 4, 25, hex_rgb("#FFFFFF"))
        for by in (8, 14, 20):
            c.rect(13, by, 19, by + 2, hex_rgb("#C4BEBA"))
        c.rect(13, 25, 19, 31, hex_rgb("#FFF0B8"))
        c.rect(15, 26, 17, 30, hex_rgb("#605852"))
    return c


def make_mage_tunic(front=True):
    """Ornate arcane Mage tunic with runic collar trim, sash & belt potion vials (slot: primary)."""
    c = Canvas(32, 32, hex_rgb("#E2E2EC"))
    for y in range(32):
        for x in range(32):
            v = 0.92 - 0.14 * abs(x - 15.5) / 16.0 + math.sin(x * 0.5) * 0.04
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.55, 1.0)))
    # Arcane trim sash & belt
    c.rect(0, 25, 32, 30, hex_rgb("#FFFFFF"))
    c.hline(0, 32, 25, hex_rgb("#6C6E80"))
    c.hline(0, 32, 29, hex_rgb("#6C6E80"))
    if front:
        # Deep ornate arcane V-lapels
        for y in range(14):
            hw = max(1, 6 - y // 2)
            c.rect(16 - hw, y, 16 + hw, y + 1, hex_rgb("#5A5C70"))
            c.rect(16 - hw - 2, y, 16 - hw, y + 1, hex_rgb("#FFFFFF"))
            c.rect(16 + hw, y, 16 + hw + 2, y + 1, hex_rgb("#FFFFFF"))
        # Central arcane diamond & belt vials
        c.rect(14, 15, 18, 25, hex_rgb("#FFFFFF"))
        c.rect(15, 17, 17, 23, hex_rgb("#A6A8BE"))
        c.rect(5, 24, 9, 30, hex_rgb("#9EE8FF"))   # mana vial
        c.rect(6, 23, 8, 25, hex_rgb("#FFFFFF"))
        c.rect(23, 24, 27, 30, hex_rgb("#FFAEAE"))  # health vial
        c.rect(24, 23, 26, 25, hex_rgb("#FFFFFF"))
    else:
        c.rect(14, 2, 18, 25, hex_rgb("#FFFFFF"))
        for ry in (6, 12, 18):
            c.rect(15, ry, 17, ry + 2, hex_rgb("#7A7C92"))
    return c


def make_healer_tunic(front=True):
    """Healer vestment with layered shawl collar, sunburst medallion & braided cord belt."""
    c = Canvas(32, 32, hex_rgb("#E8E8EE"))
    for y in range(32):
        for x in range(32):
            v = 0.94 - 0.12 * abs(x - 15.5) / 16.0 + (0.02 if (x + y) % 2 == 0 else 0.0)
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.58, 1.0)))
    # Layered shawl over shoulders
    c.rect(0, 0, 32, 9, hex_rgb("#FFFFFF"))
    c.hline(0, 32, 9, hex_rgb("#888A98"))
    # Braided cord belt
    for x in range(32):
        c.rect(x, 25, x + 1, 29, hex_rgb("#FFFFFF") if (x // 2) % 2 == 0 else hex_rgb("#AEAEB8"))
    c.hline(0, 32, 25, hex_rgb("#707280"))
    c.hline(0, 32, 29, hex_rgb("#707280"))
    if front:
        # Radiant cross/sunburst emblem on chest
        c.rect(14, 11, 18, 23, hex_rgb("#FFFFFF"))
        c.rect(10, 15, 22, 19, hex_rgb("#FFFFFF"))
        c.rect(15, 12, 17, 22, hex_rgb("#FFF0B0"))
        c.rect(11, 16, 21, 18, hex_rgb("#FFF0B0"))
    return c


def make_ranger_tunic(front=True):
    """Stitched leather Ranger jerkin with quiver strap, chest buckles & belt pouches."""
    c = Canvas(32, 32, hex_rgb("#DAD8D4"))
    for y in range(32):
        for x in range(32):
            v = 0.88 - 0.14 * abs(x - 15.5) / 16.0 + (h2(x, y, 601) - 0.5) * 0.08
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.5, 1.0)))
    # Vertical leather seam panels
    for sx in (6, 25):
        c.vline(sx, 0, 26, hex_rgb("#646260"))
        c.vline(sx + 1, 0, 26, hex_rgb("#FFFFFF"))
    # Diagonal quiver strap
    for y in range(0, 26):
        sx = (24 - int(y * 0.72)) if front else (4 + int(y * 0.72))
        c.rect(sx, y, sx + 4, y + 1, hex_rgb("#7A726A"))
        c.set(sx + 1, y, hex_rgb("#C4BCB4"))
    c.rect(0, 25, 32, 31, hex_rgb("#6E665E"))
    if front:
        for py in (7, 13, 19):
            c.rect(12, py, 20, py + 2, hex_rgb("#8A827A"))
            c.rect(15, py, 17, py + 2, hex_rgb("#FFF2C0"))
        # Belt pouches
        c.rect(3, 24, 10, 31, hex_rgb("#B2A69A"))
        c.hline(3, 10, 26, hex_rgb("#5A544E"))
        c.rect(22, 24, 29, 31, hex_rgb("#B2A69A"))
        c.hline(22, 29, 26, hex_rgb("#5A544E"))
    return c


def make_chainmail():
    """Interlocking medieval chainmail mesh (luminance map for armor sleeves/underlayers)."""
    c = Canvas(32, 32, hex_rgb("#9698A4"))
    for y in range(32):
        for x in range(32):
            ox = 2 if (y // 2) % 2 == 1 else 0
            lx = (x + ox) % 4
            ly = y % 2
            if ly == 0 and lx in (1, 2):
                v = 1.00 if lx == 1 else 0.86
            elif ly == 1 and lx in (0, 3):
                v = 0.76
            else:
                v = 0.48
            c.set(x, y, shade(hex_rgb("#FFFFFF"), v))
    return c


def make_quilted_vest():
    """Buttoned merchant/villager waistcoat with crisp white shirt collar & brass buttons."""
    c = Canvas(32, 32, hex_rgb("#E2E2E8"))
    for y in range(32):
        for x in range(32):
            v = 0.92 - 0.12 * abs(x - 15.5) / 16.0 + (0.02 if (x + y) % 2 == 0 else 0.0)
            c.set(x, y, shade(hex_rgb("#FFFFFF"), clamp(v, 0.55, 1.0)))
    # White V-shirt peek at collar
    for y in range(9):
        hw = max(1, 5 - y // 2)
        c.rect(16 - hw, y, 16 + hw, y + 1, hex_rgb("#FFFFFF"))
    # Central placket & buttons
    c.vline(15, 9, 29, hex_rgb("#747682"))
    c.vline(16, 9, 29, hex_rgb("#FFFFFF"))
    for by in (12, 17, 22, 27):
        c.rect(14, by, 16, by + 2, hex_rgb("#FFF0B0"))
    # Pocket flaps
    c.rect(4, 21, 11, 24, hex_rgb("#B6B8C4"))
    c.hline(4, 11, 21, hex_rgb("#6C6E7A"))
    c.rect(21, 21, 28, 24, hex_rgb("#B6B8C4"))
    c.hline(21, 28, 21, hex_rgb("#6C6E7A"))
    return c


def make_overalls():
    """Farmhand strapped overalls over shirt with brass clasps & chest pocket."""
    c = Canvas(32, 32, hex_rgb("#EAE8E2"))
    for y in range(32):
        for x in range(32):
            v = 0.95 - 0.08 * abs(x - 15.5) / 16.0
            c.set(x, y, shade(hex_rgb("#FFFFFF"), v))
    # Overall bib & vertical straps (darker denim-tone luminance)
    c.rect(5, 0, 10, 13, hex_rgb("#969AA8"))
    c.rect(22, 0, 27, 13, hex_rgb("#969AA8"))
    c.rect(3, 12, 29, 32, hex_rgb("#9CA0AE"))
    c.hline(3, 29, 12, hex_rgb("#626674"))
    c.hline(3, 29, 13, hex_rgb("#CFD2DC"))
    # Brass overall clasps
    c.rect(6, 11, 9, 14, hex_rgb("#FFE88A"))
    c.rect(23, 11, 26, 14, hex_rgb("#FFE88A"))
    # Front bib pocket
    c.rect(11, 16, 21, 24, hex_rgb("#888C9A"))
    c.hline(11, 21, 16, hex_rgb("#5A5E6C"))
    c.hline(11, 21, 23, hex_rgb("#5A5E6C"))
    return c


def make_guild_robe():
    """Crested Guildmaster coat with gold lapels & sword-and-shield guild crest."""
    c = make_robe(front=True)
    # Ornate bright lapels framing chest
    for y in range(14):
        hw = max(2, 7 - y // 2)
        c.rect(16 - hw, y, 16 - hw + 2, y + 1, hex_rgb("#FFFFFF"))
        c.rect(16 + hw - 2, y, 16 + hw, y + 1, hex_rgb("#FFFFFF"))
    # Crest diamond on chest
    for dy in range(-4, 5):
        hw = 4 - abs(dy)
        c.hline(16 - hw, 16 + hw + 1, 17 + dy, hex_rgb("#FFFFFF"))
    return c


def make_bandit_face_variant(kind="eyepatch"):
    """Bandit face variants: scarred eyepatch cutthroat or war-painted keen-eyed archer."""
    c = make_bandit_face()
    if kind == "eyepatch":
        # Single crisp diagonal leather eyepatch strap from upper-left brow across right eye to temple
        for x in range(0, 32):
            sy = int(round(4 + x * 0.42))
            if 0 <= sy < 31:
                c.rect(x, sy, x + 1, sy + 2, hex_rgb("#34241E"))
        c.rect(20, 12, 27, 19, hex_rgb("#261A16"))
        c.hline(20, 27, 12, hex_rgb("#5A4236"))
        c.hline(20, 27, 18, hex_rgb("#483228"))
    elif kind == "archer":
        # Dark woodland war-paint streaks under eyes + dark headband
        c.rect(0, 5, 32, 9, hex_rgb("#545C46"))
        c.hline(0, 32, 5, hex_rgb("#7C8868"))
        c.rect(5, 18, 12, 20, hex_rgb("#4A5240"))
        c.rect(20, 18, 27, 20, hex_rgb("#4A5240"))
    return c


def make_bandit_jerkin(archer=False):
    """Ragged patched bandit vest (melee: tucked dagger & patches; archer: shoulder pad & strap)."""
    c = make_cloth_fold(stitched=True)
    # Belt & buckle
    c.rect(0, 25, 32, 31, hex_rgb("#686058"))
    c.rect(13, 25, 19, 31, hex_rgb("#E2D6B8"))
    c.rect(15, 26, 17, 30, hex_rgb("#58504A"))
    if archer:
        # Reinforced bow-shoulder pad & diagonal quiver strap
        c.rect(0, 0, 13, 10, hex_rgb("#B2B2BA"))
        c.hline(0, 13, 9, hex_rgb("#5A5C64"))
        for y in range(2, 25):
            sx = 4 + int(y * 0.8)
            c.rect(sx, y, sx + 4, y + 1, hex_rgb("#827870"))
            c.set(sx + 1, y, hex_rgb("#CFC6BE"))
    else:
        # Rough stitched leather patch & dagger hilt tucked in waist
        c.rect(4, 7, 13, 16, hex_rgb("#B4ACA4"))
        c.hline(4, 13, 7, hex_rgb("#56504A"))
        c.hline(4, 13, 15, hex_rgb("#56504A"))
        c.vline(4, 7, 16, hex_rgb("#56504A"))
        c.vline(12, 7, 16, hex_rgb("#56504A"))
        # Tucked dagger at right hip
        c.rect(22, 18, 25, 25, hex_rgb("#8A7A68"))
        c.hline(20, 27, 22, hex_rgb("#FFFFFF"))
    return c


def make_brute_warpaint_face():
    """Tribal ash-painted Brute variant with crimson eyes & bone-white war stripes."""
    c = make_brute_face()
    paint = hex_rgb("#FFFFFF")
    # Jagged white war-paint stripes across brow and cheeks
    for x in (4, 5, 26, 27):
        c.vline(x, 18, 25, paint)
    for x in (8, 9, 22, 23):
        c.vline(x, 19, 24, paint)
    c.hline(6, 26, 8, paint)
    # Fierce crimson eyes
    for ex in (6, 20):
        c.rect(ex + 1, 13, ex + 5, 16, hex_rgb("#FF6A48"))
        c.rect(ex + 2, 14, ex + 4, 15, hex_rgb("#FFF0A0"))
    return c


def make_brute_skull_armor():
    """Brute battle harness with a bolted trophy skull emblem in the center."""
    c = make_brute_armor()
    # Miniature trophy skull bolted to chest center
    c.rect(12, 10, 20, 18, hex_rgb("#FFFFFF"))
    c.rect(13, 18, 19, 21, hex_rgb("#DFDFDF"))
    c.rect(13, 13, 15, 16, hex_rgb("#2C2826"))
    c.rect(17, 13, 19, 16, hex_rgb("#2C2826"))
    c.set(15, 17, hex_rgb("#2C2826"))
    c.set(16, 17, hex_rgb("#2C2826"))
    return c


def make_skull_variant(kind="archer"):
    """Distinct skulls for Skeleton Archer, Bone Mage, Grave Acolyte, and The Bone Warden."""
    c = make_skull_front(glowing=(kind != "archer"))
    if kind == "archer":
        # Battle-cracked archer skull with dark tattered headband & one cracked socket
        c.rect(0, 4, 32, 8, hex_rgb("#685A52"))
        c.hline(0, 32, 4, hex_rgb("#96867A"))
        for i in range(6):
            c.set(22 + i // 2, 18 + i, hex_rgb("#423A3E"))
    elif kind == "mage":
        # Carved arcane forehead sigil + blazing eye cores
        for (x, y) in [(15, 3), (16, 3), (14, 4), (17, 4), (13, 5), (18, 5), (14, 6), (17, 6), (15, 7), (16, 7)]:
            c.set(x, y, hex_rgb("#FFFFFF"))
        c.rect(15, 4, 17, 7, hex_rgb("#B8F0FF"))
    elif kind == "acolyte":
        # Ritual vertical paint bars & mossy patches
        c.vline(15, 2, 16, hex_rgb("#68A878"))
        c.vline(16, 2, 16, hex_rgb("#88D89E"))
        for (mx, my) in [(3, 2), (4, 3), (5, 2), (26, 3), (27, 4), (4, 26), (5, 27)]:
            c.rect(mx, my, mx + 2, my + 2, hex_rgb("#5A8E58"))
    elif kind == "warden":
        # Royal boss skull: jagged forehead rune-brand, deep temple scars, blazing spectral eyes
        c.rect(14, 2, 18, 9, hex_rgb("#FFFFFF"))
        c.rect(12, 4, 20, 7, hex_rgb("#FFFFFF"))
        c.rect(15, 3, 17, 8, hex_rgb("#C8A2FF"))
        # Blazing spectral eye glow extending slightly outward
        for ex in (5, 19):
            c.rect(ex + 1, 11, ex + 7, 17, hex_rgb("#E0C8FF"))
            c.rect(ex + 2, 12, ex + 6, 16, hex_rgb("#FFFFFF"))
        # Jagged cheek battle cracks
        for i in range(6):
            c.set(3 + i, 19 + i // 2, hex_rgb("#3C344A"))
            c.set(28 - i, 19 + i // 2, hex_rgb("#3C344A"))
    return c


def make_bone_variant(kind="mossy"):
    c = make_bone_surface()
    if kind == "mossy":
        for y in range(32):
            for x in range(32):
                if smooth_noise_wrap(x, y, 32, 32, 6.0, 650) > 0.68:
                    c.blend(x, y, hex_rgb("#5C9E54"), 0.65)
    elif kind == "spectral":
        # Dark etched spectral runes along boss bones
        for ry in (6, 15, 24):
            c.hline(10, 22, ry, hex_rgb("#FFFFFF"))
            c.rect(14, ry - 2, 18, ry + 3, hex_rgb("#FFFFFF"))
            c.rect(15, ry - 1, 17, ry + 2, hex_rgb("#A690FF"))
    return c


def make_wolf_variant(kind="alpha"):
    """Alpha scarred wolf (fierce glowing eyes), arctic snow wolf, or russet timber wolf fur."""
    if kind == "snow_fur":
        c = Canvas(32, 32, hex_rgb("#F4F8FF"))
        for y in range(32):
            for x in range(32):
                tuft = math.sin(x * 0.9 + (y // 4) * 1.7) * 0.06
                v = 0.94 + tuft + (h2(x, y, 670) - 0.5) * 0.05
                c.set(x, y, mix(hex_rgb("#C8DCF2"), hex_rgb("#FFFFFF"), clamp((v - 0.78) / 0.22, 0.0, 1.0)))
        return c
    if kind == "timber_fur":
        c = Canvas(32, 32, hex_rgb("#B6865A"))
        for y in range(32):
            for x in range(32):
                tuft = math.sin(x * 0.9 + (y // 4) * 1.7) * 0.10
                tier = 0.08 if (y % 5 == 0) else (-0.08 if (y % 5 == 4) else 0.0)
                v = 0.88 + tuft + tier + (h2(x, y, 675) - 0.5) * 0.08
                c.set(x, y, shade(hex_rgb("#C99664"), clamp(v, 0.55, 1.15)))
        return c
    c = make_wolf_face()
    if kind == "alpha":
        # Dark scarred alpha fur + glowing crimson-gold eyes + diagonal snout scar
        for (ex, flip) in [(5, False), (20, True)]:
            c.rect(ex + 1, 13, ex + 6, 16, hex_rgb("#FF6638"))
            px = ex + (3 if not flip else 2)
            c.rect(px, 13, px + 2, 16, hex_rgb("#FFF0A0"))
        for i in range(9):
            c.set(18 + i, 8 + i, hex_rgb("#48282A"))
            c.set(19 + i, 8 + i, hex_rgb("#E8C8C4"))
    elif kind == "snow_face":
        c = make_wolf_variant("snow_fur")
        for (ex, flip) in [(5, False), (20, True)]:
            c.rect(ex, 12, ex + 7, 17, hex_rgb("#263042"))
            c.rect(ex + 1, 13, ex + 6, 16, hex_rgb("#68D8FF"))
            px = ex + (3 if not flip else 2)
            c.rect(px, 13, px + 2, 16, hex_rgb("#182234"))
            c.set(px, 13, hex_rgb("#FFFFFF"))
    return c


def generate_model_textures():
    """Return dict of relative model texture id -> Canvas(32, 32)."""
    return {
        # Player model (humanoid.bqmodel) + character creator variations
        "player/head_front": make_player_head_front(),
        "player/head_side_l": make_player_head_side(left=True),
        "player/head_side_r": make_player_head_side(left=False),
        "player/head_back": make_player_head_back(),
        "player/head_top": make_player_head_top(),
        "player/head_front_glasses": make_styled_head_front("chestnut", glasses=True, smile=True),
        "player/head_front_scarred": make_styled_head_front("raven", scar=True, beard="stubble", spiky=True),
        "player/head_front_braid": make_styled_head_front("auburn", freckles=True, eyelashes=True, smile=True),
        "player/head_front_silver": make_styled_head_front("silver", beard="goatee"),
        "player/head_front_blonde": make_styled_head_front("blonde", smile=True, spiky=True),
        "player/hair_blonde_side_l": make_hair_recolor("blonde", "left"),
        "player/hair_blonde_side_r": make_hair_recolor("blonde", "right"),
        "player/hair_blonde_back": make_hair_recolor("blonde", "back"),
        "player/hair_blonde_top": make_hair_recolor("blonde", "top"),
        "player/hair_silver_side_l": make_hair_recolor("silver", "left"),
        "player/hair_silver_side_r": make_hair_recolor("silver", "right"),
        "player/hair_silver_back": make_hair_recolor("silver", "back"),
        "player/hair_silver_top": make_hair_recolor("silver", "top"),
        "player/hair_raven_side_l": make_hair_recolor("raven", "left"),
        "player/hair_raven_side_r": make_hair_recolor("raven", "right"),
        "player/hair_raven_back": make_hair_recolor("raven", "back"),
        "player/hair_raven_top": make_hair_recolor("raven", "top"),
        "player/hair_auburn_side_l": make_hair_recolor("auburn", "left"),
        "player/hair_auburn_side_r": make_hair_recolor("auburn", "right"),
        "player/hair_auburn_back": make_hair_recolor("auburn", "back"),
        "player/hair_auburn_top": make_hair_recolor("auburn", "top"),
        "player/tunic_front": make_player_tunic(front=True),
        "player/tunic_back": make_player_tunic(front=False),
        "player/tunic_side": make_player_tunic_side(),
        "player/gambeson_front": make_gambeson(front=True),
        "player/gambeson_back": make_gambeson(front=False),
        "player/mage_tunic_front": make_mage_tunic(front=True),
        "player/mage_tunic_back": make_mage_tunic(front=False),
        "player/healer_tunic_front": make_healer_tunic(front=True),
        "player/healer_tunic_back": make_healer_tunic(front=False),
        "player/ranger_tunic_front": make_ranger_tunic(front=True),
        "player/ranger_tunic_back": make_ranger_tunic(front=False),
        "player/chainmail": make_chainmail(),
        "player/sleeve": make_player_sleeve(),
        "player/forearm": make_player_forearm(),
        "player/hand": make_player_hand(),
        "player/trouser": make_player_trouser(shin=False),
        "player/shin": make_player_trouser(shin=True),
        "player/boot_front": make_player_boot(front=True),
        "player/boot_side": make_player_boot(front=False),

        # Modular Gear / Item parts (parts/*.bqmodel)
        "gear/metal_blade": make_gear_metal_blade(runic=False),
        "gear/warden_blade": make_gear_metal_blade(runic=True),
        "gear/metal_guard": make_gear_metal_guard(),
        "gear/leather_grip": make_gear_leather_grip(),
        "gear/wood_grain": make_gear_wood_grain(),
        "gear/shield_face": make_gear_shield_face(),
        "gear/armor_chest_front": make_gear_armor_chest(front=True),
        "gear/armor_chest_back": make_gear_armor_chest(front=False),
        "gear/armor_plate": make_gear_armor_plate(),
        "gear/armor_helm_front": make_gear_helm_front(),
        "gear/gem_facet": make_gear_gem_facet(),
        "gear/metal_chain": make_gear_chain(),

        # Creatures (bandits, brute, skeletons, bone warden, wolf + variants)
        "creatures/bandit_face": make_bandit_face(),
        "creatures/bandit_eyepatch_face": make_bandit_face_variant("eyepatch"),
        "creatures/bandit_archer_face": make_bandit_face_variant("archer"),
        "creatures/bandit_jerkin_front": make_bandit_jerkin(archer=False),
        "creatures/bandit_archer_tunic": make_bandit_jerkin(archer=True),
        "creatures/bandit_mask": make_cloth_fold(stitched=False),
        "creatures/bandit_hood": make_cloth_fold(stitched=True),
        "creatures/brute_face": make_brute_face(),
        "creatures/brute_warpaint_face": make_brute_warpaint_face(),
        "creatures/brute_armor": make_brute_armor(),
        "creatures/brute_skull_armor": make_brute_skull_armor(),
        "creatures/skull_front": make_skull_front(glowing=False),
        "creatures/skull_glow_front": make_skull_front(glowing=True),
        "creatures/skull_archer_front": make_skull_variant("archer"),
        "creatures/skull_mage_front": make_skull_variant("mage"),
        "creatures/skull_acolyte_front": make_skull_variant("acolyte"),
        "creatures/skull_warden_front": make_skull_variant("warden"),
        "creatures/bone_surface": make_bone_surface(),
        "creatures/bone_mossy": make_bone_variant("mossy"),
        "creatures/bone_spectral": make_bone_variant("spectral"),
        "creatures/warden_armor": make_warden_armor(cape=False),
        "creatures/warden_cape": make_warden_armor(cape=True),
        "creatures/wolf_fur": make_wolf_fur(belly=False),
        "creatures/wolf_belly": make_wolf_fur(belly=True),
        "creatures/wolf_face": make_wolf_face(),
        "creatures/wolf_alpha_face": make_wolf_variant("alpha"),
        "creatures/wolf_snow_fur": make_wolf_variant("snow_fur"),
        "creatures/wolf_snow_face": make_wolf_variant("snow_face"),
        "creatures/wolf_timber_fur": make_wolf_variant("timber_fur"),
        "creatures/wolf_paw": make_wolf_paw(),

        # NPCs & Town Guards (+ distinct town faces & outfits)
        "npcs/friendly_face": make_npc_face("friendly"),
        "npcs/bearded_face": make_npc_face("bearded"),
        "npcs/guard_face": make_npc_face("guard"),
        "npcs/elder_face": make_styled_head_front("silver", beard="elder", smile=True),
        "npcs/glasses_face": make_styled_head_front("chestnut", glasses=True, smile=True),
        "npcs/freckles_face": make_styled_head_front("auburn", freckles=True, eyelashes=True, smile=True),
        "npcs/mustache_face": make_styled_head_front("chestnut", beard="mustache", smile=True),
        "npcs/veteran_face": make_styled_head_front("silver", scar=True, beard="goatee"),
        "npcs/guard_tabard": make_guard_tabard(),
        "npcs/quilted_vest": make_quilted_vest(),
        "npcs/overalls": make_overalls(),
        "npcs/guild_robe_front": make_guild_robe(),
        "npcs/apron": make_npc_apron(),
        "npcs/pack": make_npc_pack(),
        "npcs/hat_weave": make_hat_weave(),
        "npcs/robe_front": make_robe(front=True),
        "npcs/robe_side": make_robe(front=False),
        "npcs/stole": make_stole(),
        "npcs/hair_cap": make_hair_cap(),

        # Training Dummies
        "dummies/burlap": make_dummy_burlap(),
        "dummies/target": make_dummy_target(),
    }


# ---- Contact sheet builder (for crisp visual review) --------------------------------------------

def save_contact_sheet(path, items, scale=6, cols=8, pad=8, bg="#1E2028", tint_fn=None):
    """Render a crisp nearest-neighbor contact sheet showing every tile enlarged."""
    if not items:
        return
    tile_w = items[0][1].w * scale
    tile_h = items[0][1].h * scale
    rows = (len(items) + cols - 1) // cols
    W = cols * (tile_w + pad) + pad
    H = rows * (tile_h + pad) + pad
    sheet = Canvas(W, H, hex_rgb(bg))
    for idx, (name, cv) in enumerate(items):
        r, c = divmod(idx, cols)
        ox = pad + c * (tile_w + pad)
        oy = pad + r * (tile_h + pad)
        tint = tint_fn(name) if tint_fn else None
        # Checkerboard behind transparent cutouts
        for py in range(tile_h):
            for px in range(tile_w):
                sx, sy = px // scale, py // scale
                col = cv.get(sx, sy)
                if tint:
                    col = (
                        col[0] * tint[0] // 255,
                        col[1] * tint[1] // 255,
                        col[2] * tint[2] // 255,
                        col[3],
                    )
                if col[3] < 255:
                    chk = hex_rgb("#2C303C") if ((px // 8 + py // 8) % 2 == 0) else hex_rgb("#3A3F4E")
                    col = mix(chk, (col[0], col[1], col[2], 255), col[3] / 255.0)
                sheet.set(ox + px, oy + py, col)
    sheet.save(path)


def save_variant_strip_sheet(path, blocks, scale=4, pad=6, bg="#1E2028"):
    """Show each block family that has variants as a crisp row: Base, ~2, ~3, ..."""
    families = []
    seen = set()
    for k in sorted(blocks.keys()):
        if "~" in k:
            continue
        if f"{k}~2" in blocks and k not in seen:
            seen.add(k)
            row = [blocks[k]]
            idx = 2
            while f"{k}~{idx}" in blocks:
                row.append(blocks[f"{k}~{idx}"])
                idx += 1
            families.append((k, row))
    if not families:
        return
    max_cols = max(len(r) for _, r in families)
    # Lay out families in 2 side-by-side super-columns so the sheet stays compact & easy to inspect!
    half = (len(families) + 1) // 2
    tile = 16 * scale
    col_gap = pad * 3
    group_w = max_cols * (tile + pad)
    W = pad + group_w * 2 + col_gap
    H = pad + half * (tile + pad)
    sheet = Canvas(W, H, hex_rgb(bg))
    for f_idx, (_, row) in enumerate(families):
        super_c = 0 if f_idx < half else 1
        r = f_idx if f_idx < half else (f_idx - half)
        base_x = pad + super_c * (group_w + col_gap)
        oy = pad + r * (tile + pad)
        for c_idx, cv in enumerate(row):
            ox = base_x + c_idx * (tile + pad)
            for py in range(tile):
                for px in range(tile):
                    sheet.set(ox + px, oy + py, cv.get(px // scale, py // scale))
    sheet.save(path)


def save_tiled_patch_sheet(path, blocks, scale=3, grid=6, pad=14, bg="#181A22"):
    """Render simulated 6x6 per-cell-hashed walls/fields + horizontal grass_side strips to verify seamless tiling."""
    patch_ids = [
        "grass_top", "stone_generic", "cobblestone_bricks", "crypt_bricks",
        "cobblestone", "cobblestone_mossy", "limestone_bricks", "sandstone_bricks",
        "oak_planks", "slate_tiles", "dirt", "sand",
        "crypt_stone", "basalt", "marble_bricks", "oak_leaves",
    ]
    cols = 4
    rows = (len(patch_ids) + cols - 1) // cols
    patch_px = grid * 16 * scale
    strip_h = 16 * scale
    W = cols * (patch_px + pad) + pad
    H = rows * (patch_px + pad) + pad + (strip_h + pad) * 2
    sheet = Canvas(W, H, hex_rgb(bg))

    def get_variants(bid):
        out = [blocks[bid]]
        i = 2
        while f"{bid}~{i}" in blocks:
            out.append(blocks[f"{bid}~{i}"])
            i += 1
        return out

    for p_idx, bid in enumerate(patch_ids):
        if bid not in blocks:
            continue
        variants = get_variants(bid)
        pr, pc = divmod(p_idx, cols)
        ox = pad + pc * (patch_px + pad)
        oy = pad + pr * (patch_px + pad)
        for gy in range(grid):
            for gx in range(grid):
                # Emulate voxel shader per-cell hash across the 6x6 wall/field
                hv = int(h2(gx + p_idx * 17, gy + p_idx * 31, 907) * 100003) % len(variants)
                cv = variants[hv]
                cx = ox + gx * 16 * scale
                cy = oy + gy * 16 * scale
                for py in range(16 * scale):
                    for px in range(16 * scale):
                        sheet.set(cx + px, cy + py, cv.get(px // scale, py // scale))

    # Horizontal seam-check strips for grass_side and grass_snowy_side across full width
    strip_cells = (W - 2 * pad) // (16 * scale)
    for s_idx, bid in enumerate(["grass_side", "grass_snowy_side"]):
        if bid not in blocks:
            continue
        variants = get_variants(bid)
        sy = pad + rows * (patch_px + pad) + s_idx * (strip_h + pad)
        for gx in range(strip_cells):
            hv = int(h2(gx, s_idx + 5, 919) * 100003) % len(variants)
            cv = variants[hv]
            cx = pad + gx * 16 * scale
            for py in range(16 * scale):
                for px in range(16 * scale):
                    sheet.set(cx + px, sy + py, cv.get(px // scale, py // scale))
    sheet.save(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--preview-dir", default="", help="Optional directory to save enlarged contact sheets.")
    ap.add_argument("--blocks-only", action="store_true", help="Only regenerate block textures and block previews.")
    args = ap.parse_args()

    blocks = generate_block_textures()
    for bid, cv in sorted(blocks.items()):
        cv.save(os.path.join(BLOCKS_DIR, bid + ".png"))
    base_count = sum(1 for k in blocks if "~" not in k)
    var_count = len(blocks) - base_count
    print(f"Wrote {len(blocks)} block textures ({base_count} base + {var_count} variants, 16x16) to {BLOCKS_DIR}")

    models = {}
    if not args.blocks_only:
        models = generate_model_textures()
        for mid, cv in sorted(models.items()):
            cv.save(os.path.join(MODELS_DIR, mid + ".png"))
        print(f"Wrote {len(models)} model textures (32x32) to {MODELS_DIR}")

    if args.preview_dir:
        os.makedirs(args.preview_dir, exist_ok=True)
        # 1. Base blocks contact sheet (16x16 @ 6x = 96px tiles)
        base_blocks = [(k, v) for k, v in sorted(blocks.items()) if "~" not in k]
        save_contact_sheet(
            os.path.join(args.preview_dir, "sheet_blocks.png"),
            base_blocks,
            scale=6,
            cols=8,
        )
        # 1b. Block variant strips & simulated 6x6 tiled walls/fields
        save_variant_strip_sheet(
            os.path.join(args.preview_dir, "sheet_block_variants.png"),
            blocks,
            scale=4,
        )
        save_tiled_patch_sheet(
            os.path.join(args.preview_dir, "sheet_tiled_patches.png"),
            blocks,
            scale=3,
            grid=6,
        )
        if args.blocks_only:
            print(f"Wrote block preview sheets to {args.preview_dir}")
            return
        # 2. Player textures & character creator variations
        player_items = [(k, v) for k, v in sorted(models.items()) if k.startswith("player/")]

        def player_tint(k):
            if any(x in k for x in ("head_", "hair_", "forearm", "hand")):
                return hex_rgb("#E0B48C")
            if "gambeson" in k:
                return hex_rgb("#9A423A")
            if "mage_tunic" in k:
                return hex_rgb("#4864B4")
            if "healer_tunic" in k:
                return hex_rgb("#D8D4C4")
            if "ranger_tunic" in k:
                return hex_rgb("#4C7840")
            if "chainmail" in k:
                return hex_rgb("#9EA6B2")
            if any(x in k for x in ("tunic_", "sleeve")):
                return hex_rgb("#5A78B4")
            if any(x in k for x in ("trouser", "shin")):
                return hex_rgb("#4A4A5A")
            return None  # boots use fixed #FFFFFF

        save_contact_sheet(
            os.path.join(args.preview_dir, "sheet_player.png"),
            player_items,
            scale=4,
            cols=7,
            tint_fn=player_tint,
        )
        # 3. Gear textures shown tinted with iconic BlockQuest materials (Steel, Warden, Copper, Oak, Leather, Sapphire, Ruby)
        gear_items = [(k, v) for k, v in sorted(models.items()) if k.startswith("gear/")]

        def gear_tint(k):
            if "warden" in k:
                return hex_rgb("#9A6CFF")
            if "blade" in k or "armor" in k:
                return hex_rgb("#C9CFD8")
            if "guard" in k or "chain" in k:
                return hex_rgb("#D9A84E")
            if "leather" in k:
                return hex_rgb("#8A5A36")
            if "wood" in k or "shield" in k:
                return hex_rgb("#A87E4E")
            if "gem" in k:
                return hex_rgb("#3F7AF0")
            return None

        save_contact_sheet(
            os.path.join(args.preview_dir, "sheet_gear.png"),
            gear_items,
            scale=4,
            cols=4,
            tint_fn=gear_tint,
        )
        # 4. Creature textures tinted with their iconic BlockQuest colors
        creature_items = [(k, v) for k, v in sorted(models.items()) if k.startswith("creatures/")]

        def creature_tint(k):
            if "bandit_eyepatch" in k or "bandit_face" in k or "bandit_archer_face" in k:
                return hex_rgb("#E0B48C")
            if "bandit_mask" in k:
                return hex_rgb("#3C302C")
            if "bandit_archer_tunic" in k:
                return hex_rgb("#6A7A3A")
            if "bandit_" in k:
                return hex_rgb("#8A5A3A")
            if "brute_face" in k or "brute_warpaint" in k:
                return hex_rgb("#7A9A50")
            if "brute_" in k:
                return hex_rgb("#5E7A3A")
            if "skull_warden" in k or "bone_spectral" in k or "skull_glow" in k:
                return hex_rgb("#B8B0E0")
            if "skull_mage" in k:
                return hex_rgb("#C6B8E6")
            if "skull_acolyte" in k or "bone_mossy" in k:
                return hex_rgb("#C2D2B4")
            if "skull_" in k or "bone_" in k:
                return hex_rgb("#D8D0B8")
            if "warden_" in k:
                return hex_rgb("#4A4070")
            if "wolf_snow" in k or "wolf_timber" in k:
                return None  # already colored pelts
            if "wolf_belly" in k:
                return hex_rgb("#B4B6B8")
            if "wolf_paw" in k:
                return hex_rgb("#4A4B50")
            if "wolf_" in k:
                return hex_rgb("#7B7F86")
            return None

        save_contact_sheet(
            os.path.join(args.preview_dir, "sheet_creatures.png"),
            creature_items,
            scale=4,
            cols=6,
            tint_fn=creature_tint,
        )
        # 5. NPC & Dummy textures tinted with their iconic colors
        npc_items = [(k, v) for k, v in sorted(models.items()) if k.startswith(("npcs/", "dummies/"))]

        def npc_tint(k):
            if "_face" in k:
                return hex_rgb("#E0B48C")
            if "apron" in k:
                return hex_rgb("#E8DCC0")
            if "pack" in k:
                return hex_rgb("#8A6A40")
            if "hat_" in k:
                return hex_rgb("#D8C060")
            if "guild_robe" in k:
                return hex_rgb("#8A2020")
            if "robe_" in k:
                return hex_rgb("#5B2A86")
            if "quilted_vest" in k:
                return hex_rgb("#3C78B4")
            if "overalls" in k:
                return hex_rgb("#C8B070")
            if "stole" in k:
                return hex_rgb("#D4AF37")
            if "hair_cap" in k:
                return hex_rgb("#5A3A22")
            if "burlap" in k:
                return hex_rgb("#B08A5A")
            return None  # guard_tabard & target are fixed #FFFFFF

        save_contact_sheet(
            os.path.join(args.preview_dir, "sheet_npcs.png"),
            npc_items,
            scale=4,
            cols=6,
            tint_fn=npc_tint,
        )
        print(f"Wrote contact sheets to {args.preview_dir}")


if __name__ == "__main__":
    main()
