#!/usr/bin/env python3
"""Compare authored Fixture D native CLI pixels with the Web editor preview.

Run under xvfb-run on Linux. Keep both captures and exact binary hashes in
the output directory, including on failure. Optional packaged-player parity
uses the actual native and Web players with the same d-textures package.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

from focused_render import decode_png, require
from spatial_reference_d import white, red, blue


WIDTH, HEIGHT = 1280, 720
FULL = (0, 0, WIDTH, HEIGHT)
HEADING = (50, 20, 1100, 90)
GREEN = lambda r, g, b: g > 120 and g > 1.5 * max(r, b)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def compare(native, wasm, box, predicate, empty_expected=False, wasm_bgra=True):
    x0, y0, x1, y1 = box
    require(len(native) == len(wasm) == WIDTH * HEIGHT * 4, "Unexpected capture size")

    def mask(pixels, bgra):
        result = set()
        for y in range(y0, y1):
            for x in range(x0, x1):
                i = (y * WIDTH + x) * 4
                r, g, b = pixels[i:i + 3]
                if predicate(b if bgra else r, g, r if bgra else b):
                    result.add((x, y))
        return result

    a, b = mask(native, False), mask(wasm, wasm_bgra)

    def unmatched(left, right):
        return sum(not any((x + dx, y + dy) in right
                           for dx in range(-2, 3) for dy in range(-2, 3))
                   for x, y in left) / len(left) if left else 0.0

    ratio = len(b) / len(a) if a else None
    missing, extra = unmatched(a, b), unmatched(b, a)
    passed = (not a and not b) if empty_expected else (
        min(len(a), len(b)) > 100 and 0.85 <= ratio <= 1.15
        and max(missing, extra) <= 0.05)
    return {"nativePixels": len(a), "wasmPixels": len(b), "coverageRatio": ratio,
            "unmatchedNative": missing, "unmatchedWasm": extra, "passed": passed}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "worker", "preparation", "web", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--player-fixture-dir", type=Path,
                        help="Fresh native d-textures package/capture directory")
    parser.add_argument("--web-player-build", type=Path,
                        help="Web Debug build root containing apps/player")
    args = parser.parse_args()
    if bool(args.player_fixture_dir) != bool(args.web_player_build):
        parser.error("--player-fixture-dir and --web-player-build are required together")
    source = Path(__file__).resolve().parents[2]
    cli, worker, preparation, web = (getattr(args, name).resolve(strict=True)
                                    for name in ("cli", "worker", "preparation", "web"))
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    project = output / "project"
    shutil.copytree(source / "tests/projects/spatial-reference-d", project,
                    ignore=shutil.ignore_patterns(".noveltea"))
    report = {
        "checkoutRevision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=source, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=source)),
        "cliSha256": digest(cli), "workerSha256": digest(worker),
        "preparationSha256": digest(preparation),
        "webFiles": {str(p.relative_to(web)): digest(p) for p in sorted(web.rglob("*"))
                     if p.is_file() and p.suffix in (".wasm", ".js", ".html", ".data")},
        "tolerance": {"pixelDisplacement": 2, "unmatchedFraction": 0.05,
                      "coverageRatio": [0.85, 1.15]},
        "stages": {},
    }
    require(any(name.endswith(".wasm") for name in report["webFiles"]), "Missing Web binary")

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    if args.player_fixture_dir:
        fixture = args.player_fixture_dir.resolve(strict=True)
        build = args.web_player_build.resolve(strict=True)
        identity = json.loads((fixture / "capture.json").read_text())
        package = fixture / "fixture.ntpkg"
        frame = fixture / "frame.ppm"
        require(identity["packageSha256"] == digest(package), "Native capture package changed")
        require(identity["frameSha256"] == digest(frame), "Native player capture changed")
        require(identity["checkoutRevision"] == report["checkoutRevision"],
                "Native player capture checkout differs from focused comparison")
        with frame.open("rb") as stream:
            require(stream.readline() == b"P6\n" and
                    tuple(map(int, stream.readline().split())) == (WIDTH, HEIGHT) and
                    stream.readline().strip() == b"255", "Invalid native player capture header")
            rgb = stream.read()
        require(len(rgb) == WIDTH * HEIGHT * 3, "Invalid native player capture payload")
        native = bytearray(b"\xff") * (WIDTH * HEIGHT * 4)
        for channel in range(3):
            native[channel::4] = rgb[channel::3]
        target = output / "packaged-player"
        with (output / "web-player.log").open("w") as log:
            subprocess.run(["node", str(source / "scripts/web-player-package-smoke.mjs"),
                            "--build-dir", str(build), "--package", str(package),
                            "--fixture-d-textures", str(target)],
                           cwd=source, check=True, timeout=600, stdout=log, stderr=subprocess.STDOUT,
                           env={**os.environ, "NOVELTEA_WEB_SMOKE_ANGLE_BACKEND": "swiftshader"})
        renderer = json.loads((target / "renderer.json").read_text())
        require(renderer["packageSha256"] == identity["packageSha256"],
                "Web player used a different package")
        wasm = (target / "player.rgba").read_bytes()
        box = (150, 180, 1100, 360)
        metrics = {name: compare(native, wasm, box, predicate, wasm_bgra=False)
                   for name, predicate in (("red", red), ("green", GREEN))}
        report["packagedPlayer"] = {"nativeCapture": identity, "webRenderer": renderer,
                                    "nativePixelSha256": hashlib.sha256(native).hexdigest(),
                                    "wasmPixelSha256": hashlib.sha256(wasm).hexdigest(),
                                    "metrics": metrics}
        save()
        require(all(m["passed"] for m in metrics.values()), f"Packaged-player parity: {metrics}")
    for stage in ("gallery", "texture-witness", "world", "subpixel-witness", "subpixel-cropped"):
        transport = output / stage
        transport.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(project),
                        "stage", stage, "en", str(transport), "essl-300"],
                       check=True, timeout=120)
        with (transport / "electron.log").open("w") as log:
            subprocess.run([str(source / "editor/node_modules/.bin/electron"), "--no-sandbox",
                            str(source / "editor/scripts/certify-stage-transform-delta.cjs"),
                            str(web), str(transport), "--native-prepared-only", "--fixture-d-parity"],
                           check=True, timeout=180, stdout=log, stderr=subprocess.STDOUT,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
        entry = {"renderer": json.loads((transport / "wasm-renderer.json").read_text()),
                 "samples": {}}
        report["stages"][stage] = entry
        for time in ([0, 500, 1000] if stage == "gallery" else [1000]):
            png = transport / f"native-{time}.png"
            response = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(project),
                                       "render", "stage", stage, "--backend", "software",
                                       "--locale", "en", "--width", str(WIDTH), "--height", str(HEIGHT),
                                       "--time-ms", str(time), "--output", str(png)],
                                      check=True, capture_output=True, text=True, timeout=120)
            width, height, native = decode_png(png)
            require((width, height) == (WIDTH, HEIGHT), "Wrong native capture dimensions")
            wasm = (transport / f"wasm-{time}.bgra").read_bytes()
            if stage == "gallery":
                regions = [("heading", HEADING, white)]
                if time == 1000:
                    regions += [("scripts", (50, 105, 565, 240), white),
                                ("effect-fill", (625, 105, 1190, 240), white),
                                ("effect-outline", (625, 105, 1190, 240), red),
                                ("effect-shadow", (625, 105, 1190, 240), blue),
                                ("caption", (625, 245, 1230, 325), white),
                                ("presets", (50, 360, 1230, 620), white)]
            elif stage == "texture-witness":
                regions = [("red", FULL, red), ("green", FULL, GREEN)]
            elif stage == "world":
                regions = [("text", FULL, white), ("occluder", FULL, red)]
            else:
                regions = [("text", FULL, white)]
            metrics = {name: compare(native, wasm, box, predicate,
                                     empty_expected=(stage == "gallery" and time == 0))
                       for name, box, predicate in regions}
            entry["samples"][str(time)] = {
                "nativeRenderer": json.loads(response.stdout)["render"],
                "nativePixelSha256": hashlib.sha256(native).hexdigest(),
                "wasmPixelSha256": hashlib.sha256(wasm).hexdigest(),
                "metrics": metrics,
            }
            save()
            require(all(m["passed"] for m in metrics.values()), f"{stage} at {time}: {metrics}")
    report["passed"] = True
    save()


if __name__ == "__main__":
    main()
