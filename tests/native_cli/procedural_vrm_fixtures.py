"""Deterministic, self-contained VRM 1.0 / VRMA 1.0 fixtures; no external assets."""
import base64
from copy import deepcopy
import hashlib
import json
import math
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


def complete_rig(doc, humanoid, *, source=False):
    """Extend the small admission fixture without changing its existing node indices."""
    nodes = doc["nodes"]
    bones = humanoid["humanBones"]

    def add(name, parent, translation):
        index = len(nodes)
        nodes.append({"name": name, "translation": translation})
        bones[name] = {"node": index}
        nodes[bones[parent]["node"]].setdefault("children", []).append(index)

    def reparent(name, old_parent, parent, translation):
        index = bones[name]["node"]
        nodes[bones[old_parent]["node"]]["children"].remove(index)
        nodes[bones[parent]["node"]].setdefault("children", []).append(index)
        nodes[index]["translation"] = translation

    add("chest", "spine", [0, .15, 0])
    add("upperChest", "chest", [0, .15, 0])
    add("neck", "upperChest", [0, .1, 0])
    reparent("head", "spine", "neck", [0, .1, 0])
    add("jaw", "head", [0, -.05, .04])
    for side, sign in (("left", 1), ("right", -1)):
        add(side + "Eye", "head", [.04 * sign, .04, .06])
        add(side + "Shoulder", "upperChest", [.1 * sign, 0, 0])
        reparent(side + "UpperArm", "spine", side + "Shoulder", [.1 * sign, 0, 0])
        add(side + "Toes", side + "Foot", [0, 0, .1])
        for finger, segments in (
            ("Thumb", ("Metacarpal", "Proximal", "Distal")),
            *((finger, ("Proximal", "Intermediate", "Distal"))
              for finger in ("Index", "Middle", "Ring", "Little")),
        ):
            parent = side + "Hand"
            for segment in segments:
                name = side + finger + segment
                add(name, parent, [.025 * sign, 0, 0])
                parent = name
        if source:
            for segment in ("LowerLeg", "Foot"):
                nodes[bones[side + segment]["node"]]["translation"][1] = -.6
    if source:
        nodes[0]["translation"][1] = 1.4
        nodes[2]["rotation"] = [0, 0, math.sqrt(.5), math.sqrt(.5)]
    assert len(bones) == 55


def reference_avatar():
    doc, data = avatar()
    vrm = doc["extensions"]["VRMC_vrm"]
    complete_rig(doc, vrm["humanoid"])
    vrm["meta"]["name"] = "Humanoid Character Reference"
    doc["scenes"][0]["name"] = "Main"
    material = doc["materials"][0]
    material["name"] = "Face"
    material["pbrMetallicRoughness"] = {
        "baseColorFactor": [.8, .4, .2, 1], "baseColorTexture": {"index": 0}}
    material["extensions"]["VRMC_materials_mtoon"].update({
        "shadeColorFactor": [.25, .1, .05], "shadingShiftFactor": -.2,
        "shadingToonyFactor": .8, "giEqualizationFactor": .4,
        "matcapFactor": [.1, .2, .3], "parametricRimColorFactor": [.1, .2, .3],
        "parametricRimFresnelPowerFactor": 2, "rimLightingMixFactor": .5,
        "outlineWidthMode": "worldCoordinates", "outlineWidthFactor": .025,
        "outlineColorFactor": [.05, .1, .2], "uvAnimationScrollXSpeedFactor": .25,
    })
    preset = vrm["expressions"]["preset"]
    preset["happy"].update({
        "materialColorBinds": [{"material": 0, "type": "color", "targetValue": [.2, .8, .4, 1]}],
        "textureTransformBinds": [{"material": 0, "scale": [.5, .5], "offset": [.25, .25]}],
    })
    for name in ("neutral", "blink", "aa", "lookLeft", "lookRight", "lookUp", "lookDown"):
        preset[name] = {"morphTargetBinds": [{"node": 15, "index": 0, "weight": .1}]}
    preset["blink"]["isBinary"] = True
    preset["angry"] = {"overrideBlink": "block", "overrideMouth": "blend"}
    preset["sad"] = {"overrideBlink": "blend", "overrideMouth": "blend",
                     "overrideLookAt": "blend"}
    spring = doc["extensions"]["VRMC_springBone"]
    extension = "VRMC_springBone_extended_collider"
    doc["extensionsUsed"].append(extension)
    for shape in (
        {"plane": {"offset": [0, -.4, 0], "normal": [0, 1, 0]}},
        {"sphere": {"radius": .5, "inside": True}},
        {"capsule": {"radius": .5, "tail": [0, -.2, 0], "inside": True}},
    ):
        spring["colliders"].append({"node": 2, "shape": {"sphere": {"radius": 0}},
                                    "extensions": {extension: {"specVersion": "1.0",
                                                              "shape": shape}}})
    spring["colliderGroups"][0]["colliders"] = list(range(4))
    spring["springs"][0]["center"] = 0
    spring["springs"][0]["joints"][0].update(
        {"hitRadius": .01, "gravityPower": .3, "gravityDir": [0, 0, 1], "stiffness": .4})
    return doc, data


def reference_animation():
    doc, data = animation()
    complete_rig(doc, doc["extensions"]["VRMC_vrm_animation"]["humanoid"], source=True)
    times = accessor(doc, data, [0, 1], "SCALAR", 2, min=[0], max=[1])
    hips = accessor(doc, data, [0, 1.4, 0, .28, 1.4, 0], "VEC3", 2)
    # Rest-axis offset followed by a 30 degree normalized Y rotation.
    s, c, h = math.sin(math.pi / 12), math.cos(math.pi / 12), math.sqrt(.5)
    head = accessor(doc, data, [0, 0, h, h, s*h, s*h, c*h, c*h], "VEC4", 2)
    doc["animations"].append({
        "name": "Retarget",
        "samplers": [{"input": times, "output": output, "interpolation": "LINEAR"}
                     for output in (hips, head)],
        "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}},
                     {"sampler": 1, "target": {"node": 2, "path": "rotation"}}],
    })
    doc["buffers"][0]["byteLength"] = len(data)
    return doc, data


def reference_bone_avatar():
    doc, data = reference_avatar()
    doc["extensions"]["VRMC_vrm"]["meta"]["name"] = "Humanoid Bone Gaze Reference"
    doc["extensions"]["VRMC_vrm"]["lookAt"]["type"] = "bone"
    doc["materials"][0]["extensions"]["VRMC_materials_mtoon"].update({
        "outlineWidthMode": "screenCoordinates", "outlineWidthFactor": .01})
    return doc, data


def reference_plain_model():
    doc, data = reference_avatar()
    # Same node names and geometry without any reachable humanoid extension.
    doc.pop("extensions")
    doc["extensionsUsed"] = ["KHR_materials_unlit"]
    for node in doc["nodes"]:
        node.pop("extensions", None)
    doc["materials"][0]["extensions"] = {"KHR_materials_unlit": {}}
    return doc, data


def negative_avatar(case):
    """Build a single intentionally invalid source (or an optional-extension witness)."""
    doc, data = reference_avatar()
    if case == "legacy":
        doc["extensions"]["VRMC_vrm"]["specVersion"] = "0.0"
    elif case == "scale":
        doc["nodes"][0]["scale"] = [0, 1, 1]
    elif case == "cycle":
        doc["nodes"][2]["extensions"] = {"VRMC_node_constraint": {
            "specVersion": "1.0", "constraint": {"rotation": {"source": 18}}}}
    elif case in ("limit-optional", "limit-required"):
        extension = "VRMC_springBone_limit"
        doc["extensionsUsed"].append(extension)
        if case == "limit-required":
            doc["extensionsRequired"] = [extension]
    elif case == "pairs":
        spring = doc["extensions"]["VRMC_springBone"]
        spring["colliders"] = [deepcopy(spring["colliders"][0]) for _ in range(65)]
        spring["colliderGroups"][0]["colliders"] = list(range(65))
        joints = spring["springs"][0]["joints"]
        parent = 17
        for i in range(62):
            node = len(doc["nodes"])
            doc["nodes"].append({"name": f"budget-joint-{i}", "translation": [0, -.01, 0]})
            doc["nodes"][parent]["children"] = [node]
            joints.append({"node": node})
            parent = node
        assert len(joints) * len(spring["colliders"]) == 4160
    else:
        raise ValueError(case)
    return doc, data


REFERENCE_SHA256 = {
    "reference.vrm": "7b5266bcf4a6cb1d1c2ead1cb6ede9384544b88f9e684bc1249bd1397e9ecc8f",
    "bone-gaze.vrm": "474ad4eb9ee272caab36839ab6ef608faa171c686d754c2b75a63c0c9801c9c3",
    "reference.vrma": "b56e4fb8267c2e16556c9205b3cfcae85b06efe0761bdacd6e92f086c1cda115",
    "plain.glb": "138480479c7b730b40fef8fe3909410c2fc8e80a02f9a6816ec07ab7d2876d4e",
}


def generate(root, *, reference=False):
    root = Path(root)
    root.mkdir(parents=True, exist_ok=True)
    sources = (("reference.vrm", reference_avatar), ("bone-gaze.vrm", reference_bone_avatar),
               ("reference.vrma", reference_animation), ("plain.glb", reference_plain_model)) \
        if reference else (("avatar.vrm", avatar), ("animation.vrma", animation))
    expected = REFERENCE_SHA256 if reference else EXPECTED_SHA256
    for name, source in sources:
        content = glb(*source())
        digest = hashlib.sha256(content).hexdigest()
        assert digest == expected[name], (name, digest)
        (root / name).write_bytes(content)


if __name__ == "__main__":
    generate(sys.argv[1], reference="--reference" in sys.argv[2:])
