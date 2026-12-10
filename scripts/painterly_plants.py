"""Native 64x64 painterly cross-plant, wildflower, crop, mushroom, crystal & bone sprites."""

import math
from painterly_core import (
    Canvas, TILE, hex_rgb, mix, shade, h2, clampf, smoothstep
)


def make_grass_tuft(palette, seed=10, blade_count=11, height_range=(28, 52), seed_heads=False):
    """Gracefully arcing sunlit meadow grass blades (tapered Bezier strokes, painterly highlight tips)."""
    hi, mid, lo, deep = [hex_rgb(k) for k in palette]
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    for i in range(blade_count):
        t = (i + 0.5) / blade_count
        bx = 10.0 + t * 44.0 + (h2(i, 1, seed) - 0.5) * 6.0
        by = 63.5
        bh = height_range[0] + h2(i, 2, seed) * (height_range[1] - height_range[0])
        lean = (bx - 32.0) * 0.42 + (h2(i, 3, seed) - 0.5) * 18.0
        tx = clampf(bx + lean, 4.0, 60.0)
        ty = max(4.0, 63.0 - bh)
        mx = bx + lean * 0.45 + (h2(i, 4, seed) - 0.5) * 5.0
        my = 63.0 - bh * 0.56
        base_c = mix(deep, lo, h2(i, 5, seed) * 0.65)
        tip_c = mix(mid, hi, 0.45 + h2(i, 6, seed) * 0.55)
        r0 = 2.1 + h2(i, 7, seed) * 1.1
        c.paint_curve((bx, by), (mx, my), (tx, ty), r0, 0.55, base_c, tip_c, alpha=1.0, wrap=False, cutout=True)
        # Sunlit top-left edge glint along taller blades
        if bh > 36:
            c.paint_curve((bx - 0.6, by - 4), (mx - 0.6, my), (tx, ty), 0.7, 0.35, mid, hi, alpha=0.7, wrap=False, cutout=True)
        if seed_heads and i % 3 == 1:
            c.paint_dab(tx, ty + 1.5, 2.2, 4.0, math.atan2(ty - my, tx - mx) + math.pi * 0.5,
                        hex_rgb("#E0C872"), alpha=0.95, softness=0.35, wrap=False, cutout=True)
    c.finalize_cutout(105)
    return c


def make_fern(palette, seed=20, fronds=5):
    """Lush woodland fern with arching central rachis stems and paired painterly pinnae leaflets."""
    hi, mid, lo, deep = [hex_rgb(k) for k in palette]
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    angles = [-0.85, -0.45, 0.02, 0.48, 0.88] if fronds == 5 else [-0.75, -0.25, 0.28, 0.78]
    for f_idx, ang in enumerate(angles):
        bx = 32.0 + (f_idx - (len(angles) - 1) * 0.5) * 4.0
        by = 63.0
        length = 38.0 + (1.0 - abs(ang)) * 16.0 + (h2(f_idx, 1, seed) - 0.5) * 6.0
        tx = clampf(bx + math.sin(ang) * length * 0.95, 5.0, 59.0)
        ty = max(5.0, by - math.cos(ang * 0.75) * length)
        mx = (bx + tx) * 0.5 + math.sin(ang) * 4.0
        my = (by + ty) * 0.5 - 5.0
        # Main stem
        c.paint_curve((bx, by), (mx, my), (tx, ty), 1.6, 0.5, deep, mid, alpha=1.0, wrap=False, cutout=True)
        # Paired feathered leaflets along frond
        pairs = 9
        for p in range(1, pairs):
            u = p / float(pairs)
            mt = 1.0 - u
            px = mt * mt * bx + 2 * mt * u * mx + u * u * tx
            py = mt * mt * by + 2 * mt * u * my + u * u * ty
            # Tangent vector
            dx = 2 * mt * (mx - bx) + 2 * u * (tx - mx)
            dy = 2 * mt * (my - by) + 2 * u * (ty - my)
            dlen = max(1e-4, math.hypot(dx, dy))
            nx, ny = -dy / dlen, dx / dlen
            leaf_len = (1.0 - abs(u - 0.42) * 1.15) * 8.5
            leaf_len = max(2.2, leaf_len)
            col = mix(lo, hi, clampf(u * 0.85 + 0.15))
            for side in (-1.0, 1.0):
                lx = px + (nx * side * 0.85 + dx / dlen * 0.35) * leaf_len
                ly = py + (ny * side * 0.85 + dy / dlen * 0.35) * leaf_len
                c.paint_curve((px, py), ((px + lx) * 0.5, (py + ly) * 0.5 - 0.8), (lx, ly),
                              1.45, 0.45, mix(deep, col, 0.65), col, alpha=0.98, wrap=False, cutout=True)
    c.finalize_cutout(105)
    return c


def make_wildflower(petal_hi, petal_mid, petal_lo, center_col, stem_palette, style="daisy", seed=30):
    """Hand-painted RPG wildflowers (daisy, dandelion, aster, lupine, forget_me_not, goldenrod, thistle, mustard)."""
    p_hi, p_mid, p_lo = hex_rgb(petal_hi), hex_rgb(petal_mid), hex_rgb(petal_lo)
    cen = hex_rgb(center_col)
    s_hi, s_mid, s_lo = [hex_rgb(k) for k in stem_palette]
    c = Canvas(TILE, TILE, (0, 0, 0, 0))

    # Base foliage tuft around bottom
    for i in range(6):
        bx = 22.0 + i * 4.0 + (h2(i, 1, seed) - 0.5) * 4.0
        lean = (bx - 32.0) * 0.9 + (h2(i, 2, seed) - 0.5) * 8.0
        bh = 16.0 + h2(i, 3, seed) * 14.0
        c.paint_curve((bx, 63.5), (bx + lean * 0.5, 63.0 - bh * 0.65), (clampf(bx + lean, 6, 58), 63.0 - bh),
                      2.4, 0.6, s_lo, s_hi, alpha=1.0, wrap=False, cutout=True)

    if style in ("daisy", "aster", "dandelion", "forget_me_not"):
        heads = [
            (20.0, 26.0, 7.2),
            (34.0, 17.0, 8.5),
            (46.0, 28.0, 6.8),
        ] if style != "forget_me_not" else [
            (18.0, 29.0, 5.2), (28.0, 20.0, 5.8), (37.0, 17.0, 5.4), (45.0, 27.0, 5.2), (31.0, 31.0, 4.8)
        ]
        # Stems first
        for idx, (hx, hy, hr) in enumerate(heads):
            bx = 32.0 + (hx - 32.0) * 0.35
            mx = (bx + hx) * 0.5 + (h2(idx, 9, seed) - 0.5) * 5.0
            my = (63.0 + hy) * 0.5
            c.paint_curve((bx, 63.5), (mx, my), (hx, hy + 2.0), 1.8, 1.1, s_lo, s_mid, alpha=1.0, wrap=False, cutout=True)
        # Painted blooms
        for idx, (hx, hy, hr) in enumerate(heads):
            if style == "dandelion":
                # Lush golden-yellow multi-layered fluffy floret cluster
                c.paint_disc(hx, hy, hr * 0.95, p_lo, p_mid, p_lo, alpha=1.0, cutout=True)
                for k in range(14):
                    a = k * (math.tau / 14.0) + idx * 0.4
                    px = hx + math.cos(a) * hr * 0.72
                    py = hy + math.sin(a) * hr * 0.65
                    c.paint_dab(px, py, hr * 0.42, hr * 0.24, a, p_hi if py < hy else p_mid, alpha=0.95, softness=0.3, wrap=False, cutout=True)
                c.paint_disc(hx - 0.5, hy - 0.5, hr * 0.38, cen, p_hi, p_mid, alpha=1.0, cutout=True)
            else:
                petals = 5 if style == "forget_me_not" else (10 if style == "aster" else 8)
                for k in range(petals):
                    a = k * (math.tau / petals) + idx * 0.3
                    px = hx + math.cos(a) * hr * 0.65
                    py = hy + math.sin(a) * hr * 0.60
                    pcol = p_hi if math.sin(a) < 0.1 else p_mid
                    if math.sin(a) > 0.55:
                        pcol = p_lo
                    c.paint_dab(px, py, hr * 0.52, hr * 0.26 if style != "forget_me_not" else hr * 0.38,
                                a, pcol, alpha=0.98, softness=0.28, wrap=False, cutout=True)
                c.paint_disc(hx, hy, hr * 0.36, cen, shade(cen, 1.25), shade(cen, 0.72), alpha=1.0, cutout=True)
    elif style in ("lupine", "goldenrod", "mustard"):
        # Tall flowering raceme spires!
        spires = [(20.0, 22.0, 38.0), (33.0, 10.0, 50.0), (45.0, 24.0, 36.0)]
        for s_idx, (sx, sy, sh) in enumerate(spires):
            bx = 32.0 + (sx - 32.0) * 0.35
            c.paint_curve((bx, 63.5), ((bx + sx) * 0.5, 63.0 - sh * 0.5), (sx, sy), 1.9, 0.9, s_lo, s_mid, alpha=1.0, wrap=False, cutout=True)
            buds = 14 if style == "lupine" else 16
            for b in range(buds):
                u = b / float(buds)
                fy = sy + u * (sh * 0.55)
                spread = (1.0 - abs(u - 0.55)) * (5.8 if style == "lupine" else 7.2)
                fx = sx + ((b % 2) * 2 - 1) * spread * 0.55 + (h2(b, s_idx, seed) - 0.5) * 3.0
                r = (2.2 + (1.0 - u * 0.4) * 1.4) if style == "lupine" else (1.8 + h2(b, s_idx + 5, seed) * 1.4)
                c.paint_disc(fx, fy, r, p_mid, p_hi, p_lo, alpha=0.98, cutout=True)
    elif style == "thistle":
        # Spiky silvery-green calyx cups topped with plush violet-magenta thistle plumes
        heads = [(20.0, 28.0, 6.2), (34.0, 16.0, 7.6), (46.0, 30.0, 5.8)]
        for idx, (hx, hy, hr) in enumerate(heads):
            bx = 32.0 + (hx - 32.0) * 0.35
            c.paint_curve((bx, 63.5), ((bx + hx) * 0.5, (63.0 + hy) * 0.5), (hx, hy + 4.0), 2.1, 1.3, s_lo, s_mid, alpha=1.0, wrap=False, cutout=True)
            # Soft violet plume fan
            for k in range(11):
                a = -math.pi * 0.88 + (k / 10.0) * math.pi * 0.76
                tx = hx + math.cos(a) * hr * 1.15
                ty = hy + math.sin(a) * hr * 1.15
                c.paint_curve((hx, hy + 1), (hx + math.cos(a) * hr * 0.5, hy + math.sin(a) * hr * 0.6), (tx, ty),
                              1.4, 0.45, p_lo, p_hi if k < 6 else p_mid, alpha=0.98, wrap=False, cutout=True)
            # Rounded spiny green calyx base
            c.paint_disc(hx, hy + 3.5, hr * 0.58, s_mid, s_hi, s_lo, alpha=1.0, cutout=True)
    c.finalize_cutout(105)
    return c


def make_mushroom(cap_hi, cap_mid, cap_lo, spots=False, seed=40):
    """Painterly forest mushroom cluster with curved cream stems and dome-shaded caps."""
    c_hi, c_mid, c_lo = hex_rgb(cap_hi), hex_rgb(cap_mid), hex_rgb(cap_lo)
    st_hi, st_mid, st_lo = hex_rgb("#F4EAD6"), hex_rgb("#D8C7A8"), hex_rgb("#9B8666")
    gill = hex_rgb("#B59D7A")
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    mushrooms = [(18.0, 40.0, 9.0, 5.8), (46.0, 42.0, 8.2, 5.2), (31.0, 27.0, 13.5, 8.6)]
    for idx, (cx, cy, rx, ry) in enumerate(mushrooms):
        # Slightly curved painterly stem
        lean = -2.0 if idx == 0 else (2.5 if idx == 1 else -1.0)
        c.paint_curve((cx + lean, 63.5), (cx + lean * 0.3, (63.5 + cy) * 0.5), (cx, cy + ry * 0.4),
                      rx * 0.36, rx * 0.25, st_lo, st_hi, alpha=1.0, wrap=False, cutout=True)
        # Underside gills shadow
        c.paint_dab(cx, cy + ry * 0.48, rx * 0.92, ry * 0.32, 0.0, gill, alpha=1.0, softness=0.25, wrap=False, cutout=True)
        # Smooth dome-shaded cap
        for py in range(int(cy - ry - 2), int(cy + ry * 0.65) + 1):
            dy = (py + 0.5 - cy) / ry
            for px in range(int(cx - rx - 2), int(cx + rx + 2) + 1):
                dx = (px + 0.5 - cx) / rx
                if dy > 0.48:
                    continue
                # Slightly bell-shaped mushroom silhouette
                r2 = dx * dx + (dy * (1.05 if dy < 0 else 1.45)) ** 2
                if r2 <= 1.0:
                    lit = -(dx * 0.55 + dy * 0.85)
                    col = mix(c_mid, c_hi, clampf(lit * 0.95)) if lit > 0 else mix(c_mid, c_lo, clampf(-lit * 0.95))
                    # Soft rim bounce light at cap skirt
                    if dy > 0.28:
                        col = mix(col, c_lo, 0.45)
                    c.over(px, py, col, 1.0 - smoothstep(0.84, 1.0, r2), wrap=False)
        if spots:
            for k in range(5):
                sx = cx + (h2(k, idx, seed) - 0.5) * rx * 1.25
                sy = cy - ry * 0.15 + (h2(k, idx + 7, seed) - 0.5) * ry * 0.65
                c.paint_disc(sx, sy, 1.5 + h2(k, idx + 11, seed) * 1.1, hex_rgb("#FAF3E0"), hex_rgb("#FFFFFF"), hex_rgb("#D6C9AD"), alpha=0.95, cutout=True)
    c.finalize_cutout(105)
    return c


def make_desert_plant(kind="cactus"):
    """Painterly arid flora: cactus_cholla, aloe rosette, or sagebrush shrub."""
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    if kind == "cactus":
        hi, mid, lo, deep = hex_rgb("#8DC263"), hex_rgb("#5A8E42"), hex_rgb("#3C662C"), hex_rgb("#26441C")
        # Trunk & curving saguaro/cholla arms
        arms = [
            ((32, 63.5), (31, 40), (32, 12), 6.2, 5.2),
            ((31, 44), (17, 42), (16, 22), 4.6, 3.8),
            ((33, 38), (47, 36), (48, 19), 4.4, 3.6),
        ]
        for p0, p1, p2, r0, r1 in arms:
            c.paint_curve(p0, p1, p2, r0 + 1.0, r1 + 0.8, deep, lo, alpha=1.0, wrap=False, cutout=True)
            c.paint_curve((p0[0] - 0.8, p0[1]), (p1[0] - 0.9, p1[1]), (p2[0] - 0.8, p2[1]), r0 * 0.72, r1 * 0.72, lo, mid, alpha=1.0, wrap=False, cutout=True)
            c.paint_curve((p0[0] - 1.8, p0[1]), (p1[0] - 1.8, p1[1]), (p2[0] - 1.6, p2[1]), r0 * 0.34, r1 * 0.32, mid, hi, alpha=0.9, wrap=False, cutout=True)
        # Tiny pale spines & sunlit desert blossom on tip
        for sx, sy in [(26, 26), (37, 20), (13, 28), (51, 24), (29, 46), (36, 52)]:
            c.paint_disc(sx, sy, 0.9, hex_rgb("#EAE4B8"), cutout=True)
        c.paint_disc(32, 10.5, 3.0, hex_rgb("#E88642"), hex_rgb("#FFD86E"), hex_rgb("#B54B24"), cutout=True)
    elif kind == "aloe":
        hi, mid, lo, deep = hex_rgb("#9EC87A"), hex_rgb("#6EA056"), hex_rgb("#48733B"), hex_rgb("#2C4C26")
        leaves = [(-1.05, 34), (-0.65, 44), (-0.22, 50), (0.25, 48), (0.68, 42), (1.08, 32)]
        for ang, length in leaves:
            tx = clampf(32 + math.sin(ang) * length * 0.88, 4, 60)
            ty = max(6, 63 - math.cos(ang * 0.72) * length)
            mx = 32 + math.sin(ang) * length * 0.35
            my = 63 - length * 0.58
            c.paint_curve((32, 63.5), (mx, my), (tx, ty), 4.8, 0.8, deep, lo, alpha=1.0, wrap=False, cutout=True)
            c.paint_curve((31.2, 62.5), (mx - 0.8, my - 0.6), (tx, ty), 3.1, 0.5, mid, hi, alpha=0.92, wrap=False, cutout=True)
    else:  # sagebrush
        wood_lo, wood_hi = hex_rgb("#5A4636"), hex_rgb("#846A52")
        f_hi, f_mid, f_lo = hex_rgb("#BAC6A0"), hex_rgb("#8F9E7A"), hex_rgb("#5F6E52")
        for ang in (-0.8, -0.3, 0.25, 0.78):
            tx = 32 + math.sin(ang) * 24
            ty = 63 - math.cos(ang) * 32
            c.paint_curve((32, 63.5), (32 + math.sin(ang) * 10, 48), (tx, ty), 2.5, 1.0, wood_lo, wood_hi, alpha=1.0, wrap=False, cutout=True)
        for i in range(28):
            a = h2(i, 1, 77) * math.tau
            dist = h2(i, 2, 77) * 18.0
            cx = clampf(32 + math.cos(a) * dist * 1.15, 8, 56)
            cy = clampf(38 + math.sin(a) * dist * 0.85, 14, 54)
            col = f_hi if cy < 32 else (f_lo if cy > 46 else f_mid)
            c.paint_dab(cx, cy, 4.5, 3.0, h2(i, 3, 77) * 3.14, col, alpha=0.92, softness=0.35, wrap=False, cutout=True)
    c.finalize_cutout(105)
    return c


def make_crop(kind="wheat"):
    """Painterly golden wheat sheaves or lush leafy garden carrots."""
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    if kind == "wheat":
        st_lo, st_hi = hex_rgb("#9E8238"), hex_rgb("#D8BC60")
        head_hi, head_mid, head_lo = hex_rgb("#FFF0A2"), hex_rgb("#E2BA4C"), hex_rgb("#A87E26")
        for i in range(9):
            bx = 10.0 + i * 5.5 + (h2(i, 1, 88) - 0.5) * 3.0
            lean = (i - 4) * 1.6 + (h2(i, 2, 88) - 0.5) * 5.0
            ty = 11.0 + h2(i, 3, 88) * 10.0
            tx = clampf(bx + lean, 6, 58)
            c.paint_curve((bx, 63.5), (bx + lean * 0.35, 42.0), (tx, ty + 14.0), 1.6, 1.0, st_lo, st_hi, alpha=1.0, wrap=False, cutout=True)
            # Heavy golden grain ear with overlapping kernels
            for k in range(6):
                ky = ty + k * 2.6
                kx = tx + (k % 2 - 0.5) * 2.2
                c.paint_dab(kx, ky, 2.3, 1.5, 0.5 if k % 2 == 0 else -0.5, head_hi if k < 2 else (head_mid if k < 4 else head_lo),
                            alpha=0.98, softness=0.25, wrap=False, cutout=True)
    else:  # carrots
        l_hi, l_mid, l_lo = hex_rgb("#88C448"), hex_rgb("#528E2E"), hex_rgb("#2F5E1E")
        o_hi, o_mid, o_lo = hex_rgb("#FF9C42"), hex_rgb("#E06A1E"), hex_rgb("#9E3F10")
        for bx in (18.0, 32.0, 47.0):
            # Plump orange carrot shoulder peeking out of soil
            c.paint_dab(bx, 58.0, 5.2, 6.2, 0.0, o_mid, alpha=1.0, softness=0.22, wrap=False, cutout=True)
            c.paint_dab(bx - 1.4, 56.5, 2.5, 3.8, -0.1, o_hi, alpha=0.85, softness=0.35, wrap=False, cutout=True)
            c.paint_dab(bx + 1.8, 59.0, 2.2, 3.8, 0.1, o_lo, alpha=0.75, softness=0.35, wrap=False, cutout=True)
            # Feathery green carrot greens
            for k in range(5):
                ang = -0.8 + k * 0.4
                tx = clampf(bx + math.sin(ang) * 18.0, 4, 60)
                ty = 26.0 + abs(ang) * 14.0
                c.paint_curve((bx, 54.0), (bx + math.sin(ang) * 7.0, 40.0), (tx, ty), 1.9, 0.6, l_lo, l_hi, alpha=1.0, wrap=False, cutout=True)
                c.paint_dab(tx, ty + 2, 3.2, 1.8, ang, l_mid, alpha=0.95, softness=0.3, wrap=False, cutout=True)
    c.finalize_cutout(105)
    return c


def make_amethyst_crystal_64():
    """Luminous faceted painterly violet amethyst crystal cluster (64x64 cutout)."""
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    core, hi, mid, lo, deep = hex_rgb("#FBE8FF"), hex_rgb("#D69BFF"), hex_rgb("#9F5CE8"), hex_rgb("#632CA8"), hex_rgb("#361466")

    def shard(bx, by, tx, ty, w_base):
        dx, dy = tx - bx, ty - by
        length = max(1.0, math.hypot(dx, dy))
        ux, uy = dx / length, dy / length
        nx, ny = -uy, ux
        for py in range(TILE):
            for px in range(TILE):
                rx, ry = px + 0.5 - bx, py + 0.5 - by
                along = rx * ux + ry * uy
                if along < -1.0 or along > length + 1.0:
                    continue
                t = clampf(along / length)
                # Hexagonal crystal profile: wide body, sharp chiseled tip at top 22%
                hw = w_base * (1.0 - 0.12 * t) if t < 0.78 else w_base * 0.88 * max(0.0, (1.0 - t) / 0.22)
                side = rx * nx + ry * ny
                if abs(side) <= hw:
                    u = side / max(0.5, hw)
                    if t > 0.84:
                        col = mix(hi, core, (t - 0.84) / 0.16)
                    elif u < -0.35:
                        col = mix(hi, core, 0.35 * (1.0 - abs(u + 0.65)))
                    elif u < 0.25:
                        col = mix(mid, hi, 0.35 * t)
                    else:
                        col = mix(lo, deep, clampf((u - 0.25) / 0.75))
                    # Crisp ridge line down crystal facet
                    if abs(u + 0.22) < 0.08:
                        col = mix(col, core, 0.55)
                    c.over(px, py, col, 1.0, wrap=False)

    shard(18, 63, 12, 26, 6.5)
    shard(47, 63, 53, 24, 6.8)
    shard(25, 63, 21, 16, 7.2)
    shard(40, 63, 45, 19, 6.8)
    shard(32, 63, 33, 6, 9.2)
    c.finalize_cutout(120)
    return c


def make_glowcap_64():
    """Bioluminescent cyan-teal cave mushroom cluster (64x64 painterly cutout)."""
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    st_hi, st_lo = hex_rgb("#E2F2EC"), hex_rgb("#6E968E")
    core, hi, mid, lo = hex_rgb("#E4FFF9"), hex_rgb("#7EF6DE"), hex_rgb("#34BEAC"), hex_rgb("#196E6E")
    mushrooms = [(16.0, 38.0, 9.5, 6.2), (48.0, 36.0, 10.0, 6.4), (31.0, 21.0, 14.5, 9.2)]
    for idx, (cx, cy, rx, ry) in enumerate(mushrooms):
        lean = -3.0 if idx == 0 else (3.5 if idx == 1 else -1.5)
        c.paint_curve((cx + lean, 63.5), (cx + lean * 0.25, (63.5 + cy) * 0.5), (cx, cy + ry * 0.35),
                      rx * 0.28, rx * 0.20, st_lo, st_hi, alpha=1.0, wrap=False, cutout=True)
        # Luminous underside gills
        c.paint_dab(cx, cy + ry * 0.42, rx * 0.90, ry * 0.28, 0.0, hi, alpha=0.95, softness=0.25, wrap=False, cutout=True)
        for py in range(int(cy - ry - 2), int(cy + ry * 0.6) + 1):
            dy = (py + 0.5 - cy) / ry
            for px in range(int(cx - rx - 2), int(cx + rx + 2) + 1):
                dx = (px + 0.5 - cx) / rx
                if dy > 0.45:
                    continue
                r2 = dx * dx + (dy * (1.0 if dy < 0 else 1.5)) ** 2
                if r2 <= 1.0:
                    glow = clampf(1.0 - math.hypot(dx + 0.2, dy + 0.45) * 0.85)
                    col = mix(lo, mid, smoothstep(0.0, 0.45, glow))
                    col = mix(col, hi, smoothstep(0.42, 0.78, glow))
                    col = mix(col, core, smoothstep(0.75, 1.0, glow))
                    c.over(px, py, col, 1.0 - smoothstep(0.84, 1.0, r2), wrap=False)
        # Glowing cyan spore speckles on cap
        for sx, sy in [(cx - rx * 0.35, cy - ry * 0.35), (cx + rx * 0.22, cy - ry * 0.25), (cx, cy - ry * 0.55)]:
            c.paint_disc(sx, sy, 1.4, core, core, hi, alpha=0.95, cutout=True)
    c.finalize_cutout(105)
    return c


def make_bone_pile_64():
    """Painterly dungeon ivory skull & crossed femurs (64x64 cutout)."""
    c = Canvas(TILE, TILE, (0, 0, 0, 0))
    hi, mid, lo, deep = hex_rgb("#FAF5E8"), hex_rgb("#DCD3BC"), hex_rgb("#A69A80"), hex_rgb("#352E2B")

    def bone(p0, p1):
        c.paint_curve(p0, ((p0[0] + p1[0]) * 0.5, (p0[1] + p1[1]) * 0.5 + 1.0), p1, 3.4, 3.4, lo, mid, alpha=1.0, wrap=False, cutout=True)
        c.paint_curve((p0[0], p0[1] - 1.1), ((p0[0] + p1[0]) * 0.5, (p0[1] + p1[1]) * 0.5 - 0.3), (p1[0], p1[1] - 1.1),
                      1.5, 1.5, mid, hi, alpha=0.9, wrap=False, cutout=True)
        for px, py in (p0, p1):
            c.paint_disc(px - 1.8, py - 1.4, 3.0, mid, hi, lo, cutout=True)
            c.paint_disc(px + 1.8, py + 1.4, 2.8, mid, hi, lo, cutout=True)

    bone((12, 57), (52, 46))
    bone((13, 47), (51, 58))
    # Shaded painterly skull resting atop crossed bones
    c.paint_disc(32, 36, 13.5, mid, hi, lo, cutout=True)
    c.paint_dab(32, 46, 9.5, 6.2, 0.0, mid, alpha=1.0, softness=0.22, wrap=False, cutout=True)
    c.paint_dab(32, 49, 8.0, 3.5, 0.0, lo, alpha=0.85, softness=0.35, wrap=False, cutout=True)
    # Dark eye sockets, nasal cavity & teeth crevices
    c.paint_disc(26.5, 37.5, 3.4, deep, hex_rgb("#4E4540"), deep, cutout=True)
    c.paint_disc(37.5, 37.5, 3.4, deep, hex_rgb("#4E4540"), deep, cutout=True)
    c.paint_dab(32, 42.5, 1.8, 2.5, 0.0, deep, alpha=1.0, softness=0.2, wrap=False, cutout=True)
    for tx in (27, 30, 34, 37):
        c.paint_curve((tx, 46.5), (tx, 49.0), (tx, 51.0), 0.7, 0.7, deep, deep, alpha=0.9, wrap=False, cutout=True)
    c.finalize_cutout(115)
    return c


def plant_specs():
    """Return list of (id, builder_fn, args) for all 25 core.json cross-plant textures."""
    return [
        ("plants/grass", make_grass_tuft, (["#A6D454", "#6DA83A", "#467926", "#2B5118"], 11, 12, (28, 48), False)),
        ("plants/grass2", make_grass_tuft, (["#B6DF60", "#7BB542", "#52862B", "#335B1B"], 12, 10, (20, 36), False)),
        ("plants/grass3", make_grass_tuft, (["#9AC64C", "#5E9632", "#3E6B22", "#264715"], 13, 13, (32, 54), True)),
        ("plants/sedge", make_grass_tuft, (["#C8D672", "#8FA84E", "#627A34", "#3E5220"], 14, 14, (34, 56), True)),
        ("plants/fern", make_fern, (["#88C64A", "#508E30", "#326420", "#1E4214"], 21, 5)),
        ("plants/fern2", make_fern, (["#6EA846", "#3E722C", "#274E1E", "#173413"], 22, 4)),
        ("plants/dandelion", make_wildflower, ("#FFF282", "#F2C636", "#C89218", "#FFE65C", ["#84B844", "#56882C", "#365B1C"], "dandelion", 31)),
        ("plants/oxeye_daisy", make_wildflower, ("#FFFFFF", "#ECEAE2", "#C4C2B8", "#F2BD34", ["#82B844", "#52862C", "#32581A"], "daisy", 32)),
        ("plants/aster", make_wildflower, ("#D2B8FF", "#9C78E2", "#6A4AB2", "#F4D04C", ["#7EB246", "#50802C", "#30541B"], "aster", 33)),
        ("plants/lupine", make_wildflower, ("#B6A8FF", "#6E66D8", "#463EA0", "#E4D8FF", ["#78AC44", "#4D7C2A", "#2E5019"], "lupine", 34)),
        ("plants/forget_me_not", make_wildflower, ("#B8DCFF", "#76B0F4", "#4A7EC4", "#FFE066", ["#84B84A", "#54862E", "#34581C"], "forget_me_not", 35)),
        ("plants/goldenrod", make_wildflower, ("#FFF080", "#E6BE36", "#B4881A", "#FFE866", ["#82B046", "#547E2C", "#34541C"], "goldenrod", 36)),
        ("plants/mustard", make_wildflower, ("#F6EB8C", "#D6C44C", "#A49228", "#FFF4A4", ["#A6BE68", "#748C3C", "#4B6024"], "mustard", 37)),
        ("plants/thistle", make_wildflower, ("#E4A6F0", "#B264C4", "#76368A", "#F4C8FF", ["#88A878", "#5A7A4C", "#385230"], "thistle", 38)),
        ("plants/mushroom_brown", make_mushroom, ("#C49A6E", "#966B44", "#644428", False, 41)),
        ("plants/mushroom_red", make_mushroom, ("#EC5B44", "#C63826", "#862018", True, 42)),
        ("plants/cactus_cholla", make_desert_plant, ("cactus",)),
        ("plants/aloe", make_desert_plant, ("aloe",)),
        ("plants/sagebrush", make_desert_plant, ("sagebrush",)),
        ("plants/crops/wheat_stage5", make_crop, ("wheat",)),
        ("plants/crops/carrots_stage4", make_crop, ("carrots",)),
        ("plants/amethyst_crystal", make_amethyst_crystal_64, ()),
        ("plants/glowcap", make_glowcap_64, ()),
        ("plants/bone_pile", make_bone_pile_64, ()),
    ]
