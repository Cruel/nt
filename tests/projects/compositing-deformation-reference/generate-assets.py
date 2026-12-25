#!/usr/bin/env python3
"""Generate deterministic PNG assets and asset records for Compositing & Deformation Reference."""
import argparse
import math
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parent
ASSETS_DIR = ROOT / "assets" / "images"
RECORDS_DIR = ROOT / "records" / "assets"


def png_chunk(chunk_type: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + chunk_type + data + struct.pack(">I", crc)


def encode_png(width: int, height: int, rows: list[bytes]) -> bytes:
    raw = b"".join(b"\x00" + row for row in rows)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", ihdr)
        + png_chunk(b"IDAT", zlib.compress(raw, level=9))
        + png_chunk(b"IEND", b"")
    )


def clamp_byte(value: float) -> int:
    return max(0, min(255, int(round(value))))


def render_rgba(width: int, height: int, fn) -> tuple[bytes, bool]:
    rows: list[bytes] = []
    has_alpha = False
    for y in range(height):
        row = bytearray(width * 4)
        for x in range(width):
            r, g, b, a = fn(x, y, width, height)
            ri, gi, bi, ai = clamp_byte(r), clamp_byte(g), clamp_byte(b), clamp_byte(a)
            if ai < 255:
                has_alpha = True
            idx = x * 4
            row[idx] = ri
            row[idx + 1] = gi
            row[idx + 2] = bi
            row[idx + 3] = ai
        rows.append(bytes(row))
    return encode_png(width, height, rows), has_alpha


def blend_over(dst, src):
    dr, dg, db, da = dst
    sr, sg, sb, sa = src
    af = sa / 255.0
    inv = 1.0 - af
    oa = sa + da * inv
    if oa <= 0.0:
        return (0.0, 0.0, 0.0, 0.0)
    daf = da / 255.0
    return (
        (sr * af + dr * daf * inv) / (oa / 255.0),
        (sg * af + dg * daf * inv) / (oa / 255.0),
        (sb * af + db * daf * inv) / (oa / 255.0),
        oa,
    )


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    if edge0 == edge1:
        return 0.0 if x < edge0 else 1.0
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def ellipse_cov(u: float, v: float, cx: float, cy: float, rx: float, ry: float, feather: float = 0.02) -> float:
    d = math.sqrt(((u - cx) / rx) ** 2 + ((v - cy) / ry) ** 2)
    return 1.0 - smoothstep(1.0 - feather, 1.0 + feather, d)


def draw_glyph_a(u: float, v: float) -> bool:
    # Normalized glyph box centered around (0.5, 0.5)
    if v < 0.22 or v > 0.78:
        return False
    t = (v - 0.22) / 0.56
    half_w = 0.035 + 0.14 * t
    if abs(u - (0.5 - half_w)) < 0.028 or abs(u - (0.5 + half_w)) < 0.028:
        return True
    if 0.52 <= v <= 0.58 and abs(u - 0.5) <= half_w:
        return True
    return False


def draw_glyph_b(u: float, v: float) -> bool:
    if v < 0.22 or v > 0.78:
        return False
    if 0.37 <= u <= 0.42:
        return True
    if 0.22 <= v <= 0.27 and 0.37 <= u <= 0.58:
        return True
    if 0.47 <= v <= 0.52 and 0.37 <= u <= 0.58:
        return True
    if 0.73 <= v <= 0.78 and 0.37 <= u <= 0.60:
        return True
    if 0.22 <= v <= 0.52 and abs(math.hypot((u - 0.56) * 1.15, v - 0.37) - 0.13) < 0.032 and u >= 0.52:
        return True
    if 0.48 <= v <= 0.78 and abs(math.hypot((u - 0.56) * 1.05, v - 0.63) - 0.14) < 0.034 and u >= 0.52:
        return True
    return False


def corner_marker_color(x: int, y: int, w: int, h: int, pad: int = 8, size: int = 34):
    # Top-Left: solid RED square + white inner notch
    if pad <= x < pad + size and pad <= y < pad + size:
        if pad + 4 <= x < pad + 12 and pad + 4 <= y < pad + 12:
            return (255, 255, 255, 255)
        return (235, 45, 45, 255)
    # Top-Right: solid GREEN right triangle
    if w - pad - size <= x < w - pad and pad <= y < pad + size:
        lx = x - (w - pad - size)
        ly = y - pad
        if lx >= ly:
            return (40, 215, 75, 255)
    # Bottom-Left: solid BLUE diamond
    if pad <= x < pad + size and h - pad - size <= y < h - pad:
        cx = pad + size / 2.0
        cy = h - pad - size / 2.0
        if abs(x - cx) + abs(y - cy) <= size / 2.0:
            return (45, 115, 245, 255)
    # Bottom-Right: solid YELLOW twin vertical bars
    if w - pad - size <= x < w - pad and h - pad - size <= y < h - pad:
        lx = x - (w - pad - size)
        if lx < size * 0.36 or lx > size * 0.64:
            return (245, 220, 40, 255)
    return None


def character_portrait(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    col = (0.0, 0.0, 0.0, 0.0)
    # Neck
    if 0.43 <= u <= 0.57 and 0.68 <= v <= 0.88:
        col = blend_over(col, (226, 178, 150, 255))
    # Head oval
    head = ellipse_cov(u, v, 0.5, 0.47, 0.24, 0.27, 0.03)
    if head > 0:
        shade = 1.0 - 0.14 * max(0.0, (v - 0.55) / 0.25)
        col = blend_over(col, (244 * shade, 202 * shade, 174 * shade, 255 * head))
    # Ears
    for eu in (0.255, 0.745):
        ear = ellipse_cov(u, v, eu, 0.49, 0.04, 0.065, 0.08)
        if ear > 0:
            col = blend_over(col, (230, 180, 152, 255 * ear))
    # Subtle eyebrows (slightly asymmetric for orientation clarity)
    for cx, cy, tilt in ((0.39, 0.36, -0.04), (0.61, 0.355, 0.06)):
        du = u - cx
        if abs(du) < 0.065 and abs(v - (cy + tilt * du * 4.0)) < 0.012:
            col = blend_over(col, (56, 44, 62, 255))
    # Eyes
    for cx in (0.39, 0.61):
        sclera = ellipse_cov(u, v, cx, 0.44, 0.055, 0.04, 0.08)
        if sclera > 0:
            col = blend_over(col, (252, 252, 255, 255 * sclera))
        iris = ellipse_cov(u, v, cx, 0.445, 0.03, 0.034, 0.08)
        if iris > 0:
            col = blend_over(col, (52, 92, 168, 255 * iris))
        pupil = ellipse_cov(u, v, cx, 0.448, 0.015, 0.018, 0.1)
        if pupil > 0:
            col = blend_over(col, (20, 22, 34, 255 * pupil))
        spec = ellipse_cov(u, v, cx - 0.012, 0.432, 0.01, 0.01, 0.1)
        if spec > 0:
            col = blend_over(col, (255, 255, 255, 255 * spec))
    # Nose mark
    if abs(u - 0.5) < 0.012 and 0.49 <= v <= 0.545:
        col = blend_over(col, (205, 148, 124, 220))
    # Lips (gentle smile)
    du = u - 0.5
    if abs(du) < 0.075:
        smile_y = 0.615 - 0.9 * (du * du)
        if abs(v - smile_y) < 0.015:
            col = blend_over(col, (208, 88, 102, 255))
    # Jaw contour line
    jaw = ellipse_cov(u, v, 0.5, 0.47, 0.24, 0.27, 0.03)
    jaw_inner = ellipse_cov(u, v, 0.5, 0.47, 0.228, 0.258, 0.03)
    if jaw > jaw_inner and v > 0.55:
        col = blend_over(col, (128, 86, 72, 200 * (jaw - jaw_inner)))
    return col


def character_hair(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    # Crown and sweeping side locks framing the face
    crown = ellipse_cov(u, v, 0.5, 0.31, 0.31, 0.22, 0.03)
    left_lock = ellipse_cov(u, v, 0.22, 0.56, 0.095, 0.34, 0.04)
    right_lock = ellipse_cov(u, v, 0.78, 0.58, 0.1, 0.35, 0.04)
    bangs_cut = ellipse_cov(u, v, 0.5, 0.5, 0.2, 0.19, 0.03)
    cov = max(crown * (1.0 - 0.9 * bangs_cut if v > 0.31 else 1.0), left_lock, right_lock)
    # Strand highlights for clear sway distortion readability
    if cov > 0.01:
        stripe = 0.5 + 0.5 * math.sin((u * 18.0 + math.sin(v * 8.0) * 0.4) * math.pi)
        r = 38 + 34 * stripe
        g = 46 + 44 * stripe
        b = 88 + 64 * stripe
        return (r, g, b, 255 * cov)
    return (0, 0, 0, 0)


def character_torso(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    body = ellipse_cov(u, v, 0.5, 0.96, 0.37, 0.28, 0.025)
    if body > 0.01:
        collar = 1.0 if abs(u - 0.5) < 0.11 and v < 0.80 else 0.0
        stripe = 1.0 if abs(u - 0.5) < 0.025 and v >= 0.76 else 0.0
        r = 56 + 165 * collar + 180 * stripe
        g = 122 + 110 * collar + 120 * stripe
        b = 148 + 90 * collar + 60 * stripe
        return (r, g, b, 255 * body)
    return (0, 0, 0, 0)


def character_weights(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    brow = ellipse_cov(u, v, 0.5, 0.33, 0.28, 0.1, 0.2)
    cheek_l = ellipse_cov(u, v, 0.34, 0.51, 0.11, 0.09, 0.2)
    cheek_r = ellipse_cov(u, v, 0.66, 0.51, 0.11, 0.09, 0.2)
    cheek = max(cheek_l, cheek_r)
    lip = ellipse_cov(u, v, 0.5, 0.62, 0.12, 0.06, 0.2)
    jaw = ellipse_cov(u, v, 0.5, 0.76, 0.22, 0.12, 0.2)
    return (brow * 255, cheek * 255, lip * 255, jaw * 255)


def character_mask(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    brow_band = 1.0 if 0.25 <= v <= 0.41 and 0.24 <= u <= 0.76 else 0.0
    blush = max(
        ellipse_cov(u, v, 0.34, 0.53, 0.085, 0.055, 0.45),
        ellipse_cov(u, v, 0.66, 0.53, 0.085, 0.055, 0.45),
    )
    face_cutout = ellipse_cov(u, v, 0.5, 0.48, 0.23, 0.26, 0.04)
    full_sil = max(face_cutout, ellipse_cov(u, v, 0.5, 0.32, 0.3, 0.22, 0.04))
    return (brow_band * 255, blush * 255, face_cutout * 255, full_sil * 255)


def sway_weight(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    # Top row (v=0) is anchored (0), bottom row (v=1) sways freely (255).
    return (v * 255, u * 255, 0, 255)


def packed_mask(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    # R: diagonal crisp stripe
    diag = 255.0 if abs((u + v) - 1.0) < 0.16 else 0.0
    # G: soft radial circle
    rad = ellipse_cov(u, v, 0.5, 0.5, 0.36, 0.36, 0.35) * 255.0
    # B: 4x4 checkerboard
    checker = 255.0 if (int(u * 4.0) + int(v * 4.0)) % 2 == 0 else 0.0
    # A: offset crisp hole/disc for inverted mask test
    disc = ellipse_cov(u, v, 0.5, 0.5, 0.28, 0.28, 0.05) * 255.0
    return (diag, rad, checker, disc)


def window_frame(x, y, w, h):
    border = 22
    mullion = 14
    cx, cy = w // 2, h // 2
    on_frame = (
        x < border
        or x >= w - border
        or y < border
        or y >= h - border
        or abs(x - cx) < mullion // 2
        or abs(y - cy) < mullion // 2
    )
    if on_frame:
        bevel = 1.08 if (x % 32 < 16) else 0.94
        return (118 * bevel, 78 * bevel, 48 * bevel, 255)
    return (0, 0, 0, 0)


def rain_streaks(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    r, g, b, a = 24.0, 42.0, 76.0, 210.0
    streak = math.sin((u * 14.0 + v * 6.0) * math.pi * 2.0)
    if streak > 0.88 and ((int(u * 14.0) * 37 + int(v * 10.0) * 17) % 3 != 0):
        return (165, 225, 255, 245)
    return (r, g, b, a)


def blend_swatch(x, y, w, h):
    pad = 16
    if x < pad or x >= w - pad or y < pad or y >= h - pad:
        return (0, 0, 0, 0)
    u = (x - pad) / max(1, w - 2 * pad)
    v = (y - pad) / max(1, h - 2 * pad)
    return (245 - 80 * v, 145 - 65 * u, 60 + 135 * u, 235)


def backdrop_checker(x, y, w, h):
    dark = (int(x / 16) + int(y / 16)) % 2 == 0
    return (62, 84, 112, 255) if dark else (106, 134, 166, 255)


def feed_source_a(x, y, w, h):
    marker = corner_marker_color(x, y, w, h)
    if marker is not None:
        return marker
    u, v = (x + 0.5) / w, (y + 0.5) / h
    if draw_glyph_a(u, v):
        return (255, 255, 255, 255)
    band = 18 if (int(u * 8) + int(v * 4)) % 2 == 0 else 0
    return (142 + band, 64 + band, 36 + band, 255)


def feed_source_b(x, y, w, h):
    marker = corner_marker_color(x, y, w, h)
    if marker is not None:
        return marker
    u, v = (x + 0.5) / w, (y + 0.5) / h
    if draw_glyph_b(u, v):
        return (255, 255, 255, 255)
    band = 20 if (int(u * 8) + int(v * 4)) % 2 == 0 else 0
    return (36 + band, 98 + band, 152 + band, 255)


def fabric_albedo(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    if v > 0.88:
        return (56, 24, 30, 255)
    stripe_x = (int(u * 8)) % 2 == 0
    stripe_y = (int(v * 8)) % 2 == 0
    if stripe_x and stripe_y:
        return (214, 72, 68, 255)
    if stripe_x or stripe_y:
        return (236, 212, 186, 255)
    return (168, 42, 48, 255)


def foliage_albedo(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    # Stem anchored near top center
    if abs(u - 0.5) < 0.025 and v < 0.25:
        return (96, 72, 40, 255)
    cov = max(
        ellipse_cov(u, v, 0.5, 0.45, 0.22, 0.30, 0.04),
        ellipse_cov(u, v, 0.30, 0.56, 0.16, 0.22, 0.04),
        ellipse_cov(u, v, 0.70, 0.56, 0.16, 0.22, 0.04),
        ellipse_cov(u, v, 0.5, 0.76, 0.14, 0.16, 0.04),
    )
    if cov > 0.01:
        vein = 1.0 if abs(u - 0.5) < 0.018 else 0.0
        return (58 + 52 * vein, 152 + 48 * (1.0 - v), 58 + 18 * vein, 255 * cov)
    return (0, 0, 0, 0)


def displacement_map(x, y, w, h):
    u, v = (x + 0.5) / w, (y + 0.5) / h
    dx = math.sin(u * math.pi * 2.0) * 96.0
    dy = math.cos(v * math.pi * 2.0) * 96.0
    dome = ellipse_cov(u, v, 0.5, 0.5, 0.42, 0.42, 0.5)
    dz = (dome * 2.0 - 1.0) * 110.0
    alpha = ellipse_cov(u, v, 0.5, 0.5, 0.48, 0.48, 0.45) * 255.0
    return (128.0 + dx, 128.0 + dy, 128.0 + dz, alpha)


def white_panel(x, y, w, h):
    grid = (x % 16 == 0) or (y % 16 == 0)
    return (180, 184, 198, 255) if grid else (234, 234, 238, 255)


def mtoon_outline_width(x, y, w, h):
    return (255, 255, 255, 255)


ASSETS = [
    ("character-portrait", "Character face portrait", 256, 256, character_portrait),
    ("character-hair", "Character hair layer", 256, 256, character_hair),
    ("character-torso", "Character torso layer", 256, 256, character_torso),
    ("character-weights", "Four-channel planar weights", 64, 64, character_weights),
    ("character-mask", "Character packed mask", 128, 128, character_mask),
    ("sway-weight", "Vertical sway weight ramp", 64, 64, sway_weight),
    ("packed-mask", "Packed RGBA inspection mask", 128, 128, packed_mask),
    ("window-frame", "Window frame cutout", 256, 256, window_frame),
    ("rain-streaks", "Rain streaks layer", 256, 256, rain_streaks),
    ("blend-swatch", "Blend mode swatch", 128, 128, blend_swatch),
    ("backdrop-checker", "Blend mode checker backdrop", 128, 128, backdrop_checker),
    ("feed-source-a", "Room A live feed source", 256, 144, feed_source_a),
    ("feed-source-b", "Room B live feed source", 256, 144, feed_source_b),
    ("fabric-albedo", "Woven fabric albedo", 128, 128, fabric_albedo),
    ("foliage-albedo", "Foliage leaf cluster cutout", 128, 128, foliage_albedo),
    ("displacement-map", "Signed displacement field", 64, 64, displacement_map),
    ("white-panel", "Neutral grid panel", 64, 64, white_panel),
    ("mtoon-outline-width", "MToon uniform outline width", 64, 64, mtoon_outline_width),
]


def asset_record_yaml(asset_id: str, label: str, w: int, h: int, has_alpha: bool) -> str:
    return (
        f"id: {asset_id}\n"
        f"label: {label}\n"
        f"data:\n"
        f"  kind: image\n"
        f"  source: {{type: project-file, path: assets/images/{asset_id}.png}}\n"
        f"  mimeType: image/png\n"
        f"  extension: .png\n"
        f"  imageMetadata: {{width: {w}, height: {h}, hasAlpha: {'true' if has_alpha else 'false'}, orientation: 1}}\n"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify committed bytes without writing.")
    args = parser.parse_args()

    if not args.check:
        ASSETS_DIR.mkdir(parents=True, exist_ok=True)
        RECORDS_DIR.mkdir(parents=True, exist_ok=True)

    mismatches: list[str] = []
    for asset_id, label, w, h, fn in ASSETS:
        png_bytes, has_alpha = render_rgba(w, h, fn)
        png_path = ASSETS_DIR / f"{asset_id}.png"
        rec_bytes = asset_record_yaml(asset_id, label, w, h, has_alpha).encode("utf-8")
        rec_path = RECORDS_DIR / f"{asset_id}.yaml"
        if args.check:
            if not png_path.exists() or png_path.read_bytes() != png_bytes:
                mismatches.append(str(png_path.relative_to(ROOT)))
            if not rec_path.exists() or rec_path.read_bytes() != rec_bytes:
                mismatches.append(str(rec_path.relative_to(ROOT)))
        else:
            png_path.write_bytes(png_bytes)
            rec_path.write_bytes(rec_bytes)

    if mismatches:
        raise SystemExit("Asset mismatch: " + ", ".join(mismatches))
    print(f"{'Checked' if args.check else 'Generated'} {len(ASSETS)} assets.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
