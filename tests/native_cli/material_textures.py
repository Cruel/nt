"""Material texture slots: stored bytes, sRGB decoding, alpha interpretation and overrides."""

import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import zlib

from focused_render import decode_png


# Valid as premultiplied color, and as packed numbers that any conversion would change.
PACKED = (60, 30, 12, 64)
OVERRIDE = (12, 48, 24, 64)

# Each slot reads the same bytes. The sprite's four quarters show one slot each.
SHADER = """$input v_texcoord0, v_color0
#include <bgfx_shader.sh>
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_data, 4);
SAMPLER2D(s_color, 5);
SAMPLER2D(s_premultiplied, 6);
uniform vec4 u_premultiplied;

void main()
{
    vec4 data = texture2D(s_data, v_texcoord0);
    vec4 color = texture2D(s_color, v_texcoord0);
    vec4 premultiplied = texture2D(s_premultiplied, v_texcoord0);
    vec3 shown = data.rgb;
    if (v_texcoord0.x >= 0.75)
        shown = vec3(data.a, noveltea_straight_texel(data, u_premultiplied, 4.0).r, color.a);
    else if (v_texcoord0.x >= 0.5)
        shown = noveltea_straight_texel(premultiplied, u_premultiplied, 6.0).rgb;
    else if (v_texcoord0.x >= 0.25)
        shown = color.rgb;
    gl_FragColor = vec4(shown, texture2D(s_texColor, v_texcoord0).a);
}
"""


def png(color, size=8):
    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload)))

    rows = (b"\0" + bytes(color) * size) * size
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def decode_srgb(value):
    encoded = value / 255
    linear = encoded / 12.92 if encoded <= 0.04045 else ((encoded + 0.055) / 1.055) ** 2.4
    return linear * 255


def expected(data, color, premultiplied):
    red, green, blue, alpha = data
    return [
        (red, green, blue),
        tuple(decode_srgb(channel) for channel in color[:3]),
        tuple(min(255, channel * 255 / premultiplied[3]) for channel in premultiplied[:3]),
        (alpha, red, color[3]),
    ]


def main():
    cli, source = (Path(value).resolve() for value in sys.argv[1:3])
    with TemporaryDirectory(prefix="nt-material-textures-") as temporary:
        root = Path(temporary)
        project = root / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", project,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def write(path, value):
            path = project / path
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(value if isinstance(value, str) else json.dumps(value), encoding="utf-8")

        for name, color in (("packed", PACKED), ("packed-override", OVERRIDE)):
            (project / f"assets/images/{name}.png").write_bytes(png(color))
            write(f"records/assets/{name}.yaml", {"id": name, "label": name, "data": {
                "kind": "image", "sampling": "linear", "mimeType": "image/png", "extension": ".png",
                "source": {"type": "project-file", "path": f"assets/images/{name}.png"},
                "imageMetadata": {"width": 8, "height": 8, "hasAlpha": True, "orientation": 1}}})
        write("shaders/packed.fs.sc", SHADER)
        write("records/materials/packed.yaml", {"id": "packed", "label": "Packed", "data": {
            "base": {"kind": "preset", "preset": "engine-2d"},
            "shader": {"fragment": {"kind": "project", "path": "shaders/packed.fs.sc"}},
            "parameters": {"u_premultiplied": {
                "type": "vec4", "binding": "engine.premultiplied_textures"}},
            "textures": {
                "s_data": {"source": "packed", "address": "repeat"},
                "s_color": {"source": "packed", "colorSpace": "srgb"},
                "s_premultiplied": {"source": "packed", "alphaInterpretation": "premultiplied"}}}})
        overrides = {name: {"source": "packed-override"} for name in ("s_color", "s_premultiplied")}
        write("records/stages/packed-stage.yaml", {"id": "packed-stage", "label": "Packed", "data": {
            "space": "canvas-2d", "nodes": [
                {"id": "camera", "camera": {"projection": "canvas-2d", "referenceSize": [1920, 1080]}},
                {"id": "default", "bounds": {"x": 0, "y": 0, "width": 1920, "height": 540},
                 "visual": {"kind": "image", "image": "red"},
                 "materialApplication": {"material": "packed"}},
                {"id": "overridden", "bounds": {"x": 0, "y": 540, "width": 1920, "height": 540},
                 "visual": {"kind": "image", "image": "red"},
                 "materialApplication": {"material": "packed", "textures": overrides}}]}})
        write("records/rooms/packed-room.yaml", {"id": "packed-room", "label": "Packed", "data": {
            "displayName": "Packed", "stages": [{"slotId": "canvas", "stage": "packed-stage"}]}})

        output = root / "render.png"
        result = subprocess.run(
            [str(cli), "--no-daemon", "--json", "--project", str(project), "render", "room",
             "packed-room", "--backend", "software", "--output", str(output),
             "--width", "320", "--height", "180", "--time-ms", "0"],
            capture_output=True, text=True, timeout=120,
            env={**os.environ, "NOVELTEA_NO_DAEMON": "1"})
        assert result.returncode == 0, (result.stdout, result.stderr)
        width, height, pixels = decode_png(output)
        assert (width, height) == (320, 180)

        for y, want in ((45, expected(PACKED, PACKED, PACKED)),
                        (135, expected(PACKED, OVERRIDE, OVERRIDE))):
            for column, color in enumerate(want):
                offset = (y * width + 40 + column * 80) * 4
                actual = tuple(pixels[offset:offset + 3])
                assert all(abs(a - b) <= 1 for a, b in zip(actual, color)), \
                    f"Row {y}, column {column}: expected {color}, got {actual}"
    print("Material texture slots: stored bytes, sRGB, premultiplied alpha and overrides matched")


if __name__ == "__main__":
    main()
