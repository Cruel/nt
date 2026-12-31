"""Deterministic reduction of the pinned `pink-claw-clip-girl` avatar to NovelTea's Model budgets.

Each hair strand keeps its first joints. Skin influences of the removed joints move to the last
kept joint, which leaves the rest pose, geometry, expressions and morphs unchanged.
References to its uniform placeholder textures are dropped, which does not change shading.
"""

import json
import struct

KEPT_JOINTS = 3
# Verified 8x8 images in the pinned source: solid black, and an undisturbed normal.
BLACK_TEXTURES = (2, 3)
FLAT_NORMAL_TEXTURE = 5
JSON_CHUNK = 0x4E4F534A
COMPONENTS = {5121: ("B", 1), 5123: ("H", 2), 5126: ("f", 4)}


def fit_model_budgets(source):
    magic, version, total, json_size, json_type = struct.unpack_from("<5I", source)
    if source[:4] != b"glTF" or version != 2 or total != len(source) or json_type != JSON_CHUNK:
        raise ValueError("Expected a binary glTF 2.0 source")
    document = json.loads(source[20:20 + json_size])
    binary = bytearray(source[28 + json_size:])
    if len(document["skins"]) != 1:
        raise ValueError("Expected one shared skin")

    springs = document["extensions"]["VRMC_springBone"]
    replacement = {}
    for spring in springs["springs"]:
        if spring.get("name") != "Hair":
            continue
        strand = [joint["node"] for joint in spring["joints"]]
        for node in strand[KEPT_JOINTS:]:
            replacement[node] = strand[KEPT_JOINTS - 1]
        # Nothing references the nodes past the new tail, so drop them from the scene.
        document["nodes"][strand[KEPT_JOINTS]].pop("children", None)
        # A spring's last joint only marks the tail of the one before it.
        spring["joints"] = spring["joints"][:KEPT_JOINTS + 1]
        spring.pop("colliderGroups", None)
    prune_colliders(springs)
    drop_placeholder_textures(document["materials"])

    def layout(index, width):
        accessor = document["accessors"][index]
        view = document["bufferViews"][accessor["bufferView"]]
        code, size = COMPONENTS[accessor["componentType"]]
        if "byteStride" in view or "sparse" in accessor:
            raise ValueError("Expected tightly packed skin data")
        offset = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        return accessor, offset, struct.Struct(f"<{width}{code}"), size * width

    skin = document["skins"][0]
    kept = [node for node in skin["joints"] if node not in replacement]
    ordinal = {node: index for index, node in enumerate(kept)}
    remap = [ordinal[replacement.get(node, node)] for node in skin["joints"]]
    matrices, offset, _, stride = layout(skin["inverseBindMatrices"], 16)
    for index, node in enumerate(skin["joints"]):
        if node in ordinal:
            start = offset + index * stride
            target = offset + ordinal[node] * stride
            binary[target:target + stride] = binary[start:start + stride]
    matrices["count"] = len(kept)
    skin["joints"] = kept

    influences = {primitive["attributes"]["JOINTS_0"]
                  for mesh in document["meshes"] for primitive in mesh["primitives"]}
    for index in sorted(influences):
        accessor, offset, packed, stride = layout(index, 4)
        for vertex in range(accessor["count"]):
            position = offset + vertex * stride
            joints = packed.unpack_from(binary, position)
            packed.pack_into(binary, position, *(remap[joint] for joint in joints))
        accessor.pop("min", None)
        accessor.pop("max", None)

    text = json.dumps(document, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    text += b" " * (-len(text) % 4)
    return b"".join((
        struct.pack("<4s2I", b"glTF", 2, 28 + len(text) + len(binary)),
        struct.pack("<2I", len(text), JSON_CHUNK), text,
        source[20 + json_size:28 + json_size], bytes(binary)))


def drop_placeholder_textures(materials):
    for material in materials:
        mtoon = material["extensions"]["VRMC_materials_mtoon"]
        if material.get("normalTexture", {}).get("index") == FLAT_NORMAL_TEXTURE:
            del material["normalTexture"]
        if material.get("emissiveTexture", {}).get("index") in BLACK_TEXTURES:
            del material["emissiveTexture"]
            material["emissiveFactor"] = [0.0, 0.0, 0.0]
        if mtoon.get("matcapTexture", {}).get("index") in BLACK_TEXTURES:
            del mtoon["matcapTexture"]


def prune_colliders(springs):
    groups = sorted({group for spring in springs["springs"]
                     for group in spring.get("colliderGroups", [])})
    colliders = sorted({collider for group in groups
                        for collider in springs["colliderGroups"][group]["colliders"]})
    group_index = {old: new for new, old in enumerate(groups)}
    collider_index = {old: new for new, old in enumerate(colliders)}
    springs["colliders"] = [springs["colliders"][index] for index in colliders]
    springs["colliderGroups"] = [
        {**springs["colliderGroups"][index],
         "colliders": [collider_index[c] for c in springs["colliderGroups"][index]["colliders"]]}
        for index in groups]
    for spring in springs["springs"]:
        if "colliderGroups" in spring:
            spring["colliderGroups"] = [group_index[group] for group in spring["colliderGroups"]]
