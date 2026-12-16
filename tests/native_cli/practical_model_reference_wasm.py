#!/usr/bin/env python3
"""Compare the pinned upstream animated models in native and Editor WebGL2.

The native foreground defines named interior tiles before the Web render is
read. No Web-dependent search, alignment or region exclusion is allowed.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from humanoid_character_reference_wasm import compare, rect
from practical_model_reference import (ROOT, WIDTH, HEIGHT, MODELS, make_project,
                                       model_asset, stage, capture, command, changes)
from spatial_lighting_reference import Capture, bgra_capture
from spatial_lighting_reference_wasm import digest, file_inventory

SAMPLES = (500, 1200)


def foreground(capture):
    pixels = capture.pixels
    bg = pixels[:3]
    return bytearray(max(abs(pixels[i+c] - bg[c]) for c in range(3)) > 8
                     for i in range(0, len(pixels), 4))


def interior_regions(capture, *, gradient_limit=None):
    """Select one fully interior 16x16 (or 5x5) tile per occupied third.

    Include a two-pixel margin around the tile to avoid raster edge coverage.
    Grid coordinates are relative to the bounding box of the native model.
    For strict shading samples, also require that every pixel's native 3x3
    neighborhood differs by no more than the selected channel tolerance
    (capped by the foreground threshold). This excludes internal texture,
    outline and occlusion boundaries as well as silhouette boundaries.
    Keep every occupied grid cell: if there is no stable 16x16 or 5x5
    tile, retain the ordinary interior tile and its strict comparison.
    Selection never consults the Web capture.
    """
    w, h = capture.width, capture.height
    mask = foreground(capture)
    points = [i for i, bit in enumerate(mask) if bit]
    assert len(points) > 5000, "Blank reference"
    x0, x1 = min(i % w for i in points), max(i % w for i in points) + 1
    y0, y1 = min(i // w for i in points), max(i // w for i in points) + 1
    stride = w + 1

    def integral(values):
        summed = [0] * (stride * (h + 1))
        for y in range(h):
            run = 0
            for x in range(w):
                run += values[y*w+x]
                p = (y+1)*stride+x+1
                summed[p] = summed[p-stride] + run
        return summed

    summed = integral(mask)
    stable = None
    if gradient_limit is not None:
        pixels = capture.pixels
        smooth = bytearray(w*h)
        for i in points:
            y, x = divmod(i, w)
            if not (0 < x < w-1 and 0 < y < h-1):
                continue
            r, g, b = pixels[4*i:4*i+3]
            smooth[i] = all(mask[i+k] and abs(pixels[4*(i+k)]-r) <= gradient_limit
                            and abs(pixels[4*(i+k)+1]-g) <= gradient_limit
                            and abs(pixels[4*(i+k)+2]-b) <= gradient_limit
                            for k in (-w-1, -w, -w+1, -1, 1, w-1, w, w+1))
        stable = integral(smooth)

    def inside(bounds, table=summed, margin=2):
        a, b, c, d = bounds
        a, b, c, d = a-margin, b-margin, c+margin, d+margin
        if a < 0 or b < 0 or c > w or d > h:
            return False
        return (table[d*stride+c] - table[d*stride+a] - table[b*stride+c] +
                table[b*stride+a]) == (c-a)*(d-b)

    regions = {"background": rect(16, 16, 5)}
    for row, row_name in enumerate(("upper", "middle", "lower")):
        top, bottom = (y0+(y1-y0)*i//3 for i in (row, row+1))
        for col, col_name in enumerate(("left", "center", "right")):
            left, right = (x0+(x1-x0)*i//3 for i in (col, col+1))
            cx, cy = (left+right)/2, (top+bottom)/2
            for require_stable in ((True, False) if stable is not None else (False,)):
                for size in (16, 5):
                    candidates = ((x, y) for y in range(top, bottom, 2)
                                  for x in range(left, right, 2) if inside(rect(x, y, size))
                                  and (not require_stable or inside(rect(x, y, size), stable, 0)))
                    nearest = min(candidates, key=lambda p: (p[0]-cx)**2+(p[1]-cy)**2,
                                  default=None)
                    if nearest is not None:
                        regions[f"{row_name}-{col_name}"] = rect(*nearest, size)
                        break
                if nearest is not None:
                    break
    assert len(regions) >= 4, ("Insufficient interior reference coverage", regions)
    assert all(any(name.startswith(row) for name in regions)
               for row in ("upper", "middle", "lower")), regions
    return regions


def model_options(name):
    if name in ("constraint-twist", "seed-san"):
        return {"clips": [{"clip": "Idle_Talking_Loop", "clipAsset": "motion", "layer": 0,
                           "loopMode": "loop"}], "expressionWeights": {"happy": .5}}
    return {"clips": [{"clip": "walk" if name == "cesium-man" else "Run", "layer": 0,
                       "loopMode": "loop"}]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output-root"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--skip-unbuilt-web", action="store_true")
    parser.add_argument("--native-only", action="store_true")
    parser.add_argument("--model", choices=MODELS, action="append")
    args = parser.parse_args()
    if not args.native_only and args.skip_unbuilt_web and not (args.web / "index.wasm").is_file():
        print("Editor WebGL2 artifact not built; practical parity was not verified.")
        return 77
    cli = args.cli.resolve(strict=True)
    preparation = args.preparation.resolve(strict=True)
    web = args.web.resolve(strict=not args.native_only)
    args.output_root.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="practical-wasm-", dir=args.output_root.resolve()))
    print(f"Evidence: {output}", flush=True)
    selected = args.model or MODELS
    sources = json.loads(subprocess.check_output([sys.executable, str(ROOT / "scripts/fetch-test-models.py"),
                                                  "--offline"], text=True))
    report = {"checkoutRevision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT,
                                                            text=True).strip(),
              "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
              "cliSha256": digest(cli), "preparationSha256": digest(preparation),
              "webFiles": {} if args.native_only else file_inventory(
                  web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data")),
              "resolution": [WIDTH, HEIGHT], "models": {}, "passed": False}
    if not args.native_only:
        assert any(name.endswith(".wasm") for name in report["webFiles"])

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    for name in selected:
        directory = output / name
        directory.mkdir()
        entry = {"source": sources[name], "samples": {}, "nativePassed": False, "passed": False}
        report["models"][name] = entry
        print(name, flush=True)
        project = make_project(directory, name, sources[name])
        vrm = name in ("constraint-twist", "seed-san")
        if vrm:
            model_asset(project, "idle-talking", sources["idle-talking"], "motion")
            entry["animationSource"] = sources["idle-talking"]
        stage(project, name, model_options(name), angle=20 if vrm else 0)
        command(cli, project, directory, "validate", "validate")
        native = {}
        for time in SAMPLES:
            pixels, metadata = capture(cli, project, directory, f"native-{time}", time)
            native[time] = Capture(pixels)
            broad = interior_regions(native[time])
            # Same explicit per-channel tolerance as the shading comparator;
            # do not use a Web-derived gradient mask or move either image.
            limit = 8 if vrm else 2
            regions = interior_regions(native[time], gradient_limit=limit)
            assert regions.keys() == broad.keys(), "Lost practical coverage"
            entry["samples"][time] = {"native": metadata, "regions": regions,
                                      "broadRegions": broad, "nativeGradientLimit": limit}
            save()
        repeat, _ = capture(cli, project, directory, "native-repeat", SAMPLES[0])
        assert repeat == native[SAMPLES[0]].pixels, name
        assert changes(native[SAMPLES[0]].pixels, native[SAMPLES[1]].pixels) > 100, name
        entry["nativePassed"] = True
        save()
        if args.native_only:
            continue
        transport = directory / "transport"
        transport.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(project), "stage",
                        "humanoid", "en", str(transport), "essl-300"], check=True, timeout=180)
        with (directory / "electron.log").open("w") as log:
            subprocess.run([str(ROOT / "editor/node_modules/.bin/electron"), "--no-sandbox",
                            str(ROOT / "editor/scripts/certify-stage-transform-delta.cjs"),
                            str(web), str(transport), "--native-prepared-only",
                            "--animated-model-reference-parity"], check=True, timeout=240,
                           stdout=log, stderr=subprocess.STDOUT,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
        entry["webRenderer"] = json.loads((transport / "wasm-renderer.json").read_text())
        web_captures = {}
        for time in SAMPLES:
            raw = (transport / f"wasm-{time}.bgra").read_bytes()
            web_captures[time] = bgra_capture(raw)
            sample = entry["samples"][time]
            sample["webPixelsSha256"] = hashlib.sha256(raw).hexdigest()
            a, b = foreground(native[time]), foreground(web_captures[time])
            assert 5000 < sum(b) < WIDTH*HEIGHT*.8, "Web capture is blank or full-frame"
            sample["foregroundIoU"] = sum(x and y for x, y in zip(a, b)) / sum(x or y for x, y in zip(a, b))
            sample["comparison"] = {region: compare(native[time], web_captures[time],
                region if vrm else "non-vrm", bounds) for region, bounds in sample["regions"].items()}
            sample["broadComparison"] = {region: compare(native[time], web_captures[time],
                region if vrm else "non-vrm", bounds) for region, bounds in sample["broadRegions"].items()}
            save()
        assert changes(web_captures[SAMPLES[0]].pixels, web_captures[SAMPLES[1]].pixels) > 100, name
        # Preserve the broad, unfiltered tiles and their raw maxima. Require
        # their original mean budget and foreground overlap as independent
        # guards against hiding material or geometry errors with smooth tiles.
        entry["passed"] = all(sample["foregroundIoU"] >= .99
                              and all(region["meanRgbDelta"] <= region["meanLimit"]
                                      for region in sample["broadComparison"].values())
                              and all(region["passed"] for region in sample["comparison"].values())
                              for sample in entry["samples"].values())
        save()
    if args.native_only:
        print("Practical native sampling passed; Web parity not attempted.")
        return 0
    report["passed"] = all(entry["passed"] for entry in report["models"].values())
    save()
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
