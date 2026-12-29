#!/usr/bin/env python3
"""Generate the deterministic masks, flipbook and asset records of the GPU simulation reference Project."""
import argparse
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parent
png = runpy.run_path(str(ROOT.parent / "model-reference/generate-assets.py"))["png"]
WHITE, BLACK = (255, 255, 255, 255), (0, 0, 0, 255)


def shoreline(x, y):
    """An open disc of water. Everything outside it is shore."""
    return WHITE if (x - 31.5) ** 2 + (y - 31.5) ** 2 < 26 ** 2 else BLACK


def floor(x, y):
    """Solid from three quarters down, so rain has a floor to land on."""
    return BLACK if y >= 48 else WHITE


def splash_sheet(x, y):
    return ((255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255))[x // 16]


IMAGES = [
    ("shoreline", "Round pond shoreline", 64, 64, shoreline),
    ("left-half", "Mist only on the left", 64, 32, lambda x, y: WHITE if x < 32 else BLACK),
    ("empty-mask", "Nowhere to spawn", 16, 16, lambda x, y: BLACK),
    ("sparse-mask", "One open sixteenth", 64, 32, lambda x, y: WHITE if x < 16 and y < 8 else BLACK),
    ("floor", "Rain floor", 64, 64, floor),
    ("splash-sheet", "Four splash frames", 64, 16, splash_sheet),
]


def outputs():
    files = {}
    for name, label, width, height, pixel in IMAGES:
        rows = [[pixel(x, y) for x in range(width)] for y in range(height)]
        files[f"assets/images/{name}.png"] = png(rows, True)
        files[f"records/assets/{name}.yaml"] = f"""id: {name}
label: {label}
data:
  kind: image
  source: {{type: project-file, path: assets/images/{name}.png}}
  mimeType: image/png
  extension: .png
  imageMetadata: {{width: {width}, height: {height}, hasAlpha: false, orientation: 1}}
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
