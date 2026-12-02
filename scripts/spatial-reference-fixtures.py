#!/usr/bin/env python3
"""Package, play, and inspect the authored Phase 1 spatial reference scenes."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import zipfile
import zlib


ROOT = Path(__file__).resolve().parents[1]
COLORS = {
    "red": (224, 32, 32),
    "green": (32, 224, 32),
    "blue": (32, 32, 224),
    "white": (240, 240, 240),
}


def write_png(path, rgb):
    # Deterministic, opaque 8x8 RGB fixtures; no external image tools.
    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload
                + struct.pack(">I", zlib.crc32(kind + payload)))

    path.parent.mkdir(parents=True, exist_ok=True)
    raw = (b"\0" + bytes(rgb) * 8) * 8
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw))
        + chunk(b"IEND", b"")
    )


def package(output, cli, variant):
    directory = output / variant
    directory.mkdir(parents=True, exist_ok=False)
    source = directory / "source"
    family = variant.split("-")[0]
    shutil.copytree(ROOT / "tests/projects" / f"spatial-reference-{family}", source)
    if variant != family:
        manifest_path = source / "project.yaml"
        manifest = manifest_path.read_text()
        entrypoint = "entrypoint:\n  kind: room\n  id: hall\n"
        if manifest.count(entrypoint) != 1:
            raise RuntimeError("Unexpected authored default entrypoint")
        alternate = ("entrypoint:\n  kind: room\n  id: hall-pan\n"
                     if variant == "a-pan" else
                     "entrypoint:\n  kind: scene\n  id: staged\n")
        manifest_path.write_text(manifest.replace(entrypoint, alternate))
    for name, rgb in COLORS.items():
        write_png(source / "assets/images" / f"{name}.png", rgb)
    package_path = directory / "fixture.ntpkg"
    subprocess.run([cli, "--project", source, "validate"], check=True)
    subprocess.run([cli, "--project", source, "package", "export",
                    "--output", package_path], check=True)
    config = {
        "format": "noveltea.player-config", "formatVersion": 1,
        "displayName": f"Spatial Reference {variant.upper()}",
        "applicationId": f"org.noveltea.spatial-reference-{variant}",
        "saveNamespace": f"org.noveltea.spatial-reference-{variant}",
        "versionName": "1.0.0", "capabilities": [],
        "package": {"path": package_path.name,
                    "sha256": hashlib.sha256(package_path.read_bytes()).hexdigest()},
        "display": {"referenceResolution": {"width": 1920, "height": 1080},
                    "worldRasterPolicy": "capped", "barColor": "#000000"},
        "accessibility": {"uiScale": {"enabled": True, "minimum": 1, "maximum": 2},
                          "textScale": {"enabled": True, "minimum": 1, "maximum": 2}},
    }
    (directory / "player.json").write_text(json.dumps(config, indent=2) + "\n")


def readback(output, variant):
    directory = output / variant
    config = json.loads((directory / "player.json").read_text())
    package_path = directory / "fixture.ntpkg"
    if hashlib.sha256(package_path.read_bytes()).hexdigest() != config["package"]["sha256"]:
        raise RuntimeError(f"{variant}: package/config hash mismatch")
    with zipfile.ZipFile(package_path) as archive:
        manifest = json.loads(archive.read("manifest.json"))
        game = json.loads(archive.read("game"))
        family = variant.split("-")[0]
        expected = [] if family == "a" else ["spatial-3d"]
        if manifest.get("required_features", []) != expected:
            raise RuntimeError(f"{variant}: unexpected feature requirements: {manifest}")
        if not game["saveContract"].startswith("sc2:"):
            raise RuntimeError(f"{variant}: unexpected Save Contract")
        room = "hall-pan" if variant == "a-pan" else "hall"
        mounts = game["roomStageMounts"][room]
        expected_stages = (["layered-pan"] if variant == "a-pan" else ["layered"]
                           if family == "a" else ["world", "foreground"])
        if [mount["stage"]["id"] for mount in mounts] != expected_stages:
            raise RuntimeError(f"{variant}: unexpected Stage mounts: {mounts}")
        for name in COLORS:
            if f"assets/images/{name}.png" not in archive.namelist():
                raise RuntimeError(f"{variant}: missing asset {name}")
    print(f"{variant}: archive hash, features, Save Contract, Stage mounts and assets: pass")


def capture(output, player, variant):
    directory = output / variant
    screenshot = directory / "frame.ppm"
    screenshot.unlink(missing_ok=True)
    subprocess.run(
        [player, "--player-config", directory / "player.json", "--smoke-run-runtime"],
        env={**os.environ, "XDG_DATA_HOME": str(directory / "data"),
             "NOVELTEA_PLAYER_SMOKE_FRAMES": "120",
             "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(screenshot)},
        check=True, timeout=90,
    )
    if not screenshot.is_file():
        raise RuntimeError(f"{variant}: no player readback")


def read_ppm(path):
    with path.open("rb") as file:
        if file.readline() != b"P6\n":
            raise RuntimeError(f"{path}: expected binary RGB PPM")
        width, height = map(int, file.readline().split())
        if file.readline().strip() != b"255":
            raise RuntimeError(f"{path}: expected 8-bit channels")
        pixels = file.read()
    if (width, height) != (1280, 720) or len(pixels) != width * height * 3:
        raise RuntimeError(f"{path}: unexpected frame size or payload")
    return width, pixels


def verify(output, variant):
    width, pixels = read_ppm(output / variant / "frame.ppm")
    if variant == "a":
        samples = [
            ("far layer", 210, 190, COLORS["blue"]),
            ("near layer", 210, 430, COLORS["red"]),
            ("first composition instance", 565, 175, COLORS["green"]),
            ("second composition instance", 880, 175, COLORS["green"]),
            ("flattened shader output", 530, 390, (60, 120, 240)),
            ("flattened inset", 620, 425, (56, 16, 32)),
        ]
    elif variant == "a-pan":
        # Authored alternate camera: pan 120 reference units, zoom 1.1.
        # The far layer translates by half the camera pan, the near layer
        # by the full pan. Both retain the same authored zoom factor.
        samples = [
            ("far layer, panned and zoomed", 117, 162, COLORS["blue"]),
            ("near layer, panned and zoomed", 73, 426, COLORS["red"]),
            ("first composition instance", 472, 156, COLORS["green"]),
            ("second composition instance", 824, 156, COLORS["green"]),
            ("far layer vacated right edge", 287, 190, (32, 36, 44)),
            ("near layer vacated right edge", 287, 430, (32, 36, 44)),
        ]
    else:
        samples = [
            ("foreground canvas", 100, 100, COLORS["white"]),
            ("opaque box occludes rear billboard", 490, 360, COLORS["red"]),
            ("front billboard occludes plane", 840, 360, COLORS["green"]),
            ("angled LayoutSurface Material output", 870, 165, (60, 120, 240)),
        ]
        if variant == "b-staged":
            samples.append(("screen dialogue background", 1000, 675, (17, 20, 24)))
        else:
            samples.append(("exploration without dialogue", 1000, 675, (32, 36, 44)))
    for label, x, y, expected in samples:
        # Interior 5x5 pixel regions avoid edge coverage and allow small
        # cross-driver color differences without accepting the wrong layer.
        for row in range(y - 2, y + 3):
            for column in range(x - 2, x + 3):
                offset = (row * width + column) * 3
                actual = tuple(pixels[offset:offset + 3])
                if any(abs(a - e) > 12 for a, e in zip(actual, expected)):
                    raise RuntimeError(
                        f"{variant}: {label} at ({column}, {row}): "
                        f"expected {expected} ±12, got {actual}"
                    )
        print(f"{variant}: {label}: pass")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=["package", "readback", "capture", "verify"])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--fixture", choices=["a", "a-pan", "b", "b-staged", "both"],
                        default="both")
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--player", type=Path)
    args = parser.parse_args()
    if args.phase == "package" and args.cli is None:
        parser.error("--cli is required for package")
    if args.phase == "capture" and args.player is None:
        parser.error("--player is required for capture")
    variants = ("a", "a-pan", "b", "b-staged") if args.fixture == "both" else (args.fixture,)
    for variant in variants:
        if args.phase == "package":
            package(args.output.resolve(), args.cli.resolve(strict=True), variant)
        elif args.phase == "readback":
            readback(args.output.resolve(), variant)
        elif args.phase == "capture":
            capture(args.output.resolve(), args.player.resolve(strict=True), variant)
        else:
            verify(args.output.resolve(), variant)


if __name__ == "__main__":
    main()
