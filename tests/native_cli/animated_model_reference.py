#!/usr/bin/env python3
"""Native admission and independent geometric readbacks of the animated Model fixture."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from focused_render import decode_png
from model_reference import color_bounds

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "tests/projects/animated-model-reference"
WIDTH, HEIGHT = 1280, 720
COLORS = {"left": (255, 0, 0), "right": (0, 255, 0)}


def call(cli, project, *args, expected=0):
    result = subprocess.run(
        [str(cli), "--no-daemon", "--json", "--project", str(project), *map(str, args)],
        env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=120)
    assert result.returncode == expected, (args, result.stdout, result.stderr)
    response = json.loads(result.stdout)
    assert response["success"] == (expected == 0), response
    return response


def inspect(cli, project):
    model = call(cli, project, "asset", "inspect", "animated")["model"]
    assert len(model["skins"]) == 1 and len(model["skins"][0]["joints"]) == 256
    assert len(model["meshes"]) == 2
    for mesh in model["meshes"]:
        assert mesh["morphTargets"] == [
            {"name": "stretch", "defaultWeight": 0, "sparseDeltaCount": 3}], mesh
    binding = next(b for b in model["bindings"] if b["bindingKey"] == "stretch")
    assert binding["resolvedMorphTargets"] == [{"mesh": 0, "target": 0},
                                               {"mesh": 1, "target": 0}], binding
    clips = {clip["name"]: clip for clip in model["clips"]}
    for name, interpolation in (("Step", "step"), ("Linear", "linear"),
                                ("Cubic", "cubic-spline")):
        assert clips[name]["morphChannels"] == [
            {"interpolation": interpolation, "keyCount": 3, "mesh": mesh, "target": 0}
            for mesh in range(2)], clips[name]
    return model


def render(cli, project, stage, time, output):
    metadata = call(cli, project, "render", "stage", stage, "--backend", "software",
                    "--locale", "en", "--width", WIDTH, "--height", HEIGHT,
                    "--time-ms", time, "--output", output)["render"]
    width, height, pixels = decode_png(output)
    assert (width, height) == (WIDTH, HEIGHT)
    return metadata, pixels


def weight_at(time, interpolation):
    t = time / 1000
    if interpolation == "Step":
        return 1 if 1 <= t < 2 else 0
    u = t if t <= 1 else 2 - t
    return u if interpolation == "Linear" else u * u * (3 - 2 * u)


def expected_bounds(time, interpolation="Linear", layers=1):
    # Authored camera: 80 px/m. Joint 255 translates x by t metres.
    # Sparse deltas raise only the top edge by w metres; bottom remains y=400.
    # Each of the six additive Slide layers contributes .125 * t.
    t = time / 1000
    w = weight_at(time, interpolation)
    travel = t * (1 + (layers - 1) * .125)
    height = 80 * (1 + w)
    return {name: (640 + 80 * (x + travel), 360 - 40 * w, 80, height)
            for name, x in (("left", -2), ("right", 2))}


def verify_pixels(pixels, time, interpolation="Linear", layers=1):
    expected = expected_bounds(time, interpolation, layers)
    observed = {}
    for name, color in COLORS.items():
        actual = color_bounds(pixels, WIDTH, HEIGHT, color, 0, HEIGHT)
        x, y, width, height = expected[name]
        assert abs(actual[0] - x) <= 1.5 and abs(actual[1] - y) <= 1.5, (
            name, time, actual, expected[name])
        assert abs(actual[2] - width) <= 3 and abs(actual[3] - height) <= 3, (
            name, time, actual, expected[name])
        assert .92 * width * height <= actual[4] <= 1.03 * width * height, (
            name, time, actual, expected[name])
        observed[name] = actual
    return observed


def assert_hidden(pixels, color):
    needle = bytes((*color, 255))
    offset = pixels.find(needle)
    while offset >= 0:
        assert offset % 4 != 0, "Hidden mesh was drawn"
        offset = pixels.find(needle, offset + 1)


def verify_character_and_model(cli, project, root):
    def capture(subject, identifier, name, *args):
        output = root / f"{name}.png"
        metadata = call(cli, project, "render", subject, identifier, "--backend", "software",
                        "--locale", "en", "--width", WIDTH, "--height", HEIGHT,
                        "--output", output, *args)["render"]
        assert metadata["subject"] == subject
        width, height, pixels = decode_png(output)
        assert (width, height) == (WIDTH, HEIGHT)
        return pixels

    model_samples = [capture("model", "animated", f"model-{i}", "--time-ms", time)
                     for i, time in enumerate((0, 500, 500))]
    assert model_samples[0] != model_samples[1], "Focused Model did not scrub"
    assert model_samples[1] == model_samples[2], "Focused Model scrub changed"
    character_samples = [
        capture("character", "animated-hero", f"hero-{i}", "--profile", "world",
                "--pose", "slide", "--time-ms", time)
        for i, time in enumerate((0, 500, 500))]
    assert character_samples[0] != character_samples[1], "Character Pose did not scrub"
    assert character_samples[1] == character_samples[2], "Character Pose scrub changed"
    hidden = capture("character", "animated-hero", "hero-hidden", "--appearance", "hide-right")
    color_bounds(hidden, WIDTH, HEIGHT, COLORS["left"], 0, HEIGHT)
    assert_hidden(hidden, COLORS["right"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", required=True, type=Path)
    parser.add_argument("--render", action="store_true")
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    subprocess.run([sys.executable, str(SOURCE / "generate-assets.py"), "--check"], check=True)
    with tempfile.TemporaryDirectory(prefix="noveltea-animated-reference-") as directory:
        root = Path(directory)
        project = root / "project"
        shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
        call(cli, project, "validate")
        model = inspect(cli, project)
        # An ordinal morph binding must fail closed if its pinned revision is stale.
        record = project / "records/assets/animated.yaml"
        original = record.read_text()
        record.write_text(original + "    - " + json.dumps({
            "bindingKey": "pinned", "kind": "morph", "target": {"mesh": 0, "ordinal": 0},
            "sourceRevision": model["sourceRevision"]}) + "\n")
        pinned = call(cli, project, "asset", "inspect", "animated")["model"]["bindings"][-1]
        assert pinned["resolvedMorphTargets"] == [{"mesh": 0, "target": 0}], pinned
        record.write_text(record.read_text().replace(model["sourceRevision"], "sha256:" + "0" * 64))
        rejected = call(cli, project, "asset", "inspect", "animated", expected=4)
        assert "model.binding_stale" in {d["code"] for d in rejected["diagnostics"]}, rejected
        record.write_text(original)
        if args.render:
            previous = None
            for time in (0, 500, 1200, 2000, 500):
                _, pixels = render(cli, project, "deformation", time, root / "deformation.png")
                verify_pixels(pixels, time)
                if time == 500:
                    if previous is not None:
                        assert previous == pixels, "Repeated scrub changed pixels"
                    previous = pixels
            for time in (500, 1200):
                _, pixels = render(cli, project, "layered-blend", time, root / "layers.png")
                verify_pixels(pixels, time, layers=7)
            stage = project / "records/stages/deformation.yaml"
            original = stage.read_text()
            for interpolation in ("Step", "Cubic"):
                stage.write_text(original.replace("clip: Linear", f"clip: {interpolation}"))
                for time in (250, 750, 1200):
                    _, pixels = render(cli, project, "deformation", time, root / "curve.png")
                    verify_pixels(pixels, time, interpolation)
            stage.write_text(original.replace("clip: Slide", "clip: MirrorScale"))
            _, pixels = render(cli, project, "deformation", 500, root / "mirrored.png")
            # Mirror about the shared joint and scale the morphed y coordinates by .5.
            # The color identities exchange sides; the upper edge remains taller.
            for name, x in (("left", 800), ("right", 480)):
                observed = color_bounds(pixels, WIDTH, HEIGHT, COLORS[name], 0, HEIGHT)
                expected = (x, 350, 80, 60)
                assert all(abs(a - b) <= 3 for a, b in zip(observed, expected)), (
                    name, observed, expected)
            stage.write_text(original.replace("        clips:", "        nodeVisibility: {Right: false}\n        clips:"))
            _, pixels = render(cli, project, "deformation", 500, root / "hidden.png")
            expected = expected_bounds(500)["left"]
            visible = color_bounds(pixels, WIDTH, HEIGHT, COLORS["left"], 0, HEIGHT)
            assert all(abs(a - b) <= 3 for a, b in zip(visible, expected)), visible
            assert_hidden(pixels, COLORS["right"])
            stage.write_text(original)
            verify_character_and_model(cli, project, root)
    print("Animated Model Reference admission and requested native readbacks passed.")


if __name__ == "__main__":
    main()
