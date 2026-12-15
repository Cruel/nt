#!/usr/bin/env python3
"""Deterministic 256-joint, sparse morph and scalar curve witness source."""
import argparse
import io
import runpy
import struct
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent
helpers = runpy.run_path(str(ROOT.parent / "model-reference/generate-assets.py"))
Model = helpers["Model"]


def animated_model(masked=False, zero_guard=False):
    m = Model()
    m.document["asset"]["generator"] = "NovelTea Animated Model Reference"
    if not masked:
        m.document["extensionsUsed"] = ["KHR_materials_unlit"]
    root = m.node("Rig")
    joints = [m.node(f"Joint{i:03}") for i in range(256)]
    m.document["nodes"][root]["children"] = joints
    skin = m.add("skins", {"name": "FullPalette", "skeleton": root, "joints": joints})
    mesh_nodes = []
    for name, x, color in (("Left", -2, [1, 0, 0, 1]), ("Right", 2, [0, 1, 0, 1])):
        if masked and name == "Right":
            texture = m.texture(helpers["stripes"]((255, 255, 255, 0),
                                                    (255, 255, 255, 255), True), 33071)
            material = m.material(name, color, alpha="MASK", cutoff=.5,
                                  texture=texture, double_sided=True, unlit=False)
        else:
            material = m.material(name, color, double_sided=True, unlit=not masked)
        positions = [x - .5, -.5, 0, x + .5, -.5, 0, x + .5, .5, 0,
                     x - .5, -.5, 0, x + .5, .5, 0, x - .5, .5, 0]
        attrs = {
            "POSITION": m.floats(positions, "VEC3", [x - .5, -.5, 0], [x + .5, .5, 0]),
            "NORMAL": m.floats(([0, 1, 0] if zero_guard else [0, 0, 1]) * 6, "VEC3"),
            "TANGENT": m.floats(([0, 0, 1, 1] if zero_guard else [1, 0, 0, 1]) * 6, "VEC4"),
            "TEXCOORD_0": m.floats([0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0], "VEC2"),
            "JOINTS_0": m.add("accessors", {
                "bufferView": m.view(bytes(([254, 255, 0, 0] if zero_guard else [255, 0, 0, 0]) * 6)),
                "componentType": 5121, "count": 6, "type": "VEC4"}),
            "WEIGHTS_0": m.floats(([.5, .5, 0, 0] if zero_guard else [1, 0, 0, 0]) * 6, "VEC4"),
        }
        # Only the upper edge is displaced; the lower edge must stay fixed.
        # Use genuinely sparse glTF accessors without a dense base buffer.
        indices = m.view(bytes([2, 4, 5]))
        targets = {}
        for semantic, delta in (("POSITION", [0, 1, 0]), ("NORMAL", [0, .25, 0]),
                                ("TANGENT", [0, .125, 0])):
            accessor = {"componentType": 5126, "count": 6, "type": "VEC3",
                        "sparse": {"count": 3,
                                   "indices": {"bufferView": indices, "componentType": 5121},
                                   "values": {"bufferView": m.view(struct.pack("<9f", *(delta * 3)))}}}
            if semantic == "POSITION":
                accessor.update(min=[0, 0, 0], max=[0, 1, 0])
            targets[semantic] = m.add("accessors", accessor)
        mesh = m.add("meshes", {"name": name, "weights": [0],
                               "extras": {"targetNames": ["stretch"]},
                               "primitives": [{"attributes": attrs, "material": material,
                                               "targets": [targets]}]})
        mesh_nodes.append(m.node(name, mesh, skin=skin))
    m.add("scenes", {"name": "Main", "nodes": [root, *mesh_nodes]})
    m.document["scene"] = 0
    m.clip("Slide", [joints[-1]], "translation", [0, 0, 0, 2, 0, 0])
    m.clip("MirrorScale", [joints[-1]], "scale", [-1, .5, 1, -1, .5, 1])
    if zero_guard:
        # Both individual bone transforms are nonsingular. The equal-weight
        # blend has a zero Z column, so the normal cofactor and transformed
        # tangent are zero for the authored +Y/+Z basis, respectively.
        m.clip("CancelZ", [joints[-1]], "scale", [1, 1, -1, 1, 1, -1])
    time = m.floats([0, 1, 2], "SCALAR", [0], [2])
    for name, interpolation, values in (
        ("Step", "STEP", [0, 1, 0]),
        ("Linear", "LINEAR", [0, 1, 0]),
        # Three scalars per key: in tangent, value, out tangent.
        ("Cubic", "CUBICSPLINE", [0, 0, 0, 0, 1, 0, 0, 0, 0]),
    ):
        output = m.floats(values, "SCALAR")
        m.add("animations", {
            "name": name,
            "samplers": [{"input": time, "output": output, "interpolation": interpolation}],
            "channels": [{"sampler": 0, "target": {"node": node, "path": "weights"}}
                         for node in mesh_nodes],
        })
    return m.glb()


def facial_model():
    # A genuinely morph-only asset: no skeleton, TRS animation or Ozz
    # dependency. The two independent facial channels make sparse
    # automatic speech/Expression precedence directly observable.
    m = Model()
    m.document["extensionsUsed"] = ["KHR_materials_unlit"]
    nodes = []
    for name, key, x, color in (
        ("Mouth", "mouth", -2, [1, 0, 0, 1]),
        ("Brow", "brow", 2, [0, 1, 0, 1]),
    ):
        material = m.material(name, color, double_sided=True)
        mesh = m.quad(material)
        target = {"componentType": 5126, "count": 6, "type": "VEC3",
                  "min": [0, 0, 0], "max": [0, 1, 0],
                  "sparse": {"count": 3,
                             "indices": {"bufferView": m.view(bytes([2, 4, 5])),
                                         "componentType": 5121},
                             "values": {"bufferView": m.view(struct.pack("<9f", *([0, 1, 0] * 3)))}}}
        definition = m.document["meshes"][mesh]
        definition.update(name=name, weights=[0], extras={"targetNames": [key]})
        definition["primitives"][0]["targets"] = [{"POSITION": m.add("accessors", target)}]
        nodes.append(m.node(name, mesh, translation=[x, 0, 0]))
    m.add("scenes", {"name": "Main", "nodes": nodes})
    m.document["scene"] = 0
    for name, times, values, interpolation in (
        ("Speak", [0, .2, .4], [0, 1, 0], "LINEAR"),
        ("Blink", [0, .3], [1, 1], "STEP"),
    ):
        m.add("animations", {
            "name": name,
            "samplers": [{"input": m.floats(times, "SCALAR", [0], [times[-1]]),
                          "output": m.floats(values, "SCALAR"),
                          "interpolation": interpolation}],
            "channels": [{"sampler": 0, "target": {"node": nodes[0], "path": "weights"}}],
        })
    return m.glb()


def audio_witness(seconds, amplitude):
    # Integer PCM, independently known dry RMS. The periodic polarity
    # changes avoid a DC-only test signal. No recorded speech is needed.
    result = io.BytesIO()
    with wave.open(result, "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(16000)
        cycle = struct.pack("<40h", *([amplitude] * 20 + [-amplitude] * 20))
        output.writeframes(cycle * round(seconds * 400))
    return result.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    for name, expected in (
        ("animated", animated_model()),
        ("shadow-casters", animated_model(masked=True)),
        ("zero-guard", animated_model(zero_guard=True)),
        ("facial", facial_model()),
    ):
        destination = ROOT / f"assets/models/{name}.glb"
        if args.check:
            if not destination.is_file() or destination.read_bytes() != expected:
                raise SystemExit(f"Generated asset differs: {destination}")
        else:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(expected)
    for name, expected in (("voice", audio_witness(20, 13107)),
                           ("gesture", audio_witness(.25, 6553))):
        destination = ROOT / f"assets/audio/{name}.wav"
        if args.check:
            if not destination.is_file() or destination.read_bytes() != expected:
                raise SystemExit(f"Generated asset differs: {destination}")
        else:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(expected)


if __name__ == "__main__":
    main()
