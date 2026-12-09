#!/usr/bin/env python3
"""Regenerate the tiny deterministic RGB PNGs in permanent Reference E."""

from pathlib import Path
import struct
import zlib


def chunk(kind, data):
    return (struct.pack(">I", len(data)) + kind + data +
            struct.pack(">I", zlib.crc32(kind + data)))


def png(pixel):
    pixels = b"".join(b"\0" + bytes(channel for x in range(8)
                                    for channel in pixel(x, y)) for y in range(8))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(pixels, 9)) + chunk(b"IEND", b""))


if __name__ == "__main__":
    target = Path(__file__).resolve().parents[1] / "tests/projects/spatial-reference-e/assets/images"
    target.mkdir(parents=True, exist_ok=True)
    images = {
        "panel": lambda x, y: (202, 83, 104),
        "guide": lambda x, y: (71, 173, 220),
        "crate": lambda x, y: (230, 138, 40),
        "mask": lambda x, y: (80 if x < 3 else 220 if x > 4 else 0, 0, 0),
        "coverage": lambda x, y: (255, 255, 255) if 1 <= x <= 6 and 1 <= y <= 6 else (0, 0, 0),
        "depth": lambda x, y: (y * 36,) * 3,
        "rule": lambda x, y: (x * 36,) * 3,
    }
    for name, pixel in images.items():
        (target / f"{name}.png").write_bytes(png(pixel))
