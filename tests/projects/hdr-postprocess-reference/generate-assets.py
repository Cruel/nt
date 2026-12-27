#!/usr/bin/env python3
"""Generate the deterministic images, unlit Model and asset records of the HDR reference Project."""
import argparse
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parent
helpers = runpy.run_path(str(ROOT.parent / "model-reference/generate-assets.py"))
Model, png = helpers["Model"], helpers["png"]

PLATE, PINK, CYAN, AMBER = (24, 26, 36), (255, 48, 144), (32, 208, 255), (255, 160, 32)


def sign_part(x, y):
    """Part of the 160x80 sign at a pixel: pink tube, cyan lamp, dead amber tube, or plate."""
    if 12 <= x < 88 and (14 <= y < 22 or 58 <= y < 66):
        return "r"
    if 110 <= x < 146 and 14 <= y < 34:
        return "g"
    if 110 <= x < 146 and 46 <= y < 66:
        return "b"
    return ""


def sign(x, y):
    color = {"r": PINK, "g": CYAN, "b": AMBER, "": PLATE}[sign_part(x, y)]
    return (*color, 0 if x in (0, 159) or y in (0, 79) else 255)


def sign_mask(x, y):
    part = sign_part(x, y)
    return tuple(255 * (part == channel) for channel in "rgb") + (255 * (x < 80),)


def sway_weight(x, y):
    value = round(255 * y / 63)
    return value, value, value, 255


def split_panel(x, y):
    return (192, 32, 16, 255) if x < 32 else (16, 32, 192, 255)


def portrait(x, y):
    if (x - 64) ** 2 + (y - 54) ** 2 < 34 ** 2:
        if (x - 52) ** 2 + (y - 50) ** 2 < 16 or (x - 76) ** 2 + (y - 50) ** 2 < 16:
            return 32, 24, 40, 255
        return 232, 184, 152, 255
    if y >= 92 and abs(x - 64) < 20 + (y - 92) // 2:
        return 72, 96, 168, 255
    return 0, 0, 0, 0


IMAGES = [
    ("neon-sign", "Neon sign artwork", 160, 80, sign),
    ("neon-mask", "Packed Emission Mask", 160, 80, sign_mask),
    ("sway-weight", "Sway weight ramp", 64, 64, sway_weight),
    ("split-panel", "Red and blue halves", 64, 64, split_panel),
    ("neon-pink", "Solid neon pink", 4, 4, lambda x, y: (255, 96, 160, 255)),
    ("portrait", "Street musician portrait", 128, 192, portrait),
]


def lantern_panels():
    model = Model()
    model.document["asset"]["generator"] = "NovelTea HDR Reference"
    model.document["extensionsUsed"] = ["KHR_materials_unlit"]
    # Linear factors: both display values are known without lighting.
    panels = [("Bright", -1.1, [.8, .8, .8, 1]), ("Dim", 1.1, [.2, .2, .2, 1])]
    nodes = [model.node(name, model.quad(model.material(name, color)), translation=[x, 0, 0])
             for name, x, color in panels]
    model.document["scenes"] = [{"name": "Panels", "nodes": nodes}]
    return model.glb()


def outputs():
    files = {"assets/models/lantern-panels.glb": lantern_panels()}
    files["records/assets/lantern-panels.yaml"] = b"""id: lantern-panels
label: Unlit lantern panels
data:
  kind: model
  source: {type: project-file, path: assets/models/lantern-panels.glb}
  mimeType: model/gltf-binary
  extension: .glb
  imageMetadata: null
"""
    for name, label, width, height, pixel in IMAGES:
        rows = [[pixel(x, y) for x in range(width)] for y in range(height)]
        alpha = any(value[3] < 255 for row in rows for value in row)
        files[f"assets/images/{name}.png"] = png(rows, True)
        files[f"records/assets/{name}.yaml"] = f"""id: {name}
label: {label}
data:
  kind: image
  source: {{type: project-file, path: assets/images/{name}.png}}
  mimeType: image/png
  extension: .png
  imageMetadata: {{width: {width}, height: {height}, hasAlpha: {str(alpha).lower()}, orientation: 1}}
""".encode()
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify committed bytes without writing.")
    args = parser.parse_args()
    files = outputs()
    if args.check:
        stale = [name for name, data in files.items()
                 if not (ROOT / name).is_file() or (ROOT / name).read_bytes() != data]
        if stale:
            raise SystemExit("Stale generated assets: " + ", ".join(stale))
    else:
        for name, data in files.items():
            (ROOT / name).write_bytes(data)
    print(f"{'Checked' if args.check else 'Generated'} {len(files)} files.")


if __name__ == "__main__":
    main()
