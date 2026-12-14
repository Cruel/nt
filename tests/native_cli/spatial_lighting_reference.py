#!/usr/bin/env python3
"""Native readback and semantic oracles for the permanent Lighting Reference."""
import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from focused_render import decode_png

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "tests/projects/lighting-reference"
WIDTH, HEIGHT = 1280, 720
TOLERANCE, MATCH_FRACTION = 3, .995
TIMES = {
    "pbr": (0,),
    "toon": (0, 500, 1500),
    "shadows": (0,),
    "unlit-isolation": (0,),
    "six-axis": (0, 500, 1500),
}


def rect(x, y, half_width=20, half_height=24):
    # Authored camera vertical size 9m -> 80px/m, origin at frame center.
    px, py = round(WIDTH / 2 + x * 80), round(HEIGHT / 2 - y * 80)
    return px - half_width, py - half_height, px + half_width, py + half_height


REGIONS = {
    "pbr": {
        "albedo-left": rect(-6.45, 3), "albedo-right": rect(-5.55, 3),
        "roughness-low": rect(-2.45, 3), "metal-high": rect(-1.55, 3),
        "authored-left": rect(1.55, 3), "authored-right": rect(2.45, 3),
        "generated-left": rect(5.55, 3), "generated-right": rect(6.45, 3),
        "ao-dark": rect(-6.45, 0), "ao-clear": rect(-5.55, 0),
        "emissive-red": rect(-2.45, 0), "emissive-green": rect(-1.55, 0),
        "masked-out": rect(1.55, 0), "masked-in": rect(2.45, 0),
        "blend": rect(6, 0), "ordinary": rect(-6, -3),
        "mirrored": rect(-2, -3), "double-sided": rect(2, -3),
        "asset-binding": rect(6, -3),
    },
    "toon": {
        "cel-front": rect(-4, 0), "cel-side": rect(-5.25, 0),
        "custom-primitive": rect(0, 0, 65, 65),
        "custom-model-override": rect(4, 0, 65, 65),
    },
    "shadows": {
        "receiver": rect(0, 3, 450, 18),
        "opaque-shadow": rect(-5.15, 0, 10, 30),
        "mask-shadow": rect(-.3, 0, 10, 30),
        "blend-zone": rect(2.6, 0, 10, 30),
        "point-zone": rect(0, -3, 45, 35),
        "second-camera": (1040, 575, 1200, 685),
    },
    "unlit-isolation": {
        "zero-light": rect(-4, 0, 60, 60),
        "emissive": rect(0, 0, 60, 60),
        "unlit": rect(4, 0, 60, 60),
    },
    "six-axis": {
        "light-ramp": rect(0, 0, 65, 65),
        "material-ramp": rect(5, 0, 50, 50),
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
                yield self.pixels[i:i + 4]

    def mean(self, bounds):
        sums = [0] * 4
        count = 0
        for pixel in self.region(bounds):
            count += 1
            for i, value in enumerate(pixel):
                sums[i] += value
        return tuple(value / count for value in sums)


def compare(native, web, bounds):
    """Compare RGBA native with an already channel-normalized Web capture."""
    if (native.width, native.height) != (web.width, web.height):
        raise ValueError("Capture extents differ")
    total = matched = max_error = 0
    for a, b in zip(native.region(bounds), web.region(bounds)):
        error = max(abs(left - right) for left, right in zip(a, b))
        total += 1
        matched += error <= TOLERANCE
        max_error = max(max_error, error)
    fraction = matched / total
    return {"rect": list(bounds), "pixels": total, "matchingFraction": fraction,
            "maxChannelError": max_error, "passed": fraction >= MATCH_FRACTION}


def bgra_capture(data):
    rgba = bytearray(data)
    rgba[0::4], rgba[2::4] = rgba[2::4], rgba[0::4]
    return Capture(bytes(rgba))


def distance(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def semantic_checks(stage, captures):
    """Independent authored-color and contrast oracles; no golden renderer image."""
    measurements = {
        time: {name: capture.mean(bounds) for name, bounds in REGIONS[stage].items()}
        for time, capture in captures.items()
    }
    first = measurements[0]
    checks = {}

    def check(name, result):
        checks[name] = bool(result)

    def red(pixel):
        return pixel[0] > 60 and pixel[0] > 2 * max(pixel[1], pixel[2])

    def green(pixel):
        return pixel[1] > 60 and pixel[1] > 2 * max(pixel[0], pixel[2])

    def visible(pixel):
        return distance(pixel, (32, 36, 44, 255)) > 12

    for time, means in measurements.items():
        check(f"opaque-readback-{time}", all(pixel[3] > 250 for pixel in means.values()))

    if stage == "pbr":
        check("albedo-channels", red(first["albedo-left"]) and green(first["albedo-right"]))
        check("metallic-roughness-ramp", distance(first["roughness-low"], first["metal-high"]) > 20)
        check("normal-map-contrast", distance(first["authored-left"], first["authored-right"]) > 15)
        check("generated-tangent-parity", all(
            distance(first[f"authored-{side}"], first[f"generated-{side}"]) <= 3
            for side in ("left", "right")))
        check("occlusion", sum(first["ao-clear"][:3]) > sum(first["ao-dark"][:3]) + 30)
        check("emission", red(first["emissive-red"]) and green(first["emissive-green"])
              and min(first["emissive-red"][0], first["emissive-green"][1]) > 180)
        check("mask", distance(first["masked-out"], (32, 36, 44, 255)) <= 3
              and visible(first["masked-in"]))
        check("blend", visible(first["blend"]) and first["blend"][0] > first["blend"][1] + 20)
        check("mirrored-winding", visible(first["ordinary"])
              and distance(first["ordinary"], first["mirrored"]) <= 3)
        check("double-sided", visible(first["double-sided"]))
        check("asset-binding", red(first["asset-binding"]))
    elif stage == "toon":
        check("cel-visible", visible(first["cel-front"]) and visible(first["cel-side"]))
        check("cel-bands", distance(first["cel-front"], first["cel-side"]) > 12)
        check("nested-texture-override", green(first["custom-model-override"]))
        tint = [measurements[t]["custom-primitive"] for t in TIMES[stage]]
        check("material-parameter-motion", tint[0][0] + 10 < tint[1][0] < tint[2][0] - 10)
        check("material-parameter-isolation", all(
            distance(first["custom-model-override"], means["custom-model-override"]) <= 3
            for means in measurements.values()))
    elif stage == "shadows":
        check("lit-receiver", all(visible(first[name]) for name in
                                  ("receiver", "opaque-shadow", "mask-shadow", "point-zone")))
        check("multi-camera", visible(first["second-camera"]))
        point = first["point-zone"]
        check("colored-lights", point[1] > max(point[0], point[2]) + 15)
    elif stage == "unlit-isolation":
        check("zero-light-black", max(first["zero-light"][:3]) <= 3)
        check("emissive-only", distance(first["emissive"], (255, 0, 0, 255)) <= 3)
        check("unlit-pass-through", distance(first["unlit"], (0, 255, 0, 255)) <= 3)
    elif stage == "six-axis":
        levels = [measurements[t]["light-ramp"][0] for t in TIMES[stage]]
        check("seekable-light-motion", levels[0] <= 3 and levels[0] + 20 < levels[1] < levels[2] - 20)
        tint = [measurements[t]["material-ramp"][0] for t in TIMES[stage]]
        check("seekable-material-motion", tint[0] + 10 < tint[1] < tint[2] - 10)
    else:
        raise ValueError(stage)
    return {"means": measurements, "checks": checks, "passed": all(checks.values())}


def call(cli, project, *args):
    result = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(project),
                             *map(str, args)], env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
                            capture_output=True, text=True, timeout=180)
    if result.returncode:
        raise RuntimeError(f"{args}: {result.returncode}\n{result.stdout}\n{result.stderr}")
    response = json.loads(result.stdout)
    if not response["success"]:
        raise RuntimeError(response)
    return response


def render(cli, project, subject, stage, time, output):
    response = call(cli, project, "render", subject, stage, "--backend", "software",
                    "--locale", "en", "--width", WIDTH, "--height", HEIGHT,
                    "--time-ms", time, "--output", output)
    width, height, pixels = decode_png(output)
    if (width, height) != (WIDTH, HEIGHT):
        raise ValueError(f"Unexpected capture extent: {(width, height)}")
    return Capture(pixels), response


def copy_project(destination):
    subprocess.run([sys.executable, str(SOURCE / "generate-assets.py"), "--check"], check=True)
    shutil.copytree(SOURCE, destination, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))


def validate_fixture(cli, project):
    call(cli, project, "validate")
    # The mixed Model may request shadows, but an explicitly blend-only
    # selection must fail at the authoring boundary.
    shadow_path = project / "records/stages/shadows.yaml"
    original = shadow_path.read_text()
    assert original.count("scene: Blend, castShadows: true") == 1
    try:
        shadow_path.write_text(original.replace("scene: Blend, castShadows: true",
                                                "scene: BlendOnly, castShadows: true"))
        result = subprocess.run([str(cli), "--no-daemon", "--json", "--project",
                                 str(project), "validate"], capture_output=True,
                                text=True, timeout=180)
        response = json.loads(result.stdout)
        assert result.returncode != 0 and not response["success"], response
        assert any(item["severity"] == "error" and
                   "spatial.blend_model_shadow_ignored" in item["message"]
                   for item in response["diagnostics"]), response
    finally:
        shadow_path.write_text(original)


def native_samples(cli, project, stage, output):
    captures, metadata = {}, {}
    repeats = (500, 0) if 500 in TIMES[stage] else (0,)
    for index, time in enumerate((*TIMES[stage], *repeats)):
        capture, response = render(cli, project, "stage", stage, time, output / f"native-{time}-{index}.png")
        if time in captures and captures[time] != capture:
            raise AssertionError(f"{stage}: repeated {time}ms render differs")
        captures[time] = capture
        metadata[time] = response
    return captures, metadata


def auxiliary_checks(cli, project, output, originals):
    """Change one authored feature at a time in the disposable Project."""
    result = {}
    shadow_path = project / "records/stages/shadows.yaml"
    source = shadow_path.read_text()
    shadow_baseline = originals["shadows"][0]

    def toggle(node, before, after):
        # Each named node occupies one block in this fixture. Fail if the
        # expected source changes rather than silently testing an unchanged copy.
        start = source.index(f"    - id: {node}\n")
        end = source.find("    - id: ", start + 1)
        if end == -1:
            end = source.index("  outputs:", start)
        block = source[start:end]
        if block.count(before) != 1:
            raise ValueError(f"Unexpected authored witness: {node}")
        shadow_path.write_text(source[:start] + block.replace(before, after) + source[end:])
        try:
            capture, _ = render(cli, project, "stage", "shadows", 0, output / f"no-{node}.png")
        finally:
            shadow_path.write_text(source)
        return capture

    for node in ("sun", "spot-left", "spot-right", "opaque", "masked", "blended", "receiver"):
        field = "receiveShadows" if node == "receiver" else "castShadows"
        changed = toggle(node, f"{field}: true", f"{field}: false")
        metric = compare(shadow_baseline, changed, (20, 20, 1260, 700))
        # The blended caster must be excluded; every enabled map and actual
        # caster/receiver must have a measurable visible effect independently.
        fraction = 1 - metric["matchingFraction"]
        result[f"shadow-{node}"] = {**metric, "changedFraction": fraction,
                                    "passed": fraction == 0 if node == "blended" else fraction > .0001}

    isolated, _ = render(cli, project, "room", "unlit-isolation", 0, output / "stacked-isolation.png")
    for name, bounds in REGIONS["unlit-isolation"].items():
        result[f"stacked-{name}"] = compare(originals["unlit-isolation"][0], isolated, bounds)

    day, _ = render(cli, project, "room", "day", 0, output / "day.png")
    night, _ = render(cli, project, "room", "night", 0, output / "night.png")
    bounds = rect(0, 3, 50, 30)
    daylight, moonlight = day.mean(bounds), night.mean(bounds)
    result["room-resolve-day-night"] = {"day": daylight, "night": moonlight,
                                       "passed": sum(daylight[:3]) > sum(moonlight[:3]) + 30}

    overflow, response = render(cli, project, "stage", "overflow", 0, output / "overflow.png")
    overflow_path = project / "records/stages/overflow.yaml"
    source = overflow_path.read_text()
    start = source.index("    - id: overflow-magenta\n")
    end = source.index("  outputs:", start)
    try:
        overflow_path.write_text(source[:start] + source[end:])
        admitted, _ = render(cli, project, "stage", "overflow", 0, output / "eight-lights.png")
    finally:
        overflow_path.write_text(source)
    result["direct-light-cap"] = {
        **compare(admitted, overflow, (20, 20, 1260, 700)), "native": response,
    }
    return result


class OracleTests(unittest.TestCase):
    def test_channel_tolerance_and_region_fraction(self):
        a = Capture(bytes([80, 100, 120, 255] * 200), 200, 1)
        data = bytearray([77, 100, 120, 255] * 200)
        bounds = (0, 0, 200, 1)
        self.assertTrue(compare(a, Capture(bytes(data), 200, 1), bounds)["passed"])
        data[0] = 76
        self.assertTrue(compare(a, Capture(bytes(data), 200, 1), bounds)["passed"])
        data[4] = 76
        self.assertFalse(compare(a, Capture(bytes(data), 200, 1), bounds)["passed"])

    def test_matching_blank_images_cannot_certify(self):
        blank = Capture(bytes([0, 0, 0, 255] * (WIDTH * HEIGHT)))
        for stage, times in TIMES.items():
            self.assertFalse(semantic_checks(stage, dict.fromkeys(times, blank))["passed"])

    def test_channel_order(self):
        self.assertEqual(bgra_capture(bytes([1, 2, 3, 255] * (WIDTH * HEIGHT))).pixels[:4],
                         bytes([3, 2, 1, 255]))

    def test_invalid_region(self):
        pixel = Capture(bytes(4), 1, 1)
        with self.assertRaises(ValueError):
            compare(pixel, pixel, (0, 0, 0, 1))
        with self.assertRaises(ValueError):
            compare(pixel, Capture(bytes(8), 2, 1), (0, 0, 1, 1))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--validate-only", action="store_true")
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="noveltea-lighting-reference-") as temp:
        project = Path(temp) / "project"
        copy_project(project)
        validate_fixture(cli, project)
        if args.validate_only:
            return
        output = args.output.resolve() if args.output else Path(temp) / "report"
        output.mkdir(parents=True, exist_ok=False)
        reports, originals = {}, {}
        for stage in TIMES:
            directory = output / stage
            directory.mkdir()
            captures, metadata = native_samples(cli, project, stage, directory)
            originals[stage] = captures
            reports[stage] = {"semantics": semantic_checks(stage, captures), "native": metadata}
            (output / "native-report.json").write_text(json.dumps(reports, indent=2) + "\n")
        auxiliary = auxiliary_checks(cli, project, output, originals)
        (output / "auxiliary-report.json").write_text(json.dumps(auxiliary, indent=2) + "\n")
        if not (all(report["semantics"]["passed"] for report in reports.values())
                and all(check["passed"] for check in auxiliary.values())):
            raise SystemExit("Lighting Reference native semantic witnesses failed")


if __name__ == "__main__":
    main()
