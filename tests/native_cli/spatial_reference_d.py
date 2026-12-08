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
        shutil.copyfile(Path(__file__).resolve().parents[1] /
                        "projects/spatial-reference-b/assets/images/green.png",
                        root / "assets/images/green.png")
        red_asset = (root / "records/assets/red.yaml").read_text()
        (root / "records/assets/green.yaml").write_text(red_asset.replace("red", "green"))
        (root / "shaders/texture-style.fs.sc").write_text('''$input v_texcoord0, v_color0, v_texcoord1, v_texcoord2
#include <bgfx_shader.sh>
#include "active_text_style.sc"
SAMPLER2D(s_textAtlas, 0);
SAMPLER2D(s_pattern, 1);
void main()
{
    float coverage = texture2D(s_textAtlas, v_texcoord0).r;
    vec3 tint = texture2D(s_pattern, vec2(0.5, 0.5)).rgb;
    gl_FragColor = noveltea_active_text_style(coverage, v_texcoord2.w, fwidth(coverage), vec4(tint, v_color0.a));
}
''')
        (root / "records/materials/texture-style.yaml").write_text('''id: texture-style
label: Texture style
data:
  base: {kind: preset, preset: active-text}
  displayName: Texture style
  shader:
    fragment: {kind: project, path: shaders/texture-style.fs.sc}
  parameters: {}
  textures:
    s_pattern: {source: {$ref: {collection: assets, id: red}}, address: clamp, filter: nearest}
''')
        typography = root / "typography.yaml"
        typography.write_text(typography.read_text() + '''
  textured-red:
    extends: heading
    material:
      material: {$ref: {collection: materials, id: texture-style}}
      parameters: {}
      textures: {}
  textured-green:
    extends: textured-red
    material:
      material: {$ref: {collection: materials, id: texture-style}}
      parameters: {}
      textures:
        s_pattern: {source: {$ref: {collection: assets, id: green}}}
''')
        textured = render("style-textures", "text-style", "textured-red", ms=5000,
                          extra=("--sample", "Red [style=textured-green]Green[/style]"))
        require(count(textured, (0, 0, 1280, 720), red) > 100 and
                count(textured, (0, 0, 1280, 720), lambda r, g, b: g > 120 and g > 1.5 * max(r, b)) > 100,
                "Text Style sampler override did not bind its image")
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
