#!/usr/bin/env python3
"""Native and Editor WebGL2 regional readback witnesses for the humanoid Project."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from animated_model_reference import ROOT, WIDTH, HEIGHT, render
from humanoid_character_reference import SOURCE, command
from procedural_vrm_fixtures import generate
from spatial_lighting_reference import Capture, bgra_capture
from spatial_lighting_reference_wasm import file_inventory

SAMPLES = (500, 1200)


def rect(x, y, size):
    return (x - size // 2, y - size // 2, x - size // 2 + size, y - size // 2 + size)


# The orthographic Stage spans five metres vertically (144 pixels/metre).
# Interior points are chosen from authored triangle and box positions, not
# from either renderer's output. Keep clear of moving triangle edges.
REGIONS = {
    "retargeted-face": rect(425, 303, 16),
    "semantic-face": rect(670, 303, 16),
    "bone-gaze-face": rect(863, 303, 16),
    "world-outline-skinned-hull": rect(585, 343, 16),
    "mirrored-screen-outline-skinned-hull": rect(954, 343, 16),
    "standalone-mtoon": rect(928, 648, 5),
    "non-vrm": rect(410, 518, 16),
    "background": rect(640, 500, 5),
}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def semantics(capture):
    colors = {name: capture.mean(bounds)[:3] for name, bounds in REGIONS.items()}
    for name in ("retargeted-face", "semantic-face", "bone-gaze-face",
                 "world-outline-skinned-hull", "mirrored-screen-outline-skinned-hull"):
        red, green, blue = colors[name]
        assert red > 40 and red > 2 * max(green, blue), (name, colors)
    red, green, blue = colors["non-vrm"]
    assert red > 150 and red > 2 * max(green, blue), colors
    assert max(colors["standalone-mtoon"]) + 20 < max(colors["background"]), colors
    return colors


def compare(native, web, name, bounds):
    errors = [abs(a - b) for left, right in zip(native.region(bounds), web.region(bounds))
              for a, b in zip(left[:3], right[:3])]
    mean = sum(errors) / len(errors)
    maximum = max(errors)
    limit = 2 if name == "non-vrm" else 12
    return {"rect": bounds, "meanRgbDelta": mean, "maxChannelDelta": maximum,
            "meanLimit": 4, "maxLimit": limit, "passed": mean <= 4 and maximum <= limit}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path,
                        default=ROOT / "build/linux-debug/tools/editor_tool/native-cli/noveltea")
    parser.add_argument("--preparation", type=Path,
                        default=ROOT / "build/linux-debug/tools/editor_tool/noveltea-focused-preparation-certify")
    parser.add_argument("--web", type=Path,
                        default=ROOT / "build/web-editor-preview/apps/editor_preview")
    parser.add_argument("--output-root", type=Path,
                        default=ROOT / "build/linux-debug/reports/humanoid-character-reference")
    parser.add_argument("--native-only", action="store_true")
    parser.add_argument("--skip-unbuilt-web", action="store_true")
    args = parser.parse_args()
    if not args.native_only and args.skip_unbuilt_web and not (args.web / "index.wasm").is_file():
        print("Editor WebGL2 artifact not built; humanoid parity was not verified.")
        return 77
    cli = args.cli.resolve(strict=True)
    output_root = args.output_root.resolve()
    output_root.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="readback-", dir=output_root))
    print(f"Evidence: {output}", flush=True)
    project = output / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
        ".noveltea", "*.vrm", "*.vrma", "*.glb"))
    generate(project / "assets/models", reference=True)
    report = {
        "checkoutRevision": subprocess.check_output(
            ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
        "scope": "humanoid-room-regional-readback",
        "resolution": [WIDTH, HEIGHT], "samples": {},
        "cliSha256": digest(cli), "nativePassed": False, "passed": False,
        "fixtureFiles": file_inventory(project, lambda p: ".noveltea" not in p.parts),
    }

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    command(cli, project, "validate")
    native = {}
    for time in SAMPLES:
        metadata, pixels = render(cli, project, "humanoid", time, output / f"native-{time}.png",
                                  subject="room")
        native[time] = Capture(pixels)
        report["samples"][time] = {
            "nativeRenderer": metadata, "nativePixelsSha256": hashlib.sha256(pixels).hexdigest(),
            "nativeSemantics": semantics(native[time]),
        }
        save()
    _, repeat = render(cli, project, "humanoid", SAMPLES[0], output / "native-repeat.png",
                       subject="room")
    assert repeat == native[SAMPLES[0]].pixels, "Native static scrub must repeat exactly"
    report["nativePassed"] = True
    save()
    if args.native_only:
        print("Native humanoid Room regional witness passed; Web parity not attempted.")
        return 0

    preparation, web = (p.resolve(strict=True) for p in (args.preparation, args.web))
    report["preparationSha256"] = digest(preparation)
    report["webFiles"] = file_inventory(web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data"))
    assert any(name.endswith(".wasm") for name in report["webFiles"])
    save()
    transport = output / "transport"
    transport.mkdir()
    # Standalone interactive Stage previews have no Room cast authority.
    # Both paths must resolve the same mounted semantic Character.
    subprocess.run([str(preparation), "--emit-interactive-witness", str(project),
                    "room", "humanoid", "en", str(transport), "essl-300"],
                   check=True, timeout=180)
    electron = ROOT / "editor/node_modules/.bin/electron"
    harness = ROOT / "editor/scripts/certify-stage-transform-delta.cjs"
    with (output / "electron.log").open("w") as log:
        subprocess.run([str(electron), "--no-sandbox", str(harness), str(web), str(transport),
                        "--native-prepared-only", "--animated-model-reference-parity"],
                       check=True, timeout=240, stdout=log, stderr=subprocess.STDOUT,
                       env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
    report["webRenderer"] = json.loads((transport / "wasm-renderer.json").read_text())
    for time in SAMPLES:
        raw = (transport / f"wasm-{time}.bgra").read_bytes()
        web_capture = bgra_capture(raw)
        sample = report["samples"][time]
        sample["webPixelsSha256"] = hashlib.sha256(raw).hexdigest()
        sample["webSemantics"] = semantics(web_capture)
        sample["comparison"] = {name: compare(native[time], web_capture, name, bounds)
                                for name, bounds in REGIONS.items()}
        save()
    report["passed"] = all(region["passed"] for sample in report["samples"].values()
                           for region in sample["comparison"].values())
    save()
    assert report["passed"], f"Humanoid readback parity failed: {output}"
    print("Humanoid Room native/Web regional readback parity passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
