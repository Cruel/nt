#!/usr/bin/env python3
"""Generate the deterministic procedural VRMA 1.0 clips shipped with the NovelTea CLI."""

import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUTPUT_DIR = ROOT / "tools/editor_tool/review-motions"
LOCK_FILE = ROOT / "tests/assets/models.lock.json"
PINNED_EXTERNAL_IDS = ("idle-talking", "walk-loop", "sprint-loop")

# Minimal VRM 1.0 humanoid rig matching tests/native_cli/procedural_vrm_fixtures.py.
HUMANOID_RIG = (
    ("hips", None, [0.0, 1.0, 0.0]),
    ("spine", "hips", [0.0, 0.2, 0.0]),
    ("head", "spine", [0.0, 0.5, 0.0]),
    ("leftUpperLeg", "hips", [0.1, -0.1, 0.0]),
    ("leftLowerLeg", "leftUpperLeg", [0.0, -0.4, 0.0]),
    ("leftFoot", "leftLowerLeg", [0.0, -0.4, 0.1]),
    ("rightUpperLeg", "hips", [-0.1, -0.1, 0.0]),
    ("rightLowerLeg", "rightUpperLeg", [0.0, -0.4, 0.0]),
    ("rightFoot", "rightLowerLeg", [0.0, -0.4, 0.1]),
    ("leftUpperArm", "spine", [0.2, 0.3, 0.0]),
    ("leftLowerArm", "leftUpperArm", [0.3, 0.0, 0.0]),
    ("leftHand", "leftLowerArm", [0.3, 0.0, 0.0]),
    ("rightUpperArm", "spine", [-0.2, 0.3, 0.0]),
    ("rightLowerArm", "rightUpperArm", [-0.3, 0.0, 0.0]),
    ("rightHand", "rightLowerArm", [-0.3, 0.0, 0.0]),
)


def yaw_quaternion(degrees):
    half = math.radians(degrees) * 0.5
    return (0.0, math.sin(half), 0.0, math.cos(half))


def append_accessor(doc, data, values, value_type, count, **fields):
    data.extend(b"\0" * (-len(data) % 4))
    offset = len(data)
    data.extend(struct.pack("<" + "f" * len(values), *values))
    views = doc.setdefault("bufferViews", [])
    views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data) - offset})
    accessors = doc.setdefault("accessors", [])
    accessors.append(
        {
            "bufferView": len(views) - 1,
            "componentType": 5126,
            "type": value_type,
            "count": count,
            **fields,
        }
    )
    return len(accessors) - 1


def pack_glb(document, data):
    encoded = json.dumps(document, sort_keys=True, separators=(",", ":")).encode("utf-8")
    encoded += b" " * (-len(encoded) % 4)
    padded = bytes(data) + b"\0" * (-len(data) % 4)
    chunks = struct.pack("<II", len(encoded), 0x4E4F534A) + encoded
    if padded:
        chunks += struct.pack("<II", len(padded), 0x004E4942) + padded
    return struct.pack("<III", 0x46546C67, 2, 12 + len(chunks)) + chunks


def build_turn_stop_clip(name, target_bone, turn_start, turn_end, duration, yaw_deg, steps=6):
    nodes = []
    bones = {}
    for bone_name, parent, translation in HUMANOID_RIG:
        index = len(nodes)
        nodes.append({"name": bone_name, "translation": translation})
        bones[bone_name] = {"node": index}
        if parent is not None:
            nodes[bones[parent]["node"]].setdefault("children", []).append(index)

    # Constant-velocity ramp from 0 to yaw_deg followed by an abrupt stop and long hold
    # so secondary-motion springs overshoot and settle completely within the clip.
    times = [0.0, turn_start]
    yaws = [0.0, 0.0]
    for step in range(1, steps + 1):
        fraction = step / steps
        times.append(round(turn_start + (turn_end - turn_start) * fraction, 6))
        yaws.append(yaw_deg * fraction)
    times.append(duration)
    yaws.append(yaw_deg)

    quaternions = []
    for deg in yaws:
        quaternions.extend(yaw_quaternion(deg))

    doc = {
        "asset": {"version": "2.0", "generator": "NovelTea generate-review-motions.py"},
        "nodes": nodes,
        "extensionsUsed": ["VRMC_vrm_animation"],
        "extensions": {
            "VRMC_vrm_animation": {
                "specVersion": "1.0",
                "humanoid": {"humanBones": bones},
            }
        },
    }
    data = bytearray()
    input_accessor = append_accessor(
        doc, data, times, "SCALAR", len(times), min=[times[0]], max=[times[-1]]
    )
    output_accessor = append_accessor(doc, data, quaternions, "VEC4", len(yaws))
    doc["animations"] = [
        {
            "name": name,
            "samplers": [
                {
                    "input": input_accessor,
                    "output": output_accessor,
                    "interpolation": "LINEAR",
                }
            ],
            "channels": [
                {
                    "sampler": 0,
                    "target": {"node": bones[target_bone]["node"], "path": "rotation"},
                }
            ],
        }
    ]
    doc["buffers"] = [{"byteLength": len(data)}]
    return pack_glb(doc, data)


GENERATED_CLIPS = {
    "head-turn-stop.vrma": lambda: build_turn_stop_clip(
        name="HeadTurnStop",
        target_bone="head",
        turn_start=0.20,
        turn_end=0.40,
        duration=2.00,
        yaw_deg=60.0,
    ),
    "body-turn-stop.vrma": lambda: build_turn_stop_clip(
        name="BodyTurnStop",
        target_bone="hips",
        turn_start=0.20,
        turn_end=0.50,
        duration=2.00,
        yaw_deg=90.0,
    ),
}


def sha256_bytes(content):
    return hashlib.sha256(content).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path, default=DEFAULT_OUTPUT_DIR)
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify generated clips match disk byte-for-byte and external clips match models.lock.json.",
    )
    args = parser.parse_args()
    output_dir = args.output_dir.resolve()

    if args.check:
        ok = True
        for filename, builder in sorted(GENERATED_CLIPS.items()):
            expected = builder()
            target = output_dir / filename
            if not target.is_file():
                print(f"MISSING generated clip: {target}", file=sys.stderr)
                ok = False
                continue
            actual = target.read_bytes()
            if actual != expected:
                print(
                    f"DRIFT in generated clip {filename}: "
                    f"actual={sha256_bytes(actual)} expected={sha256_bytes(expected)}",
                    file=sys.stderr,
                )
                ok = False
        lock = json.loads(LOCK_FILE.read_text(encoding="utf-8"))["models"]
        for model_id in PINNED_EXTERNAL_IDS:
            entry = lock[model_id]
            target = output_dir / entry["filename"]
            if not target.is_file():
                print(f"MISSING pinned clip: {target}", file=sys.stderr)
                ok = False
                continue
            actual_hash = sha256_bytes(target.read_bytes())
            if actual_hash != entry["sha256"]:
                print(
                    f"SHA-256 mismatch for {entry['filename']}: "
                    f"actual={actual_hash} expected={entry['sha256']}",
                    file=sys.stderr,
                )
                ok = False
        notice = output_dir / "NOTICE.txt"
        if not notice.is_file():
            print(f"MISSING notice: {notice}", file=sys.stderr)
            ok = False
        return 0 if ok else 1

    output_dir.mkdir(parents=True, exist_ok=True)
    for filename, builder in sorted(GENERATED_CLIPS.items()):
        content = builder()
        target = output_dir / filename
        target.write_bytes(content)
        print(f"Wrote {target} ({len(content)} bytes, sha256={sha256_bytes(content)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
