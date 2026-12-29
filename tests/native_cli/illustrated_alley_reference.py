#!/usr/bin/env python3
"""Artwork replacement, the authored playthrough and Composition independence in the Illustrated Alley Reference Project."""
import argparse
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

from focused_render import decode_png
from spatial_compositing_deformation_reference import Capture, call_cli

PROJECTS = Path(__file__).resolve().parents[1] / "projects"
NAME = "illustrated-alley-reference"
SIGN_A, SIGN_B = (36, 26, 280, 142), (996, 26, 1240, 142)
PUDDLE_A, PUDDLE_B = (240, 585, 550, 700), (740, 585, 1050, 700)


def generator(project, *args):
    return subprocess.run([sys.executable, str(project / "generate-assets.py"), *args], text=True, capture_output=True)


def replace_artwork(cli, project):
    """Approved art of the same name and size is accepted without touching a record."""
    png = runpy.run_path(str(PROJECTS / "model-reference/generate-assets.py"))["png"]
    listing = project / "artwork.json"
    artwork = json.loads(listing.read_text("utf-8"))
    for layer in artwork["layers"]:
        layer.update(source="https://example.invalid/art", license="CC-BY-4.0")
    listing.write_text(json.dumps(artwork), "utf-8")
    lantern = project / "assets/images/lantern.png"
    painted = png([[(40, 160, 90, 255 if 60 < y < 320 else 0)] * 256 for y in range(384)], True)
    lantern.write_bytes(painted)
    result = generator(project, "--check")
    assert result.returncode == 0, result.stderr
    assert generator(project).returncode == 0 and lantern.read_bytes() == painted, "approved art was rewritten"
    call_cli(cli, project, "validate")
    lantern.write_bytes(png([[(40, 160, 90, 255)] * 128] * 384, True))
    result = generator(project, "--check")
    assert result.returncode != 0 and "lantern.png is not 256x384" in result.stderr, result.stderr


def render(cli, project, output, time_ms):
    call_cli(cli, project, "render", "room", "composition-board", "--output", output, "--time-ms", time_ms)
    return Capture(decode_png(output)[2])


def independent_mounts(cli, project, output):
    start = render(cli, project, output / "start.png", 0)
    dimmed = render(cli, project, output / "dimmed.png", 60)

    def same(first, second, box):
        return list(first.region(box)) == list(second.region(box))

    assert same(start, dimmed, SIGN_A), "the flicker of one sign reached the other"
    assert not same(start, dimmed, SIGN_B), "the animated input does nothing"
    stage = project / "records/stages/composition-board.yaml"
    text = stage.read_text("utf-8")
    assert "{rain: 0.1, glow: 0.2}" in text
    stage.write_text(text.replace("{rain: 0.1, glow: 0.2}", "{rain: 0.8, glow: 0.2}"), "utf-8")
    wetter = render(cli, project, output / "wetter.png", 0)
    assert same(start, wetter, PUDDLE_A), "the input of one puddle reached the other"
    assert not same(start, wetter, PUDDLE_B), "the rain input does nothing"


def emitter_only_compositions(cli, project, output):
    """A particle pool has no extent, so the preview must not frame its one-unit artwork."""
    for name in ("rain", "steam"):
        picture = output / f"{name}.png"
        call_cli(cli, project, "render", "composition", name, "--output", picture)
        _, _, rgba = decode_png(picture)
        background = rgba[:4]
        drawn = sum(rgba[i:i + 4] != background for i in range(0, len(rgba), 4))
        assert drawn > 1000, f"the {name} Composition draws only {drawn} pixels"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", required=True, type=Path)
    parser.add_argument("--render", action="store_true", help="Also draw the board.")
    args = parser.parse_args()
    result = generator(PROJECTS / NAME, "--check")
    assert result.returncode == 0, result.stderr
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        project = root / NAME
        shutil.copytree(PROJECTS / NAME, project, ignore=shutil.ignore_patterns(".noveltea"))
        (root / "model-reference").mkdir()
        shutil.copy(PROJECTS / "model-reference/generate-assets.py", root / "model-reference")
        if args.render:
            emitter_only_compositions(args.cli.resolve(), project, root)
            independent_mounts(args.cli.resolve(), project, root)
        # Rooms, the menu, muffled ambience and the Lua gust, without pictures.
        call_cli(args.cli.resolve(), project, "test", "run", "playthrough", "--verify-spatial")
        replace_artwork(args.cli.resolve(), project)
    print("Illustrated Alley Reference passed.")


if __name__ == "__main__":
    main()
