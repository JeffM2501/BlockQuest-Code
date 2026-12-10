"""Generate native 64x64 painterly voxel-fantasy block, variant & plant textures for BlockQuest.

Writes:
  * 60 base block textures + water + 117 authored ~2..~6 variants + 24 cross-plants -> assets/textures/blocks/
  * Smoothly upscales any remaining legacy 16x16 PNGs in assets/textures/blocks/ to 64x64 so zero
    size-mismatch warnings occur in the 64x64 atlas packer.
  * Optional preview contact sheets & 5x5 tiled wall/field sheets via --preview-dir DIR.

Pure Python standard library (zero external dependencies), multiprocessed across CPU cores.
Run from workspace root:
  python code/scripts/make_painterly_blocks.py [--preview-dir PATH] [--upscale-legacy]
"""

import argparse
from concurrent.futures import ProcessPoolExecutor
import math
import os
import time

from painterly_core import (
    Canvas, TILE, hex_rgb, clamp, clampf, smoothstep, mix, shift_rgb, shade,
    h2, value_grid, fbm_grid, aniso_fbm_grid, sample_bilinear_wrap, blend_border_locked,
    apply_height_lighting, add_painterly_brush_finish,
    upscale_legacy_16_to_64, save_contact_sheet, save_tiled_patch_sheet,
)
from painterly_plants import plant_specs

HERE = os.path.dirname(os.path.abspath(__file__))
CODE = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(CODE)
BLOCKS_DIR = os.path.join(WORKSPACE, "assets", "textures", "blocks")


# =================================================================================================
# 1. LUSH PAINTERLY TERRAIN: GRASS, DIRT, SAND, SNOW, MUD, FARMLAND, WATER
# =================================================================================================

def make_painterly_grass_top(variant=0):
    """Velvety hand-painted meadow turf with layered gouache dabs & graceful curved grass blades."""
    sun, hi, mid, lo, deep = (
        hex_rgb("#A6D454"), hex_rgb("#82BA42"), hex_rgb("#5E9632"),
        hex_rgb("#437325"), hex_rgb("#2F561B"),
    )
    warm_tip = hex_rgb("#C4DC5C")
    clover_hi, clover_lo = hex_rgb("#8AC64E"), hex_rgb("#4B7E2B")
    seed = 101 + variant * 43
    g_broad = fbm_grid(TILE, seed=seed, weights=((32, 0.50), (16, 0.35), (8, 0.15)))
    g_fine = fbm_grid(TILE, seed=seed + 17, weights=((8, 0.55), (4, 0.30), (2, 0.15)))
    g_flow = value_grid(TILE, 32, seed + 31)

    c = Canvas(TILE, TILE, mid)
    for i in range(TILE * TILE):
        v = g_broad[i] * 0.62 + g_fine[i] * 0.38
        if v > 0.56:
            col = mix(mid, hi, smoothstep(0.56, 0.86, v))
        elif v < 0.44:
            col = mix(lo, mid, smoothstep(0.16, 0.44, v))
        else:
            col = mid
        c.px[i] = col

    # Soft directional gouache meadow strokes following gentle breeze flow
    dab_count = 85 if variant != 2 else 95
    for i in range(dab_count):
        cx = h2(i, 1, seed + 5) * TILE
        cy = h2(i, 2, seed + 5) * TILE
        ang = -0.55 + (g_flow[(int(cy) % TILE) * TILE + (int(cx) % TILE)] - 0.5) * 0.85
        rx = 4.2 + h2(i, 3, seed + 5) * 5.2
        ry = 1.6 + h2(i, 4, seed + 5) * 1.9
        t = h2(i, 5, seed + 5)
        col = hi if t > 0.62 else (lo if t < 0.32 else mid)
        if variant == 4 and t > 0.84:
            col = mix(hi, warm_tip, 0.55)
        c.paint_dab(cx, cy, rx, ry, ang, col, alpha=0.28, softness=0.58, wrap=True)

    # Curved multi-pixel painterly grass blades (no Minecraft single-pixel dots!)
    blade_count = 20 if variant == 2 else 30
    tuft_shadow = mix(lo, deep, 0.32)
    for i in range(blade_count):
        bx = h2(i, 11, seed + 23) * TILE
        by = h2(i, 12, seed + 23) * TILE
        lean = -3.8 + h2(i, 13, seed + 23) * 7.6
        bh = 4.5 + h2(i, 14, seed + 23) * 4.5
        p0 = (bx, by)
        p1 = (bx + lean * 0.42, by - bh * 0.58)
        p2 = (bx + lean, by - bh)
        # Soft ground shadow beneath blade base
        c.paint_dab(bx + 0.8, by + 0.9, 2.2, 1.3, 0.0, tuft_shadow, alpha=0.32, softness=0.65, wrap=True)
        tip = warm_tip if (variant == 4 and i % 4 == 0) else (sun if i % 3 == 0 else hi)
        c.paint_curve(p0, p1, p2, 1.25, 0.35, lo, tip, alpha=0.68 if variant == 2 else 0.78, wrap=True)

    if variant == 3:
        # Soft painted clover rosettes tucked into the turf
        for k in range(4):
            cx = (8 + k * 15 + h2(k, 1, seed + 71) * 9) % TILE
            cy = (10 + k * 14 + h2(k, 2, seed + 71) * 10) % TILE
            c.paint_dab(cx + 0.8, cy + 1.0, 3.6, 3.0, 0.0, tuft_shadow, alpha=0.35, softness=0.6, wrap=True)
            for l in range(3):
                a = l * (math.tau / 3.0) + k * 0.5
                c.paint_dab(cx + math.cos(a) * 1.9, cy + math.sin(a) * 1.9, 1.9, 1.5, a,
                            clover_hi if l == 0 else clover_lo, alpha=0.72, softness=0.45, wrap=True)
    elif variant == 5:
        # Whisper-delicate sunlit wildflower buds scattered sparingly
        for k in range(3):
            fx = (11 + k * 21 + h2(k, 1, seed + 91) * 8) % TILE
            fy = (13 + k * 19 + h2(k, 2, seed + 91) * 8) % TILE
            c.paint_dab(fx + 0.6, fy + 0.8, 2.1, 1.6, 0.0, tuft_shadow, alpha=0.32, softness=0.55, wrap=True)
            c.paint_disc(fx, fy, 1.35, hex_rgb("#E8E28A"), hex_rgb("#FFF8BA"), hex_rgb("#B2AA4E"), alpha=0.72, wrap=True, cutout=False)

    return c


def make_painterly_dirt(variant=0):
    """Rich layered painterly forest earth with boundary-locked seamless heightfield, clods, pebbles & roots."""
    hi, mid, lo, deep = hex_rgb("#A6744C"), hex_rgb("#825535"), hex_rgb("#603C24"), hex_rgb("#422717")
    peb_hi, peb_mid, peb_lo = hex_rgb("#C2A07A"), hex_rgb("#9B7A58"), hex_rgb("#5A422E")
    seed = 201 + variant * 47
    # Shared seamless border field + unique interior field -> ZERO seams between any pair of dirt variants!
    g_sh = fbm_grid(TILE, seed=201, weights=((16, 0.44), (8, 0.36), (4, 0.20)))
    g1 = blend_border_locked(g_sh, fbm_grid(TILE, seed=seed, weights=((16, 0.44), (8, 0.36), (4, 0.20))), margin=11.0)
    a_sh = aniso_fbm_grid(TILE, seed=220, x_scale=0.85, y_scale=1.35, octaves=((16, 0.45), (8, 0.35), (4, 0.20)))
    g2 = blend_border_locked(a_sh, aniso_fbm_grid(TILE, seed=seed + 19, x_scale=0.85, y_scale=1.35, octaves=((16, 0.45), (8, 0.35), (4, 0.20))), margin=11.0)
    H = [g1[i] * 0.56 + g2[i] * 0.44 for i in range(TILE * TILE)]

    c = Canvas(TILE, TILE, mid)
    for i in range(TILE * TILE):
        v = H[i]
        c.px[i] = mix(lo, hi, smoothstep(0.20, 0.82, v))
    apply_height_lighting(c, H, hi, lo, deep, strength=2.6)
    # Paint interior brushstrokes slightly away from extreme edge so border stays locked across variants
    for i in range(72):
        cx = 6.0 + h2(i, 1, seed + 5) * (TILE - 12.0)
        cy = 6.0 + h2(i, 2, seed + 5) * (TILE - 12.0)
        rx = 3.5 + h2(i, 3, seed + 5) * 4.5
        ry = 1.6 + h2(i, 4, seed + 5) * 1.6
        ang = -0.2 + (h2(i, 5, seed + 5) - 0.5) * 0.8
        base = c.get(int(cx), int(cy))
        c.paint_dab(cx, cy, rx, ry, ang, shade(base, 0.90 + h2(i, 6, seed + 5) * 0.22), alpha=0.22, softness=0.55, wrap=False)

    # Smoothly shaded rounded river pebbles nestled in soil
    peb_count = 7 if variant != 2 else 5
    for i in range(peb_count):
        px = 7.0 + h2(i, 1, seed + 31) * (TILE - 14.0)
        py = 7.0 + h2(i, 2, seed + 31) * (TILE - 14.0)
        r = 1.5 + h2(i, 3, seed + 31) * 1.8
        c.paint_dab(px + 0.9, py + 1.0, r * 1.25, r * 0.95, 0.2, deep, alpha=0.40, softness=0.55, wrap=False)
        c.paint_disc(px, py, r, peb_mid, peb_hi, peb_lo, alpha=0.86, wrap=False, cutout=False)

    # Fine pale tree-root wisps on variants 3 and 4
    if variant in (3, 4):
        root_hi, root_lo = hex_rgb("#B28C60"), hex_rgb("#68482C")
        for k in range(3):
            rx = 10.0 + h2(k, 1, seed + 77) * 32.0
            ry = 10.0 + h2(k, 2, seed + 77) * 36.0
            c.paint_curve((rx, ry), (rx + 6, ry + 3), (rx + 12, ry + 7), 1.2, 0.4, root_lo, root_hi, alpha=0.58, wrap=False)
    return c


def make_painterly_grass_side(snow=False, variant=0):
    """Cascading painterly grass or snow overhang over forest earth; x=0 and x=63 lock depth for seamless cliffs."""
    c = make_painterly_dirt(variant=variant)
    seed = (340 if snow else 300) + variant * 37
    if snow:
        sun, hi, mid, lo, deep = (
            hex_rgb("#FFFFFF"), hex_rgb("#F2F6FC"), hex_rgb("#DCE7F5"),
            hex_rgb("#B6C9E0"), hex_rgb("#88A2C4"),
        )
    else:
        sun, hi, mid, lo, deep = (
            hex_rgb("#A6D454"), hex_rgb("#82BA42"), hex_rgb("#5E9632"),
            hex_rgb("#417024"), hex_rgb("#2A4C18"),
        )
    g_cap = fbm_grid(TILE, seed=seed, weights=((16, 0.55), (8, 0.30), (4, 0.15)))

    # Organic periodic overhang depth profile; locked to depth=18.0 at x=0 and x=63 for 100% seamless neighbors!
    phase1 = variant * 1.57
    phase2 = variant * 2.35
    depths = []
    for x in range(TILE):
        u = x / float(TILE)
        env = math.sin(u * math.pi)  # 0 at x=0 and x=63 -> guarantees identical edge depth across all variants!
        w = (
            math.sin(u * math.tau * 2.0 + phase1) * 4.5
            + math.sin(u * math.tau * 5.0 + phase2) * 2.6
            + math.cos(u * math.tau * 3.0 - phase1) * 2.2
        )
        depths.append(18.0 + w * (0.35 + 0.65 * env))

    # Paint soft ambient-occlusion shadow cast onto dirt underneath overhang first
    for x in range(TILE):
        d = depths[x]
        for y in range(int(d), min(TILE, int(d) + 9)):
            t = 1.0 - smoothstep(d, d + 8.5, y + 0.5)
            c.blend(x, y, hex_rgb("#2C1A10"), 0.52 * t, wrap=False)

    # Paint lush layered grass/snow drape from top down
    for x in range(TILE):
        d = depths[x]
        for y in range(min(TILE, int(d) + 2)):
            yf = y + 0.5
            if yf > d + 0.8:
                continue
            cov = 1.0 - smoothstep(d - 1.2, d + 0.8, yf)
            v = g_cap[y * TILE + x]
            # Vertical lighting gradient: bright sunlit crown at y=0, rich rounded underside near overhang lip
            ty = yf / max(1.0, d)
            if ty < 0.25:
                col = mix(sun, hi, ty / 0.25 * 0.65 + v * 0.35)
            elif ty > 0.72:
                col = mix(mid, lo, smoothstep(0.72, 1.0, ty))
                if ty > 0.88:
                    col = mix(col, deep, smoothstep(0.88, 1.0, ty) * 0.65)
            else:
                col = mix(hi, mid, smoothstep(0.20, 0.75, ty) * 0.75 + (1.0 - v) * 0.25)
            c.blend(x, y, col, cov, wrap=False)

    # Individual overhanging painted grass blades (or soft snow icicle pillows) along the drape!
    if not snow:
        for i in range(28):
            bx = 2.0 + (i + h2(i, 1, seed + 13) * 0.7) * (TILE - 4.0) / 28.0
            d = depths[int(bx) % TILE]
            blen = 5.0 + h2(i, 2, seed + 13) * 6.5
            lean = (h2(i, 3, seed + 13) - 0.5) * 4.0
            y0 = max(1.0, d - blen * 0.75)
            y2 = min(TILE - 2.0, d + blen * 0.45)
            c.paint_curve((bx, y0), (bx + lean * 0.4, (y0 + y2) * 0.5), (bx + lean, y2),
                          1.6, 0.45, hi if i % 2 == 0 else sun, lo, alpha=0.78, wrap=False)
    else:
        for i in range(18):
            bx = 3.0 + i * (TILE - 6.0) / 18.0
            d = depths[int(bx) % TILE]
            c.paint_dab(bx, d - 3.5, 4.2, 2.4, 0.0, sun, alpha=0.55, softness=0.55, wrap=False)
            c.paint_dab(bx + 1.0, d - 1.2, 3.5, 1.5, 0.0, lo, alpha=0.45, softness=0.55, wrap=False)
    return c


def make_painterly_sand(variant=0):
    """Silky wind-sculpted desert sand dunes with smooth heightfield shading & warm apricot troughs."""
    sun, hi, mid, lo, deep = (
        hex_rgb("#FAF0CC"), hex_rgb("#EFD79B"), hex_rgb("#DFC17B"),
        hex_rgb("#BE9C58"), hex_rgb("#96743A"),
    )
    seed = 501 + variant * 37
    g_w_sh = fbm_grid(TILE, seed=501, weights=((16, 0.58), (8, 0.28), (4, 0.14)))
    g_warp = blend_border_locked(g_w_sh, fbm_grid(TILE, seed=seed, weights=((16, 0.58), (8, 0.28), (4, 0.14))), margin=11.0)
    g_gr_sh = fbm_grid(TILE, seed=520, weights=((8, 0.55), (4, 0.30), (2, 0.15)))
    g_grain = blend_border_locked(g_gr_sh, fbm_grid(TILE, seed=seed + 19, weights=((8, 0.55), (4, 0.30), (2, 0.15))), margin=10.0)
    amp = 3.8
    H = [0.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            # Gentle periodic wind ripples with boundary-locked seamless drift across all 5 sand variants
            wy = y + math.sin(x * math.tau / TILE) * amp + (g_warp[idx] - 0.5) * 7.2
            wave = math.sin(wy * math.tau / 16.0) * 0.5 + 0.5
            dune = math.pow(wave, 0.85)
            h = dune * 0.56 + g_warp[idx] * 0.26 + g_grain[idx] * 0.18
            H[idx] = h
            c.px[idx] = mix(lo, hi, smoothstep(0.18, 0.88, h))
    apply_height_lighting(c, H, sun, lo, deep, strength=1.55)
    add_painterly_brush_finish(c, seed + 7, count=55, rx_range=(6.0, 12.0), ry_range=(1.4, 2.6), angle_base=0.05, angle_jitter=0.18, alpha=0.14)
    if variant == 3:
        # Wind-smoothed tiny desert pebble
        c.paint_dab(26.5, 37.5, 2.6, 1.8, 0.2, deep, alpha=0.35, softness=0.55, wrap=True)
        c.paint_disc(25.5, 36.5, 1.9, hex_rgb("#B8965A"), hex_rgb("#DEC282"), hex_rgb("#7C5D30"), alpha=0.85, wrap=True, cutout=False)
    elif variant == 4:
        # Subtle pearlescent shell speck
        c.paint_disc(44.0, 21.0, 1.6, hex_rgb("#F4EAD0"), hex_rgb("#FFFFFF"), hex_rgb("#BBA67E"), alpha=0.78, wrap=True, cutout=False)
    return c


def make_painterly_snow(variant=0):
    """Velvety painted alpine snowdrifts with soft periwinkle shadow hollows and warm sunlit crests."""
    sun, hi, mid, lo, deep = (
        hex_rgb("#FFFFFF"), hex_rgb("#F4F8FF"), hex_rgb("#E2ECF8"),
        hex_rgb("#BDD0E8"), hex_rgb("#96B0D2"),
    )
    seed = 401 + variant * 41
    g1 = fbm_grid(TILE, seed=seed, weights=((32, 0.55), (16, 0.30), (8, 0.15)))
    g2 = fbm_grid(TILE, seed=seed + 13, weights=((16, 0.55), (8, 0.30), (4, 0.15)))
    H = [0.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            drift = math.sin((y + math.sin(x * math.tau / TILE) * 4.5 + variant * 9.0) * math.tau / 32.0) * 0.5 + 0.5
            h = g1[idx] * 0.52 + drift * 0.32 + g2[idx] * 0.16
            H[idx] = h
            c.px[idx] = mix(lo, hi, smoothstep(0.15, 0.88, h))
    apply_height_lighting(c, H, sun, lo, deep, strength=1.7)
    add_painterly_brush_finish(c, seed + 5, count=50, rx_range=(5.0, 11.0), ry_range=(2.0, 4.0), angle_base=-0.25, alpha=0.18)
    # Delicate ice-crystal sunlit glints
    for i in range(14):
        sx = h2(i, 1, seed + 55) * TILE
        sy = h2(i, 2, seed + 55) * TILE
        c.paint_disc(sx, sy, 0.75, sun, sun, hi, alpha=0.75, wrap=True, cutout=False)
    return c


def make_painterly_mud(variant=0):
    """Smooth damp riverbank clay with painterly trowel sheen & subtle ripples."""
    hi, mid, lo, deep = hex_rgb("#BCA893"), hex_rgb("#98826E"), hex_rgb("#745F4E"), hex_rgb("#524134")
    seed = 210 + variant * 37
    g1 = fbm_grid(TILE, seed=seed, weights=((32, 0.48), (16, 0.32), (8, 0.14), (4, 0.06)))
    g2 = fbm_grid(TILE, seed=seed + 23, weights=((16, 0.6), (8, 0.4)))
    H = [g1[i] * 0.65 + g2[i] * 0.35 for i in range(TILE * TILE)]
    c = Canvas(TILE, TILE, mid)
    for i in range(TILE * TILE):
        c.px[i] = mix(lo, hi, smoothstep(0.18, 0.84, H[i]))
    apply_height_lighting(c, H, hex_rgb("#D6C6B4"), lo, deep, strength=2.2)
    add_painterly_brush_finish(c, seed + 9, count=65, rx_range=(5.0, 11.0), ry_range=(2.2, 4.2), angle_base=-0.3, alpha=0.20)
    if variant == 2:
        # Fine drying clay hairline crack
        c.paint_curve((14, 24), (26, 28), (36, 36), 0.9, 0.4, deep, lo, alpha=0.75, wrap=True)
        c.paint_curve((25, 27), (32, 22), (40, 20), 0.7, 0.35, deep, lo, alpha=0.65, wrap=True)
    elif variant in (1, 3):
        px, py = (20, 18) if variant == 1 else (42, 44)
        c.paint_disc(px, py, 2.3, hex_rgb("#A6927E"), hex_rgb("#CEBEA8"), deep, alpha=0.75, wrap=True, cutout=False)
    return c


def make_painterly_farmland(variant=0):
    """Mounded plowed garden soil rows with warm sunlit crests and moist dark furrows."""
    hi, mid, lo, deep = hex_rgb("#885D3D"), hex_rgb("#644128"), hex_rgb("#482D1B"), hex_rgb("#2C190E")
    seed = 190 + variant * 31
    g = fbm_grid(TILE, seed=seed, weights=((16, 0.45), (8, 0.35), (4, 0.20)))
    H = [0.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        # 4 aligned garden furrows per block (y % 16 == 15 is deepest trough)
        ry = (y % 16) / 16.0
        mound = math.sin(ry * math.pi)
        for x in range(TILE):
            idx = y * TILE + x
            h = mound * 0.78 + g[idx] * 0.22
            H[idx] = h
            col = mix(deep, hi, smoothstep(0.08, 0.92, h))
            c.px[idx] = col
    apply_height_lighting(c, H, hex_rgb("#A47652"), lo, deep, strength=2.9)
    add_painterly_brush_finish(c, seed + 5, count=50, rx_range=(5.0, 9.0), ry_range=(1.4, 2.5), angle_base=0.0, angle_jitter=0.12, alpha=0.16)
    for i in range(6):
        px = h2(i, 1, seed + 41) * TILE
        py = (i % 4) * 16 + 4 + h2(i, 2, seed + 41) * 7
        c.paint_disc(px, py, 1.4 + h2(i, 3, seed + 41), mid, hi, deep, alpha=0.72, wrap=True, cutout=False)
    return c


def make_painterly_water():
    """Smooth low-contrast stylized azure-teal water with soft flowing painterly caustic bands."""
    hi, mid, lo = hex_rgb("#78BCE0"), hex_rgb("#4A8EC2"), hex_rgb("#356FA0")
    g1 = fbm_grid(TILE, seed=601, weights=((32, 0.55), (16, 0.30), (8, 0.15)))
    g2 = fbm_grid(TILE, seed=607, weights=((16, 0.55), (8, 0.30), (4, 0.15)))
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            # Gentle flowing watercolor ripple ribbons (low contrast so water shader's Fresnel & sun glint lead)
            w = math.sin((x * 0.196 + y * 0.098 + g1[idx] * 3.8)) * 0.5 + 0.5
            caustic = smoothstep(0.68, 0.96, w * 0.65 + g2[idx] * 0.35)
            col = mix(lo, mid, smoothstep(0.15, 0.85, g1[idx]))
            col = mix(col, hi, caustic * 0.52)
            c.px[idx] = col
    add_painterly_brush_finish(c, 619, count=45, rx_range=(6.0, 12.0), ry_range=(2.0, 3.6), angle_base=0.35, alpha=0.12)
    return c


# =================================================================================================
# 2. SCULPTED PAINTERLY STONE, CLIFFS, MARBLE & HAND-HEWN ASHLAR MASONRY
# =================================================================================================

def make_painterly_stone(palette, seed=10, crack_density=0.22, variant=0):
    """Sculpted fantasy cliff & cave rock: boundary-locked sweeping geological strata & chiseled rock planes."""
    hi, mid, lo, deep = [hex_rgb(k) for k in palette]
    vseed = seed + variant * 53

    def rock_fields(s):
        wx = fbm_grid(TILE, seed=s + 3, weights=((16, 0.60), (8, 0.40)))
        wy = fbm_grid(TILE, seed=s + 7, weights=((16, 0.60), (8, 0.40)))
        sa = aniso_fbm_grid(TILE, seed=s + 13, x_scale=0.50, y_scale=1.80, octaves=((16, 0.45), (8, 0.35), (4, 0.20)))
        sb = aniso_fbm_grid(TILE, seed=s + 23, x_scale=0.95, y_scale=1.15, octaves=((16, 0.48), (8, 0.34), (4, 0.18)))
        fn = fbm_grid(TILE, seed=s + 29, weights=((8, 0.55), (4, 0.30), (2, 0.15)))
        h_out = [0.0] * (TILE * TILE)
        ao_out = [1.0] * (TILE * TILE)
        for y in range(TILE):
            for x in range(TILE):
                idx = y * TILE + x
                qx = (x + (wx[idx] - 0.5) * 11.0) % TILE
                qy = (y + (wy[idx] - 0.5) * 8.5) % TILE
                a = sample_bilinear_wrap(sa, TILE, qx, qy)
                b = sample_bilinear_wrap(sb, TILE, qx, qy)
                raw = a * 0.58 + b * 0.42
                # Crisp sculpted rock-shelf terraces (broad gouache planes with clean angled bevels!)
                st = 4.5
                frac_s = (raw * st) % 1.0
                terr = math.floor(raw * st) / st + smoothstep(0.24, 0.76, frac_s) / st
                ridge = abs(frac_s - 0.5) * 2.0
                h_out[idx] = terr * 0.78 + fn[idx] * 0.22
                ao_out[idx] = 0.70 + 0.30 * (1.0 - smoothstep(0.80, 1.0, ridge))
        return h_out, ao_out, sb

    h_sh, ao_sh, sb_sh = rock_fields(seed)
    if variant == 0:
        H, ao, sb = h_sh, ao_sh, sb_sh
    else:
        h_v, ao_v, sb_v = rock_fields(vseed)
        H = blend_border_locked(h_sh, h_v, margin=12.0)
        ao = blend_border_locked(ao_sh, ao_v, margin=12.0)
        sb = blend_border_locked(sb_sh, sb_v, margin=12.0)

    c = Canvas(TILE, TILE, mid)
    for i in range(TILE * TILE):
        h = H[i]
        col = mix(lo, hi, smoothstep(0.16, 0.84, h))
        w_shift = (sb[i] - 0.5) * 12.0
        col = shift_rgb(col, int(w_shift), int(w_shift * 0.35), int(-w_shift * 0.85))
        c.px[i] = mix(mid, col, 0.80)

    apply_height_lighting(c, H, hi, lo, deep, strength=3.4, ao_map=ao)
    # Soft interior gouache rock planes (kept off extreme borders so every variant pair joins seamlessly!)
    for i in range(75):
        cx = 7.0 + h2(i, 1, vseed + 61) * (TILE - 14.0)
        cy = 7.0 + h2(i, 2, vseed + 61) * (TILE - 14.0)
        rx = 5.0 + h2(i, 3, vseed + 61) * 6.5
        ry = 1.8 + h2(i, 4, vseed + 61) * 2.0
        ang = -0.10 + (h2(i, 5, vseed + 61) - 0.5) * 0.45
        base = c.get(int(cx), int(cy))
        c.paint_dab(cx, cy, rx, ry, ang, shade(base, 0.90 + h2(i, 6, vseed + 61) * 0.22), alpha=0.18, softness=0.52, wrap=False)
    return c


def make_painterly_masonry(palette, rows=4, cols=2, seed=20, variant=0, moss_tint=0.0, cracked=False):
    """Hand-hewn fantasy ashlar stonework: warped chiseled edges, 3D beveled faces, painterly stone glazes."""
    hi, mid, lo, mortar = [hex_rgb(k) for k in palette]
    vseed = seed + variant * 59
    rh = TILE // rows
    cw = TILE // cols

    # Organic edge-warp grids so masonry feels hand-dressed rather than rigid Minecraft rectangles
    wx = fbm_grid(TILE, seed=vseed + 3, weights=((16, 0.6), (8, 0.4)))
    wy = fbm_grid(TILE, seed=vseed + 7, weights=((16, 0.6), (8, 0.4)))
    chisel = aniso_fbm_grid(TILE, seed=vseed + 17, x_scale=0.5, y_scale=1.5)
    fine = fbm_grid(TILE, seed=vseed + 29, weights=((8, 0.55), (4, 0.30), (2, 0.15)))

    # Optional split half-stone on variants 2 and 4 (breaks strict brick cadence while keeping course seams locked!)
    split_target = None
    if variant == 2 and rows == 4 and cols == 2:
        split_target = ((seed + 1) % rows, seed % cols)
    elif variant == 4 and rows == 4 and cols == 2:
        split_target = ((seed + 3) % rows, (seed + 1) % cols)

    # Zero-centered per-stone tone & warm/cool hue glaze so walls never checkerboard
    stone_tints = {}
    stone_warm = {}
    vals = []
    for r in range(rows):
        for b in range(cols * 2):
            v = (h2(b, r, vseed) - 0.5) * 0.24
            stone_tints[(r, b)] = v
            stone_warm[(r, b)] = (h2(b + 17, r + 9, vseed + 11) - 0.5) * 14.0
            vals.append(v)
    mean_v = sum(vals) / max(1, len(vals))
    for k in stone_tints:
        stone_tints[k] -= mean_v

    H = [0.0] * (TILE * TILE)
    ao = [1.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, mortar)
    mortar_mask = [0.0] * (TILE * TILE)

    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            # Subtle organic hand-hewn warp (0.85px Y, 1.35px X; zero Y-warp right on outer row seams?
            # Wait: wrapping wy seamlessly guarantees top/bottom courses align identically across blocks!)
            qy = (y + (wy[idx] - 0.5) * 1.9) % TILE
            qx = (x + (wx[idx] - 0.5) * 2.4) % TILE
            r = int(qy // rh) % rows
            ly = qy - r * rh
            shift_x = (cw // 2) if (r % 2 == 1) else 0
            sx = (qx - shift_x) % TILE
            b = int(sx // cw) % cols
            lx = sx - b * cw

            # Check half-stone split inside target stone
            sub_b = b * 2
            eff_cw = float(cw)
            eff_lx = lx
            if split_target == (r, b):
                half = cw * 0.5
                if lx >= half:
                    sub_b = b * 2 + 1
                    eff_lx = lx - half
                eff_cw = half

            # Distance to nearest stone edge (rounded worn stone corners via soft-min!)
            dx_edge = min(eff_lx, eff_cw - eff_lx)
            dy_edge = min(ly, rh - ly)
            # Smooth rounded corner distance
            corner_r = 2.6
            cx_d = max(0.0, corner_r - dx_edge)
            cy_d = max(0.0, corner_r - dy_edge)
            dist_edge = min(dx_edge, dy_edge) - (math.hypot(cx_d, cy_d) - max(cx_d, cy_d)) * 0.72

            mortar_w = 1.45 if cols == 2 else 1.25
            bevel_w = 4.2 if cols == 2 else 3.2
            if dist_edge < mortar_w:
                m_f = 0.0
                ao[idx] = 0.42 + 0.18 * fine[idx]
                mortar_mask[idx] = 1.0
                mcol = shade(mortar, 0.88 + 0.24 * fine[idx])
                c.px[idx] = mcol
                H[idx] = 0.08 * fine[idx]
            else:
                bevel = smoothstep(mortar_w, mortar_w + bevel_w, dist_edge)
                # Slightly crowned weathered stone face with subtle chisel striations
                dome = math.pow(bevel, 0.62)
                surf = chisel[idx] * 0.62 + fine[idx] * 0.38
                H[idx] = 0.18 + dome * (0.64 + 0.20 * surf)
                ao[idx] = 0.58 + 0.42 * smoothstep(mortar_w, mortar_w + 2.4, dist_edge)
                mortar_mask[idx] = 1.0 - smoothstep(mortar_w, mortar_w + 2.6, dist_edge)

                base = shade(mid, 1.0 + stone_tints[(r, sub_b)])
                w_sh = stone_warm[(r, sub_b)]
                base = shift_rgb(base, int(w_sh), int(w_sh * 0.35), int(-w_sh * 0.8))
                # Soft painterly surface variation inside each stone
                col = mix(lo, hi, smoothstep(0.18, 0.85, surf))
                c.px[idx] = mix(base, col, 0.38)

    apply_height_lighting(c, H, hi, lo, mortar, strength=3.2, ao_map=ao)
    add_painterly_brush_finish(c, vseed + 41, count=65, rx_range=(4.0, 9.0), ry_range=(1.6, 3.0), angle_base=-0.08, angle_jitter=0.25, alpha=0.14)

    # Hand-painted hairline stone cracks & chipped corners on select variants
    crack_count = 3 if cracked else (2 if variant in (1, 4) else (1 if variant == 3 else 0))
    for k in range(crack_count):
        rr = (k * 2 + variant + seed) % rows
        bb = (k + variant) % cols
        shift_x = (cw // 2) if (rr % 2 == 1) else 0
        cx0 = (bb * cw + shift_x + cw * (0.28 + 0.44 * h2(k, 1, vseed + 71))) % TILE
        cy0 = rr * rh + 2.5
        cy2 = rr * rh + rh - 2.5
        cx2 = cx0 + (h2(k, 2, vseed + 71) - 0.5) * 9.0
        p1 = ((cx0 + cx2) * 0.5 + (h2(k, 3, vseed + 71) - 0.5) * 4.0, (cy0 + cy2) * 0.5)
        c.paint_curve((cx0 + 0.9, cy0), (p1[0] + 0.9, p1[1]), (cx2 + 0.9, cy2), 0.7, 0.4, hi, hi, alpha=0.45, wrap=True)
        c.paint_curve((cx0, cy0), p1, (cx2, cy2), 0.95, 0.45, mortar, lo, alpha=0.78, wrap=True)

    if variant in (1, 3, 4) and rows == 4:
        # Soft weathered chip on one stone corner
        rr = (variant + seed) % rows
        shift_x = (cw // 2) if (rr % 2 == 1) else 0
        chip_x = (shift_x + 2.5) % TILE
        chip_y = rr * rh + 2.5
        c.paint_dab(chip_x, chip_y, 2.8, 2.2, 0.4, mortar, alpha=0.68, softness=0.4, wrap=True)
        c.paint_dab(chip_x + 1.8, chip_y + 1.2, 1.8, 1.2, 0.4, hi, alpha=0.42, softness=0.5, wrap=True)

    # Velvety tucked mortar moss wisps (on mossy variants)
    if moss_tint > 0.0:
        mg = fbm_grid(TILE, seed=vseed + 131, weights=((16, 0.55), (8, 0.30), (4, 0.15)))
        m_hi, m_mid, m_lo = hex_rgb("#7EB246"), hex_rgb("#518030"), hex_rgb("#32541F")
        for y in range(TILE):
            for x in range(TILE):
                idx = y * TILE + x
                border = min(x, TILE - 1 - x, y, TILE - 1 - y)
                b_fade = smoothstep(0.0, 5.0, border)
                score = mg[idx] * 0.75 + mortar_mask[idx] * 0.42 - (1.0 - b_fade) * 0.25
                if score > 0.78 - 0.10 * moss_tint:
                    t = smoothstep(0.76 - 0.10 * moss_tint, 0.96, score) * moss_tint
                    mcol = m_hi if mg[idx] > 0.68 else (m_mid if mg[idx] > 0.52 else m_lo)
                    c.blend(x, y, mcol, min(0.85, t * 1.15), wrap=False)
    return c


def make_painterly_cobble(palette, seed=30, mossy=False, variant=0, gravel=False):
    """Hand-laid domed river/field cobblestones via domain-warped torus Voronoi heightfield."""
    hi, mid, lo, mortar = [hex_rgb(k) for k in palette]
    vseed = seed + variant * 53
    wx = fbm_grid(TILE, seed=vseed + 5, weights=((16, 0.65), (8, 0.35)))
    wy = fbm_grid(TILE, seed=vseed + 9, weights=((16, 0.65), (8, 0.35)))
    surf = fbm_grid(TILE, seed=vseed + 17, weights=((8, 0.55), (4, 0.30), (2, 0.15)))

    # Well-spaced organic stone centers on 64x64 torus: lock outer ring (gx==0 or gy==0) to shared seed so
    # stones straddling voxel edges match 100% seamlessly across ANY pair of cobblestone variants!
    wx_sh = fbm_grid(TILE, seed=seed + 5, weights=((16, 0.65), (8, 0.35)))
    wy_sh = fbm_grid(TILE, seed=seed + 9, weights=((16, 0.65), (8, 0.35)))
    wx = blend_border_locked(wx_sh, wx, margin=10.0)
    wy = blend_border_locked(wy_sh, wy, margin=10.0)
    grid_n = 5 if gravel else 4
    step = TILE / float(grid_n)
    pts = []
    for gy in range(grid_n):
        for gx in range(grid_n):
            is_border = (gx == 0 or gy == 0)
            pseed = seed if is_border else vseed
            px = (gx + 0.18 + h2(gx, gy, pseed + 1) * 0.64) * step
            py = (gy + 0.18 + h2(gx, gy, pseed + 2) * 0.64) * step
            if gy % 2 == 1:
                px = (px + step * 0.42) % TILE
            tint = (h2(gx, gy, pseed + 3) - 0.5) * (0.34 if gravel else 0.24)
            warm = (h2(gx, gy, pseed + 4) - 0.5) * (20.0 if gravel else 12.0)
            pts.append((px, py, tint, warm))
    mean_t = sum(p[2] for p in pts) / len(pts)
    pts = [(px, py, t - mean_t, w) for (px, py, t, w) in pts]

    H = [0.0] * (TILE * TILE)
    ao = [1.0] * (TILE * TILE)
    edge_map = [0.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, mortar)
    warp_amp = 4.2 if gravel else 5.8
    mortar_w = 1.6 if gravel else 2.2

    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            qx = (x + (wx[idx] - 0.5) * warp_amp) % TILE
            qy = (y + (wy[idx] - 0.5) * warp_amp) % TILE
            d1 = d2 = 999.0
            best = 0
            for pi, (px, py, _, _) in enumerate(pts):
                dx = ((qx - px + 32.0) % TILE) - 32.0
                dy = ((qy - py + 32.0) % TILE) - 32.0
                d = math.hypot(dx * 0.94, dy * 1.06)
                if d < d1:
                    d2, d1, best = d1, d, pi
                elif d < d2:
                    d2 = d
            edge = d2 - d1
            edge_map[idx] = edge
            if edge < mortar_w:
                H[idx] = 0.08 * surf[idx]
                ao[idx] = 0.52 + 0.20 * surf[idx]
                c.px[idx] = shade(mortar, 0.90 + 0.20 * surf[idx])
            else:
                dome = math.pow(smoothstep(mortar_w, mortar_w + (4.2 if gravel else 6.2), edge), 0.58)
                H[idx] = 0.16 + dome * (0.72 + 0.16 * surf[idx])
                ao[idx] = 0.62 + 0.38 * smoothstep(mortar_w, mortar_w + 3.0, edge)
                _, _, tint, warm = pts[best]
                base = shade(mid, 1.0 + tint)
                base = shift_rgb(base, int(warm), int(warm * 0.35), int(-warm * 0.75))
                col = mix(lo, hi, smoothstep(0.18, 0.86, surf[idx]))
                c.px[idx] = mix(base, col, 0.34)

    apply_height_lighting(c, H, hi, lo, mortar, strength=3.4, ao_map=ao)
    add_painterly_brush_finish(c, vseed + 33, count=55, rx_range=(3.2, 6.5), ry_range=(1.8, 3.2), alpha=0.14)

    if mossy:
        # Velvety painterly moss cushions nestled in mortar crevices (softly tapered near tile border so
        # adjacent cobblestone_mossy variants blend seamlessly without square cuts!)
        mg = fbm_grid(TILE, seed=vseed + 91, weights=((16, 0.52), (8, 0.32), (4, 0.16)))
        m_hi, m_mid, m_lo, m_deep = hex_rgb("#7EB448"), hex_rgb("#518230"), hex_rgb("#376021"), hex_rgb("#244215")
        for y in range(TILE):
            for x in range(TILE):
                idx = y * TILE + x
                edge = edge_map[idx]
                border = min(x, TILE - 1 - x, y, TILE - 1 - y)
                b_fade = smoothstep(0.0, 6.0, border)
                crevice = 1.0 - smoothstep(1.5, 6.0, edge)
                score = mg[idx] * 0.68 + crevice * 0.44 - (1.0 - b_fade) * 0.28
                if score > 0.62:
                    t = smoothstep(0.60, 0.82, score)
                    mcol = m_hi if score > 0.88 else (m_mid if score > 0.74 else m_lo)
                    c.blend(x, y, mcol, min(0.95, t * 1.1), wrap=False)
        # Tiny painted moss tuft dabs for velvety depth
        for i in range(28):
            mx = 6.0 + h2(i, 1, vseed + 109) * (TILE - 12.0)
            my = 6.0 + h2(i, 2, vseed + 109) * (TILE - 12.0)
            idx = (int(my) % TILE) * TILE + (int(mx) % TILE)
            if edge_map[idx] < 4.5 and mg[idx] > 0.48:
                c.paint_dab(mx, my, 2.8, 2.0, h2(i, 3, vseed + 109) * 3.14, m_hi if i % 2 == 0 else m_mid,
                            alpha=0.55, softness=0.5, wrap=False)
    return c


def make_painterly_marble(bricks=False, variant=0):
    if bricks:
        return make_painterly_masonry(["#FAF8F3", "#E8E3D9", "#CBC5BA", "#9B958C"], rows=4, cols=2, seed=220, variant=variant)
    hi, mid, lo, vein, vein_soft = (
        hex_rgb("#FDFBF7"), hex_rgb("#ECE7DF"), hex_rgb("#D6D0C5"),
        hex_rgb("#A69E92"), hex_rgb("#C4BDB2"),
    )
    seed = 221 + variant * 37
    g1 = fbm_grid(TILE, seed=seed, weights=((32, 0.55), (16, 0.30), (8, 0.15)))
    g2 = fbm_grid(TILE, seed=seed + 13, weights=((16, 0.50), (8, 0.32), (4, 0.18)))
    # Smooth seamless watercolor marble veins using periodic torus waves + domain warp
    slopes = [(1.0, 1.0), (1.0, -1.0), (2.0, 1.0), (1.0, 2.0)]
    sx, sy = slopes[variant % 4]
    phase = variant * 1.7
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            col = mix(lo, hi, smoothstep(0.15, 0.88, g1[idx]))
            # Domain-warped ridge vein: abs(sin(...)) approaches 0 smoothly along sweeping organic ribbons!
            arg = (x * sx + y * sy) * (math.tau / TILE) + phase + (g1[idx] - 0.5) * 3.2 + (g2[idx] - 0.5) * 1.4
            v_primary = 1.0 - smoothstep(0.0, 0.14, abs(math.sin(arg)))
            v_halo = 1.0 - smoothstep(0.0, 0.36, abs(math.sin(arg)))
            col = mix(col, vein_soft, v_halo * 0.45)
            col = mix(col, vein, v_primary * 0.65)
            c.px[idx] = col
    add_painterly_brush_finish(c, seed + 29, count=45, rx_range=(6.0, 12.0), ry_range=(2.0, 3.8), angle_base=0.6, alpha=0.10)
    return c


# =================================================================================================
# 3. HAND-PLANED TIMBER PLANKS, TREE BARK, FOLIAGE, ROOFS & DRAPED CLOTH
# =================================================================================================

def make_painterly_planks(palette, seed=60, variant=0):
    """4 horizontal hand-planed timber planks with flowing domain-warped wood grain, chamfered grooves & knots."""
    hi, mid, lo, seam = [hex_rgb(k) for k in palette]
    vseed = seed + variant * 47
    grain_warp = aniso_fbm_grid(TILE, seed=vseed + 3, x_scale=0.35, y_scale=1.6)
    grain_fine = aniso_fbm_grid(TILE, seed=vseed + 11, x_scale=0.25, y_scale=3.2)

    # Interior plank joints (never near x=0 or x=63 so boards flow seamlessly across blocks!)
    joint_sets = [
        [16, 44, 10, 50],
        [36, 14, 48, 24],
        [12, 34, 52, 20],
        [42, 20, 14, 38],
    ]
    joints = joint_sets[variant % 4]
    raw_tints = [(h2(i, vseed, 5) - 0.5) * 0.16 for i in range(8)]
    mean_t = sum(raw_tints) / len(raw_tints)

    # Optional knot center on variants 1 and 3
    knot = None
    if variant in (1, 3):
        kp = 1 if variant == 1 else 2
        jx_k = joints[(kp + seed) % 4]
        kx = (jx_k + 28) % TILE
        if 8 <= kx <= 56 and abs(kx - jx_k) > 10:
            knot = (kx, kp * 16 + 7.5)

    H = [0.0] * (TILE * TILE)
    ao = [1.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, mid)
    for p in range(4):
        y0 = p * 16
        jx = joints[(p + seed) % 4]
        for dy in range(16):
            y = y0 + dy
            for x in range(TILE):
                idx = y * TILE + x
                # Soft chamfered horizontal & vertical plank grooves
                d_row = min(dy, 15.5 - dy)
                d_jnt = abs(x - jx)
                d_edge = min(d_row, d_jnt)
                groove = smoothstep(0.6, 2.8, d_edge)
                # Flowing cathedral wood-grain rings (warped horizontally + deflected around knot!)
                ky_off = 0.0
                knot_d = 99.0
                if knot and p == int(knot[1] // 16):
                    kdx = (x - knot[0]) * 0.55
                    kdy = (y - knot[1]) * 1.15
                    knot_d = math.hypot(kdx, kdy)
                    ky_off = math.exp(-knot_d * 0.25) * 5.0 * (1.0 if y >= knot[1] else -1.0)
                ring_phase = (dy + ky_off + (grain_warp[idx] - 0.5) * 6.5) * 1.15
                ring = math.sin(ring_phase) * 0.5 + 0.5
                grain = ring * 0.48 + grain_fine[idx] * 0.52

                H[idx] = 0.15 + groove * (0.68 + 0.16 * grain)
                ao[idx] = 0.42 + 0.58 * smoothstep(0.4, 2.4, d_edge)

                board_id = p * 2 + (1 if x > jx else 0)
                base = shade(mid, 1.0 + raw_tints[board_id] - mean_t)
                col = mix(lo, hi, smoothstep(0.16, 0.88, grain))
                col = mix(base, col, 0.55)
                if knot_d < 4.5:
                    kt = 1.0 - smoothstep(1.2, 4.5, knot_d)
                    col = mix(col, seam, kt * 0.72)
                    H[idx] -= kt * 0.15
                if d_edge < 0.85:
                    col = mix(seam, col, d_edge / 0.85 * 0.35)
                c.px[idx] = col

    apply_height_lighting(c, H, hi, lo, seam, strength=2.6, ao_map=ao)
    # Subtle hand-forged wooden/iron peg beside each plank joint
    for p in range(4):
        y0 = p * 16
        jx = joints[(p + seed) % 4]
        for nx in ((jx - 3.0) % TILE, (jx + 3.0) % TILE):
            c.paint_disc(nx, y0 + 7.5, 0.95, seam, mix(lo, hi, 0.35), hex_rgb("#24150A"), alpha=0.55, wrap=True, cutout=False)
    return c


def make_painterly_log_side(palette, seed=70, variant=0):
    """Deeply sculpted painterly bark ridges & fissures (aligned vertical phase so tall trunks connect!)."""
    hi, mid, lo, groove = [hex_rgb(k) for k in palette]
    vseed = seed + variant * 37
    bark_w = aniso_fbm_grid(TILE, seed=vseed, x_scale=1.6, y_scale=0.35)
    fine = aniso_fbm_grid(TILE, seed=vseed + 17, x_scale=2.4, y_scale=0.6)
    H = [0.0] * (TILE * TILE)
    ao = [1.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            # Periodic 8-ridge vertical bark phase + organic warp
            ridge = math.sin((x + (bark_w[idx] - 0.5) * 4.5) * math.tau / 16.0) * 0.5 + 0.5
            plate = smoothstep(0.18, 0.82, ridge * 0.62 + bark_w[idx] * 0.38)
            h = plate * 0.76 + fine[idx] * 0.24
            H[idx] = h
            ao[idx] = 0.48 + 0.52 * smoothstep(0.12, 0.55, plate)
            col = mix(lo, hi, smoothstep(0.20, 0.86, h))
            c.px[idx] = mix(mid, col, 0.78)
    apply_height_lighting(c, H, hi, lo, groove, strength=3.4, ao_map=ao)
    # Organic bark knot on variant 1, weathered moss-flecked bark cleft on variant 2
    if variant == 1:
        c.paint_dab(25, 29, 4.8, 6.2, 0.08, groove, alpha=0.72, softness=0.4, wrap=True)
        c.paint_dab(24, 28, 2.8, 3.6, 0.08, lo, alpha=0.82, softness=0.45, wrap=True)
        c.paint_dab(22.5, 25.5, 2.0, 2.8, 0.08, hi, alpha=0.52, softness=0.55, wrap=True)
    elif variant == 2:
        c.paint_curve((44, 14), (42, 28), (45, 42), 1.8, 0.9, groove, lo, alpha=0.75, wrap=True)
        c.paint_dab(41, 24, 3.2, 5.5, 0.0, hex_rgb("#688A46"), alpha=0.35, softness=0.6, wrap=True)
    return c


def make_painterly_log_top(bark_col, ring_hi, ring_mid, ring_lo):
    """Organic hand-painted cut timber rings with radial seasoning checks & gnarled bark border."""
    bk, hi, mid, lo = hex_rgb(bark_col), hex_rgb(ring_hi), hex_rgb(ring_mid), hex_rgb(ring_lo)
    bk_hi, bk_lo = shade(bk, 1.25), shade(bk, 0.68)
    g = fbm_grid(TILE, seed=79, weights=((16, 0.55), (8, 0.30), (4, 0.15)))
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        for x in range(TILE):
            dx, dy = x + 0.5 - 32.0, y + 0.5 - 32.0
            edge_d = min(x, TILE - 1 - x, y, TILE - 1 - y)
            w = (g[y * TILE + x] - 0.5) * 4.5
            r = math.hypot(dx, dy) + w
            if edge_d < 4.5 + (g[y * TILE + x] - 0.5) * 2.5:
                col = mix(bk_lo, bk_hi, smoothstep(0.2, 0.85, g[y * TILE + x]))
            elif edge_d < 6.5:
                col = mix(bk, lo, 0.55)
            else:
                ring = math.sin(r * 1.15) * 0.5 + 0.5
                col = mix(lo, hi, smoothstep(0.18, 0.86, ring * 0.72 + g[y * TILE + x] * 0.28))
                if r < 7.0:
                    col = mix(col, mix(lo, bk, 0.45), 1.0 - r / 7.0)
            c.set(x, y, col)
    # Subtle radial heartwood check cracks
    for ang in (0.4, 2.3, 4.4):
        c.paint_curve((32, 32), (32 + math.cos(ang) * 9, 32 + math.sin(ang) * 9),
                      (32 + math.cos(ang) * 18, 32 + math.sin(ang) * 18), 0.9, 0.3, bk_lo, lo, alpha=0.62, wrap=False)
    return c


def make_painterly_leaves(palette, seed=80, variant=0):
    """Lush overlapping painted foliage leaf clusters with warm sunlit rims and deep cool canopy shade."""
    hi, mid, lo, deep = [hex_rgb(k) for k in palette]
    sun = shade(hi, 1.18)
    vseed = seed + variant * 43
    g = fbm_grid(TILE, seed=vseed, weights=((16, 0.55), (8, 0.30), (4, 0.15)))
    c = Canvas(TILE, TILE, deep)
    for i in range(TILE * TILE):
        c.px[i] = mix(deep, lo, smoothstep(0.2, 0.85, g[i]) * 0.65)

    # Layer 1: deep shadow leaf beds -> Layer 2: mid-canopy foliage -> Layer 3: sunlit outer leaf tips!
    layers = [
        (58, lo, 4.8, 2.8, 0.85, 1),
        (54, mid, 4.4, 2.5, 0.88, 2),
        (46, hi, 3.8, 2.1, 0.86, 3),
        (24, sun, 2.8, 1.5, 0.75, 4),
    ]
    for count, col, rx_m, ry_m, alpha, lid in layers:
        for i in range(count):
            cx = h2(i, lid * 7 + 1, vseed) * TILE
            cy = h2(i, lid * 7 + 2, vseed) * TILE
            # Bias sunlit leaves toward warmer clusters of fBm canopy light
            if lid >= 3 and g[(int(cy) % TILE) * TILE + (int(cx) % TILE)] < (0.36 if lid == 3 else 0.54):
                continue
            ang = h2(i, lid * 7 + 3, vseed) * math.tau
            rx = rx_m * (0.75 + h2(i, lid * 7 + 4, vseed) * 0.5)
            ry = ry_m * (0.75 + h2(i, lid * 7 + 5, vseed) * 0.5)
            # Soft drop shadow under upper leaves
            if lid >= 2:
                c.paint_dab(cx + 1.2, cy + 1.5, rx * 0.95, ry * 0.95, ang, deep, alpha=0.35, softness=0.45, wrap=True)
            lcol = shade(col, 0.92 + h2(i, lid * 7 + 6, vseed) * 0.18)
            c.paint_dab(cx, cy, rx, ry, ang, lcol, alpha=alpha, softness=0.32, wrap=True)
    return c


def make_painterly_slate_tiles(variant=0):
    """Curved scalloped medieval blue-slate roof shingles with soft overlapping shadows & subtle lichen."""
    hi, mid, lo, deep = hex_rgb("#8290A6"), hex_rgb("#5A667A"), hex_rgb("#3E4858"), hex_rgb("#222833")
    vseed = 111 + variant * 47
    surf = fbm_grid(TILE, seed=vseed + 9, weights=((16, 0.5), (8, 0.32), (4, 0.18)))
    # 4 rows x 4 scalloped shingles per 64x64 tile (16x16 per shingle, staggered by 8px on odd rows)
    raw_tints = [(h2(col_i, row, vseed) - 0.5) * 0.24 for row in range(4) for col_i in range(4)]
    mean_t = sum(raw_tints) / len(raw_tints)

    H = [0.0] * (TILE * TILE)
    ao = [1.0] * (TILE * TILE)
    c = Canvas(TILE, TILE, deep)

    for y in range(TILE):
        for x in range(TILE):
            idx = y * TILE + x
            # Determine which overlapping scalloped shingle sits on top at (x, y)
            # Each row overlaps slightly onto the row below with a rounded bottom lip!
            r_base = y // 16
            best_row = r_base
            # Check if the rounded scallop from the row ABOVE extends down into y
            r_above = (r_base - 1) % 4
            ox_above = 8 if (r_above % 2 == 1) else 0
            lx_above = ((x - ox_above) % 16) - 8.0
            ly_above = (y % 16)
            # Rounded scallop arch sticking 3.5px below the row line
            arch_above = 3.2 * max(0.0, 1.0 - (lx_above / 7.5) ** 2)
            if ly_above < arch_above:
                best_row = r_above
                ly = 16.0 + ly_above
                ox = ox_above
            else:
                ly = float(ly_above)
                ox = 8 if (r_base % 2 == 1) else 0

            sx = (x - ox) % TILE
            col_i = (sx // 16) % 4
            lx = sx - col_i * 16
            center_x = lx - 8.0
            arch_bot = 16.0 + 3.2 * max(0.0, 1.0 - (center_x / 7.5) ** 2)
            d_bot = arch_bot - ly
            d_side = min(lx, 16.0 - lx)

            # Soft cast shadow immediately below the overlapping scallop above
            shadow_under = smoothstep(arch_above, arch_above + 3.8, ly_above) if best_row == r_base else 1.0
            bevel = smoothstep(0.0, 2.2, min(d_bot, d_side))
            slope = (ly / 19.0) * 0.45 + 0.35  # tilted roof shingle slope
            H[idx] = slope * bevel + surf[idx] * 0.16
            ao[idx] = (0.45 + 0.55 * shadow_under) * (0.50 + 0.50 * smoothstep(0.0, 1.6, min(d_bot, d_side)))

            tint = raw_tints[best_row * 4 + col_i] - mean_t
            base = shade(mid, 1.0 + tint)
            base = shift_rgb(base, int((h2(col_i, best_row, vseed + 23) - 0.5) * 10), 0, int((h2(col_i, best_row, vseed + 25) - 0.5) * 12))
            col = mix(lo, hi, smoothstep(0.18, 0.86, surf[idx]))
            col = mix(base, col, 0.38)
            # Subtle sunlit weathered edge along bottom curved lip of each slate tile
            if 0.8 < d_bot < 2.2:
                col = mix(col, hi, 0.38)
            c.px[idx] = col

    apply_height_lighting(c, H, hi, lo, deep, strength=2.6, ao_map=ao)
    add_painterly_brush_finish(c, vseed + 37, count=50, rx_range=(3.0, 6.5), ry_range=(1.8, 3.2), alpha=0.14)
    if variant in (1, 3):
        # Subtle chipped shingle corner
        cx = 16 * ((variant + 1) % 4) + (8 if variant % 2 == 1 else 0) + 12
        cy = variant * 16 + 13
        c.paint_dab(cx % TILE, cy % TILE, 3.0, 2.4, 0.3, deep, alpha=0.78, softness=0.35, wrap=True)
    if variant == 2:
        # Delicate sage roof lichen tufts
        for lx, ly in [(24, 22), (48, 52), (10, 40)]:
            c.paint_dab(lx, ly, 3.8, 2.6, 0.4, hex_rgb("#6E8D70"), alpha=0.52, softness=0.55, wrap=True)
            c.paint_dab(lx - 0.8, ly - 0.6, 2.0, 1.5, 0.2, hex_rgb("#8EAD86"), alpha=0.45, softness=0.5, wrap=True)
    return c


def make_painterly_thatch(side=True, variant=0):
    """Golden layered wheat-straw thatch with individual curved painted straw strands & braided twine."""
    sun, hi, mid, lo, deep = (
        hex_rgb("#F6DF86"), hex_rgb("#E5C462"), hex_rgb("#C49B3E"),
        hex_rgb("#936E24"), hex_rgb("#5E4314"),
    )
    vseed = (91 if side else 191) + variant * 37
    g = aniso_fbm_grid(TILE, seed=vseed, x_scale=2.2 if side else 1.2, y_scale=0.5 if side else 1.2)
    c = Canvas(TILE, TILE, mid)
    for i in range(TILE * TILE):
        c.px[i] = mix(lo, hi, smoothstep(0.16, 0.86, g[i]))

    if side:
        # 4 overlapping golden straw tiers (aligned across blocks!) with hundreds of flowing straw strokes
        for tier in range(4):
            y_top = tier * 16
            # Soft shadow cast beneath the straw lip above
            for x in range(TILE):
                for dy in range(4):
                    c.blend(x, (y_top + dy) % TILE, deep, 0.45 * (1.0 - dy / 4.0), wrap=True)
            for s in range(46):
                sx = h2(s, tier * 5 + 1, vseed) * TILE
                lean = (h2(s, tier * 5 + 2, vseed) - 0.5) * 3.8
                slen = 13.0 + h2(s, tier * 5 + 3, vseed) * 5.0
                tcol = sun if s % 4 == 0 else (hi if s % 2 == 0 else mid)
                bcol = lo if s % 3 == 0 else deep
                c.paint_curve((sx, y_top), (sx + lean * 0.5, y_top + slen * 0.55), (sx + lean, y_top + slen),
                              1.15, 0.55, tcol, bcol, alpha=0.82, wrap=True)
        # Braided hemp twine bindings at aligned y=24 and y=56
        rope_hi, rope_mid, rope_lo = hex_rgb("#C89456"), hex_rgb("#986734"), hex_rgb("#5A3818")
        for ry in (24, 56):
            for x in range(TILE):
                twist = math.sin(x * 0.78 + variant) * 0.5 + 0.5
                c.blend(x, ry - 2, deep, 0.55, wrap=True)
                c.set(x, ry - 1, mix(rope_mid, rope_hi, twist), True)
                c.set(x, ry, mix(rope_lo, rope_mid, twist), True)
                c.set(x, ry + 1, rope_lo, True)
                c.blend(x, ry + 2, deep, 0.65, wrap=True)
    else:
        # Woven thatch roof top: dense overlapping painted golden wisps
        for s in range(150):
            sx = h2(s, 1, vseed) * TILE
            sy = h2(s, 2, vseed) * TILE
            ang = -0.35 + (h2(s, 3, vseed) - 0.5) * 0.85
            slen = 7.0 + h2(s, 4, vseed) * 7.0
            p0 = (sx, sy)
            p2 = (sx + math.cos(ang) * slen, sy + math.sin(ang) * slen)
            p1 = ((p0[0] + p2[0]) * 0.5, (p0[1] + p2[1]) * 0.5 - 1.2)
            col0 = sun if s % 4 == 0 else (hi if s % 2 == 0 else mid)
            col1 = lo if s % 3 == 0 else mid
            c.paint_curve(p0, p1, p2, 1.1, 0.45, col0, col1, alpha=0.72, wrap=True)
    return c


def make_painterly_cloth(base_hex, stripe_hex):
    """Softly draped woven medieval market awning canvas with linen weave & gentle fold shading."""
    base, stripe = hex_rgb(base_hex), hex_rgb(stripe_hex)
    g = fbm_grid(TILE, seed=sum(base[:3]), weights=((32, 0.55), (16, 0.30), (8, 0.15)))
    c = Canvas(TILE, TILE, base)
    for y in range(TILE):
        # Gentle vertical canopy drape shading (slightly brighter along sunlit ridges, softer near scalloped hem)
        hem = 0.90 + 0.10 * smoothstep(0, 6, min(y, TILE - 1 - y))
        for x in range(TILE):
            # 2 crisp broad stripes per 64px (matching original 16px awning cadence!)
            is_stripe = ((x // 16) % 2 == 1)
            col = stripe if is_stripe else base
            # Soft painterly fabric fold wave across each stripe + fine linen cross-weave
            fold = 0.93 + 0.13 * (math.sin(x * math.tau / 16.0) * 0.5 + 0.5)
            weave = 0.96 + 0.08 * ((math.sin(x * 1.57) * math.sin(y * 1.57)) * 0.5 + 0.5)
            brush = 0.95 + 0.10 * g[y * TILE + x]
            c.set(x, y, shade(col, fold * weave * brush * hem))
    # Subtle stitched seam thread along stripe borders
    for sx in (0, 16, 32, 48):
        for y in range(0, TILE, 4):
            c.blend(sx, y, shade(base, 0.65), 0.45, wrap=True)
            c.blend(sx, y + 1, shade(base, 0.65), 0.45, wrap=True)
    return c


# =================================================================================================
# 4. PAINTERLY ORES, CRAFTING STATIONS & DUNGEON SPECIAL BLOCKS (64x64)
# =================================================================================================

def make_painterly_ore(ore_palette, seed=130):
    """Faceted metallic/crystalline ore pockets embedded into sculpted 64x64 cliff rock."""
    c = make_painterly_stone(["#B2B6BE", "#8B909A", "#686E7A", "#464C58"], seed=10, crack_density=0.14, variant=0)
    o_hi, o_mid, o_lo, o_rim = [hex_rgb(k) for k in ore_palette]
    pockets = [
        (14, 13, 7.5), (44, 15, 6.8), (29, 31, 8.2), (50, 42, 7.0), (13, 48, 6.6),
    ]
    ox, oy = (seed * 9) % TILE, (seed * 13) % TILE
    for p_idx, (px, py, rad) in enumerate(pockets):
        cx, cy = (px + ox) % TILE, (py + oy) % TILE
        # Recessed dark rock socket around each mineral vein
        c.paint_dab(cx + 1.2, cy + 1.6, rad * 1.15, rad * 0.82, 0.35 * p_idx, o_rim, alpha=0.78, softness=0.45, wrap=True)
        # Cluster of 3-4 faceted metallic ore chunks
        for k in range(4):
            a = k * 1.55 + p_idx * 0.7
            ox2 = cx + math.cos(a) * rad * 0.38
            oy2 = cy + math.sin(a) * rad * 0.32
            r = rad * (0.42 if k == 0 else 0.32)
            c.paint_disc(ox2, oy2, r, o_mid, o_hi, o_lo, alpha=0.96, wrap=True, cutout=False)
            # Crisp specular glint on top-left facet
            c.paint_disc(ox2 - r * 0.32, oy2 - r * 0.32, max(0.8, r * 0.28), shade(o_hi, 1.22), shade(o_hi, 1.25), o_hi, alpha=0.85, wrap=True, cutout=False)
    return c


def make_painterly_workbench_top():
    """Master carpenter's oak bench top: mitered border trim, etched drafting grid, iron tools & buckled leather strap."""
    c = make_painterly_planks(["#D4A466", "#B07C42", "#885B2D", "#543519"], seed=140, variant=0)
    trim_hi, trim_mid, dark = hex_rgb("#9A6838"), hex_rgb("#6E4624"), hex_rgb("#3B2210")
    # Beveled oak frame around all 4 edges
    for y in range(TILE):
        for x in range(TILE):
            if x < 4 or x >= 60 or y < 4 or y >= 60:
                if x < 2 or y < 2:
                    c.blend(x, y, trim_hi, 0.72)
                elif x >= 62 or y >= 62:
                    c.blend(x, y, dark, 0.85)
                else:
                    c.blend(x, y, trim_mid, 0.75)
            elif x == 4 or y == 4:
                c.blend(x, y, dark, 0.55)
    # Carved 3x3 artisan crafting grid (cols 8..44, rows 8..44)
    grid_lo, grid_hi = hex_rgb("#5A361A"), hex_rgb("#DFB276")
    for k in (8, 20, 32, 44):
        c.paint_curve((8, k), (26, k), (44, k), 0.9, 0.9, grid_lo, grid_lo, alpha=0.82, wrap=False)
        c.paint_curve((8, k + 1.2), (26, k + 1.2), (44, k + 1.2), 0.6, 0.6, grid_hi, grid_hi, alpha=0.35, wrap=False)
        c.paint_curve((k, 8), (k, 26), (k, 44), 0.9, 0.9, grid_lo, grid_lo, alpha=0.82, wrap=False)
    # Hand-painted forged steel hammer resting on right side (cols 48..58)
    steel_hi, steel_mid, steel_lo = hex_rgb("#E2E8F0"), hex_rgb("#A8B2C0"), hex_rgb("#5B6370")
    handle_hi, handle_lo = hex_rgb("#B27844"), hex_rgb("#6A4220")
    c.paint_dab(53, 19, 6.5, 4.0, 0.08, dark, alpha=0.45, softness=0.45, wrap=False)
    c.paint_curve((52, 20), (52, 34), (52, 47), 2.1, 1.9, handle_lo, handle_hi, alpha=1.0, wrap=False)
    c.paint_dab(52.5, 17.5, 5.8, 3.4, 0.04, steel_mid, alpha=1.0, softness=0.22, wrap=False)
    c.paint_dab(51.2, 16.4, 4.2, 1.5, 0.04, steel_hi, alpha=0.88, softness=0.35, wrap=False)
    c.paint_dab(53.5, 19.2, 4.2, 1.2, 0.04, steel_lo, alpha=0.75, softness=0.35, wrap=False)
    # Red-brown stitched leather tool strap with brass buckle along bottom
    c.paint_curve((10, 52), (28, 52), (45, 52), 2.8, 2.8, hex_rgb("#9E3E2E"), hex_rgb("#782C20"), alpha=0.95, wrap=False)
    c.paint_curve((10, 50.8), (28, 50.8), (45, 50.8), 0.8, 0.8, hex_rgb("#C9624E"), hex_rgb("#C9624E"), alpha=0.55, wrap=False)
    c.paint_disc(26, 52, 3.2, hex_rgb("#E8C252"), hex_rgb("#FFF0A0"), hex_rgb("#9E7A24"), alpha=1.0, wrap=False, cutout=False)
    return c


def make_painterly_workbench_side():
    """Sturdy timber workshop bench side with thick tabletop overhang, framed legs & hanging iron tools."""
    c = make_painterly_planks(["#CA9A5E", "#A6733D", "#805428", "#503216"], seed=145, variant=0)
    frame_hi, frame_mid, dark = hex_rgb("#8C5B30"), hex_rgb("#684120"), hex_rgb("#382010")
    # Thick oak tabletop lip across top 14 pixels
    for y in range(14):
        for x in range(TILE):
            if y < 3:
                c.blend(x, y, hex_rgb("#E6BC80"), 0.85)
            elif y < 10:
                c.blend(x, y, hex_rgb("#B68248"), 0.72)
            elif y < 12:
                c.blend(x, y, frame_mid, 0.85)
            else:
                c.blend(x, y, dark, 0.90)
    # Cast shadow under tabletop lip
    for y in range(14, 20):
        t = 1.0 - (y - 14) / 6.0
        for x in range(TILE):
            c.blend(x, y, dark, 0.50 * t)
    # Corner timber posts
    for y in range(12, TILE):
        for x in list(range(0, 8)) + list(range(56, 64)):
            is_edge = x in (7, 56)
            c.blend(x, y, dark if is_edge else frame_mid, 0.85)
            if x in (1, 2, 58, 59):
                c.blend(x, y, frame_hi, 0.45)
    # Mid tool shelf
    for y in range(36, 42):
        for x in range(8, 56):
            c.blend(x, y, dark if y in (36, 41) else frame_mid, 0.88)
    # Hanging forged iron hand-saw & mallet silhouetted cleanly above shelf
    steel_hi, steel_mid, steel_lo = hex_rgb("#DCE4EE"), hex_rgb("#A6B0BE"), hex_rgb("#5A6270")
    c.paint_curve((18, 22), (23, 27), (28, 34), 3.2, 2.2, steel_mid, steel_hi, alpha=0.95, wrap=False)
    c.paint_disc(16.5, 20.5, 3.2, hex_rgb("#8E562A"), hex_rgb("#BC7F4A"), dark, alpha=1.0, wrap=False, cutout=False)
    c.paint_dab(42, 22, 5.5, 3.2, 0.0, steel_mid, alpha=0.98, softness=0.22, wrap=False)
    c.paint_dab(41, 21, 4.0, 1.3, 0.0, steel_hi, alpha=0.85, softness=0.35, wrap=False)
    c.paint_curve((42, 24), (42, 30), (42, 35), 1.8, 1.7, hex_rgb("#966032"), hex_rgb("#68401E"), alpha=1.0, wrap=False)
    return c


def make_painterly_forge_front():
    """Arched dark masonry blacksmith hearth with glowing molten coals, dancing flames & wrought-iron grate."""
    c = make_painterly_masonry(["#90949E", "#6A6E78", "#4D515B", "#2B2E36"], rows=4, cols=2, seed=150, variant=0)
    # Warm ember bounce glow illuminating masonry around firebox arch
    for y in range(10, 62):
        for x in range(4, 60):
            d = math.hypot((x - 32.0) * 0.9, (y - 42.0) * 0.85)
            if d < 28.0:
                c.blend(x, y, hex_rgb("#FF7A24"), (1.0 - d / 28.0) ** 2 * 0.38, wrap=False)
    # Recessed dark stone arch firebox (x=12..52, y=18..56)
    for y in range(16, 57):
        for x in range(11, 53):
            dx = (x - 32.0) / 20.0
            arch_top = 18.0 + dx * dx * 10.0
            if y >= arch_top:
                # Stone arch rim
                if y < arch_top + 2.5 or x < 13 or x > 50:
                    c.set(x, y, hex_rgb("#363942"))
                else:
                    # Glowing molten coal bed & dancing orange-gold fire!
                    fy = (y - arch_top) / max(1.0, 56.0 - arch_top)
                    fx = abs(dx)
                    flame_w = 0.85 - (1.0 - fy) * 0.55 + math.sin(x * 0.45) * 0.10
                    if fy > 0.72:
                        col = mix(hex_rgb("#FF741C"), hex_rgb("#FFF082"), smoothstep(0.0, 0.85, 1.0 - fx * 0.7))
                    elif fx < flame_w:
                        t = clampf(fy * 1.15 - fx * 0.6)
                        col = mix(hex_rgb("#B82C12"), hex_rgb("#FF9E2C"), smoothstep(0.15, 0.65, t))
                        col = mix(col, hex_rgb("#FFF288"), smoothstep(0.65, 0.95, t))
                    else:
                        col = hex_rgb("#24191C")
                    c.set(x, y, col)
    # Wrought-iron hearth bars & stone hearth sill
    iron, iron_hi = hex_rgb("#2D313A"), hex_rgb("#686E7C")
    for bx in (20, 32, 44):
        for y in range(22, 55):
            c.set(bx - 1, y, iron)
            c.set(bx, y, iron_hi)
            c.set(bx + 1, y, iron)
    for y in range(54, 59):
        for x in range(10, 54):
            c.set(x, y, iron_hi if y == 54 else (iron if y < 58 else hex_rgb("#1B1D24")))
    return c


def make_painterly_forge_top():
    """Dark masonry forge top with recessed iron brazier grate & glowing ember core."""
    c = make_painterly_masonry(["#8A8E98", "#666A74", "#4A4E58", "#2A2D35"], rows=4, cols=2, seed=152, variant=0)
    for y in range(14, 50):
        for x in range(14, 50):
            if x < 17 or x >= 47 or y < 17 or y >= 47:
                c.set(x, y, hex_rgb("#353942"))
            else:
                d = math.hypot(x - 31.5, y - 31.5) / 16.0
                col = mix(hex_rgb("#FFF082"), hex_rgb("#F2721E"), smoothstep(0.15, 0.62, d))
                col = mix(col, hex_rgb("#6A1D12"), smoothstep(0.58, 1.0, d))
                c.set(x, y, col)
    # Iron grate bars across ember pit
    for k in (24, 32, 40):
        for i in range(16, 48):
            c.set(k, i, hex_rgb("#2C3038"))
            c.set(k + 1, i, hex_rgb("#4C515C"))
    return c


def make_painterly_runeforge_side():
    """Carved obsidian-slate altar etched with softly glowing violet-cyan arcane diamond & corner runes."""
    c = make_painterly_masonry(["#6C6A82", "#4B485F", "#343246", "#1E1C2B"], rows=4, cols=2, seed=160, variant=0)
    rim, dark = hex_rgb("#827FA0"), hex_rgb("#1A1826")
    # Ornate carved bevel frame
    for y in range(TILE):
        for x in range(TILE):
            if x < 4 or x >= 60 or y < 4 or y >= 60:
                c.blend(x, y, rim if (x < 4 or y < 4) else dark, 0.78)
            elif 11 <= x <= 52 and 11 <= y <= 52:
                c.blend(x, y, hex_rgb("#262436"), 0.82)
    # Soft arcane ambient aura
    glow, core, cyan = hex_rgb("#A66BFF"), hex_rgb("#F0D6FF"), hex_rgb("#7BE8FF")
    for y in range(8, 56):
        for x in range(8, 56):
            d = abs(x - 31.5) + abs(y - 31.5)
            aura = math.exp(-abs(d - 16.0) * 0.25) * 0.55 + math.exp(-math.hypot(x - 31.5, y - 31.5) * 0.14) * 0.65
            c.blend(x, y, glow, min(0.75, aura), wrap=False)
    # Crisp glowing etched diamond & center crystal
    pts = [(31.5, 15.5), (47.5, 31.5), (31.5, 47.5), (15.5, 31.5)]
    for i in range(4):
        p0, p2 = pts[i], pts[(i + 1) % 4]
        c.paint_curve(p0, ((p0[0] + p2[0]) * 0.5, (p0[1] + p2[1]) * 0.5), p2, 1.5, 1.5, glow, core, alpha=0.95, wrap=False)
    c.paint_disc(31.5, 31.5, 4.5, cyan, core, glow, alpha=1.0, wrap=False, cutout=False)
    for rx, ry in [(15, 15), (48, 15), (15, 48), (48, 48)]:
        c.paint_disc(rx, ry, 2.2, glow, core, hex_rgb("#6832C4"), alpha=0.95, wrap=False, cutout=False)
    return c


def make_painterly_runeforge_top():
    """Carved obsidian-slate altar top inlaid with a softly glowing arcane runic circle."""
    c = make_painterly_stone(["#5E5B74", "#3E3C52", "#2C2A3E", "#1A1826"], seed=165, crack_density=0.1, variant=0)
    rim, dark = hex_rgb("#827FA0"), hex_rgb("#1A1826")
    glow, core, cyan = hex_rgb("#A264FF"), hex_rgb("#F2DCFF"), hex_rgb("#7BE8FF")
    for y in range(TILE):
        for x in range(TILE):
            if x < 4 or x >= 60 or y < 4 or y >= 60:
                c.blend(x, y, rim if (x < 4 or y < 4) else dark, 0.80)
            d = math.hypot(x - 31.5, y - 31.5)
            ring = math.exp(-abs(d - 19.5) * 0.55)
            inner = math.exp(-d * 0.18)
            c.blend(x, y, glow, min(0.85, ring * 0.85 + inner * 0.55))
            if abs(d - 19.5) < 1.35:
                c.blend(x, y, core, 0.85)
            elif d < 6.5:
                c.blend(x, y, core if d < 3.2 else cyan, 0.92)
    # Four glowing cardinal rune spokes
    for p0, p2 in [((31.5, 12), (31.5, 24)), ((31.5, 40), (31.5, 52)), ((12, 31.5), (24, 31.5)), ((40, 31.5), (52, 31.5))]:
        c.paint_curve(p0, ((p0[0] + p2[0]) * 0.5, (p0[1] + p2[1]) * 0.5), p2, 1.3, 1.3, glow, cyan, alpha=0.88, wrap=False)
    return c


def make_painterly_portal_frame():
    """Obsidian-violet carved dungeon portal stone with luminous inset arcane inlays."""
    c = make_painterly_masonry(["#60557D", "#443B5C", "#2E2742", "#1B1629"], rows=4, cols=2, seed=170, variant=0)
    glow, core = hex_rgb("#9F68FA"), hex_rgb("#EAD0FF")
    for ry in (9.5, 54.5):
        c.paint_curve((10, ry), (32, ry), (54, ry), 2.2, 2.2, glow, glow, alpha=0.45, wrap=False)
        for rx in range(12, 54, 10):
            c.paint_curve((rx, ry), (rx + 3, ry), (rx + 6, ry), 1.3, 1.3, core, glow, alpha=0.92, wrap=False)
    c.paint_disc(31.5, 31.5, 5.5, glow, core, hex_rgb("#5A2CA6"), alpha=0.65, wrap=False, cutout=False)
    c.paint_disc(31.5, 31.5, 2.8, core, hex_rgb("#FFFFFF"), glow, alpha=0.95, wrap=False, cutout=False)
    return c


def make_painterly_barrier():
    """Shimmering painterly arcane energy lattice for sealed dungeon doors."""
    bg, line, hi, core = hex_rgb("#482488"), hex_rgb("#965AF8"), hex_rgb("#CCA2FF"), hex_rgb("#F4E4FF")
    g = fbm_grid(TILE, seed=176, weights=((16, 0.55), (8, 0.30), (4, 0.15)))
    c = Canvas(TILE, TILE, bg)
    for y in range(TILE):
        for x in range(TILE):
            col = shade(bg, 0.80 + 0.42 * g[y * TILE + x])
            d1 = abs(((x + y) % 16) - 8)
            d2 = abs(((x - y) % 16) - 8)
            d = min(d1, d2)
            glow = math.exp(-d * 0.65)
            col = mix(col, line, glow * 0.78)
            if d < 1.3:
                col = mix(col, hi, 0.75)
            if d1 < 1.5 and d2 < 1.5:
                col = mix(col, core, 0.88)
            c.set(x, y, col)
    return c


def make_painterly_iron_door():
    """Heavy dark forged medieval dungeon iron gate with brushed steel plates, cross-bands & rivets."""
    hi, mid, lo, dark = hex_rgb("#828894"), hex_rgb("#585E68"), hex_rgb("#3C414A"), hex_rgb("#22252C")
    g = aniso_fbm_grid(TILE, seed=180, x_scale=1.5, y_scale=0.45)
    c = Canvas(TILE, TILE, mid)
    for y in range(TILE):
        for x in range(TILE):
            col = mix(lo, hi, smoothstep(0.18, 0.86, g[y * TILE + x]))
            col = mix(mid, col, 0.55)
            # Outer heavy iron frame & reinforced horizontal bands
            if x < 4 or x >= 60 or y < 4 or y >= 60:
                col = dark if (x < 2 or x >= 62 or y < 2 or y >= 62) else (hi if (x < 4 or y < 4) else lo)
            elif 28 <= y <= 35:
                col = hi if y == 28 else (dark if y in (29, 35) else lo)
            elif x in (16, 17, 31, 32, 46, 47):
                col = dark if x in (16, 31, 46) else hi
            c.set(x, y, col)
    # Forged iron dome rivets
    for rx in (8, 55):
        for ry in (8, 24, 39, 55):
            c.paint_disc(rx, ry, 2.4, hex_rgb("#9AA2B0"), hex_rgb("#D2DAE6"), dark, alpha=1.0, wrap=False, cutout=False)
    return c


# =================================================================================================
# 5. FULL CATALOG & PARALLEL DISPATCH
# =================================================================================================

def build_task_list():
    """Return list of (texture_id, fn, args) for every native 64x64 block, variant & plant."""
    tasks = []

    def add_variants(base_id, count, fn, args_fn):
        for idx in range(count):
            tid = base_id if idx == 0 else f"{base_id}~{idx + 1}"
            tasks.append((tid, fn, args_fn(idx)))

    # Terrain & Nature
    add_variants("grass_top", 6, make_painterly_grass_top, lambda v: (v,))
    add_variants("grass_side", 4, make_painterly_grass_side, lambda v: (False, v))
    add_variants("grass_snowy_side", 4, make_painterly_grass_side, lambda v: (True, v))
    add_variants("dirt", 5, make_painterly_dirt, lambda v: (v,))
    add_variants("stone_generic", 6, make_painterly_stone, lambda v: (["#B5B9C1", "#8C919B", "#686E7A", "#444A56"], 10, 0.22, v))
    add_variants("gravel", 4, make_painterly_cobble, lambda v: (["#BAB5AA", "#928D84", "#706C64", "#4D4A45"], 35, False, v, True))
    add_variants("sand", 5, make_painterly_sand, lambda v: (v,))
    add_variants("sandstone", 4, make_painterly_stone, lambda v: (["#F2DAA0", "#D5B779", "#B39154", "#826434"], 14, 0.16, v))
    add_variants("sandstone_bricks", 5, make_painterly_masonry, lambda v: (["#F2DAA0", "#D4B575", "#B08F52", "#7C6032"], 4, 2, 15, v))
    add_variants("sandstone_tiles", 4, make_painterly_masonry, lambda v: (["#F2DAA0", "#D6B778", "#B59355", "#846838"], 4, 4, 230, v))
    add_variants("snow", 4, make_painterly_snow, lambda v: (v,))
    add_variants("farmland", 3, make_painterly_farmland, lambda v: (v,))
    add_variants("mud", 4, make_painterly_mud, lambda v: (v,))
    tasks.append(("water", make_painterly_water, ()))

    add_variants("oak_log_side", 3, make_painterly_log_side, lambda v: (["#8E6642", "#6C4B2E", "#4F351F", "#322012"], 70, v))
    tasks.append(("oak_log_top", make_painterly_log_top, ("#593C24", "#D4A974", "#B68853", "#8E6538")))
    add_variants("oak_leaves", 4, make_painterly_leaves, lambda v: (["#7EB842", "#508C2F", "#356620", "#1F4014"], 80, v))
    add_variants("pine_log_side", 3, make_painterly_log_side, lambda v: (["#72543E", "#553C2B", "#3D291C", "#271810"], 73, v))
    tasks.append(("pine_log_top", make_painterly_log_top, ("#463022", "#CBA778", "#AA8557", "#82613B")))
    add_variants("pine_leaves", 4, make_painterly_leaves, lambda v: (["#528C5A", "#346640", "#22482C", "#152E1C"], 84, v))
    add_variants("beech_log_side", 3, make_painterly_log_side, lambda v: (["#CAB088", "#AC9068", "#8A704D", "#644E34"], 76, v))
    tasks.append(("beech_log_top", make_painterly_log_top, ("#9A805A", "#E0C498", "#C4A476", "#9E7E54")))

    # Town, City & Fortress Masonry / Timber / Roofs / Awnings
    add_variants("cobblestone", 5, make_painterly_cobble, lambda v: (["#B8BCC4", "#8B909A", "#686E79", "#4C515C"], 30, False, v, False))
    add_variants("cobblestone_mossy", 4, make_painterly_cobble, lambda v: (["#B2B7BE", "#868B95", "#656B76", "#494E58"], 31, True, v, False))
    add_variants("cobblestone_bricks", 5, make_painterly_masonry, lambda v: (["#C6C7C4", "#9E9F9C", "#797B7C", "#4B4E54"], 4, 2, 20, v, 0.50 if v == 3 else 0.0, False))
    add_variants("limestone_bricks", 5, make_painterly_masonry, lambda v: (["#DFD8C4", "#BFB7A0", "#9A917B", "#6B6454"], 4, 2, 21, v, 0.40 if v == 3 else 0.0, False))
    add_variants("granite_bricks", 4, make_painterly_masonry, lambda v: (["#B8978D", "#94736A", "#72554E", "#4A3631"], 4, 2, 22, v))
    add_variants("marble", 4, make_painterly_marble, lambda v: (False, v))
    add_variants("marble_bricks", 4, make_painterly_marble, lambda v: (True, v))
    add_variants("mud_bricks", 4, make_painterly_masonry, lambda v: (["#B28D68", "#8F6B49", "#6E5035", "#4A3422"], 4, 2, 24, v))
    add_variants("oak_planks", 4, make_painterly_planks, lambda v: (["#D4A466", "#B07C42", "#885B2D", "#543519"], 60, v))
    add_variants("pine_planks", 4, make_painterly_planks, lambda v: (["#906640", "#704C2D", "#54361E", "#362212"], 61, v))
    add_variants("beech_planks", 4, make_painterly_planks, lambda v: (["#E2C08C", "#C49E67", "#9B7847", "#6A4F2B"], 62, v))
    add_variants("hay_side", 3, make_painterly_thatch, lambda v: (True, v))
    add_variants("hay_top", 3, make_painterly_thatch, lambda v: (False, v))
    add_variants("slate", 4, make_painterly_masonry, lambda v: (["#7E8A9B", "#5A6475", "#404957", "#282F3A"], 4, 2, 25, v))
    add_variants("slate_top", 4, make_painterly_stone, lambda v: (["#7D889A", "#586272", "#404856", "#29303B"], 26, 0.22, v))
    add_variants("slate_tiles", 4, make_painterly_slate_tiles, lambda v: (v,))
    add_variants("basalt", 4, make_painterly_masonry, lambda v: (["#626572", "#434550", "#2E3039", "#1A1C22"], 4, 2, 28, v))

    tasks.append(("cloth_red", make_painterly_cloth, ("#BC3D35", "#ECE3CC")))
    tasks.append(("cloth_blue", make_painterly_cloth, ("#3760A8", "#ECE3CC")))
    tasks.append(("cloth_yellow", make_painterly_cloth, ("#DFA938", "#F2E8CE")))
    tasks.append(("cloth_green", make_painterly_cloth, ("#428648", "#ECE3CC")))

    # Caves & Ores
    tasks.append(("copper_ore", make_painterly_ore, (["#F7A85E", "#CF7736", "#964E1E", "#3B2820"], 130)))
    tasks.append(("iron_ore", make_painterly_ore, (["#F0F4F8", "#C4CAD2", "#8E949E", "#3A3E48"], 131)))
    tasks.append(("coal_ore", make_painterly_ore, (["#5C5E68", "#36373F", "#1F2026", "#141418"], 132)))

    # Dungeons (The Sunken Crypt)
    add_variants("crypt_stone", 5, make_painterly_stone, lambda v: (["#76748A", "#525064", "#3B394B", "#22212E"], 41, 0.28, v))
    add_variants("crypt_bricks", 5, make_painterly_masonry, lambda v: (["#827F96", "#5E5B70", "#434054", "#252332"], 4, 2, 42, v, 0.55 if v == 3 else 0.0, True))
    tasks.append(("portal_frame", make_painterly_portal_frame, ()))
    tasks.append(("barrier", make_painterly_barrier, ()))
    tasks.append(("iron_door", make_painterly_iron_door, ()))

    # Crafting Stations
    tasks.append(("workbench_top", make_painterly_workbench_top, ()))
    tasks.append(("workbench_side", make_painterly_workbench_side, ()))
    tasks.append(("forge_top", make_painterly_forge_top, ()))
    tasks.append(("forge_front", make_painterly_forge_front, ()))
    tasks.append(("forge_side", make_painterly_masonry, (["#8C909A", "#686C76", "#4B4F59", "#2C2F37"], 4, 2, 155, 0)))
    tasks.append(("runeforge_top", make_painterly_runeforge_top, ()))
    tasks.append(("runeforge_side", make_painterly_runeforge_side, ()))

    # All 24 cross-plants, wildflowers, crops, crystals & bone piles
    tasks.extend(plant_specs())
    return tasks


def _run_task(spec):
    tid, fn, args = spec
    cv = fn(*args)
    out_path = os.path.join(BLOCKS_DIR, tid + ".png")
    cv.save(out_path)
    return tid, cv


def _upscale_task(path):
    return upscale_legacy_16_to_64(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--preview-dir", default="", help="Optional directory to save preview contact & tiled sheets.")
    ap.add_argument("--upscale-legacy", action="store_true",
                    help="Also smoothly upscale any remaining 16x16 PNGs in assets/textures/blocks/ to 64x64.")
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 4)), help="Parallel worker processes.")
    args = ap.parse_args()

    t0 = time.perf_counter()
    tasks = build_task_list()
    blocks = {}
    with ProcessPoolExecutor(max_workers=args.workers) as pool:
        for tid, cv in pool.map(_run_task, tasks):
            blocks[tid] = cv

    base_count = sum(1 for k in blocks if "~" not in k and not k.startswith("plants/"))
    var_count = sum(1 for k in blocks if "~" in k)
    plant_count = sum(1 for k in blocks if k.startswith("plants/"))
    print(f"Wrote {len(blocks)} native 64x64 painterly textures "
          f"({base_count} blocks + {var_count} variants + {plant_count} plants) in {time.perf_counter() - t0:.1f}s")

    if args.upscale_legacy:
        t1 = time.perf_counter()
        legacy_paths = []
        for dp, _, fs in os.walk(BLOCKS_DIR):
            for f in fs:
                if f.endswith(".png"):
                    p = os.path.join(dp, f)
                    rel = os.path.relpath(p, BLOCKS_DIR).replace("\\", "/")[:-4]
                    if rel not in blocks:
                        legacy_paths.append(p)
        upscaled = 0
        with ProcessPoolExecutor(max_workers=args.workers) as pool:
            for ok in pool.map(_upscale_task, legacy_paths):
                if ok:
                    upscaled += 1
        print(f"Smoothly upscaled {upscaled} legacy 16x16 PNGs to 64x64 in {time.perf_counter() - t1:.1f}s")

    if args.preview_dir:
        os.makedirs(args.preview_dir, exist_ok=True)
        base_items = [(k, v) for k, v in sorted(blocks.items()) if "~" not in k and not k.startswith("plants/")]
        plant_items = [(k, v) for k, v in sorted(blocks.items()) if k.startswith("plants/")]
        save_contact_sheet(os.path.join(args.preview_dir, "sheet_blocks_64.png"), base_items, scale=2, cols=8)
        save_contact_sheet(os.path.join(args.preview_dir, "sheet_plants_64.png"), plant_items, scale=2, cols=6)
        save_tiled_patch_sheet(os.path.join(args.preview_dir, "sheet_tiled_patches_64.png"), blocks, grid=5)
        print(f"Wrote 64x64 preview sheets to {args.preview_dir}")


if __name__ == "__main__":
    main()
