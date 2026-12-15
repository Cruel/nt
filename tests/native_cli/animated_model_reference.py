#!/usr/bin/env python3
"""Native admission and independent geometric readbacks of the animated Model fixture."""
import argparse
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from focused_render import decode_png
from model_reference import color_bounds
from spatial_lighting_reference import Capture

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
    assert binding["resolvedMorphTargets"] == [{"node": 257, "target": 0},
                                               {"node": 258, "target": 0}], binding
    clips = {clip["name"]: clip for clip in model["clips"]}
    for name, interpolation in (("Step", "step"), ("Linear", "linear"),
                                ("Cubic", "cubic-spline")):
        assert clips[name]["morphChannels"] == [
            {"interpolation": interpolation, "keyCount": 3, "node": node, "target": 0}
            for node in (257, 258)], clips[name]
    return model


def render(cli, project, stage, time, output, subject="stage"):
    metadata = call(cli, project, "render", subject, stage, "--backend", "software",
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


def box(x, y, half_width=8, half_height=5):
    x, y = round(x), round(y)
    return x - half_width, y - half_height, x + half_width, y + half_height


def lit_regions(time):
    """Camera-projected interior probes for each Material and the debug basis."""
    travel = time / 1000
    weight = weight_at(time, "Linear")
    regions = {}
    for name, y in (("unlit", 3), ("pbr", 1), ("toon", -1), ("custom", -3), ("zero-guard", -3)):
        mirrored = name in ("toon", "custom")
        scale = .45 if name == "zero-guard" else .7
        scale_y = .5 * scale if mirrored else scale
        offset = -4.5 if name == "zero-guard" else 0
        for side, x in (("left", -2), ("right", 2)):
            world_x = -x if mirrored else x + (0 if name == "zero-guard" else travel)
            cx = 640 + 80 * (offset + scale * world_x)
            bottom = 360 - 80 * (y - .5 * scale_y)
            height = 80 * scale_y * (1 + weight)
            for label, f in (("low", .25), ("high", .75)):
                regions[f"{name}-{side}-{label}"] = box(cx, bottom - f * height, 9, 3)
    return regions


def normalized(vector):
    length = math.sqrt(sum(x * x for x in vector))
    return tuple(x / length for x in vector)


def srgb(value):
    value = min(1, max(0, value))
    return 255 * (12.92 * value if value <= .0031308 else
                  1.055 * value ** (1 / 2.4) - .055)


def custom_basis_color(weight, fraction, zero_z=False):
    # At the lower edge the authored basis is (N=+Z, T=+X). At the
    # upper edge sparse NORMAL/TANGENT deltas are added before skinning.
    # The mirrored joint scales (-1,.5,1); inverse-transpose normals
    # therefore retain +Z and double the Y component. Tangents are
    # transformed directly and projected off that normal.
    if zero_z:
        # The two weighted transforms cancel Z. Both the normal cofactor
        # (+Y) and transformed tangent (+Z) are zero, so the fallback
        # preserves +Y and constructs a perpendicular +X tangent.
        return (255, 255, srgb(.5), 255)
    n0 = (0, 0, 1)
    n1 = normalized((0, .5 * weight, 1))
    t0 = (-1, 0, 0)
    raw = (-1, .0625 * weight, 0)
    dot = sum(a * b for a, b in zip(raw, n1))
    t1 = normalized(tuple(a - dot * b for a, b in zip(raw, n1)))
    n = normalized(tuple(a * (1 - fraction) + b * fraction for a, b in zip(n0, n1)))
    t = normalized(tuple(a * (1 - fraction) + b * fraction for a, b in zip(t0, t1)))
    return (srgb(.5 + .5 * n[1]), srgb(.5 + .5 * t[0]),
            srgb(.5 + 8 * sum(a * b for a, b in zip(n, t))), 255)


def verify_lit(pixels, time):
    capture = Capture(pixels)
    means = {name: capture.mean(bounds) for name, bounds in lit_regions(time).items()}
    for name, value in means.items():
        r, g, b, a = value
        assert a > 250, (name, value)
        if name.startswith("unlit"):
            color = COLORS["left" if "-left-" in name else "right"]
            assert max(abs(x - y) for x, y in zip(value, (*color, 255))) <= 3, (name, value)
        elif name.startswith("pbr"):
            assert min(r, g, b) > 100 and max(r, g, b) - min(r, g, b) < 5, (name, value)
        elif name.startswith("toon"):
            assert b > g > r + 20 and r > 50, (name, value)
        else:
            expected = custom_basis_color(weight_at(time, "Linear"),
                                          .25 if name.endswith("low") else .75,
                                          name.startswith("zero-guard"))
            assert max(abs(x - y) for x, y in zip(value, expected)) <= 5, (
                time, name, value, expected)
    return means


def shadow_regions(time):
    # Receiver is z=0; caster is z=2. The directional light travels
    # toward -X at 35 degrees from -Z, shifting the shadow left.
    travel = time / 1000
    shift = 80 * 2 * math.tan(math.radians(35))
    opaque = 640 + 80 * (-2 + travel) - shift
    mask = 640 + 80 * (2 + travel) - shift
    # y=310 is above the undeformed top edge (320), within the morphed
    # silhouette at both certification samples. Probe mask halves separately.
    return {"opaque": box(opaque, 310), "masked-out": box(mask - 20, 310),
            "masked-in": box(mask + 20, 310), "unoccluded": box(150, 310)}


def verify_shadows(pixels, time, enabled=True):
    means = {name: Capture(pixels).mean(bounds) for name, bounds in shadow_regions(time).items()}
    clear = means["unoccluded"]
    assert min(clear[:3]) > 110 and clear[3] > 250, clear
    for name, value in means.items():
        assert value[3] > 250, (name, value)
        if enabled and name in ("opaque", "masked-in"):
            assert all(a - b > 40 for a, b in zip(clear[:3], value[:3])), (name, value, clear)
        else:
            assert max(abs(a - b) for a, b in zip(clear, value)) <= 3, (name, value, clear)
    return means


def verify_lit_and_shadow_stages(cli, project, root):
    for time in (500, 1200):
        _, pixels = render(cli, project, "skinning-lit", time, root / f"lit-{time}.png")
        verify_lit(pixels, time)
        _, pixels = render(cli, project, "morph-shadows", time, root / f"shadow-{time}.png")
        verify_shadows(pixels, time)
    shadow = project / "records/stages/morph-shadows.yaml"
    original = shadow.read_text()
    try:
        # A real receiver contrast must disappear both without casting
        # and without the morph that extends the silhouette above y=320.
        for name, changed in (
            ("no-cast", original.replace("        castShadows: true", "        castShadows: false")),
            ("no-morph", original.replace("          - {clip: Linear, layer: 1, clock: gameplay, loopMode: once}\n", "")),
        ):
            assert changed != original
            shadow.write_text(changed)
            _, pixels = render(cli, project, "morph-shadows", 500, root / f"{name}.png")
            verify_shadows(pixels, 500, enabled=False)
    finally:
        shadow.write_text(original)


def character_bounds(time):
    t = time / 1000
    w = weight_at(time, "Linear")
    return {
        "upper-left": (480 + 80 * t, 200, 80, 80),
        "upper-right": (800 + 80 * t, 200, 80, 80),
        # Layer 1 Pose translation + layer 2 additive Idle translation
        # at weight .25. Layer 3 Expression writes only the morph.
        "lower-left": (480 + 100 * t, 520 - 40 * w, 80, 80 * (1 + w)),
    }


def verify_character_room(pixels, time):
    observed = {}
    for name, expected in character_bounds(time).items():
        band = (0, 360) if name.startswith("upper") else (360, HEIGHT)
        color = COLORS["left" if name.endswith("left") else "right"]
        actual = color_bounds(pixels, WIDTH, HEIGHT, color, *band)
        assert all(abs(a - b) <= 3 for a, b in zip(actual, expected)), (
            name, time, actual, expected)
        assert .92 * expected[2] * expected[3] <= actual[4] <= 1.03 * expected[2] * expected[3], (
            name, actual, expected)
        observed[name] = actual
    assert_hidden(pixels[4 * WIDTH * 360:], COLORS["right"])
    return observed


def six_axis_bounds(time):
    bounds = {f"upper-{name}": (x, y - 160, width, height)
              for name, (x, y, width, height) in expected_bounds(time).items()}
    # The independent Composition input applies .75 to both meshes.
    for name, x in (("left", 480), ("right", 800)):
        bounds[f"lower-{name}"] = (x, 490, 80, 140)
    return bounds


def verify_six_axis(pixels, time):
    observed = {}
    for name, expected in six_axis_bounds(time).items():
        band = (0, 360) if name.startswith("upper") else (360, HEIGHT)
        actual = color_bounds(pixels, WIDTH, HEIGHT, COLORS[name.split("-")[1]], *band)
        assert all(abs(a - b) <= 3 for a, b in zip(actual, expected)), (
            name, time, actual, expected)
        assert .92 * expected[2] * expected[3] <= actual[4] <= 1.03 * expected[2] * expected[3]
        observed[name] = actual
    return observed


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
    # At 800 ms a live 600 ms interval blink would be closing/opening.
    # Static focused rendering must keep the automatic channel neutral.
    blink_samples = [
        capture("character", "animated-hero", f"blink-{i}", "--profile", "blink-interval",
                "--pose", "rest", "--time-ms", time)
        for i, time in enumerate((0, 800, 1400, 800))]
    assert all(sample == blink_samples[0] for sample in blink_samples)
    hidden = capture("character", "animated-hero", "hero-hidden", "--appearance", "hide-right")
    color_bounds(hidden, WIDTH, HEIGHT, COLORS["left"], 0, HEIGHT)
    assert_hidden(hidden, COLORS["right"])
    previous = None
    for time in (500, 1200, 500):
        _, pixels = render(cli, project, "character-3d", time,
                           root / f"character-room-{time}.png", subject="room")
        verify_character_room(pixels, time)
        if time == 500:
            if previous is not None:
                assert pixels == previous, "Character Room scrub changed"
            previous = pixels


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
        assert pinned["resolvedMorphTargets"] == [{"node": 257, "target": 0}], pinned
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
                _, pixels = render(cli, project, "six-axis", time, root / f"axis-{time}.png")
                verify_six_axis(pixels, time)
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
            verify_lit_and_shadow_stages(cli, project, root)
    print("Animated Model Reference admission and requested native readbacks passed.")


if __name__ == "__main__":
    main()
