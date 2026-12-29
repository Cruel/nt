#!/usr/bin/env python3
"""Generate the deterministic placeholder artwork, masks, sounds and asset records of the illustrated alley."""
import argparse
import array
import json
import math
from pathlib import Path
import re
import runpy
import struct
import sys

ROOT = Path(__file__).resolve().parent
png = runpy.run_path(str(ROOT.parent / "model-reference/generate-assets.py"))["png"]
CLEAR = (0, 0, 0, 0)
# A layer with its own `source` in artwork.json is approved art, which this script never rewrites.
PLACEHOLDER = {"source": "generate-assets.py (placeholder)", "license": "Same as this repository"}


def smooth(low, high, value):
    t = min(max((value - low) / (high - low), 0), 1)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    return tuple(round(x + (y - x) * t) for x, y in zip(a, b))


def alpha(color, coverage):
    return (*color[:3], round(255 * min(max(coverage, 0), 1)))


def noise(x, y=0):
    """Repeatable 0..1 value for one integer cell."""
    value = (x * 374761393 + y * 668265263 + 1274126177) & 0xffffffff
    value = ((value ^ (value >> 13)) * 1103515245) & 0xffffffff
    return ((value ^ (value >> 16)) & 0xffff) / 65535


def segment(x, y, x0, y0, x1, y1):
    """Distance from a point to a line segment."""
    dx, dy = x1 - x0, y1 - y0
    t = min(max(((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy), 0), 1)
    return math.hypot(x - x0 - t * dx, y - y0 - t * dy)


def windows(x, y, wide, high, seed, lit=.4):
    """Color of a lit window at a pixel, or None on the wall."""
    if not (wide * .25 < x % wide < wide * .75 and high * .25 < y % high < high * .75):
        return None
    chance = noise(x // wide + seed, y // high)
    return mix((92, 62, 46), (226, 160, 88), chance / lit) if chance < lit else None


def alley_sky(x, y):
    sky = mix((14, 18, 40), (74, 56, 92), smooth(0, 640, y))
    if y > 560 - 170 * noise(x // 50):
        return (*(windows(x, y, 16, 24, 7, .2) or (30, 30, 56)), 255)
    if noise(x // 3, y // 3) > .9985:
        return 170, 176, 206, 255
    return *sky, 255


def alley_far_buildings(x, y):
    block = x // 130
    if y < 250 + 230 * noise(block, 3):
        return CLEAR
    return (*(windows(x, y, 32, 46, block, .35) or mix((38, 36, 62), (24, 24, 44), noise(block, 9))), 255)


def alley_walls(x, y):
    if y >= 650:  # Wet cobbles
        depth = smooth(650, 900, y)
        row = int((y - 650) ** .5 * 1.3)
        joint = (x + 31 * (row % 2)) % 62 < 3 or int((y - 649) ** .5 * 1.3) != int((y - 650) ** .5 * 1.3)
        return *mix((38, 40, 58), (22, 23, 36), depth if not joint else 1), 255
    left, right = 470 - y * .12, 1130 + y * .12
    if left < x < right:
        return CLEAR
    if 200 <= y < 262 and (x < 640 or x > 980):
        return *((132, 48, 52) if x // 34 % 2 else (188, 170, 150)), 255
    if 1240 < x < 1350 and 560 < y < 630:  # Vent
        return *((14, 15, 20) if y // 9 % 2 else (72, 76, 86)), 255
    if 150 < x < 390 and 330 < y < 650:  # Shop door
        return *((70, 44, 36) if (x - 150) % 80 < 8 or (y - 330) % 106 < 8 else (196, 142, 84)), 255
    brick = y % 22 < 2 or (x + 24 * (y // 22 % 2)) % 48 < 2
    tone = noise((x + 24 * (y // 22 % 2)) // 48, y // 22)
    return *((30, 26, 36) if brick else mix((66, 48, 56), (52, 40, 50), tone)), 255


def alley_foreground(x, y):
    eave = 70 + 18 * abs(x % 80 / 40 - 1) + 60 * smooth(500, 0, x) + 60 * smooth(1100, 1600, x)
    cable = abs(y - (150 + ((x - 800) / 800) ** 2 * -60)) < 3
    crates = (x < 250 and y > 690) or (x < 160 and y > 560) or (x > 1420 and y > 720)
    if y < eave or cable:
        return 12, 11, 20, 255
    if crates:
        return *((8, 8, 14) if x % 90 < 8 or y % 65 < 7 else (24, 20, 28)), 255
    return CLEAR


def interior_room(x, y):
    if 900 <= x < 1300 and 200 <= y < 520:
        return (64, 38, 30, 255) if min((x - 900) % 200, (y - 200) % 160) < 8 else CLEAR
    if 880 <= x < 1320 and 180 <= y < 540:
        return 84, 52, 38, 255
    if y > 690:
        return *((70, 44, 34) if y % 52 < 4 else (112, 74, 52)), 255
    if 250 < x < 700 and 560 < y < 600 or y > 599 and (270 < x < 300 or 650 < x < 680):
        return 78, 44, 34, 255
    if 430 < x < 520 and 505 < y <= 560:  # Teapot
        return 58, 104, 108, 255
    if 250 < x < 700 and 180 < y < 400 and (y - 180) % 110 < 10:
        return 78, 44, 34, 255
    return *mix((156, 116, 82), (98, 70, 62), smooth(0, 690, y) * .7 + .3 * abs(x / 800 - 1)), 255


def lantern_paper(x, y):
    return 1 - smooth(.97, 1.02, math.hypot((x - 127.5) / 106, (y - 190) / 122))


def lantern_frame(x, y):
    return (abs(x - 127.5) < 3 and y < 70) or (abs(x - 127.5) < 52 and (62 <= y < 82 or 300 <= y < 318)) or (
        abs(x - 127.5) < 9 and 318 <= y < 372)


def lantern(x, y):
    if lantern_frame(x, y):
        return (150, 46, 38, 255) if y >= 318 else (40, 26, 26, 255)
    rib = .72 if y % 24 < 3 else 1
    shade = rib * (1 - .35 * abs(x - 127.5) / 106)
    return alpha(tuple(round(c * shade) for c in (214, 92, 52)), lantern_paper(x, y))


def lantern_paper_mask(x, y):
    glow = 0 if lantern_frame(x, y) else lantern_paper(x, y)
    value = round(255 * glow * (1 - .55 * min(math.hypot((x - 127.5) / 106, (y - 200) / 122), 1)))
    return value, value, value, 255


def soft_glow(x, y):
    return alpha((255, 255, 255), smooth(1, 0, math.hypot(x - 63.5, y - 63.5) / 62) ** 2)


def hanging_cloth(x, y):
    if 10 <= y < 24:
        return 72, 46, 34, 255
    hem = 494 - 6 * math.sin(x / 19)
    slit = y > 190 and (abs(x - 138) < 3 or abs(x - 246) < 3)
    if not 32 <= x < 352 or y < 16 or y > hem or slit:
        return CLEAR
    fold = .82 + .18 * math.sin(x / 13)
    ring = abs(math.hypot(x - 192, y - 130) - 48) < 9
    color = (226, 214, 190) if ring or 452 < y < 466 else (44, 74, 122)
    return *(round(c * fold) for c in color), 255


def hanging_cloth_weight(x, y):
    value = round(255 * smooth(6, 122, y))
    return value, value, value, 255


CUP = [(70, 78, 70, 128), (70, 128, 100, 178), (100, 178, 170, 178), (170, 178, 200, 128),
       (200, 128, 200, 78), (200, 78, 70, 78), (200, 96, 232, 104), (232, 104, 232, 136), (232, 136, 196, 146)]
ACCENT = [(106, 60, 98, 48), (98, 48, 110, 34), (136, 60, 128, 48), (128, 48, 140, 34), (166, 60, 158, 48),
          (158, 48, 170, 34), (280, 178, 440, 178), (280, 196, 440, 196)]
LETTERS = [(280, 72, 350, 72), (315, 72, 315, 150), (376, 72, 376, 150), (376, 72, 440, 72),
           (376, 111, 428, 111), (376, 150, 440, 150)]


def tube(x, y, lines):
    return min(segment(x, y, *line) for line in lines)


def neon_sign(x, y):
    dx, dy = max(abs(x - 255.5) - 224, 0), max(abs(y - 127.5) - 96, 0)
    plate = 1 - smooth(22, 24, math.hypot(dx, dy))
    if plate == 0:
        return CLEAR
    main, accent = tube(x, y, CUP + LETTERS), tube(x, y, ACCENT)
    if min(main, accent) < 6:
        color = (255, 88, 150) if main <= accent else (96, 220, 255)
        return *mix(color, (255, 236, 240), .5 * smooth(4, 0, min(main, accent))), 255
    shade = (30, 27, 42) if math.hypot(dx, dy) < 16 else (66, 60, 78)
    return alpha(shade, plate)


def neon_sign_mask(x, y):
    main, accent = tube(x, y, CUP + LETTERS), tube(x, y, ACCENT)
    return round(255 * smooth(7, 5, main)), round(255 * smooth(7, 5, accent)), 0, 255


def puddle_reflection(x, y):
    color = mix((52, 44, 74), (20, 24, 46), smooth(0, 256, y))
    if x < 250 or x > 540:
        color = mix((58, 42, 52), (32, 28, 42), smooth(0, 220, y))
    pools = [(150, 90, 60, (255, 150, 74)), (400, 70, 110, (255, 80, 150)), (640, 100, 56, (255, 150, 74))]
    for px, py, radius, light in pools:
        color = mix(color, light, .85 * smooth(1, 0, math.hypot((x - px) / radius, (y - py) / (radius * .9))))
    return *color, 255


def puddle_shore(x, y):
    angle = math.atan2(y - 127.5, (x - 383.5) / 3)
    edge = 1 + .04 * math.sin(3 * angle + 1) + .02 * math.sin(7 * angle)
    value = round(255 * smooth(edge, edge - .12, math.hypot((x - 383.5) / 330, (y - 127.5) / 106)))
    return value, value, value, 255


def steam_puff(x, y):
    lobes = [(128, 132, 84), (92, 146, 58), (166, 148, 56), (118, 92, 54), (156, 104, 46)]
    cover = 1.0
    for px, py, radius in lobes:
        cover *= 1 - .3 * smooth(1, 0, math.hypot(x - px, y - py) / radius)
    return alpha((255, 255, 255), 1 - cover)


def passerby(x, y):
    if y < 330 and math.hypot((x - 255.5) / 236, (y - 300) / 250) < 1:  # Umbrella
        rib = abs(math.sin((x - 255.5) / 236 * math.pi * 2)) < .06
        return (104, 28, 44, 255) if rib or y > 318 else (168, 48, 62, 255)
    if math.hypot(x - 256, y - 400) < 60:
        return (46, 34, 44, 255) if y < 388 or x > 292 else (228, 182, 152, 255)
    if 210 < x < 330 and 440 <= y < 500:
        return 220, 164, 72, 255
    if 480 <= y < 860 and abs(x - 256) < 70 + (y - 480) * .16:
        return (40, 52, 74, 255) if abs(x - 256) < 3 else (58, 76, 106, 255)
    if y >= 860 and (abs(x - 220) < 22 or abs(x - 292) < 22):
        return (26, 22, 28, 255) if y > 980 else (44, 40, 52, 255)
    if abs(x - 352) < 4 and 300 < y < 620:
        return 60, 44, 40, 255
    return CLEAR


def passerby_weights(x, y):
    head = smooth(470, 430, y) * smooth(330, 350, y)
    scarf = smooth(80, 50, abs(x - 270)) * smooth(40, 25, abs(y - 470))
    torso = smooth(470, 520, y) * smooth(720, 640, y)
    hem = smooth(640, 860, y) * smooth(880, 862, y)
    return tuple(round(255 * value) for value in (head, scarf, torso, hem))


def rain_shelter(x, y):
    """Dry air under the left awning of the 1280x720 frame."""
    dry = smooth(300, 270, x) * smooth(168, 176, y)
    value = round(255 * (1 - dry))
    return value, value, value, 255


def steam_vents(x, y):
    return (255, 255, 255, 255) if x % 32 < 18 and 6 <= y < 26 else (0, 0, 0, 255)


PAINT = {
    "alley-sky": alley_sky, "alley-far-buildings": alley_far_buildings, "alley-walls": alley_walls,
    "alley-foreground": alley_foreground, "interior-room": interior_room, "lantern": lantern,
    "hanging-cloth": hanging_cloth, "neon-sign": neon_sign, "puddle-reflection": puddle_reflection,
    "steam-puff": steam_puff, "passerby": passerby,
}
# Technical images. The first five follow the artwork and are redrawn with it when its shapes change.
MASKS = [
    ("lantern-paper-mask", "Glowing paper of the lantern", 256, 384, lantern_paper_mask, False, "lantern"),
    ("hanging-cloth-weight", "Freedom of the cloth to sway", 384, 512, hanging_cloth_weight, False, "hanging-cloth"),
    ("neon-sign-mask", "Tube groups of the neon sign", 512, 256, neon_sign_mask, False, "neon-sign"),
    ("puddle-shore", "Water inside the puddle", 768, 256, puddle_shore, False, "puddle-reflection"),
    ("passerby-weights", "Moving parts of the passerby", 512, 1024, passerby_weights, True, "passerby"),
    ("rain-shelter-mask", "Where rain may show", 640, 360, lambda x, y: rain_shelter(2 * x, 2 * y), False, None),
    ("steam-vent-mask", "Vents that let steam out", 128, 32, steam_vents, False, None),
    ("soft-glow", "Round light falloff", 128, 128, soft_glow, True, None),
]


RATE = 22050


def low_pass(samples, hertz):
    """One-pole filter that goes around the loop twice, so that the end runs into the start."""
    step, value, result = 1 - math.exp(-2 * math.pi * hertz / RATE), 0, []
    for _ in range(2):
        result = []
        for sample in samples:
            value += step * (sample - value)
            result.append(value)
    return result


def hiss(length, seed):
    return [noise(i, seed) * 2 - 1 for i in range(length)]


def drops(length, count, seed, low, high, decay):
    """Short falling notes at repeatable moments. A note at the end continues at the start."""
    result = [0.0] * length
    for drop in range(count):
        start = int(noise(drop, seed) * length)
        pitch = low + (high - low) * noise(drop, seed + 1)
        level = .3 + .7 * noise(drop, seed + 2)
        for i in range(int(RATE * decay * 6)):
            t = i / RATE
            result[(start + i) % length] += level * math.exp(-t / decay) * math.sin(2 * math.pi * pitch * t * (1 - t))
    return result


def rain_loop():
    length = 4 * RATE
    rumble = low_pass(low_pass(hiss(length, 1), 260), 260)
    patter = low_pass(hiss(length, 2), 3800)
    return [2.5 * a + .5 * b for a, b in zip(rumble, patter)]


def puddle_loop():
    return drops(3 * RATE, 34, 11, 1100, 2600, .02)


def neon_hum():
    # Whole cycles of a 120 Hz buzz, with most of its energy in the high harmonics.
    parts = [(1, .12)] + [(n, 1.6 / n) for n in range(9, 27, 2)]
    return [sum(level * math.sin(2 * math.pi * 120 * n * i / RATE) for n, level in parts) for i in range(RATE)]


def kettle_loop():
    simmer = low_pass(hiss(3 * RATE, 31), 1500)
    return [.7 * a + .25 * b for a, b in zip(simmer, drops(3 * RATE, 60, 41, 240, 620, .012))]


SOUNDS = [
    ("rain-loop", "Rain on roofs and awnings", rain_loop), ("puddle-loop", "Drops in a puddle", puddle_loop),
    ("neon-hum", "Buzz of the neon sign", neon_hum), ("kettle-loop", "Simmering kettle", kettle_loop),
]


def wav(samples):
    loudest = max(map(abs, samples))
    data = array.array("h", (round(sample / loudest * 24000) for sample in samples))
    if sys.byteorder == "big":
        data.byteswap()
    data = data.tobytes()
    return b"RIFF" + struct.pack("<I4s4sIHHIIHH4sI", 36 + len(data), b"WAVE", b"fmt ", 16, 1, 1, RATE, RATE * 2, 2, 16,
                                 b"data", len(data)) + data


def sound_record(name, label):
    return f"""id: {name}
label: {label}
data:
  kind: audio
  source: {{type: project-file, path: assets/audio/{name}.wav}}
  mimeType: audio/wav
  extension: .wav
  imageMetadata: null
""".encode()


def record(name, label, width, height, has_alpha):
    return f"""id: {name}
label: {label}
data:
  kind: image
  source: {{type: project-file, path: assets/images/{name}.png}}
  mimeType: image/png
  extension: .png
  imageMetadata: {{width: {width}, height: {height}, hasAlpha: {str(has_alpha).lower()}, orientation: 1}}
""".encode()


def layers():
    return [{**PLACEHOLDER, **layer}
            for layer in json.loads((ROOT / "artwork.json").read_text("utf-8"))["layers"]]


def artwork_problem(path, width, height, has_alpha):
    """Why an approved PNG does not fit its layer, or None."""
    head = path.read_bytes()[:26] if path.is_file() else b""
    if head[:8] != b"\x89PNG\r\n\x1a\n":
        return "is not a PNG file"
    if struct.unpack(">II", head[16:24]) != (width, height):
        return f"is not {width}x{height}"
    if (head[25] in (4, 6)) != has_alpha:
        return "needs an alpha channel" if has_alpha else "must have no alpha channel"
    return None


def outputs():
    files, problems, approved = {}, [], set()
    images = []
    for layer in layers():
        name, has_alpha = layer["name"], layer["transparency"] == "alpha"
        images.append((name, re.split("[.:]", layer["purpose"])[0], layer["width"], layer["height"], PAINT[name], has_alpha))
        if layer["source"] != PLACEHOLDER["source"]:
            approved.add(name)
    for name, label, width, height, pixel, has_alpha, artwork in MASKS:
        images.append((name, label, width, height, pixel, has_alpha))
        if artwork in approved:
            approved.add(name)
    for name, label, width, height, pixel, has_alpha in images:
        path = f"assets/images/{name}.png"
        if name in approved:
            problem = artwork_problem(ROOT / path, width, height, has_alpha)
            if problem:
                problems.append(f"{path} {problem}")
        else:
            files[path] = png([[pixel(x, y) for x in range(width)] for y in range(height)], has_alpha)
        files[f"records/assets/{name}.yaml"] = record(name, label, width, height, has_alpha)
    for name, label, sound in SOUNDS:
        files[f"assets/audio/{name}.wav"] = wav(sound())
        files[f"records/assets/{name}.yaml"] = sound_record(name, label)
    return files, problems


def markdown():
    lines = ["| Layer | Size | Transparency | Mask | Purpose | Source | License |", "| --- | --- | --- | --- | --- | --- | --- |"]
    for layer in layers():
        lines.append("| `{name}` | {width}×{height} | {transparency} | {mask} | {purpose} | {source} | {license} |".format(**layer))
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify committed bytes without writing.")
    parser.add_argument("--list", action="store_true", help="Print the artwork list as Markdown and stop.")
    args = parser.parse_args()
    if args.list:
        print(markdown())
        return
    files, problems = outputs()
    if args.check:
        problems += [f"{name} is stale" for name, data in files.items()
                     if not (ROOT / name).is_file() or (ROOT / name).read_bytes() != data]
    else:
        for name, data in files.items():
            (ROOT / name).write_bytes(data)
    if problems:
        raise SystemExit("Problems: " + "; ".join(problems))
    print(f"{'Checked' if args.check else 'Generated'} {len(files)} files.")


if __name__ == "__main__":
    main()
