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
    ROOT, SOURCE, WIDTH, HEIGHT, call, character_bounds, expected_bounds, lit_regions, render,
    shadow_regions, six_axis_bounds, verify_character_room, verify_lit, verify_pixels,
    verify_shadows, verify_six_axis,
)
from model_reference_wasm import digest, TOLERANCE, MATCH_FRACTION
from spatial_lighting_reference import Capture, bgra_capture, compare
from spatial_lighting_reference_wasm import file_inventory

# The existing Electron driver scrubs 500, 1200 and repeats 500 ms.
SAMPLES = (500, 1200)
STAGES = ("deformation", "layered-blend", "skinning-lit", "morph-shadows", "character-3d", "six-axis")


def regions(stage, time):
    """Use authored geometry, not the observed pixels, to select solid interiors."""
    if stage == "skinning-lit":
        return lit_regions(time)
    if stage == "morph-shadows":
        return shadow_regions(time)
    layers = 7 if stage == "layered-blend" else 1
    result = {}
    bounds = (character_bounds(time) if stage == "character-3d" else
              six_axis_bounds(time) if stage == "six-axis" else expected_bounds(time, layers=layers))
    for name, (x, y, width, height) in bounds.items():
        result[name] = (math.ceil(x - width / 2 + 4), math.ceil(y - height / 2 + 4),
                        math.floor(x + width / 2 - 4), math.floor(y + height / 2 - 4))
    return result


def semantics(stage, time, pixels):
    if stage == "skinning-lit":
        return verify_lit(pixels, time)
    if stage == "morph-shadows":
        return verify_shadows(pixels, time)
    if stage == "character-3d":
        return verify_character_room(pixels, time)
    if stage == "six-axis":
        return verify_six_axis(pixels, time)
    return verify_pixels(pixels, time, layers=7 if stage == "layered-blend" else 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output-root"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--skip-unbuilt-web", action="store_true")
    parser.add_argument("--stage", choices=STAGES, action="append",
                        help="Limit to selected stages for development; not a full witness")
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
        "scope": "animated-model-stage-readbacks",
        "selectedStages": args.stage or list(STAGES),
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
    for stage in report["selectedStages"]:
        subject = "room" if stage == "character-3d" else "stage"
        directory = output / stage
        directory.mkdir()
        entry = report["regions"][stage] = {"samples": {}, "passed": False}
        native = {}
        for time in SAMPLES:
            metadata, pixels = render(cli, project, stage, time, directory / f"native-{time}.png",
                                      subject=subject)
            native[time] = pixels
            entry["samples"][time] = {
                "nativeRenderer": metadata, "nativePixelsSha256": hashlib.sha256(pixels).hexdigest(),
                "nativeSemantics": semantics(stage, time, pixels),
            }
        save()
        transport = directory / "transport"
        transport.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(project),
                        subject, stage, "en", str(transport), "essl-300"],
                       check=True, timeout=180)
        if subject == "room":
            document = json.loads((transport / "focused-document.json").read_text())["data"]
            catalog = document["modelCharacterCatalog"]
            assert [character["id"] for character in catalog["characters"]] == ["animated-hero"]
            assert [asset["id"] for asset in catalog["assets"]] == ["animated"]
            assert catalog["assets"][0]["modelSpawn"]["scenes"]
            assert all(not catalog["characters"][0][field] for field in
                       ("traits", "properties", "propertyAssignments", "inventories"))
            assert all(cast["visual"]["kind"] == "model-3d" and not cast["visual"]["layers"]
                       for cast in document["world"]["cast"])
            assert len(document["world"]["cast"]) == 2
            assert "staticProject" not in document
        with (directory / "electron.log").open("w") as log:
            subprocess.run([str(electron), "--no-sandbox", str(harness), str(web),
                            str(transport), "--native-prepared-only", "--animated-model-reference-parity"],
                           check=True, timeout=240, stdout=log, stderr=subprocess.STDOUT,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
        entry["webRenderer"] = json.loads((transport / "wasm-renderer.json").read_text())
        for time in SAMPLES:
            raw = (transport / f"wasm-{time}.bgra").read_bytes()
            sample = entry["samples"][time]
            sample["webPixelsSha256"] = hashlib.sha256(raw).hexdigest()
            web_capture = bgra_capture(raw)
            sample["comparison"] = {
                name: compare(Capture(native[time]), web_capture, bounds)
                for name, bounds in regions(stage, time).items()
            }
            save()
            sample["webSemantics"] = semantics(stage, time, web_capture.pixels)
            save()
        entry["passed"] = all(region["passed"] for sample in entry["samples"].values()
                              for region in sample["comparison"].values())
        save()
    report["passed"] = all(entry["passed"] for entry in report["regions"].values())
    save()
    if not report["passed"]:
        raise SystemExit("Animated Model readback parity failed")
    print("Selected Animated Model Stage native/Web parity passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
