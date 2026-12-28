#!/usr/bin/env python3
"""Generate 1:1 Apple Silicon Startup Options Retina UI assets for QVANISE (3000x2120).

Produces:
  - firmware/Platforms/OnePlus/caihongPkg/Include/PadAppleUiAssets.h
  - /tmp/apple_boot_picker_preview.png (full 3000x2120 visual preview)
"""

from __future__ import annotations

import math
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parents[1]
OUT_HEADER = ROOT / "firmware/Platforms/OnePlus/caihongPkg/Include/PadAppleUiAssets.h"
PREVIEW_PNG = Path("/tmp/apple_boot_picker_preview.png")

FONT_TITLE_PATH = "/usr/share/fonts/opentype/urw-base35/NimbusSans-Regular.otf"
FONT_UI_PATH = "/usr/share/fonts/truetype/ibm-plex/IBMPlexSans-Medium.ttf"

ICON_SIZE = 240
GLYPH_SIZE = 60
BOOT_LOGO_W = 160
BOOT_LOGO_H = 196


def lerp(a: float, b: float, t: float) -> float:
    return a + (b - a) * t


def clamp(v: float, lo: float = 0.0, hi: float = 255.0) -> int:
    return int(max(lo, min(hi, round(v))))


def draw_apple_silhouette(draw: ImageDraw.ImageDraw, cx: float, cy: float, scale: float, fill) -> None:
    """Crisp geometric Apple silhouette (leaf + apple body with bite) rendered via dense cubic Bezier sampling."""
    def cubic(p0, p1, p2, p3, n=32):
        pts = []
        for i in range(n + 1):
            t = i / n
            mt = 1.0 - t
            x = mt**3 * p0[0] + 3 * mt**2 * t * p1[0] + 3 * mt * t**2 * p2[0] + t**3 * p3[0]
            y = mt**3 * p0[1] + 3 * mt**2 * t * p1[1] + 3 * mt * t**2 * p2[1] + t**3 * p3[1]
            pts.append((cx + x * scale, cy + y * scale))
        return pts

    body = []
    body += cubic((0.00, -0.22), (0.09, -0.22), (0.18, -0.31), (0.31, -0.31))
    body += cubic((0.31, -0.31), (0.43, -0.31), (0.50, -0.23), (0.53, -0.15))
    body += cubic((0.53, -0.15), (0.40, -0.09), (0.38, 0.08), (0.54, 0.16))
    body += cubic((0.54, 0.16), (0.49, 0.31), (0.37, 0.50), (0.23, 0.50))
    body += cubic((0.23, 0.50), (0.14, 0.50), (0.09, 0.45), (0.00, 0.45))
    body += cubic((0.00, 0.45), (-0.09, 0.45), (-0.14, 0.50), (-0.23, 0.50))
    body += cubic((-0.23, 0.50), (-0.39, 0.50), (-0.54, 0.24), (-0.54, 0.00))
    body += cubic((-0.54, 0.00), (-0.54, -0.22), (-0.39, -0.31), (-0.25, -0.31))
    body += cubic((-0.25, -0.31), (-0.12, -0.31), (-0.07, -0.22), (0.00, -0.22))
    draw.polygon(body, fill=fill)

    leaf = []
    leaf += cubic((0.01, -0.27), (0.01, -0.42), (0.11, -0.54), (0.25, -0.56))
    leaf += cubic((0.25, -0.56), (0.26, -0.41), (0.15, -0.28), (0.01, -0.27))
    draw.polygon(leaf, fill=fill)


def rounded_trapezoid_mask(S: int, x_tl: float, x_tr: float, x_bl: float, x_br: float,
                           y_top: float, y_bot: float, r_top: float, r_bot: float) -> Image.Image:
    """Analytical anti-aliased rounded trapezoid mask using exact edge distance."""
    # Vertices of inner shrunk trapezoid (offset inward by radius along normals)
    # Left slanted edge vector: (x_bl - x_tl, y_bot - y_top)
    mask = Image.new("L", (S, S), 0)
    px = mask.load()

    # Precompute inward unit normals for left and right slanted edges
    ldx, ldy = (x_bl - x_tl), (y_bot - y_top)
    llen = math.hypot(ldx, ldy)
    # Inward normal for left edge (pointing right & slightly up): (ldy/llen, -ldx/llen)
    lnx, lny = ldy / llen, -ldx / llen

    rdx, rdy = (x_br - x_tr), (y_bot - y_top)
    rlen = math.hypot(rdx, rdy)
    # Inward normal for right edge (pointing left & slightly up): (-rdy/rlen, rdx/rlen)
    rnx, rny = -rdy / rlen, rdx / rlen

    # Corner circle centers tangent to top/bottom horizontal edges and left/right slanted edges
    # Top-left: y = y_top + r_top, signed dist to left edge = r_top
    # (cx - x_tl)*lnx + (cy - y_top)*lny = r_top
    cy_t = y_top + r_top
    cx_tl = x_tl + (r_top - r_top * lny) / lnx
    cx_tr = x_tr + (r_top - r_top * rny) / rnx

    cy_b = y_bot - r_bot
    cx_bl = x_bl + (r_bot - (-r_bot) * lny) / lnx
    cx_br = x_br + (r_bot - (-r_bot) * rny) / rnx

    y0 = max(0, int(y_top) - 2)
    y1 = min(S, int(y_bot) + 3)
    x0 = max(0, int(min(x_tl, x_bl)) - 2)
    x1 = min(S, int(max(x_tr, x_br)) + 3)

    for y in range(y0, y1):
        py = y + 0.5
        d_top = py - y_top
        d_bot = y_bot - py
        for x in range(x0, x1):
            pxf = x + 0.5
            # Signed inward distances to the 4 straight sides
            d_left = (pxf - x_tl) * lnx + (py - y_top) * lny
            d_right = (pxf - x_tr) * rnx + (py - y_top) * rny

            # Start with minimum straight-edge inward distance
            sd = min(d_top, d_bot, d_left, d_right)

            # Apply exact circular corner clipping in the 4 corner Voronoi regions
            if py < cy_t and pxf < cx_tl:
                # Check if outside inner tangent normals
                if (pxf - cx_tl) * lnx + (py - cy_t) * lny < 0 or py < cy_t:
                    sd = min(sd, r_top - math.hypot(pxf - cx_tl, py - cy_t))
            elif py < cy_t and pxf > cx_tr:
                sd = min(sd, r_top - math.hypot(pxf - cx_tr, py - cy_t))
            elif py > cy_b and pxf < cx_bl:
                sd = min(sd, r_bot - math.hypot(pxf - cx_bl, py - cy_b))
            elif py > cy_b and pxf > cx_br:
                sd = min(sd, r_bot - math.hypot(pxf - cx_br, py - cy_b))

            if sd >= 0.5:
                px[x, y] = 255
            elif sd > -0.5:
                px[x, y] = clamp((sd + 0.5) * 255.0)
    return mask


def make_apple_drive_icon(variant: str, size: int = ICON_SIZE) -> Image.Image:
    """Render an authentic Apple Silicon Startup Options brushed-aluminum internal SSD icon."""
    S = size * 3  # 720x720 supersampled -> crisp Lanczos downsample to 240x240
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    pad_x = int(S * 0.095)
    top_y = int(S * 0.155)
    bot_y = int(S * 0.855)
    lip_h = int(S * 0.112)
    top_plate_bot = bot_y - int(lip_h * 0.54)

    # 1. Soft contact shadow beneath drive
    shadow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle(
        (pad_x + 6, bot_y - int(lip_h * 0.45), S - pad_x - 6, bot_y + int(S * 0.036)),
        radius=int(S * 0.042),
        fill=(0, 0, 0, 175),
    )
    shadow = shadow.filter(ImageFilter.GaussianBlur(radius=int(S * 0.022)))
    img.alpha_composite(shadow)

    # Harmonious Apple anodized aluminum finishes
    if variant == "macos":
        top_c0 = (234, 236, 240)
        top_c1 = (198, 201, 208)
        top_c2 = (178, 181, 189)
        rim_hi = (252, 253, 255, 215)
        lip_top = (142, 145, 152)
        lip_bot = (84, 86, 92)
        slot_col = (34, 36, 40, 238)
        led_col = (228, 250, 238, 235)
        emblem_dark = (94, 98, 106, 185)
        emblem_hi = (250, 252, 255, 120)
    elif variant == "ipados":
        top_c0 = (228, 234, 244)
        top_c1 = (192, 200, 214)
        top_c2 = (170, 179, 196)
        rim_hi = (248, 251, 255, 215)
        lip_top = (134, 142, 156)
        lip_bot = (80, 86, 98)
        slot_col = (30, 34, 42, 238)
        led_col = (192, 228, 255, 238)
        emblem_dark = (82, 92, 110, 195)
        emblem_hi = (246, 250, 255, 125)
    else:  # android — Apple Space Silver / Titanium (harmonious brightness with macOS & iPadOS)
        top_c0 = (192, 196, 202)
        top_c1 = (158, 162, 169)
        top_c2 = (138, 142, 149)
        rim_hi = (230, 234, 238, 185)
        lip_top = (108, 111, 118)
        lip_bot = (66, 68, 74)
        slot_col = (28, 30, 34, 240)
        led_col = (132, 236, 172, 235)
        emblem_dark = (68, 73, 79, 195)
        emblem_hi = (228, 232, 238, 110)

    # 2. Front extruded anodized base
    base = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    bpx = base.load()
    base_top = top_plate_bot - int(S * 0.06)
    for y in range(base_top, bot_y):
        t = (y - base_top) / max(1, (bot_y - base_top - 1))
        r = lerp(lip_top[0], lip_bot[0], t)
        g = lerp(lip_top[1], lip_bot[1], t)
        b = lerp(lip_top[2], lip_bot[2], t)
        for x in range(pad_x, S - pad_x):
            nx = (x - pad_x) / max(1, (S - 2 * pad_x - 1))
            edge = 1.0 - 0.17 * (2.0 * nx - 1.0) ** 4
            bpx[x, y] = (clamp(r * edge), clamp(g * edge), clamp(b * edge), 255)
    base_mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(base_mask).rounded_rectangle(
        (pad_x, base_top, S - pad_x - 1, bot_y - 1),
        radius=int(S * 0.056),
        fill=255,
    )
    base.putalpha(base_mask)
    img.alpha_composite(base)

    # 3. Top brushed-aluminum deck (analytical rounded trapezoid)
    taper = int(S * 0.048)
    x_tl = pad_x + taper
    x_tr = S - pad_x - taper
    x_bl = pad_x
    x_br = S - pad_x
    r_top = S * 0.056
    r_bot = S * 0.048

    deck = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    dpx = deck.load()
    for y in range(top_y, top_plate_bot + 1):
        t = (y - top_y) / max(1, (top_plate_bot - top_y))
        if t < 0.55:
            u = t / 0.55
            rr = lerp(top_c0[0], top_c1[0], u)
            gg = lerp(top_c0[1], top_c1[1], u)
            bb = lerp(top_c0[2], top_c1[2], u)
        else:
            u = (t - 0.55) / 0.45
            rr = lerp(top_c1[0], top_c2[0], u)
            gg = lerp(top_c1[1], top_c2[1], u)
            bb = lerp(top_c1[2], top_c2[2], u)
        sheen = 1.0 + 0.010 * math.sin(y * 0.52) + 0.007 * math.sin(y * 1.27)
        for x in range(pad_x, S - pad_x):
            nx = (x - S * 0.5) / (S * 0.41)
            radial = 1.0 - 0.052 * (nx * nx)
            f = sheen * radial
            dpx[x, y] = (clamp(rr * f), clamp(gg * f), clamp(bb * f), 255)

    deck_mask = rounded_trapezoid_mask(S, x_tl, x_tr, x_bl, x_br, top_y, top_plate_bot, r_top, r_bot)
    deck.putalpha(deck_mask)
    img.alpha_composite(deck)

    # 4. Crisp machined top & front bevel highlights
    bevel = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    bd = ImageDraw.Draw(bevel)
    bd.line([(x_bl + r_bot, top_plate_bot - 2), (x_br - r_bot, top_plate_bot - 2)], fill=rim_hi, width=4)
    bd.line([(x_tl + r_top, top_y + 2), (x_tr - r_top, top_y + 2)], fill=(255, 255, 255, 135), width=3)
    bevel = ImageChops.composite(bevel, Image.new("RGBA", (S, S), (0, 0, 0, 0)), deck_mask)
    img.alpha_composite(bevel)

    # 5. Recessed front face slot + subtle Apple status LED slit
    front_y = (top_plate_bot + bot_y) // 2 + int(S * 0.005)
    slot_w = int(S * 0.44)
    slot_h = int(S * 0.022)
    fd = ImageDraw.Draw(img)
    fd.rounded_rectangle(
        (S // 2 - slot_w // 2, front_y - slot_h // 2, S // 2 + slot_w // 2, front_y + slot_h // 2),
        radius=slot_h // 2,
        fill=slot_col,
    )
    led_x = S - pad_x - int(S * 0.115)
    led_w = int(S * 0.036)
    led_h = int(S * 0.015)
    fd.rounded_rectangle(
        (led_x - led_w // 2, front_y - led_h // 2, led_x + led_w // 2, front_y + led_h // 2),
        radius=led_h // 2,
        fill=led_col,
    )

    # 6. Tasteful laser-etched OS emblem on aluminum deck
    ecx = S * 0.5
    ecy = (top_y + top_plate_bot) * 0.502
    emblem = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ed = ImageDraw.Draw(emblem)

    if variant == "macos":
        draw_apple_silhouette(ed, ecx, ecy + 3, S * 0.255, emblem_hi)
        draw_apple_silhouette(ed, ecx, ecy, S * 0.255, emblem_dark)
    elif variant == "ipados":
        # Bold laser-etched iPad Pro silhouette with sleek bezel & Home bar
        tw = int(S * 0.34)
        th = int(S * 0.24)
        stroke = int(S * 0.024)
        for dy, col in ((3, emblem_hi), (0, emblem_dark)):
            x0, y0 = int(ecx - tw / 2), int(ecy - th / 2 + dy)
            x1, y1 = int(ecx + tw / 2), int(ecy + th / 2 + dy)
            ed.rounded_rectangle((x0, y0, x1, y1), radius=int(S * 0.032), outline=col, width=stroke)
            # Home indicator bar
            bw = int(tw * 0.36)
            bh = max(4, int(S * 0.012))
            by = y1 - int(S * 0.044)
            ed.rounded_rectangle((int(ecx - bw / 2), by - bh // 2, int(ecx + bw / 2), by + bh // 2),
                                 radius=bh // 2, fill=col)
            # Subtle center Apple glyph inside the iPad screen!
            draw_apple_silhouette(ed, ecx, (y0 + by) * 0.495, S * 0.095, col)
    else:
        for dy, col in ((3, emblem_hi), (0, emblem_dark)):
            rad = int(S * 0.148)
            cy0 = int(ecy + int(S * 0.052) + dy)
            ed.pieslice((int(ecx - rad), cy0 - rad, int(ecx + rad), cy0 + rad), start=180, end=360, fill=col)
            for side in (-1, 1):
                ax0 = ecx + side * rad * 0.44
                ay0 = cy0 - rad * 0.80
                ax1 = ecx + side * rad * 0.72
                ay1 = cy0 - rad * 1.28
                ed.line([(ax0, ay0), (ax1, ay1)], fill=col, width=int(S * 0.020))
                ar = int(S * 0.010)
                ed.ellipse((ax1 - ar, ay1 - ar, ax1 + ar, ay1 + ar), fill=col)
        eye_mask = Image.new("L", (S, S), 255)
        emd = ImageDraw.Draw(eye_mask)
        rad = int(S * 0.148)
        cy0 = int(ecy + int(S * 0.052))
        er = int(S * 0.018)
        for side in (-1, 1):
            ex = int(ecx + side * rad * 0.44)
            ey = int(cy0 - rad * 0.42)
            emd.ellipse((ex - er, ey - er, ex + er, ey + er), fill=0)
        emblem.putalpha(ImageChops.multiply(emblem.getchannel("A"), eye_mask))

    img.alpha_composite(emblem)
    return img.resize((size, size), Image.Resampling.LANCZOS)


def make_power_glyph(size: int = GLYPH_SIZE) -> Image.Image:
    """Crisp SF Symbols 'power' 8-bit alpha glyph."""
    S = size * 4
    mask = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(mask)
    cx = cy = S / 2.0
    r = S * 0.34
    stroke = max(4, int(round(S * 0.082)))
    d.arc((cx - r, cy - r, cx + r, cy + r), start=-52, end=232, fill=255, width=stroke)
    cap_r = stroke / 2.0
    for deg in (-52, 232):
        rad = math.radians(deg)
        px = cx + (r - stroke / 2.0) * math.cos(rad)
        py = cy + (r - stroke / 2.0) * math.sin(rad)
        d.ellipse((px - cap_r, py - cap_r, px + cap_r, py + cap_r), fill=255)
    y0 = cy - r * 1.12
    y1 = cy - r * 0.10
    d.rounded_rectangle((cx - cap_r, y0, cx + cap_r, y1), radius=cap_r, fill=255)
    return mask.resize((size, size), Image.Resampling.LANCZOS)


def make_restart_glyph(size: int = GLYPH_SIZE) -> Image.Image:
    """Crisp SF Symbols 'arrow.clockwise' 8-bit alpha glyph (authentic Apple Startup Options Restart icon)."""
    S = size * 4
    mask = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(mask)
    cx = S / 2.0
    cy = S * 0.53
    r = S * 0.33
    stroke = max(4, int(round(S * 0.082)))
    cap_r = stroke / 2.0
    rm = r - stroke / 2.0

    # Clockwise arc starting at top (-90 deg) going around counter-clockwise? No:
    # PIL angles increase clockwise (0 = right, 90 = down, 180 = left, 270/-90 = top).
    # Draw arc from -18 deg clockwise all the way around to 285 deg (gap on upper-right between 285 and 342)
    # Wait: Apple Restart arrow has open gap at upper-right, arrowhead pointing clockwise right-down at ~ -55 deg!
    # Arc from -5 deg (right) clockwise through bottom (90), left (180), top (270) to 305 deg (-55 deg)!
    d.arc((cx - r, cy - r, cx + r, cy + r), start=-8, end=302, fill=255, width=stroke)
    # Rounded tail cap at -8 deg
    rad_tail = math.radians(-8)
    tx0 = cx + rm * math.cos(rad_tail)
    ty0 = cy + rm * math.sin(rad_tail)
    d.ellipse((tx0 - cap_r, ty0 - cap_r, tx0 + cap_r, ty0 + cap_r), fill=255)

    # Arrowhead at end of arc (302 deg = -58 deg), pointing clockwise along tangent!
    # At angle theta (PIL clockwise), unit radial = (cos, sin), clockwise tangent = (-sin, cos)
    ang = math.radians(308)
    ux, uy = math.cos(ang), math.sin(ang)
    tx, ty = -math.sin(ang), math.cos(ang)  # clockwise forward direction

    base_x = cx + rm * ux
    base_y = cy + rm * uy
    tip_len = S * 0.115
    wing_half = S * 0.115
    back_len = S * 0.065

    p_tip = (base_x + tx * tip_len, base_y + ty * tip_len)
    p_out = (base_x - tx * back_len + ux * wing_half, base_y - ty * back_len + uy * wing_half)
    p_in = (base_x - tx * back_len - ux * wing_half, base_y - ty * back_len - uy * wing_half)
    d.polygon([p_tip, p_out, p_in], fill=255)

    return mask.resize((size, size), Image.Resampling.LANCZOS)


def make_boot_logo(w: int = BOOT_LOGO_W, h: int = BOOT_LOGO_H) -> Image.Image:
    """Crisp white Apple boot logo 8-bit alpha mask for seamless transition into XNU."""
    S = 4
    mask = Image.new("L", (w * S, h * S), 0)
    d = ImageDraw.Draw(mask)
    draw_apple_silhouette(d, w * S * 0.5, h * S * 0.525, w * S * 0.86, 255)
    return mask.resize((w, h), Image.Resampling.LANCZOS)


def build_font_atlas(font_path: str, px_size: int) -> dict:
    """Render ASCII 0x20..0x7E as compact packed 8-bit anti-aliased alpha glyphs."""
    font = ImageFont.truetype(font_path, px_size)
    ascent, descent = font.getmetrics()
    line_h = ascent + descent

    glyphs = []
    blob = bytearray()
    for code in range(0x20, 0x7F):
        ch = chr(code)
        adv = max(1, int(round(font.getlength(ch))))
        bbox = font.getbbox(ch, anchor="ls")
        if bbox is None or ch == " ":
            glyphs.append((len(blob), 0, 0, 0, 0, adv))
            continue
        x0, y0, x1, y1 = bbox
        gw = max(0, x1 - x0)
        gh = max(0, y1 - y0)
        if gw == 0 or gh == 0:
            glyphs.append((len(blob), 0, 0, 0, 0, adv))
            continue
        pad = 2
        cw = gw + pad * 2
        ch_h = gh + pad * 2
        canvas = Image.new("L", (cw, ch_h), 0)
        ImageDraw.Draw(canvas).text((pad - x0, pad - y0), ch, fill=255, font=font, anchor="ls")
        nz = canvas.getbbox()
        if nz is None:
            glyphs.append((len(blob), 0, 0, 0, 0, adv))
            continue
        crop = canvas.crop(nz)
        bx = x0 - pad + nz[0]
        by = ascent + y0 - pad + nz[1]
        bw, bh = crop.size
        off = len(blob)
        blob.extend(crop.tobytes())
        glyphs.append((off, bw, bh, bx, by, adv))

    return {
        "px_size": px_size,
        "ascent": ascent,
        "descent": descent,
        "line_h": line_h,
        "glyphs": glyphs,
        "blob": bytes(blob),
    }


def fmt_c_bytes(data: bytes, cols: int = 16) -> str:
    lines = []
    for i in range(0, len(data), cols):
        chunk = data[i : i + cols]
        lines.append("  " + ", ".join(f"0x{b:02X}" for b in chunk) + ",")
    return "\n".join(lines)


def write_header(icons: dict[str, Image.Image], pwr: Image.Image, rst: Image.Image, logo: Image.Image,
                 font_title: dict, font_ui: dict) -> None:
    OUT_HEADER.parent.mkdir(parents=True, exist_ok=True)
    parts = [
        "/**",
        "  @file",
        "  Auto-generated Apple Silicon Startup Options Retina UI assets for QVANISE.",
        "  Generated by scripts/gen_apple_boot_ui_assets.py — do not hand-edit.",
        "**/",
        "",
        "#ifndef PAD_APPLE_UI_ASSETS_H_",
        "#define PAD_APPLE_UI_ASSETS_H_",
        "",
        "#include <Uefi.h>",
        "",
        f"#define APPLE_UI_ICON_SIZE       {ICON_SIZE}",
        f"#define APPLE_UI_GLYPH_SIZE      {GLYPH_SIZE}",
        f"#define APPLE_UI_BOOT_LOGO_W     {BOOT_LOGO_W}",
        f"#define APPLE_UI_BOOT_LOGO_H     {BOOT_LOGO_H}",
        "",
        "typedef struct {",
        "  UINT32    Offset;",
        "  UINT16    Width;",
        "  UINT16    Height;",
        "  INT16     BearingX;",
        "  INT16     BearingY;",
        "  UINT16    Advance;",
        "} APPLE_UI_GLYPH;",
        "",
        "typedef struct {",
        "  UINT16                   LineHeight;",
        "  UINT16                   Ascent;",
        "  CONST APPLE_UI_GLYPH     *Glyphs;",
        "  CONST UINT8              *Bitmap;",
        "} APPLE_UI_FONT;",
        "",
    ]

    for name, img in icons.items():
        raw = bytearray()
        for r, g, b, a in img.get_flattened_data():
            raw.extend((b, g, r, a))
        parts.append(f"STATIC CONST UINT8 gAppleIcon_{name}[{len(raw)}] = {{")
        parts.append(fmt_c_bytes(bytes(raw), 16))
        parts.append("};\n")

    for name, img in (("Power", pwr), ("Restart", rst), ("BootLogo", logo)):
        raw = img.tobytes()
        parts.append(f"STATIC CONST UINT8 gAppleMask_{name}[{len(raw)}] = {{")
        parts.append(fmt_c_bytes(raw, 16))
        parts.append("};\n")

    for name, f in (("Title", font_title), ("Ui", font_ui)):
        parts.append(f"STATIC CONST APPLE_UI_GLYPH gAppleFontGlyphs_{name}[95] = {{")
        for (off, bw, bh, bx, by, adv) in f["glyphs"]:
            parts.append(f"  {{ {off}u, {bw}u, {bh}u, {bx}, {by}, {adv}u }},")
        parts.append("};\n")
        parts.append(f"STATIC CONST UINT8 gAppleFontBitmap_{name}[{len(f['blob'])}] = {{")
        parts.append(fmt_c_bytes(f["blob"], 16))
        parts.append("};\n")
        parts.append(
            f"STATIC CONST APPLE_UI_FONT gAppleFont_{name} = {{\n"
            f"  {f['line_h']}u, {f['ascent']}u, gAppleFontGlyphs_{name}, gAppleFontBitmap_{name}\n"
            f"}};\n"
        )

    parts.append("#endif // PAD_APPLE_UI_ASSETS_H_\n")
    OUT_HEADER.write_text("\n".join(parts), encoding="utf-8")
    print(f"Wrote {OUT_HEADER} ({OUT_HEADER.stat().st_size / 1024:.1f} KiB)")


def draw_atlas_text(canvas: Image.Image, font: dict, x: int, y: int, text: str, rgb: tuple[int, int, int]) -> int:
    blob = font["blob"]
    glyphs = font["glyphs"]
    cx = x
    for ch in text:
        code = ord(ch)
        idx = (code - 0x20) if (0x20 <= code <= 0x7E) else (ord("?") - 0x20)
        off, bw, bh, bx, by, adv = glyphs[idx]
        if bw > 0 and bh > 0:
            alpha = Image.frombytes("L", (bw, bh), blob[off : off + bw * bh])
            solid = Image.new("RGBA", (bw, bh), (*rgb, 255))
            solid.putalpha(alpha)
            canvas.alpha_composite(solid, (cx + bx, y + by))
        cx += adv
    return cx - x


def measure_atlas_text(font: dict, text: str) -> int:
    glyphs = font["glyphs"]
    w = 0
    for ch in text:
        code = ord(ch)
        idx = (code - 0x20) if (0x20 <= code <= 0x7E) else (ord("?") - 0x20)
        w += glyphs[idx][5]
    return w


def render_preview(icons: dict[str, Image.Image], pwr: Image.Image, rst: Image.Image,
                   font_title: dict, font_ui: dict) -> None:
    """Render exact 3000x2120 1:1 preview matching UiApple.c layout coordinates."""
    W, H = 3000, 2120
    img = Image.new("RGBA", (W, H), (0, 0, 0, 255))
    d = ImageDraw.Draw(img)

    entries = [
        ("macOS", icons["MacOS"], True),
        ("iPadOS", icons["iPadOS"], False),
        ("Android", icons["Android"], False),
    ]
    spacing = 468
    row_cy = 900
    start_cx = W // 2 - spacing * (len(entries) - 1) // 2

    tile_w = 328
    tile_h = 328
    tile_r = 46

    for i, (title, icon, selected) in enumerate(entries):
        cx = start_cx + i * spacing
        if selected:
            x0, y0 = cx - tile_w // 2, row_cy - tile_h // 2
            x1, y1 = x0 + tile_w, y0 + tile_h
            # Borderless Apple Silicon Startup Options dark focus squircle
            d.rounded_rectangle((x0, y0, x1, y1), radius=tile_r, fill=(38, 38, 41, 255))
        img.alpha_composite(icon, (cx - ICON_SIZE // 2, row_cy - ICON_SIZE // 2))

        tw = measure_atlas_text(font_title, title)
        ty = row_cy + tile_h // 2 + 30
        col = (255, 255, 255) if selected else (154, 154, 160)
        draw_atlas_text(img, font_title, cx - tw // 2, ty, title, col)

        if selected:
            btn_w, btn_h = 224, 66
            bx0 = cx - btn_w // 2
            by0 = ty + font_title["line_h"] + 28
            d.rounded_rectangle((bx0, by0, bx0 + btn_w, by0 + btn_h), radius=btn_h // 2,
                                fill=(50, 50, 54, 255))
            label = "Continue"
            lw = measure_atlas_text(font_ui, label)
            ly = by0 + (btn_h - font_ui["line_h"]) // 2 + 1
            draw_atlas_text(img, font_ui, cx - lw // 2, ly, label, (255, 255, 255))

    actions = [
        ("Shut Down", pwr, W // 2 - 140),
        ("Restart", rst, W // 2 + 140),
    ]
    btn_cy = 1790
    btn_r = 54
    for label, gmask, cx in actions:
        d.ellipse((cx - btn_r, btn_cy - btn_r, cx + btn_r, btn_cy + btn_r),
                  fill=(38, 38, 41, 255))
        gimg = Image.new("RGBA", gmask.size, (226, 226, 232, 255))
        gimg.putalpha(gmask)
        img.alpha_composite(gimg, (cx - GLYPH_SIZE // 2, btn_cy - GLYPH_SIZE // 2))
        lw = measure_atlas_text(font_ui, label)
        draw_atlas_text(img, font_ui, cx - lw // 2, btn_cy + btn_r + 22, label, (154, 154, 160))

    caption = "Starting macOS in 5s"
    cw = measure_atlas_text(font_ui, caption)
    draw_atlas_text(img, font_ui, W // 2 - cw // 2, 1986, caption, (108, 108, 114))

    img.convert("RGB").save(PREVIEW_PNG)
    print(f"Wrote 1:1 preview {PREVIEW_PNG} ({W}x{H})")


def main() -> None:
    icons = {
        "MacOS": make_apple_drive_icon("macos"),
        "iPadOS": make_apple_drive_icon("ipados"),
        "Android": make_apple_drive_icon("android"),
    }
    pwr = make_power_glyph()
    rst = make_restart_glyph()
    logo = make_boot_logo()
    font_title = build_font_atlas(FONT_TITLE_PATH, 42)
    font_ui = build_font_atlas(FONT_UI_PATH, 30)
    write_header(icons, pwr, rst, logo, font_title, font_ui)
    render_preview(icons, pwr, rst, font_title, font_ui)


if __name__ == "__main__":
    main()
