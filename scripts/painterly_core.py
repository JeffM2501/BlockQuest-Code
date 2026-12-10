"""Pure-Python 64x64 painterly rendering toolkit for BlockQuest block & plant textures.

Provides:
  * Fast PNG read/write (RGBA8 sRGB, straight alpha)
  * Seamless periodic 64x64 multi-octave fBm & domain-warped noise fields
  * Heightfield -> smooth Sobel normal lighting (warm top-left key light + cool cavity bounce)
  * Soft elliptical gouache brush dabs, tapered Bezier blades/cracks/veins, shaded discs
  * Smooth Catmull-Rom painterly 4x upscaler for legacy 16x16 PNGs
  * Contact sheet & 6x6 simulated tiled wall/field preview renderers
"""

import math
import os
import struct
import zlib

TILE = 64


# ---- Color helpers ------------------------------------------------------------------------------

def hex_rgb(s):
    s = s.lstrip("#")
    if len(s) == 6:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), 255)
    return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16), int(s[6:8], 16))


def clamp(v, lo=0, hi=255):
    return lo if v < lo else (hi if v > hi else v)


def clampf(v, lo=0.0, hi=1.0):
    return lo if v < lo else (hi if v > hi else v)


def smoothstep(e0, e1, x):
    if e1 == e0:
        return 0.0
    t = clampf((x - e0) / (e1 - e0))
    return t * t * (3.0 - 2.0 * t)


def mix(c1, c2, t):
    if t <= 0.0:
        return c1
    if t >= 1.0:
        return c2
    inv = 1.0 - t
    return (
        int(c1[0] * inv + c2[0] * t + 0.5),
        int(c1[1] * inv + c2[1] * t + 0.5),
        int(c1[2] * inv + c2[2] * t + 0.5),
        int(c1[3] * inv + c2[3] * t + 0.5),
    )


def shift_rgb(c, dr=0, dg=0, db=0):
    return (clamp(c[0] + dr), clamp(c[1] + dg), clamp(c[2] + db), c[3])


def shade(c, factor):
    """Hue-shifted painterly shading: shadows drift cooler, highlights drift warmer."""
    r, g, b, a = c
    if factor < 1.0:
        d = 1.0 - factor
        return (
            clamp(int(r * (1.0 - d * 1.08) + 0.5)),
            clamp(int(g * (1.0 - d * 0.99) + 0.5)),
            clamp(int(b * (1.0 - d * 0.86) + 0.5)),
            a,
        )
    d = factor - 1.0
    return (
        clamp(int(r + (255 - r) * d * 0.96 + 0.5)),
        clamp(int(g + (255 - g) * d * 0.90 + 0.5)),
        clamp(int(b + (255 - b) * d * 0.72 + 0.5)),
        a,
    )


# ---- PNG I/O (pure stdlib) ----------------------------------------------------------------------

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
    idat = zlib.compress(bytes(raw), 6)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b""))


def read_png(path):
    """Minimal pure-Python RGBA8 PNG decoder (handles 8-bit RGB, RGBA, Gray, GrayA, Indexed)."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"not a PNG: {path}"
    pos = 8
    w = h = bd = ct = 0
    idat = bytearray()
    plte = None
    trns = None
    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        tag = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            w, h, bd, ct, _, _, inter = struct.unpack(">IIBBBBB", body)
            if bd != 8 or inter != 0:
                return None
        elif tag == b"PLTE":
            plte = [body[i:i + 3] for i in range(0, len(body), 3)]
        elif tag == b"tRNS":
            trns = body
        elif tag == b"IDAT":
            idat.extend(body)
        elif tag == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    bpp_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    bpp = bpp_map.get(ct)
    if not bpp:
        return None
    stride = w * bpp
    recon = bytearray(h * stride)

    def paeth(a, b, c):
        p = a + b - c
        pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
        if pa <= pb and pa <= pc:
            return a
        return b if pb <= pc else c

    i = 0
    for y in range(h):
        ft = raw[i]
        i += 1
        row_off = y * stride
        prev_off = (y - 1) * stride
        for x in range(stride):
            v = raw[i]
            i += 1
            a = recon[row_off + x - bpp] if x >= bpp else 0
            b = recon[prev_off + x] if y > 0 else 0
            c = recon[prev_off + x - bpp] if (y > 0 and x >= bpp) else 0
            if ft == 1:
                v = (v + a) & 0xFF
            elif ft == 2:
                v = (v + b) & 0xFF
            elif ft == 3:
                v = (v + ((a + b) >> 1)) & 0xFF
            elif ft == 4:
                v = (v + paeth(a, b, c)) & 0xFF
            recon[row_off + x] = v

    px = []
    if ct == 6:
        for k in range(0, len(recon), 4):
            px.append((recon[k], recon[k + 1], recon[k + 2], recon[k + 3]))
    elif ct == 2:
        for k in range(0, len(recon), 3):
            px.append((recon[k], recon[k + 1], recon[k + 2], 255))
    elif ct == 4:
        for k in range(0, len(recon), 2):
            g = recon[k]
            px.append((g, g, g, recon[k + 1]))
    elif ct == 0:
        for g in recon:
            px.append((g, g, g, 255))
    elif ct == 3 and plte:
        for idx in recon:
            r, g, b = plte[idx]
            a = trns[idx] if (trns and idx < len(trns)) else 255
            px.append((r, g, b, a))
    else:
        return None
    return w, h, px


# ---- Deterministic hashing & fast seamless 64x64 noise grids ------------------------------------

def h2(x, y, seed=0):
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0


def value_grid(size, period, seed):
    """Build a seamless size x size float grid [0..1] from a periodic lattice of spacing `period`."""
    cells = max(1, int(round(size / period)))
    lat = [[h2(cx, cy, seed) for cx in range(cells)] for cy in range(cells)]
    inv_p = cells / float(size)
    out = [0.0] * (size * size)
    for y in range(size):
        fy = y * inv_p
        iy = int(fy)
        ty = fy - iy
        ty = ty * ty * (3.0 - 2.0 * ty)
        r0 = lat[iy % cells]
        r1 = lat[(iy + 1) % cells]
        row_base = y * size
        for x in range(size):
            fx = x * inv_p
            ix = int(fx)
            tx = fx - ix
            tx = tx * tx * (3.0 - 2.0 * tx)
            ix0 = ix % cells
            ix1 = (ix + 1) % cells
            a = r0[ix0] + (r0[ix1] - r0[ix0]) * tx
            b = r1[ix0] + (r1[ix1] - r1[ix0]) * tx
            out[row_base + x] = a + (b - a) * ty
    return out


def fbm_grid(size=TILE, seed=1, weights=((16, 0.45), (8, 0.32), (4, 0.16), (2, 0.07))):
    """Seamless multi-octave fBm float grid normalized to [0..1]."""
    acc = [0.0] * (size * size)
    wsum = 0.0
    for idx, (per, w) in enumerate(weights):
        g = value_grid(size, per, seed + idx * 97)
        for i in range(size * size):
            acc[i] += g[i] * w
        wsum += w
    if wsum > 0:
        inv = 1.0 / wsum
        for i in range(size * size):
            acc[i] *= inv
    return acc


def aniso_fbm_grid(size=TILE, seed=1, x_scale=1.0, y_scale=1.0, octaves=((16, 0.48), (8, 0.32), (4, 0.20))):
    """Anisotropic seamless fBm (great for horizontal rock strata, wood grain, vertical bark)."""
    acc = [0.0] * (size * size)
    wsum = 0.0
    for idx, (per, w) in enumerate(octaves):
        px = max(1, int(round(size * x_scale / per)))
        py = max(1, int(round(size * y_scale / per)))
        lat = [[h2(cx, cy, seed + idx * 89) for cx in range(px)] for cy in range(py)]
        sx = px / float(size)
        sy = py / float(size)
        for y in range(size):
            fy = y * sy
            iy = int(fy)
            ty = fy - iy
            ty = ty * ty * (3.0 - 2.0 * ty)
            r0 = lat[iy % py]
            r1 = lat[(iy + 1) % py]
            rb = y * size
            for x in range(size):
                fx = x * sx
                ix = int(fx)
                tx = fx - ix
                tx = tx * tx * (3.0 - 2.0 * tx)
                i0 = ix % px
                i1 = (ix + 1) % px
                a = r0[i0] + (r0[i1] - r0[i0]) * tx
                b = r1[i0] + (r1[i1] - r1[i0]) * tx
                acc[rb + x] += (a + (b - a) * ty) * w
        wsum += w
    inv = 1.0 / max(1e-6, wsum)
    for i in range(size * size):
        acc[i] *= inv
    return acc


def sample_bilinear_wrap(grid, size, fx, fy):
    fx = fx % size
    fy = fy % size
    x0 = int(fx)
    y0 = int(fy)
    x1 = (x0 + 1) % size
    y1 = (y0 + 1) % size
    tx = fx - x0
    ty = fy - y0
    a = grid[y0 * size + x0] + (grid[y0 * size + x1] - grid[y0 * size + x0]) * tx
    b = grid[y1 * size + x0] + (grid[y1 * size + x1] - grid[y1 * size + x0]) * tx
    return a + (b - a) * ty


def blend_border_locked(shared, var, size=TILE, margin=11.0):
    """Blend a shared edge field with a unique variant interior so ANY pair of variants tiles seamlessly."""
    out = [0.0] * (size * size)
    for y in range(size):
        ey = smoothstep(0.0, margin, min(y, size - 1 - y))
        rb = y * size
        for x in range(size):
            ex = smoothstep(0.0, margin, min(x, size - 1 - x))
            t = ex * ey
            idx = rb + x
            out[idx] = shared[idx] * (1.0 - t) + var[idx] * t
    return out


# ---- Painterly Canvas ---------------------------------------------------------------------------

class Canvas:
    def __init__(self, w=TILE, h=TILE, fill=(0, 0, 0, 0)):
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
        if t <= 0.0:
            return
        if wrap:
            idx = (y % self.h) * self.w + (x % self.w)
        elif 0 <= x < self.w and 0 <= y < self.h:
            idx = y * self.w + x
        else:
            return
        cur = self.px[idx]
        if cur[3] == 0 and col[3] > 0:
            # Painting onto transparent canvas (for cutout sprites)
            a = clamp(int(col[3] * t + 0.5))
            self.px[idx] = (col[0], col[1], col[2], a)
        else:
            self.px[idx] = mix(cur, col, min(1.0, t))

    def over(self, x, y, col, alpha=1.0, wrap=False):
        """Standard Porter-Duff source-over compositing (clean for transparent cutout sprites!)."""
        if alpha <= 0.0:
            return
        if wrap:
            idx = (y % self.h) * self.w + (x % self.w)
        elif 0 <= x < self.w and 0 <= y < self.h:
            idx = y * self.w + x
        else:
            return
        sa = (col[3] / 255.0) * min(1.0, alpha)
        if sa <= 0.0:
            return
        dr, dg, db, da_b = self.px[idx]
        da = da_b / 255.0
        oa = sa + da * (1.0 - sa)
        if oa <= 1e-6:
            return
        inv = 1.0 / oa
        r = clamp(int((col[0] * sa + dr * da * (1.0 - sa)) * inv + 0.5))
        g = clamp(int((col[1] * sa + dg * da * (1.0 - sa)) * inv + 0.5))
        b = clamp(int((col[2] * sa + db * da * (1.0 - sa)) * inv + 0.5))
        self.px[idx] = (r, g, b, clamp(int(oa * 255.0 + 0.5)))

    def paint_dab(self, cx, cy, rx, ry, angle, col, alpha=0.55, softness=0.45, wrap=True, cutout=False):
        """Paint a soft elliptical gouache brushstroke dab oriented at `angle` radians."""
        ca, sa = math.cos(angle), math.sin(angle)
        rad = int(math.ceil(max(rx, ry))) + 1
        ix0, iy0 = int(math.floor(cx)) - rad, int(math.floor(cy)) - rad
        ix1, iy1 = int(math.ceil(cx)) + rad, int(math.ceil(cy)) + rad
        inv_rx = 1.0 / max(0.35, rx)
        inv_ry = 1.0 / max(0.35, ry)
        for y in range(iy0, iy1 + 1):
            dy = y + 0.5 - cy
            for x in range(ix0, ix1 + 1):
                dx = x + 0.5 - cx
                u = (dx * ca + dy * sa) * inv_rx
                v = (-dx * sa + dy * ca) * inv_ry
                d = math.hypot(u, v)
                if d >= 1.0:
                    continue
                edge = 1.0 - smoothstep(1.0 - softness, 1.0, d)
                # Subtle gouache bristle/wet-edge modulation along brush axis
                t = alpha * edge * (0.88 + 0.12 * (1.0 - abs(v)))
                if cutout:
                    self.over(x, y, col, t, wrap=wrap)
                else:
                    self.blend(x, y, col, t, wrap=wrap)

    def paint_curve(self, p0, p1, p2, r0, r1, col0, col1=None, alpha=0.85, wrap=True, cutout=False, steps=None):
        """Paint a smooth tapered quadratic Bezier brushstroke (grass blades, stems, cracks, veins, roots)."""
        if col1 is None:
            col1 = col0
        if steps is None:
            dist = math.hypot(p1[0] - p0[0], p1[1] - p0[1]) + math.hypot(p2[0] - p1[0], p2[1] - p1[1])
            steps = max(8, int(dist * 2.2))
        for i in range(steps + 1):
            t = i / float(steps)
            mt = 1.0 - t
            x = mt * mt * p0[0] + 2.0 * mt * t * p1[0] + t * t * p2[0]
            y = mt * mt * p0[1] + 2.0 * mt * t * p1[1] + t * t * p2[1]
            r = r0 + (r1 - r0) * t
            col = mix(col0, col1, t)
            rad = int(math.ceil(r)) + 1
            for py in range(int(math.floor(y)) - rad, int(math.ceil(y)) + rad + 1):
                dy = py + 0.5 - y
                for px in range(int(math.floor(x)) - rad, int(math.ceil(x)) + rad + 1):
                    d = math.hypot(px + 0.5 - x, dy)
                    if d < r + 0.65:
                        cov = 1.0 - smoothstep(max(0.0, r - 0.55), r + 0.65, d)
                        if cutout:
                            self.over(px, py, col, alpha * cov, wrap=wrap)
                        else:
                            self.blend(px, py, col, alpha * cov, wrap=wrap)

    def paint_disc(self, cx, cy, r, col, hi_col=None, lo_col=None, alpha=1.0, wrap=False, cutout=True):
        """Paint a softly 3D-shaded disc/pebble/petal/berry with top-left sunlight & bottom-right shadow."""
        rad = int(math.ceil(r)) + 1
        for py in range(int(math.floor(cy)) - rad, int(math.ceil(cy)) + rad + 1):
            dy = py + 0.5 - cy
            for px in range(int(math.floor(cx)) - rad, int(math.ceil(cx)) + rad + 1):
                dx = px + 0.5 - cx
                d = math.hypot(dx, dy)
                if d < r + 0.65:
                    cov = 1.0 - smoothstep(max(0.0, r - 0.55), r + 0.65, d)
                    lit = -(dx * 0.6 + dy * 0.8) / max(0.5, r)
                    c = col
                    if hi_col and lit > 0.15:
                        c = mix(col, hi_col, min(1.0, (lit - 0.15) * 0.85))
                    elif lo_col and lit < -0.15:
                        c = mix(col, lo_col, min(1.0, (-lit - 0.15) * 0.85))
                    if cutout:
                        self.over(px, py, c, alpha * cov, wrap=wrap)
                    else:
                        self.blend(px, py, c, alpha * cov, wrap=wrap)

    def finalize_cutout(self, threshold=110):
        """Sharpen alpha into crisp 0/255 cutout silhouette while keeping rich anti-aliased interior RGB!"""
        for i, (r, g, b, a) in enumerate(self.px):
            if a < threshold:
                self.px[i] = (0, 0, 0, 0)
            else:
                self.px[i] = (r, g, b, 255)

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


# ---- Heightfield -> Painterly Normal Shading ----------------------------------------------------

def apply_height_lighting(canvas, H, hi, lo, deep, strength=2.4, ao_map=None, wrap_y=True):
    """Shade a 64x64 Canvas using Sobel normals from heightfield H + top-left warm sun & cool valleys."""
    w, h = canvas.w, canvas.h
    # Normalized top-left warm key light
    lx, ly, lz = -0.60, -0.72, 0.35
    llen = math.sqrt(lx * lx + ly * ly + lz * lz)
    lx, ly, lz = lx / llen, ly / llen, lz / llen
    for y in range(h):
        ym = (y - 1) % h if wrap_y else max(0, y - 1)
        yp = (y + 1) % h if wrap_y else min(h - 1, y + 1)
        rb = y * w
        for x in range(w):
            xm = (x - 1) % w
            xp = (x + 1) % w
            # Sobel gradient
            gx = (
                (H[ym * w + xp] + 2.0 * H[rb + xp] + H[yp * w + xp])
                - (H[ym * w + xm] + 2.0 * H[rb + xm] + H[yp * w + xm])
            ) * 0.25 * strength
            gy = (
                (H[yp * w + xm] + 2.0 * H[yp * w + x] + H[yp * w + xp])
                - (H[ym * w + xm] + 2.0 * H[ym * w + x] + H[ym * w + xp])
            ) * 0.25 * strength
            nx, ny, nz = -gx, -gy, 1.0
            inv = 1.0 / math.sqrt(nx * nx + ny * ny + nz * nz)
            ndl = (nx * lx + ny * ly + nz * lz) * inv
            col = canvas.px[rb + x]
            # Smooth sunlit highlight vs cool shadow curve
            if ndl > 0.44:
                col = mix(col, hi, clampf((ndl - 0.44) * 1.15, 0.0, 0.72))
            elif ndl < 0.28:
                col = mix(col, lo, clampf((0.28 - ndl) * 1.35, 0.0, 0.72))
            if ao_map is not None:
                ao = ao_map[rb + x]
                if ao < 0.99:
                    col = mix(deep, col, clampf(ao, 0.0, 1.0))
            canvas.px[rb + x] = col


def add_painterly_brush_finish(canvas, seed, count=75, rx_range=(3.5, 8.0), ry_range=(1.6, 3.2),
                               angle_base=-0.35, angle_jitter=0.45, alpha=0.14, wrap=True):
    """Layer subtle translucent gouache brushwork dabs across a finished tile to give unified canvas feel."""
    w, h = canvas.w, canvas.h
    for i in range(count):
        cx = h2(i, 1, seed) * w
        cy = h2(i, 2, seed) * h
        rx = rx_range[0] + h2(i, 3, seed) * (rx_range[1] - rx_range[0])
        ry = ry_range[0] + h2(i, 4, seed) * (ry_range[1] - ry_range[0])
        ang = angle_base + (h2(i, 5, seed) - 0.5) * 2.0 * angle_jitter
        base = canvas.get(int(cx) % w, int(cy) % h, wrap=True)
        # Slightly warmer or cooler glaze of the local pixel
        s = 0.90 + h2(i, 6, seed) * 0.22
        col = shade(base, s)
        canvas.paint_dab(cx, cy, rx, ry, ang, col, alpha=alpha, softness=0.55, wrap=wrap)


# ---- Smooth Painterly 4x Upscaler for Unused Legacy 16x16 PNGs ----------------------------------

def _cubic_w(t):
    a = -0.5
    at = abs(t)
    if at <= 1.0:
        return (a + 2.0) * at * at * at - (a + 3.0) * at * at + 1.0
    if at < 2.0:
        return a * at * at * at - 5.0 * a * at * at + 8.0 * a * at - 4.0 * a
    return 0.0


def upscale_legacy_16_to_64(src_path, dst_path=None):
    """Smooth painterly Catmull-Rom 4x upscale (16x16 -> 64x64) with gentle brushwork grain."""
    if dst_path is None:
        dst_path = src_path
    res = read_png(src_path)
    if not res:
        return False
    sw, sh, spx = res
    if sw != 16 or sh != 16:
        return False
    has_alpha = any(p[3] < 255 for p in spx)
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    seed = zlib.crc32(os.path.basename(src_path).encode("utf-8")) & 0xFFFF
    g = fbm_grid(TILE, seed=seed + 71)
    for y in range(TILE):
        sy = (y + 0.5) / 4.0 - 0.5
        iy = int(math.floor(sy))
        for x in range(TILE):
            sx = (x + 0.5) / 4.0 - 0.5
            ix = int(math.floor(sx))
            rr = gg = bb = aa = wa = wsum = 0.0
            for ky in range(-1, 3):
                wy = _cubic_w(sy - (iy + ky))
                py = max(0, min(sh - 1, iy + ky)) if has_alpha else ((iy + ky) % sh)
                for kx in range(-1, 3):
                    w = wy * _cubic_w(sx - (ix + kx))
                    px = max(0, min(sw - 1, ix + kx)) if has_alpha else ((ix + kx) % sw)
                    pr, pg, pb, pa = spx[py * sw + px]
                    wsum += w
                    aa += pa * w
                    if has_alpha:
                        wt = w * (pa / 255.0)
                        rr += pr * wt
                        gg += pg * wt
                        bb += pb * wt
                        wa += wt
                    else:
                        rr += pr * w
                        gg += pg * w
                        bb += pb * w
            if has_alpha:
                a_out = clamp(int(aa + 0.5))
                if a_out < 120 or wa <= 1e-4:
                    c.set(x, y, (0, 0, 0, 0))
                else:
                    inv = 1.0 / wa
                    col = (clamp(int(rr * inv + 0.5)), clamp(int(gg * inv + 0.5)), clamp(int(bb * inv + 0.5)), 255)
                    col = shade(col, 0.94 + g[y * TILE + x] * 0.12)
                    c.set(x, y, col)
            else:
                col = (clamp(int(rr + 0.5)), clamp(int(gg + 0.5)), clamp(int(bb + 0.5)), 255)
                col = shade(col, 0.93 + g[y * TILE + x] * 0.14)
                c.set(x, y, col)
    if not has_alpha:
        add_painterly_brush_finish(c, seed + 13, count=50, alpha=0.13)
    c.save(dst_path)
    return True


# ---- Contact Sheets & 6x6 Tiled Patch Sheets ----------------------------------------------------

def save_contact_sheet(path, items, scale=2, cols=8, pad=8, bg="#1B1E26"):
    if not items:
        return
    tw = items[0][1].w * scale
    th = items[0][1].h * scale
    rows = (len(items) + cols - 1) // cols
    W = cols * (tw + pad) + pad
    H = rows * (th + pad) + pad
    sheet = Canvas(W, H, hex_rgb(bg))
    for idx, (_, cv) in enumerate(items):
        r, c = divmod(idx, cols)
        ox = pad + c * (tw + pad)
        oy = pad + r * (th + pad)
        for py in range(th):
            sy = py // scale
            for px in range(tw):
                col = cv.get(px // scale, sy)
                if col[3] < 255:
                    chk = hex_rgb("#282D38") if ((px // 12 + py // 12) % 2 == 0) else hex_rgb("#343A48")
                    col = mix(chk, (col[0], col[1], col[2], 255), col[3] / 255.0)
                sheet.set(ox + px, oy + py, col)
    sheet.save(path)


def save_tiled_patch_sheet(path, blocks, grid=5, pad=16, bg="#161920"):
    """Render 5x5 per-cell-hashed 64x64 tiled walls/fields + seamless grass_side horizontal strips."""
    patch_ids = [
        "grass_top", "stone_generic", "cobblestone_bricks", "crypt_bricks",
        "cobblestone", "cobblestone_mossy", "limestone_bricks", "sandstone_bricks",
        "oak_planks", "slate_tiles", "dirt", "sand",
        "crypt_stone", "basalt", "marble_bricks", "oak_leaves",
    ]
    cols = 4
    rows = (len(patch_ids) + cols - 1) // cols
    patch_px = grid * TILE
    strip_h = TILE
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
                hv = int(h2(gx + p_idx * 17, gy + p_idx * 31, 907) * 100003) % len(variants)
                cv = variants[hv]
                cx = ox + gx * TILE
                cy = oy + gy * TILE
                for py in range(TILE):
                    src_off = py * TILE
                    dst_off = (cy + py) * W + cx
                    sheet.px[dst_off:dst_off + TILE] = cv.px[src_off:src_off + TILE]

    strip_cells = (W - 2 * pad) // TILE
    for s_idx, bid in enumerate(["grass_side", "grass_snowy_side"]):
        if bid not in blocks:
            continue
        variants = get_variants(bid)
        sy = pad + rows * (patch_px + pad) + s_idx * (strip_h + pad)
        for gx in range(strip_cells):
            hv = int(h2(gx, s_idx + 5, 919) * 100003) % len(variants)
            cv = variants[hv]
            cx = pad + gx * TILE
            for py in range(TILE):
                src_off = py * TILE
                dst_off = (sy + py) * W + cx
                sheet.px[dst_off:dst_off + TILE] = cv.px[src_off:src_off + TILE]
    sheet.save(path)
