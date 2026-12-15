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


def integer_accessor(doc, data, values, kind, count, *, component_type=5121):
    code = {5121: "B", 5123: "H"}[component_type]
    data.extend(b"\0" * (-len(data) % 4))
    offset = len(data)
    data.extend(struct.pack("<" + code * len(values), *values))
    views = doc.setdefault("bufferViews", [])
    views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data) - offset})
    accessors = doc.setdefault("accessors", [])
    accessors.append({"bufferView": len(views) - 1, "componentType": component_type,
                      "type": kind, "count": count})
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


def add_reference_skin(doc, data):
    """Closed, smoothly normaled hull with a morph and two real joint binds."""
    data.extend(b"\0" * (-len(data) % 4))
    # The head rests at 1.7 m; hair is its child. Place the hull beside the
    # original face, with its lower half following the spring joint.
    center = [-.38, 1.62, 0]
    half = [.20, .20, .16]
    corners = [(-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1),
               (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]
    positions = [center[i] + sign[i] * half[i] for sign in corners for i in range(3)]
    normals = [axis / math.sqrt(3) for sign in corners for axis in sign]
    indices = [4, 5, 6, 4, 6, 7, 0, 3, 2, 0, 2, 1, 1, 2, 6, 1, 6, 5,
               0, 4, 7, 0, 7, 3, 3, 7, 6, 3, 6, 2, 0, 1, 5, 0, 5, 4]
    attributes = {
        "POSITION": accessor(doc, data, positions, "VEC3", 8,
                             min=[c-h for c, h in zip(center, half)],
                             max=[c+h for c, h in zip(center, half)]),
        "NORMAL": accessor(doc, data, normals, "VEC3", 8),
        "TEXCOORD_0": accessor(doc, data, [v for x, y, _ in corners
                                         for v in ((x+1)/2, (y+1)/2)], "VEC2", 8),
        "WEIGHTS_0": accessor(doc, data, [v for _, y, _ in corners
                                         for v in ((1, 0, 0, 0) if y > 0 else (.25, .75, 0, 0))],
                              "VEC4", 8),
        "JOINTS_0": integer_accessor(doc, data, [0, 1, 0, 0] * 8, "VEC4", 8),
    }
    data.extend(b"\0" * (-len(data) % 4))
    morph = accessor(doc, data, [v for _, y, _ in corners for v in (0, .12 if y > 0 else 0, 0)],
                     "VEC3", 8, min=[0, 0, 0], max=[0, .12, 0])
    inverse = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1.7, 0, 1]
    skin = {"name": "HeadAndHair", "skeleton": 2, "joints": [2, 16],
            "inverseBindMatrices": accessor(doc, data, inverse * 2, "MAT4", 2)}
    doc["skins"] = [skin]
    mesh = len(doc["meshes"])
    doc["meshes"].append({"name": "ClosedHull", "weights": [0], "extras": {"targetNames": ["hullMorph"]},
                          "primitives": [{"attributes": attributes, "material": 0,
                                          "indices": integer_accessor(doc, data, indices, "SCALAR", 36,
                                                                      component_type=5123),
                                          "targets": [{"POSITION": morph}]}]})
    node = len(doc["nodes"])
    doc["nodes"].append({"name": "skinnedHull", "mesh": mesh, "skin": 0})
    doc["scenes"][0]["nodes"].append(node)
    doc["extensions"]["VRMC_vrm"]["expressions"]["preset"]["happy"]["morphTargetBinds"].append(
        {"node": node, "index": 0, "weight": .5})
    doc["buffers"][0]["byteLength"] = len(data)


def reference_avatar(*, skinned=True):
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
    if skinned:
        add_reference_skin(doc, data)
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
    # Separate non-node channels to measure them without unrelated skeletal
    # motion or expression-layer precedence.
    linear = accessor(doc, data, [0, 0, 0, 1, 0, 0], "VEC3", 2)
    gaze = accessor(doc, data, [0, 0, 0, 1, 0, s, 0, c], "VEC4", 2)
    for name, node, path, output in (
        ("ExpressionLinear", 15, "translation", linear),
        ("GazeBaseline", 16, "rotation", gaze),
    ):
        doc["animations"].append({
            "name": name,
            "samplers": [{"input": times, "output": output, "interpolation": "LINEAR"}],
            "channels": [{"sampler": 0, "target": {"node": node, "path": path}}],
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
    doc, data = reference_avatar(skinned=False)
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
    "reference.vrm": "7645d7313c853fc3e117868771508888511bd269d1b10e8b48edfd99a749e92b",
    "bone-gaze.vrm": "0ce33e208594c06ff5c39c501e1b80ee50bbfbeaf1c419bf9f3f16aafef507fe",
    "reference.vrma": "5cad3256099b9df0471b117052ac8d5f22673e61872d6505099c786f19c6bea2",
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
