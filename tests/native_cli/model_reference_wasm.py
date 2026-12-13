#!/usr/bin/env python3
"""Model Reference static-material native/real Electron WebGL2 pixel certification.

Run under xvfb-run with binaries built from the same clean revision. The report,
native PNG, raw Web BGRA pixels, native-prepared transport and Electron log are
retained even when a gate fails. No screenshots are synthesized by the oracle.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import unittest

from focused_render import decode_png

ROOT = Path(__file__).resolve().parents[2]
WIDTH, HEIGHT = 1280, 720
TOLERANCE = 3
MATCH_FRACTION = 0.995

# Fixed world-to-raster mapping: orthographic vertical size 9, 80 pixels/metre.
# Interior regions intentionally avoid rasterization-dependent triangle edges.
# A region may have multiple subrectangles with independent semantic checks.
REGIONS = {
    "opaque-albedo": [((105, 145, 215, 255), "red")],
    "mask-cutout": [((425, 145, 465, 255), "stage-background"),
                    ((495, 145, 535, 255), "yellow")],
    "blend-interleave": [((745, 145, 855, 255), "red-over-green-over-blue")],
    "double-sided-back": [((1065, 145, 1175, 255), "cyan")],
    "mirrored-neg-scale": [((105, 465, 215, 575), "green")],
    "vertex-color": [((425, 465, 535, 575), "magenta")],
    "uv-transform": [((745, 465, 785, 575), "cyan"),
                     ((815, 465, 855, 575), "red")],
    "texture-override-locale": [((1055, 465, 1070, 575), "blue"),
                                ((1140, 465, 1180, 575), "yellow")],
}
AUXILIARY = {
    "selected-shared-geometry": [((625, 665, 655, 695), "red")],
    "unselected-subtree-absent": [((725, 665, 755, 695), "stage-background")],
}
COLORS = {"red": (255, 0, 0), "green": (0, 255, 0), "blue": (0, 0, 255),
          "stage-background": (32, 36, 44),
          "black": (0, 0, 0), "yellow": (255, 255, 0), "cyan": (0, 255, 255),
          "magenta": (255, 0, 255)}


def digest(path):
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def semantic_match(pixel, expected):
    r, g, b, a = pixel
    if a < 252:
        return False
    if expected == "red-over-green-over-blue":
        # Over opaque black: blue at alpha .8, green at alpha 192/255,
        # red at alpha .5. Omitting either Model or the interleaved Mesh fails.
        return all(abs(channel - want) <= 8
                   for channel, want in zip((r, g, b), (128, 96, 25)))
    return all(abs(channel - want) <= 8 for channel, want in zip((r, g, b), COLORS[expected]))


def rgba(pixel, bgra=False):
    if bgra:
        return (pixel[2], pixel[1], pixel[0], pixel[3])
    return tuple(pixel)


def compare(native, web, rectangles, width=WIDTH, height=HEIGHT):
    if len(native) != width * height * 4 or len(web) != len(native):
        raise ValueError("Unexpected native or Web capture dimensions")
    reports = []
    for (x0, y0, x1, y1), expected in rectangles:
        if not (0 <= x0 < x1 <= width and 0 <= y0 < y1 <= height):
            raise ValueError("Region falls outside the fixed capture")
        total = (x1 - x0) * (y1 - y0)
        matched = native_expected = web_expected = 0
        max_error = 0
        for y in range(y0, y1):
            for x in range(x0, x1):
                i = 4 * (y * width + x)
                a = rgba(native[i:i + 4])
                b = rgba(web[i:i + 4], bgra=True)
                error = max(abs(left - right) for left, right in zip(a, b))
                max_error = max(error, max_error)
                matched += error <= TOLERANCE
                native_expected += semantic_match(a, expected)
                web_expected += semantic_match(b, expected)
        ratios = [matched / total, native_expected / total, web_expected / total]
        reports.append({
            "rect": [x0, y0, x1, y1], "expected": expected, "pixels": total,
            "matchingFraction": ratios[0], "nativeSemanticFraction": ratios[1],
            "webSemanticFraction": ratios[2], "maxChannelError": max_error,
            "passed": min(ratios) >= MATCH_FRACTION,
        })
    return {"subregions": reports, "passed": all(item["passed"] for item in reports)}


def native_semantics(pixels, rectangles):
    if len(pixels) != WIDTH * HEIGHT * 4:
        raise ValueError("Unexpected native capture dimensions")
    reports = []
    for (x0, y0, x1, y1), expected in rectangles:
        total = (x1 - x0) * (y1 - y0)
        matched = sum(
            semantic_match(pixels[4 * (y * WIDTH + x):4 * (y * WIDTH + x) + 4], expected)
            for y in range(y0, y1) for x in range(x0, x1)
        )
        reports.append({"rect": [x0, y0, x1, y1], "expected": expected,
                        "nativeSemanticFraction": matched / total,
                        "passed": matched / total >= MATCH_FRACTION})
    return {"subregions": reports, "passed": all(item["passed"] for item in reports)}


class OracleTests(unittest.TestCase):
    def test_bgra_and_tolerance(self):
        native = bytes([255, 0, 0, 255] * 200)
        region = [((0, 0, 200, 1), "red")]
        web = bytearray([0, 0, 252, 255] * 200)
        self.assertTrue(compare(native, web, region, 200, 1)["passed"])
        web[2] = 251
        self.assertTrue(compare(native, web, region, 200, 1)["passed"])
        web[6] = 251
        self.assertFalse(compare(native, web, region, 200, 1)["passed"])

    def test_blank_or_matching_wrong_color_fails(self):
        native = bytes([0, 0, 0, 255] * 4)
        self.assertFalse(compare(native, native, [((0, 0, 2, 2), "red")], 2, 2)["passed"])

    def test_empty_or_invalid_region_rejected(self):
        with self.assertRaises(ValueError):
            compare(bytes(4), bytes(4), [((0, 0, 0, 1), "black")], 1, 1)
        with self.assertRaises(ValueError):
            compare(bytes(4), bytes(3), [((0, 0, 1, 1), "black")], 1, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--preparation", type=Path)
    parser.add_argument("--web", type=Path)
    parser.add_argument("--native-only", action="store_true")
    args = parser.parse_args()
    if not args.native_only and (not args.preparation or not args.web):
        parser.error("Cross-target certification requires --preparation and --web")
    cli = args.cli.resolve(strict=True)
    preparation = args.preparation.resolve(strict=True) if args.preparation else None
    web = args.web.resolve(strict=True) if args.web else None
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    project = output / "project"
    source = ROOT / "tests/projects/model-reference"
    subprocess.run(["python3", str(source / "generate-assets.py"), "--check"], check=True)
    shutil.copytree(source, project, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT))
    report = {
        "checkoutRevision": revision, "dirty": dirty, "resolution": [WIDTH, HEIGHT],
        "locale": "fr", "sampleTimeMs": 0, "cliSha256": digest(cli),
        "preparationSha256": digest(preparation) if preparation else None,
        "webFiles": {str(p.relative_to(web)): digest(p) for p in sorted(web.rglob("*"))
                     if p.is_file() and p.suffix in (".wasm", ".js", ".html", ".data")} if web else {},
        "fixtureFiles": {str(p.relative_to(source)): digest(p) for p in sorted(source.rglob("*"))
                         if p.is_file() and ".noveltea" not in p.parts
                         and "__pycache__" not in p.parts},
        "tolerance": {"maxChannelError": TOLERANCE, "minimumMatchingFraction": MATCH_FRACTION},
        "regions": {}, "auxiliary": {}, "nativeSemanticPassed": False, "passed": False,
        "scope": "native-only" if args.native_only else "native-web",
    }

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    if not args.native_only and not any(name.endswith(".wasm") for name in report["webFiles"]):
        raise ValueError("Missing Web WASM binary")
    transport = output / "static-multimaterial"
    transport.mkdir()
    # Native preparation requires an empty output directory. Keep the native
    # renderer's readback outside the transport directory.
    native_png = output / "native-0.png"
    response = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(project),
                               "render", "stage", "static-multimaterial", "--backend", "software",
                               "--locale", "fr", "--width", str(WIDTH), "--height", str(HEIGHT),
                               "--time-ms", "0", "--output", str(native_png)],
                              check=True, capture_output=True, text=True, timeout=120)
    width, height, native = decode_png(native_png)
    if (width, height) != (WIDTH, HEIGHT):
        raise ValueError(f"Unexpected native capture dimensions: {width}x{height}")
    report["nativeRenderer"] = json.loads(response.stdout)["render"]
    report["nativePixelsSha256"] = hashlib.sha256(native).hexdigest()
    report["nativeSemantics"] = {
        name: native_semantics(native, rectangles)
        for name, rectangles in {**REGIONS, **AUXILIARY}.items()
    }
    report["nativeSemanticPassed"] = all(value["passed"]
                                         for value in report["nativeSemantics"].values())
    save()
    if not report["nativeSemanticPassed"]:
        raise SystemExit("Native Model Reference semantic witnesses failed")
    if args.native_only:
        print("Native Model Reference semantic witnesses passed; Web parity was not checked.")
        return
    subprocess.run([str(preparation), "--emit-interactive-witness", str(project),
                    "stage", "static-multimaterial", "fr", str(transport), "essl-300"],
                   check=True, timeout=120)
    with (transport / "electron.log").open("w") as log:
        subprocess.run([str(ROOT / "editor/node_modules/.bin/electron"), "--no-sandbox",
                        str(ROOT / "editor/scripts/certify-stage-transform-delta.cjs"),
                        str(web), str(transport), "--native-prepared-only",
                        "--model-reference-parity"],
                       check=True, timeout=180, stdout=log, stderr=subprocess.STDOUT,
                       env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
    report["webRenderer"] = json.loads((transport / "wasm-renderer.json").read_text())
    pixels = (transport / "wasm-0.bgra").read_bytes()
    report["webPixelsSha256"] = hashlib.sha256(pixels).hexdigest()
    for key, regions in (("regions", REGIONS), ("auxiliary", AUXILIARY)):
        for name, rectangles in regions.items():
            report[key][name] = compare(native, pixels, rectangles)
    report["passed"] = all(value["passed"] for key in ("regions", "auxiliary")
                           for value in report[key].values())
    save()
    if not report["passed"]:
        failed = [name for key in ("regions", "auxiliary") for name, value in report[key].items()
                  if not value["passed"]]
        raise SystemExit("Model Reference parity failed: " + ", ".join(failed))
    print("Model Reference static material readbacks passed all eight named regions.")


if __name__ == "__main__":
    main()
