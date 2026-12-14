"""Deterministic, self-contained VRM 1.0 / VRMA 1.0 fixtures; no external assets."""
import base64
import hashlib
import json
from pathlib import Path
import struct
import sys


def rig():
    nodes = []
    bones = {}
    for name, parent, translation in [
        ("hips", None, [0, 1, 0]), ("spine", "hips", [0, .2, 0]),
        ("head", "spine", [0, .5, 0]),
        ("leftUpperLeg", "hips", [.1, -.1, 0]),
        ("leftLowerLeg", "leftUpperLeg", [0, -.4, 0]),
        ("leftFoot", "leftLowerLeg", [0, -.4, .1]),
        ("rightUpperLeg", "hips", [-.1, -.1, 0]),
        ("rightLowerLeg", "rightUpperLeg", [0, -.4, 0]),
        ("rightFoot", "rightLowerLeg", [0, -.4, .1]),
        ("leftUpperArm", "spine", [.2, .3, 0]),
        ("leftLowerArm", "leftUpperArm", [.3, 0, 0]),
        ("leftHand", "leftLowerArm", [.3, 0, 0]),
        ("rightUpperArm", "spine", [-.2, .3, 0]),
        ("rightLowerArm", "rightUpperArm", [-.3, 0, 0]),
        ("rightHand", "rightLowerArm", [-.3, 0, 0]),
    ]:
        index = len(nodes)
        nodes.append({"name": name, "translation": translation})
        bones[name] = {"node": index}
        if parent is not None:
            nodes[bones[parent]["node"]].setdefault("children", []).append(index)
    return nodes, {"humanBones": bones}


def glb(document, data):
    encoded = json.dumps(document, sort_keys=True, separators=(",", ":")).encode()
    encoded += b" " * (-len(encoded) % 4)
    data += b"\0" * (-len(data) % 4)
    chunks = struct.pack("<II", len(encoded), 0x4E4F534A) + encoded
    if data:
        chunks += struct.pack("<II", len(data), 0x004E4942) + data
    return struct.pack("<III", 0x46546C67, 2, 12 + len(chunks)) + chunks


def accessor(doc, data, values, kind, count, **fields):
    offset = len(data)
    data.extend(struct.pack("<" + "f" * len(values), *values))
    views = doc.setdefault("bufferViews", [])
    views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data) - offset})
    accessors = doc.setdefault("accessors", [])
    accessors.append({"bufferView": len(views) - 1, "componentType": 5126,
                      "type": kind, "count": count, **fields})
    return len(accessors) - 1


def avatar():
    nodes, humanoid = rig()
    nodes += [{"name": "face", "mesh": 0}, {"name": "hair", "children": [17]},
              {"name": "hairTip", "translation": [0, -.2, 0]}, {"name": "constraint"}]
    nodes[2]["children"] = [15, 16, 18]
    nodes[18]["extensions"] = {"VRMC_node_constraint": {
        "specVersion": "1.0", "constraint": {"rotation": {"source": 2, "weight": .5}}}}
    vrm = {"specVersion": "1.0", "humanoid": humanoid,
           "meta": {"name": "Procedural Avatar", "version": "1", "authors": ["NovelTea"],
                    "thumbnailImage": 0,
                    "licenseUrl": "https://vrm.dev/licenses/1.0/"},
           "firstPerson": {}, "lookAt": {"type": "expression"},
           "expressions": {"preset": {"happy": {"morphTargetBinds": [
               {"node": 15, "index": 0, "weight": 1}]}}}}
    spring = {"specVersion": "1.0",
              "colliders": [{"node": 2, "shape": {"sphere": {"radius": .1}}}],
              "colliderGroups": [{"name": "head", "colliders": [0]}],
              "springs": [{"name": "hair", "joints": [{"node": 16}, {"node": 17}],
                           "colliderGroups": [0]}]}
    doc = {"asset": {"version": "2.0"}, "nodes": nodes,
           "scene": 0, "scenes": [{"nodes": [0]}],
           "extensionsUsed": ["VRMC_vrm", "VRMC_materials_mtoon", "VRMC_springBone",
                              "VRMC_node_constraint", "KHR_materials_unlit"],
           "extensions": {"VRMC_vrm": vrm, "VRMC_springBone": spring},
           "materials": [{"extensions": {"KHR_materials_unlit": {},
                                        "VRMC_materials_mtoon": {
                                            "specVersion": "1.0",
                                            **{slot: {"index": 0} for slot in (
                                                "shadeMultiplyTexture", "shadingShiftTexture",
                                                "matcapTexture", "rimMultiplyTexture",
                                                "outlineWidthMultiplyTexture", "uvAnimationMaskTexture"
                                            )}}}}]}
    data = bytearray()
    pos = accessor(doc, data, [0, 0, 0, 1, 0, 0, 0, 1, 0], "VEC3", 3,
                   min=[0, 0, 0], max=[1, 1, 0])
    morph = accessor(doc, data, [0, 0, .1, 0, 0, 0, 0, 0, 0], "VEC3", 3)
    uv = accessor(doc, data, [0, 0, 1, 0, 0, 1], "VEC2", 3)
    png = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==")
    image_view = len(doc["bufferViews"])
    doc["bufferViews"].append({"buffer": 0, "byteOffset": len(data), "byteLength": len(png)})
    data.extend(png)
    doc["images"] = [{"bufferView": image_view, "mimeType": "image/png"}]
    doc["textures"] = [{"source": 0}]
    doc["meshes"] = [{"primitives": [{"attributes": {"POSITION": pos, "TEXCOORD_0": uv}, "material": 0,
                                     "targets": [{"POSITION": morph}]}]}]
    doc["buffers"] = [{"byteLength": len(data)}]
    return doc, data


def animation():
    nodes, humanoid = rig()
    nodes += [{"name": "happy"}, {"name": "lookAt"}]
    doc = {"asset": {"version": "2.0"}, "nodes": nodes,
           "extensionsUsed": ["VRMC_vrm_animation"],
           "extensions": {"VRMC_vrm_animation": {
               "specVersion": "1.0", "humanoid": humanoid,
               "expressions": {"preset": {"happy": {"node": 15}}}, "lookAt": {"node": 16}}}}
    data = bytearray()
    times = accessor(doc, data, [0, 1], "SCALAR", 2, min=[0], max=[1])
    linear = accessor(doc, data, [0, 0, 0, 1, 0, 0], "VEC3", 2)
    cubic = accessor(doc, data, [0, 0, 0, 0, 0, 0, .5, 0, 0,
                                .5, 0, 0, 1, 0, 0, 0, 0, 0], "VEC3", 6)
    rotation = accessor(doc, data, [0, 0, 0, 1, 0, 0, 0, 1], "VEC4", 2)
    def clip(name, tracks):
        return {"name": name, "samplers": [
            {"input": times, "output": output, "interpolation": mode}
            for _, _, output, mode in tracks], "channels": [
            {"sampler": i, "target": {"node": node, "path": path}}
            for i, (node, path, _, _) in enumerate(tracks)]}
    doc["animations"] = [
        clip("ExpressionStep", [(15, "translation", linear, "STEP")]),
        clip("ExpressionCubic", [(15, "translation", cubic, "CUBICSPLINE")]),
        clip("Mixed", [(15, "translation", linear, "LINEAR"),
                       (16, "rotation", rotation, "LINEAR"),
                       (2, "rotation", rotation, "LINEAR")])]
    doc["buffers"] = [{"byteLength": len(data)}]
    return doc, data


EXPECTED_SHA256 = {
    "avatar.vrm": "e4403d2c0d592e63c0f62b9bebc626dcf34c6a5b8a98a824c45d51b23f29742c",
    "animation.vrma": "82fec9c434a25e4dbffe22b7c17a4838b7aec310cddf3a62f800ad463a8f4ae6",
}


def generate(root):
    root = Path(root)
    root.mkdir(parents=True, exist_ok=True)
    for name, source in [("avatar.vrm", avatar), ("animation.vrma", animation)]:
        content = glb(*source())
        digest = hashlib.sha256(content).hexdigest()
        assert digest == EXPECTED_SHA256[name], (name, digest)
        (root / name).write_bytes(content)


if __name__ == "__main__":
    generate(sys.argv[1])
