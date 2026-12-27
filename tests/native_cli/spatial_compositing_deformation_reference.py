#!/usr/bin/env python3
"""Native readback and independent semantic oracles for Compositing & Deformation Reference."""
import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from focused_render import decode_png

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "tests/projects/compositing-deformation-reference"
WIDTH, HEIGHT = 1280, 720
TOLERANCE, MATCH_FRACTION = 3, 0.995
TIMES = {
    "character-rig": (0, 500, 1000, 1500),
    "window-environment": (0, 1000),
    "window-environment-b": (0,),
    "world-fabric-foliage": (0, 500),
}


def world_rect(x, y, half_width=24, half_height=24):
    # Authored camera vertical size 9m -> 80px/m, origin at frame center.
    px, py = round(WIDTH / 2 + x * 80), round(HEIGHT / 2 - y * 80)
    return px - half_width, py - half_height, px + half_width, py + half_height


REGIONS = {
    "character-rig": {
        "backdrop": (10, 10, 50, 50),
        "mask-r": (75, 120, 115, 140),
        "mask-g": (195, 140, 215, 160),
        "mask-b": (80, 260, 110, 290),
        "mask-a": (210, 260, 240, 290),
        "rig-face": (540, 220, 740, 440),
        "rig-hair-left": (440, 320, 520, 520),
        "rig-torso": (540, 510, 740, 610),
        "weights-panel": (1000, 110, 1200, 310),
        "cutout-panel": (1020, 420, 1180, 580),
    },
    "window-environment": {
        "backdrop": (10, 10, 35, 35),
        "clip-leak-left": (10, 240, 35, 300),
        "clip-leak-top": (260, 20, 320, 52),
        "clip-leak-right": (568, 240, 595, 300),
        "window-interior": (120, 140, 210, 230),
        "inverted-hole-center": (395, 160, 435, 200),
        "blend-normal": (645, 75, 735, 165),
        "blend-add": (800, 75, 890, 165),
        "blend-screen": (955, 75, 1045, 165),
        "blend-multiply": (1110, 75, 1200, 165),
        "outer-group": (640, 260, 860, 420),
        "inner-group": (960, 280, 1160, 400),
        "monitor-local": (60, 530, 276, 634),
        "monitor-mask-live": (340, 530, 540, 634),
        "mon1-tl": (620, 510, 646, 536),
        "mon1-tr": (866, 510, 886, 526),
        "mon1-bl": (624, 632, 642, 648),
        "mon1-br": (864, 632, 882, 648),
        "mon1-center": (710, 548, 798, 614),
        "mon2-tl": (942, 510, 962, 526),
        "mon2-tr": (1182, 510, 1208, 536),
        "mon2-center": (1030, 548, 1118, 614),
    },
    "window-environment-b": {
        "mon1-tl": (620, 510, 646, 536),
        "mon1-bl": (624, 632, 642, 648),
        "mon1-center": (710, 548, 798, 614),
        "mon2-center": (1030, 548, 1118, 614),
    },
    "world-fabric-foliage": {
        "foliage-unlit": world_rect(-5.5, 2.0, 60, 60),
        "fabric-bend": world_rect(-1.9, 2.0, 60, 60),
        "fabric-wave": world_rect(1.9, 2.0, 60, 60),
        "mtoon-worst-case": world_rect(5.4, 2.0, 60, 60),
        "fabric-displacement": world_rect(-5.2, -2.0, 60, 60),
        "ripple-plane": world_rect(-1.2, -2.0, 60, 60),
        "pip-monitor": world_rect(3.2, -2.0, 90, 50),
        "edge-sway": (1190, 440, 1270, 600),
    },
}


@dataclass(frozen=True)
class Capture:
    pixels: bytes
    width: int = WIDTH
    height: int = HEIGHT

    def __post_init__(self):
        if len(self.pixels) != self.width * self.height * 4:
            raise ValueError("Capture size does not match RGBA extent")

    def region(self, bounds):
        x0, y0, x1, y1 = bounds
        if not (0 <= x0 < x1 <= self.width and 0 <= y0 < y1 <= self.height):
            raise ValueError(f"Invalid witness rectangle: {bounds}")
        for y in range(y0, y1):
            start = 4 * (y * self.width + x0)
            end = 4 * (y * self.width + x1)
            for i in range(start, end, 4):
                yield self.pixels[i : i + 4]

    def mean(self, bounds):
        sums = [0, 0, 0, 0]
        count = 0
        for pixel in self.region(bounds):
            count += 1
            for i, value in enumerate(pixel):
                sums[i] += value
        return tuple(value / count for value in sums)

    def mad(self, other, bounds):
        total = 0
        diff = 0
        for a, b in zip(self.region(bounds), other.region(bounds)):
            total += 1
            diff += sum(abs(x - y) for x, y in zip(a, b))
        return diff / (total * 4)

    def max_distance(self, bounds, reference):
        return max(distance(pixel, reference) for pixel in self.region(bounds))


def compare(native, web, bounds):
    if (native.width, native.height) != (web.width, web.height):
        raise ValueError("Capture extents differ")
    total = matched = max_error = 0
    for a, b in zip(native.region(bounds), web.region(bounds)):
        error = max(abs(left - right) for left, right in zip(a, b))
        total += 1
        matched += error <= TOLERANCE
        max_error = max(max_error, error)
    fraction = matched / total
    return {
        "rect": list(bounds),
        "pixels": total,
        "matchingFraction": fraction,
        "maxChannelError": max_error,
        "passed": fraction >= MATCH_FRACTION,
    }


def distance(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def semantic_checks(shot, captures, extra=None):
    """Independent authored-color, motion, flip and clip oracles."""
    checks = {}

    def check(name, value):
        checks[name] = bool(value)

    def reddish(p):
        return p[0] > p[1] + 25 and p[0] > p[2] + 25

    def greenish(p):
        return p[1] > p[0] + 25 and p[1] > p[2] + 25

    def bluish(p):
        return p[2] > p[0] + 25 and p[2] > p[1] + 10

    first = captures[0]
    means = {name: first.mean(bounds) for name, bounds in REGIONS[shot].items()}
    check("opaque-readback", all(pixel[3] > 250 for pixel in means.values()))

    if shot == "character-rig":
        bg = means["backdrop"]
        for region in ("rig-face", "rig-hair-left", "rig-torso", "cutout-panel"):
            check(f"{region}-visible", distance(means[region], bg) > 10)
        # character-weights encodes the fourth influence in alpha, so sample peak contrast.
        check("weights-panel-visible", first.max_distance(REGIONS[shot]["weights-panel"], bg) > 40)
        for card in ("mask-r", "mask-g", "mask-b", "mask-a"):
            check(f"{card}-visible", first.max_distance(REGIONS[shot][card], bg) > 40)
        if 500 in captures:
            check("face-motion-delta", first.mad(captures[500], REGIONS[shot]["rig-face"]) > 0.05)
        if 1000 in captures:
            check("torso-breath-delta", first.mad(captures[1000], REGIONS[shot]["rig-torso"]) > 0.05)
    elif shot == "window-environment":
        bg = means["backdrop"]
        for edge in ("clip-leak-left", "clip-leak-top", "clip-leak-right"):
            check(f"{edge}-no-leak", distance(means[edge], bg) <= 4)
        check("blend-modes-distinct", len({tuple(round(c / 4) for c in means[k][:3]) for k in ("blend-normal", "blend-add", "blend-screen", "blend-multiply")}) >= 3)
        check("mon1-orientation-tl-red", reddish(means["mon1-tl"]))
        check("mon1-orientation-tr-green", greenish(means["mon1-tr"]))
        check("mon1-orientation-bl-blue", bluish(means["mon1-bl"]))
        check("mon2-flipped-tl-green", greenish(means["mon2-tl"]))
        check("mon2-flipped-tr-red", reddish(means["mon2-tr"]))
        check("monitor-live-mask-visible", distance(means["monitor-mask-live"], bg) > 10)
        if 1000 in captures:
            check("blur-animation-delta", first.mad(captures[1000], REGIONS[shot]["outer-group"]) > 0.5)
    elif shot == "window-environment-b":
        check("mon1-b-orientation-tl-red", reddish(means["mon1-tl"]))
        check("mon1-b-orientation-bl-blue", bluish(means["mon1-bl"]))
        check("mon1-b-cool-center", means["mon1-center"][2] > means["mon1-center"][0])
        if extra and "roomA" in extra:
            check("two-room-source-changed", distance(means["mon1-center"], extra["roomA"].mean(REGIONS[shot]["mon1-center"])) > 20)
            check("two-room-mon2-changed", distance(means["mon2-center"], extra["roomA"].mean(REGIONS[shot]["mon2-center"])) > 20)
    elif shot == "world-fabric-foliage":
        for name, pixel in means.items():
            check(f"{name}-non-empty", pixel[3] > 250)
        check("mtoon-visible", distance(means["mtoon-worst-case"], means["pip-monitor"]) > 4)
        if 500 in captures:
            check("world-motion-delta", first.mad(captures[500], REGIONS[shot]["fabric-wave"]) > 0.05)

    return {"passed": all(checks.values()), "checks": checks}


def call_cli(cli, project, *args, timeout=180):
    command = [str(cli), "--no-daemon", "--project", str(project), *map(str, args)]
    result = subprocess.run(command, text=True, capture_output=True, timeout=timeout)
    if result.returncode != 0:
        raise RuntimeError(f"CLI failed ({result.returncode}): {command}\n{result.stdout}\n{result.stderr}")
    return result


def render_room(cli, project, room, output_png, time_ms=0):
    call_cli(
        cli, project, "render", "room", room,
        "--output", output_png,
        "--time-ms", str(time_ms),
        "--width", str(WIDTH), "--height", str(HEIGHT),
        "--locale", "en",
        "--backend", "software",
    )
    width, height, pixels = decode_png(Path(output_png))
    return Capture(pixels, width, height)


def copy_project(destination):
    shutil.copytree(SOURCE, destination, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))


class OracleTests(unittest.TestCase):
    def _solid(self, rgba):
        return Capture(bytes(rgba) * (WIDTH * HEIGHT))

    def test_regions_within_frame(self):
        for shot, regions in REGIONS.items():
            for name, (x0, y0, x1, y1) in regions.items():
                self.assertTrue(0 <= x0 < x1 <= WIDTH and 0 <= y0 < y1 <= HEIGHT, (shot, name))

    def test_compare_tolerance(self):
        a = self._solid((100, 120, 140, 255))
        b = self._solid((103, 120, 138, 255))
        self.assertTrue(compare(a, b, (0, 0, 16, 16))["passed"])
        c = self._solid((105, 120, 140, 255))
        self.assertFalse(compare(a, c, (0, 0, 16, 16))["passed"])

    def test_detects_vertical_flip_and_stale_feed(self):
        buf = bytearray(bytes((27, 32, 41, 255)) * (WIDTH * HEIGHT))

        def paint(bounds, rgba):
            x0, y0, x1, y1 = bounds
            for y in range(y0, y1):
                for x in range(x0, x1):
                    idx = (y * WIDTH + x) * 4
                    buf[idx : idx + 4] = bytes(rgba)

        r = REGIONS["window-environment"]
        paint(r["mon1-tl"], (235, 45, 45, 255))
        paint(r["mon1-tr"], (40, 215, 75, 255))
        paint(r["mon1-bl"], (45, 115, 245, 255))
        paint(r["mon2-tl"], (40, 215, 75, 255))
        paint(r["mon2-tr"], (235, 45, 45, 255))
        paint(r["blend-normal"], (200, 120, 60, 255))
        paint(r["blend-add"], (255, 220, 180, 255))
        paint(r["blend-screen"], (220, 170, 130, 255))
        paint(r["blend-multiply"], (80, 40, 20, 255))
        paint(r["monitor-mask-live"], (220, 120, 80, 255))
        paint(r["mon1-center"], (160, 70, 40, 255))
        room_a = Capture(bytes(buf))
        self.assertTrue(semantic_checks("window-environment", {0: room_a})["passed"])

        # Swap TL/BL to simulate vertical flip: oracle must fail.
        paint(r["mon1-tl"], (45, 115, 245, 255))
        paint(r["mon1-bl"], (235, 45, 45, 255))
        flipped = Capture(bytes(buf))
        self.assertFalse(semantic_checks("window-environment", {0: flipped})["checks"]["mon1-orientation-tl-red"])

        # Stale Room B equals Room A: oracle must fail.
        self.assertFalse(semantic_checks("window-environment-b", {0: room_a}, {"roomA": room_a})["checks"]["two-room-source-changed"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)

    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp) / "project"
        copy_project(project)
        call_cli(cli, project, "validate", "--json")

        report = {"passed": True, "shots": {}}
        captures_by_shot = {}
        for shot, times in TIMES.items():
            shot_dir = output / shot
            shot_dir.mkdir()
            caps = {}
            for t in times:
                caps[t] = render_room(cli, project, shot, shot_dir / f"{t}.png", t)
            captures_by_shot[shot] = caps
            extra = {"roomA": captures_by_shot["window-environment"][0]} if shot == "window-environment-b" else None
            result = semantic_checks(shot, caps, extra=extra)
            report["shots"][shot] = result
            report["passed"] = report["passed"] and result["passed"]

        # An HDR viewport keeps every deformed shape and the look of its opaque lit planes. The SDR
        # detail feed shares their Materials.
        stage = project / "records/stages/world-fabric-foliage.yaml"
        text = stage.read_text()
        viewport = "      target: {kind: viewport}\n"
        assert text.count(viewport) == 1
        stage.write_text(text.replace(viewport, viewport + "      colorPipeline: hdr\n"))
        sdr = captures_by_shot["world-fabric-foliage"]
        hdr = {t: render_room(cli, project, "world-fabric-foliage",
                              output / "world-fabric-foliage" / f"{t}-hdr.png", t) for t in sdr}
        result = semantic_checks("world-fabric-foliage", hdr)
        result["opaqueMad"] = {
            f"{name}@{t}": sdr[t].mad(hdr[t], REGIONS["world-fabric-foliage"][name])
            for t in sdr for name in ("fabric-bend", "fabric-wave", "fabric-displacement")}
        result["passed"] = result["passed"] and max(result["opaqueMad"].values()) <= 2
        report["shots"]["world-fabric-foliage-hdr"] = result
        report["passed"] = report["passed"] and result["passed"]

        # Standalone missing-context preview must remain a non-crashing diagnostic render.
        standalone = subprocess.run(
            [str(cli), "--no-daemon", "--project", str(project),
             "render", "stage", "window-environment",
             "--output", str(output / "window-environment-standalone.png"),
             "--backend", "software", "--width", str(WIDTH), "--height", str(HEIGHT)],
            text=True, capture_output=True, timeout=180,
        )
        report["standaloneMissingContext"] = {"exitCode": standalone.returncode, "stderrTail": standalone.stderr[-400:]}
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
        if not report["passed"]:
            raise SystemExit(f"Semantic checks failed: {json.dumps(report, indent=2)}")
    return 0


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] in ("discover",):
        unittest.main()
    else:
        raise SystemExit(main())
