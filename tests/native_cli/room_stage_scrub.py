#!/usr/bin/env python3
"""Fixture E absolute Stage scrub and CLI static Room/Stage/Composition parity."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess

from focused_render import decode_png


def run(*args, env=None):
    subprocess.run([str(arg) for arg in args], check=True, env=env, timeout=180)


def centroid(pixels, width, height, rgb):
    points = [(i % width, i // width) for i in range(width * height)
              if tuple(pixels[i * 4:i * 4 + 3]) == rgb]
    if len(points) < 100:
        raise RuntimeError(f"Missing authored landmark {rgb}: {len(points)} pixels")
    return tuple(sum(p[axis] for p in points) / len(points) for axis in (0, 1))


def check_position(pixels, rgb, expected):
    actual = centroid(pixels, 1280, 720, rgb)
    if max(abs(a - b) for a, b in zip(actual, expected)) > 2:
        raise RuntimeError(f"Unexpected landmark {rgb}: {actual}, expected {expected}")
    return actual


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "harness", "project", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    cli, preparation, harness, project, output = (
        getattr(args, name).resolve() for name in
        ("cli", "preparation", "harness", "project", "output"))
    output.mkdir(parents=True, exist_ok=False)
    times = (0, 1000, 500, 1000)
    report = {}
    for focus_id, kind, record, rgb in (
            ("room:vn:default", "room", "vn", (239, 195, 60)),
            ("camera-scrub", "stage", "camera-scrub", (202, 83, 104))):
        case = output / record
        transport, mount, samples = (case / name for name in ("transport", "mount", "samples"))
        for folder in (transport, mount, samples):
            folder.mkdir(parents=True)
        run(preparation, "--emit-interactive-witness", project, "stage", focus_id,
            "en", transport, "glsl-330")
        document = json.loads((transport / "focused-document.json").read_text())
        expected_stage = "default" if kind == "room" else record
        if ([stage["id"] for stage in document["data"]["stages"]] != [expected_stage]
                or document["data"].get("inlineStageRoom") != (record if kind == "room" else None)):
            raise RuntimeError(f"{record}: focused document admitted an unrelated Stage or owner")
        for i, resource in enumerate(document["resources"]):
            destination = mount / resource["logicalPath"].removeprefix("project:/")
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(transport / "__focused-prepared" / ("a" * 32) / str(i), destination)
        shutil.copy2(transport / "focused-document.json", mount / "focused-document.json")
        run(harness, "[fixture-e][gpu]", "--reporter", "compact",
            env={**os.environ, "NOVELTEA_FIXTURE_E_FOCUSED": str(mount),
                 "NOVELTEA_FIXTURE_E_SAMPLES": str(samples)})
        rows = []
        for i, ms in enumerate(times):
            path = case / f"cli-{i}.png"
            run(cli, "--no-daemon", "--project", project, "render", kind, record,
                "--backend", "software", "--width", "1280", "--height", "720",
                "--time-ms", ms, "--output", path)
            width, height, pixels = decode_png(path)
            if (width, height) != (1280, 720):
                raise RuntimeError("Unexpected render extent")
            focused = (samples / f"{i}.rgba").read_bytes()
            if len(focused) != len(pixels):
                raise RuntimeError("Unexpected focused sample extent")
            if kind == "room":
                # Authored marker moves from x=800 to x=1100 over 1000 ms.
                expected = ((800 + 300 * ms / 1000 + 60) * 2 / 3 - .5,
                            (800 + 60) * 2 / 3 - .5)
            else:
                # Authored Camera moves from +1 to -1 at z=6, fov=50.
                expected = (639.5 - (1 - 2 * ms / 1000) * 360 /
                            (6 * math.tan(math.radians(25))), 359.5)
            cli_center = check_position(pixels, rgb, expected)
            focus_center = check_position(focused, rgb, expected)
            if kind == "stage" and focused != pixels:
                raise RuntimeError("Standalone focused/CLI sample differs")
            rows.append({"timeMs": ms, "cliCenter": cli_center, "focusedCenter": focus_center,
                         "cliPixelsSha256": hashlib.sha256(pixels).hexdigest(),
                         "focusedPixelsSha256": hashlib.sha256(focused).hexdigest()})
        if rows[1] != rows[3]:
            raise RuntimeError(f"{record}: absolute sample depends on scrub history")
        report[record] = rows
    ornament = output / "ornament.png"
    run(cli, "--no-daemon", "--project", project, "render", "composition", "ornament",
        "--backend", "software", "--width", 1280, "--height", 720, "--time-ms", 500,
        "--output", ornament)
    width, height, pixels = decode_png(ornament)
    check_position(pixels, (131, 215, 192), (639.5, 359.5))
    report["ornament"] = {"pixelsSha256": hashlib.sha256(pixels).hexdigest()}
    (output / "samples.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Fixture E focused absolute samples and static CLI Room/Stage/Composition: pass")


if __name__ == "__main__":
    main()
