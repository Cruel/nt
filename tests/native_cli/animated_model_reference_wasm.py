#!/usr/bin/env python3
"""Compare real native and Editor WebGL2 readbacks for animated Model samples."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from animated_model_reference import (
    ROOT, SOURCE, WIDTH, HEIGHT, call, expected_bounds, render, verify_pixels,
)
from model_reference_wasm import compare, digest, TOLERANCE, MATCH_FRACTION
from spatial_lighting_reference_wasm import file_inventory

# The existing Electron driver scrubs 500, 1200 and repeats 500 ms.
SAMPLES = (500, 1200)
STAGES = {"deformation": 1, "layered-blend": 7}


def regions(time, layers):
    """Use authored geometry, not the observed pixels, to select solid interiors."""
    result = []
    for name, (x, y, width, height) in expected_bounds(time, layers=layers).items():
        result.append(((math.ceil(x - width / 2 + 4), math.ceil(y - height / 2 + 4),
                        math.floor(x + width / 2 - 4), math.floor(y + height / 2 - 4)),
                       {"left": "red", "right": "green"}[name]))
    return result


def to_rgba(raw):
    assert len(raw) == WIDTH * HEIGHT * 4, len(raw)
    result = bytearray(raw)
    result[0::4], result[2::4] = raw[2::4], raw[0::4]
    return bytes(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output-root"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--skip-unbuilt-web", action="store_true")
    args = parser.parse_args()
    if args.skip_unbuilt_web and not (args.web / "index.wasm").is_file():
        print("Editor WebGL2 artifact not built; parity was not verified.")
        return 77
    cli, preparation, web = (p.resolve(strict=True) for p in
                             (args.cli, args.preparation, args.web))
    output_root = args.output_root.resolve()
    output_root.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="run-", dir=output_root))
    print(f"Evidence: {output}", flush=True)
    project = output / "project"
    subprocess.run([sys.executable, str(SOURCE / "generate-assets.py"), "--check"], check=True)
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
    report = {
        "checkoutRevision": subprocess.check_output(
            ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
        "scope": "unlit-deformation-and-layered-blend",
        "resolution": [WIDTH, HEIGHT], "locale": "en",
        "cliSha256": digest(cli), "preparationSha256": digest(preparation),
        "webFiles": file_inventory(web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data")),
        "fixtureFiles": file_inventory(SOURCE, lambda p: ".noveltea" not in p.parts
                                        and "__pycache__" not in p.parts),
        "tolerance": {"maxChannelError": TOLERANCE, "minimumMatchingFraction": MATCH_FRACTION},
        "regions": {}, "passed": False,
    }

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    assert any(name.endswith(".wasm") for name in report["webFiles"]), "No Web binary"
    call(cli, project, "validate")
    electron = ROOT / "editor/node_modules/.bin/electron"
    harness = ROOT / "editor/scripts/certify-stage-transform-delta.cjs"
    for stage, layers in STAGES.items():
        directory = output / stage
        directory.mkdir()
        entry = report["regions"][stage] = {"samples": {}, "passed": False}
        native = {}
        for time in SAMPLES:
            metadata, pixels = render(cli, project, stage, time, directory / f"native-{time}.png")
            native[time] = pixels
            entry["samples"][time] = {
                "nativeRenderer": metadata, "nativePixelsSha256": hashlib.sha256(pixels).hexdigest(),
                "nativeBounds": verify_pixels(pixels, time, layers=layers),
            }
        save()
        transport = directory / "transport"
        transport.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(project),
                        "stage", stage, "en", str(transport), "essl-300"],
                       check=True, timeout=180)
        with (directory / "electron.log").open("w") as log:
            subprocess.run([str(electron), "--no-sandbox", str(harness), str(web),
                            str(transport), "--native-prepared-only", "--model-reference-parity"],
                           check=True, timeout=240, stdout=log, stderr=subprocess.STDOUT,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
        entry["webRenderer"] = json.loads((transport / "wasm-renderer.json").read_text())
        for time in SAMPLES:
            raw = (transport / f"wasm-{time}.bgra").read_bytes()
            sample = entry["samples"][time]
            sample["webPixelsSha256"] = hashlib.sha256(raw).hexdigest()
            sample["comparison"] = compare(native[time], raw, regions(time, layers))
            save()
            sample["webBounds"] = verify_pixels(to_rgba(raw), time, layers=layers)
            save()
        entry["passed"] = all(sample["comparison"]["passed"]
                              for sample in entry["samples"].values())
        save()
    report["passed"] = all(entry["passed"] for entry in report["regions"].values())
    save()
    if not report["passed"]:
        raise SystemExit("Animated Model readback parity failed")
    print("Animated Model unlit deformation and eight-layer native/Web parity passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
