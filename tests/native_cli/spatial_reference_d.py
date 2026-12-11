#!/usr/bin/env python3
"""Rendered-pixel witnesses for the permanent Phase 3 reference project."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

from focused_render import decode_png, require


def count(frame, box, predicate):
    width, height, pixels = frame
    x0, y0, x1, y1 = box
    require(0 <= x0 < x1 <= width and 0 <= y0 < y1 <= height, "Invalid sample box")
    return sum(predicate(*pixels[i:i + 3])
               for y in range(y0, y1)
               for i in range(4 * (y * width + x0), 4 * (y * width + x1), 4))


def white(r, g, b):
    return min(r, g, b) > 180


def red(r, g, b):
    return r > 120 and r > 1.5 * max(g, b)


def blue(r, g, b):
    return b > 120 and b > 1.5 * max(r, g)


def verify_subpixel_witness(frame):
    width, height, pixels = frame
    require((width, height) == (1280, 720), "Wrong phase witness dimensions")
    def crop(x, y):
        return b"".join(pixels[4 * (r * width + x):4 * (r * width + x + 120)]
                        for r in range(y, y + 60))
    rows = [[crop(x - 8, y - 5) for x in (128, 384, 640, 896)] for y in (120, 240)]
    counts = [[sum(p[i] > 180 for i in range(0, len(p), 4)) for p in row] for row in rows]
    for row, coverage in zip(rows, counts):
        require(min(coverage) > 100, f"Missing phase glyphs: {coverage}")
        require(len(set(row)) == 4, "Quarter-pixel phases collapsed in actual text rendering")
    # The opaque glyph interiors and fractional edge coverage should match
    # under the same viewport projection, allowing only quantization noise
    # from the extra premultiplied-alpha surface composition.
    errors = [max(abs(a[i] - b[i]) for i in range(0, len(a), 4))
              for a, b in zip(*rows)]
    require(max(errors) <= 3, f"Matched direct/flatten phase coverage differs: {errors}")
    return {"whitePixels": counts, "maxChannelError": errors,
            "phaseHashes": [[hashlib.sha256(p).hexdigest() for p in row] for row in rows]}


def verify_cropped_text_target(frame):
    width, height, pixels = frame
    require((width, height) == (1280, 720), "Wrong cropped target dimensions")
    def coverage(x):
        return [pixels[4 * (y * width + column)] for y in range(195, 255)
                for column in range(x, x + 120)]
    automatic, explicit = coverage(192), coverage(448)
    # The actual producer is dense enough to require SDF. Compare against
    # the explicit canonical SDF Material, not a second automatic-tier draw.
    # Allow edge AA/compositing noise, normalized to foreground coverage so
    # the surrounding empty space cannot hide a wrong raster tier.
    counts = [sum(v > 180 for v in sample) for sample in (automatic, explicit)]
    require(min(counts) > 100, f"Missing cropped text: {counts}")
    error = sum(abs(a - b) for a, b in zip(automatic, explicit)) / sum(
        max(a, b) for a, b in zip(automatic, explicit))
    require(error <= 0.02, f"Cropped target did not select canonical SDF: {error}")
    return {"whitePixels": counts, "normalizedCoverageError": error}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--backend", default="software")
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    root = output / "project"
    shutil.copytree(Path(__file__).resolve().parents[1] / "projects/spatial-reference-d", root,
                    ignore=shutil.ignore_patterns(".noveltea"))
    report = {"cliSha256": hashlib.sha256(cli.read_bytes()).hexdigest(), "captures": {}, "metrics": {}}

    def render(name, subject, ident, ms=1000, extra=(), expected=0):
        path = output / (name + ".png")
        result = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(root),
                                 "render", subject, ident, "--backend", args.backend,
                                 "--width", "1280", "--height", "720", "--time-ms", str(ms),
                                 "--output", str(path), *extra], capture_output=True, text=True,
                                timeout=90)
        require(result.returncode == expected, f"{name}: {result.stdout} {result.stderr}")
        response = json.loads(result.stdout)
        if expected:
            require(not path.exists(), "Rejected render created an image")
            return None
        frame = decode_png(path)
        require(frame[:2] == (1280, 720), f"{name}: wrong dimensions")
        report["captures"][name] = {**response["render"],
                                   "pixelSha256": hashlib.sha256(frame[2]).hexdigest()}
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
        return frame

    metrics = report["metrics"]
    try:
        early, middle, full = [render(f"gallery-{t}", "stage", "gallery", t)
                               for t in (0, 500, 1000)]
        repeat = render("gallery-repeat", "stage", "gallery")
        require(full == repeat, "Repeated same-backend Stage sample differs")
        heading = (50, 20, 1100, 90)
        metrics["headingWhitePixels"] = reveal = [count(f, heading, white) for f in (early, middle, full)]
        require(reveal[0] == 0 and 100 < reveal[1] < reveal[2], "Reveal track did not expose text")
        for name, region in (("scripts", (50, 105, 565, 240)), ("parallax", (30, 220, 575, 320)),
                             ("caption", (625, 245, 1230, 325)), ("presets", (50, 360, 1230, 620))):
            metrics[name + "WhitePixels"] = count(full, region, white)
            require(metrics[name + "WhitePixels"] > 500, f"Missing {name} glyphs")
        effects = (625, 105, 1190, 240)
        metrics["effectPixels"] = [count(full, effects, p) for p in (white, red, blue)]
        require(min(metrics["effectPixels"]) > 100, "Flattened SDF fill/outline/shadow missing")
        room = render("room", "room", "hall")
        metrics["roomHeadingWhitePixels"] = count(room, heading, white)
        require(metrics["roomHeadingWhitePixels"] > 500, "Room Stage text missing")
        world = render("world", "stage", "world")
        metrics["worldWhitePixels"] = count(world, (0, 0, 1280, 720), white)
        metrics["worldRedPixels"] = count(world, (0, 0, 1280, 720), red)
        require(min(metrics["worldWhitePixels"], metrics["worldRedPixels"]) > 500,
                "World text or occluding geometry missing")
        default = render("caption", "composition", "caption")
        inputs = output / "inputs.json"

        def bound(name, value, expected=0):
            inputs.write_text(json.dumps(value))
            return render(name, "composition", "caption", extra=("--inputs", str(inputs)), expected=expected)

        alternate = bound("caption-alternate", {"appearance": {"kind": "text-style", "id": "alternate"}})
        require(default != alternate, "Closed style binding did not affect pixels")
        hidden = bound("caption-hidden", {"amount": 0})
        require(count(hidden, (0, 0, 1280, 720), white) == 0, "Zero reveal binding drew text")
        bound("caption-invalid", {"appearance": {"kind": "text-style", "id": "effects"}}, expected=4)
        literal = bound("caption-literal", {"content": "[fx=missing]Literal[/fx]"})
        require(count(literal, (0, 0, 1280, 720), white) > 100, "Plain string input interpreted as markup")
        style = render("style", "text-style", "effects", extra=("--sample", "Outline Shadow Glow"))
        require(count(style, (0, 0, 1280, 720), white) > 100, "Text Style sample missing")
        sample = render("style-material", "text-style", "heading",
                        extra=("--sample", "[fx=lab-text u_amount=1]Sample[/fx]"))
        require(count(sample, (0, 0, 1280, 720), red) > 100,
                "Text Style sample omitted its explicit Material")
        plain_ligature = render("ligature-plain", "text-style", "heading", ms=5000,
                                extra=("--sample", "ffi"))
        colored_ligature = render("ligature-colored", "text-style", "heading", ms=5000,
                                  extra=("--sample", "f[color=#ff0000]fi[/color]"))
        require(plain_ligature != colored_ligature and
                count(colored_ligature, (0, 0, 1280, 720), red) > 10,
                "Formatting inside a potential ligature disappeared")
        # Two Text Styles share one Material but select different author samplers.
        # Exercise both in the same draw so retained bindings cannot alias by Material ID.
        textured = render("style-textures", "text-style", "textured-red", ms=5000,
                          extra=("--sample", "Red [style=textured-green]Green[/style]"))
        require(count(textured, (0, 0, 1280, 720), red) > 100 and
                count(textured, (0, 0, 1280, 720), lambda r, g, b: g > 120 and g > 1.5 * max(r, b)) > 100,
                "Text Style sampler override did not bind its image")
        texture_stage = render("stage-textures", "stage", "texture-witness")
        metrics["textureStagePixels"] = [count(texture_stage, (0, 0, 1280, 720), p) for p in
                                          (red, lambda r, g, b: g > 120 and g > 1.5 * max(r, b))]
        require(min(metrics["textureStagePixels"]) > 100, "Stage sampler override did not bind its image")
        metrics["subpixel"] = verify_subpixel_witness(render("subpixel", "stage", "subpixel-witness"))
        metrics["croppedTextTarget"] = verify_cropped_text_target(
            render("subpixel-cropped", "stage", "subpixel-cropped"))
        render("layout", "layout", "nvl")
        # Regression: escapes and plain Stage Text must not introduce false Material edges.
        stage = root / "records/stages/gallery.yaml"
        before = stage.read_text()
        stage.write_text(before.replace("Typography / office é Å", "Escaped [[fx=missing]]"))
        render("escaped", "stage", "gallery")
        stage.write_text(before.replace('markup: active-text, source: {kind: inline, text: "Typography / office é Å"}',
                                        'markup: plain, source: {kind: inline, text: "[fx=missing]Literal[/fx]"}'))
        render("plain", "stage", "gallery")
        # Use a Material not present in the World Stage or its default Style.
        # The source graph must follow the named Message, not retain every
        # Material in the project to make focused rendering succeed.
        messages = root / "i18n/messages.yaml"
        messages.write_text('''messages:
  25700000-0000-4000-8000-000000000001:
    kind: named
    key: fixture.world
    source: "[fx=lab-text u_amount=1]Localized[/fx]"
structuredMessageIds: {}
''')
        world_stage = root / "records/stages/world.yaml"
        world_stage.write_text(world_stage.read_text().replace(
            'markup: plain, source: {kind: inline, text: "Planar"}',
            'markup: active-text, source: {kind: localized, key: fixture.world}'))
        localized = render("localized-world", "stage", "world")
        require(localized != world, "Named Message did not affect Stage Text pixels")
        # A still-referenced but schema-invalid definition must not crash the
        # native Project validator while collecting instance diagnostics.
        notice = root / "records/interactables/notice.yaml"
        notice.write_text("id: notice\nlabel: Notice\ndata:\n  displayName: Notice\n")
        invalid = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(root),
                                  "validate"], capture_output=True, text=True, timeout=90)
        require(invalid.returncode == 4, f"Malformed Interactable: {invalid.returncode} {invalid.stderr}")
        require(bool(json.loads(invalid.stdout).get("diagnostics")), "Missing validation diagnostics")
        report["passed"] = True
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(metrics, indent=2))


if __name__ == "__main__":
    main()
