"""Generate small, deterministic, self-contained glTF and Image witness sources."""
import argparse
import json
import math
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parent


def png(rows, alpha=False):
    height, width = len(rows), len(rows[0])
    channels = 4 if alpha else 3

    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))

    raw = b"".join(b"\0" + bytes(c for pixel in row for c in pixel[:channels])
                   for row in rows)
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8,
                                        6 if alpha else 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


class Model:
    def __init__(self):
        self.document = {
            "asset": {"version": "2.0", "generator": "NovelTea Model Reference"},
            "scenes": [], "nodes": [], "meshes": [], "materials": [],
            "bufferViews": [], "accessors": [],
        }
        self.payload = bytearray()

    def add(self, collection, item):
        items = self.document.setdefault(collection, [])
        items.append(item)
        return len(items) - 1

    def view(self, data):
        self.payload.extend(b"\0" * (-len(self.payload) % 4))
        offset = len(self.payload)
        self.payload.extend(data)
        return self.add("bufferViews", {"buffer": 0, "byteOffset": offset,
                                         "byteLength": len(data)})

    def floats(self, values, kind, minimum=None, maximum=None):
        count = len(values) // {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[kind]
        accessor = {"bufferView": self.view(struct.pack(f"<{len(values)}f", *values)),
                    "componentType": 5126, "count": count, "type": kind}
        if minimum is not None:
            accessor.update(min=minimum, max=maximum)
        return self.add("accessors", accessor)

    def texture(self, data, wrap=10497):
        image = self.add("images", {"bufferView": self.view(data), "mimeType": "image/png"})
        sampler = self.add("samplers", {"wrapS": wrap, "wrapT": 33071,
                                        "minFilter": 9728, "magFilter": 9728})
        return self.add("textures", {"source": image, "sampler": sampler})

    def material(self, name, color, *, alpha="OPAQUE", cutoff=None,
                 double_sided=False, texture=None, offset=None, unlit=True):
        material = {"name": name, "alphaMode": alpha, "doubleSided": double_sided,
                    "pbrMetallicRoughness": {"baseColorFactor": color}}
        if unlit:
            material["extensions"] = {"KHR_materials_unlit": {}}
        if cutoff is not None:
            material["alphaCutoff"] = cutoff
        if texture is not None:
            slot = {"index": texture}
            if offset is not None:
                slot["extensions"] = {"KHR_texture_transform": {"offset": offset}}
            material["pbrMetallicRoughness"]["baseColorTexture"] = slot
        return self.add("materials", material)

    def quad(self, material, color=None):
        # CCW viewed from the authored camera on +Z. Keep independent vertex
        # attributes so COLOR_0 and transformed texture coordinates are explicit.
        positions = [-1, -1, 0, 1, -1, 0, 1, 1, 0,
                     -1, -1, 0, 1, 1, 0, -1, 1, 0]
        uv = [0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0]
        attrs = {"POSITION": self.floats(positions, "VEC3", [-1, -1, 0], [1, 1, 0]),
                 "TEXCOORD_0": self.floats(uv, "VEC2")}
        if color is not None:
            attrs["COLOR_0"] = self.floats(color * 6, "VEC4")
        return self.add("meshes", {"primitives": [{"attributes": attrs, "material": material}]})

    def node(self, name, mesh=None, **fields):
        value = {"name": name, **fields}
        if mesh is not None:
            value["mesh"] = mesh
        return self.add("nodes", value)

    def clip(self, name, targets, path, values, duration=2):
        time = self.floats([0, duration], "SCALAR", [0], [duration])
        output = self.floats(values, "VEC4" if path == "rotation" else "VEC3")
        self.add("animations", {
            "name": name,
            "samplers": [{"input": time, "output": output, "interpolation": "LINEAR"}],
            "channels": [{"sampler": 0, "target": {"node": i, "path": path}}
                         for i in targets],
        })

    def glb(self):
        self.document["buffers"] = [{"byteLength": len(self.payload)}]
        header = json.dumps(self.document, separators=(",", ":")).encode("utf-8")
        header += b" " * (-len(header) % 4)
        payload = bytes(self.payload) + b"\0" * (-len(self.payload) % 4)
        chunks = (struct.pack("<II", len(header), 0x4E4F534A) + header
                  + struct.pack("<II", len(payload), 0x004E4942) + payload)
        return struct.pack("<III", 0x46546C67, 2, 12 + len(chunks)) + chunks


def stripes(left, right, alpha=False):
    return png([[left, left, right, right]] * 4, alpha)


def static_model():
    m = Model()
    m.document["extensionsUsed"] = ["KHR_materials_unlit", "KHR_texture_transform"]
    white = [1, 1, 1, 1]
    mask = m.texture(stripes((255, 255, 0, 128), (255, 255, 0, 255), True), 33071)
    transformed = m.texture(stripes((255, 0, 0), (0, 255, 255)))
    repeat = m.texture(stripes((255, 255, 255), (255, 255, 255)))
    clamp = m.texture(stripes((255, 255, 255), (255, 255, 255)), 33071)
    roots = []

    def tile(name, position, color=white, vertex_color=None, rotation=None, scale=None, **kwargs):
        material = m.material(name, color, **kwargs)
        mesh = m.quad(material, vertex_color)
        fields = {"translation": position}
        if rotation:
            fields["rotation"] = rotation
        if scale:
            fields["scale"] = scale
        roots.append(m.node(name, mesh, **fields))
        return mesh

    # The static native/Web witness compares exact display-encoded colors.
    # Use explicitly unlit shading instead of the retired implicit fallback.
    opaque = tile("Opaque", [-6, 2, 0], [1, 0, 0, 1])
    tile("Mask", [-2, 2, 0], texture=mask, alpha="MASK", cutoff=0.6)
    tile("BlendBase", [2, 2, -0.5], [0, 0, 0, 1])
    tile("BlendBack", [2, 2, 0], [0, 0, 1, 0.8], alpha="BLEND")
    tile("BlendFront", [2, 2, 1], [1, 0, 0, 0.5], alpha="BLEND")
    tile("DoubleSided", [6, 2, 0], [0, 1, 1, 1],
         double_sided=True, rotation=[0, 1, 0, 0])
    tile("Mirrored", [-6, -2, 0], [0, 1, 0, 1], scale=[-1, 1, 1])
    tile("VertexColor", [-2, -2, 0], vertex_color=[1, 0, 1, 1])
    tile("UVTransform", [2, -2, 0], texture=transformed, offset=[0.5, 0])
    tile("Repeat", [5.5, -2, 0], texture=repeat, offset=[1.125, 0],
         scale=[0.4, 1, 1])
    tile("Clamp", [6.5, -2, 0], texture=clamp, offset=[1.125, 0],
         scale=[0.4, 1, 1])
    shared = m.node("Shared", opaque)
    hidden = m.node("NotSelected", opaque, translation=[5, 0, 0])
    m.document["scenes"] = [{"name": "Main", "nodes": roots},
                             {"name": "Alternate", "nodes": [shared, hidden]}]
    return m.glb()


def articulated_model(variant="original"):
    m = Model()
    m.document["extensionsUsed"] = ["KHR_materials_unlit"]
    door_mesh = m.quad(m.material("DoorPaint", [1, 0, 0, 1]))
    marker_mesh = m.quad(m.material("MarkerPaint", [0, 1, 0, 1]))
    dial_mesh = m.quad(m.material("DialPaint", [0, 0, 1, 1]))
    door = m.node("Door", door_mesh, translation=[-3, 0, 0], scale=[0.5, 0.75, 1])
    marker = m.node("Marker", marker_mesh, translation=[0, 2, 0], scale=[0.5, 0.5, 1])
    dial = m.node("Dial", dial_mesh, translation=[3, 0, 0], scale=[0.5, 0.5, 1])
    lever = m.node("Lever", marker_mesh, translation=[0, -2, 0], scale=[0.5, 0.5, 1])
    rig = m.node("Rig", children=[door, marker, dial, lever])
    m.document["scenes"] = [{"name": "Main", "nodes": [rig]}]
    m.document["scene"] = 0
    m.clip("Slide", [door], "translation", [-3, 0, 0, 1, 0, 0])
    m.clip("Turn", [door], "rotation", [0, 0, 0, 1, 0, 0, 1, 0])
    m.clip("Ambient", [dial], "translation", [3, 0, 0, 3, 2, 0])
    m.clip("Open", [marker], "translation", [0, 2, 0, 1, 2, 0])
    m.clip("Open", [lever], "translation", [0, -2, 0, 1, -2, 0])
    if variant == "reordered":
        nodes = m.document["nodes"]
        remap = {i: len(nodes) - 1 - i for i in range(len(nodes))}
        nodes.reverse()
        for node in nodes:
            if "children" in node:
                node["children"] = [remap[i] for i in node["children"]]
        m.document["scenes"][0]["nodes"] = [remap[rig]]
        for clip in m.document["animations"]:
            for channel in clip["channels"]:
                channel["target"]["node"] = remap[channel["target"]["node"]]
    elif variant == "swapped-open":
        clips = m.document["animations"]
        clips[-1], clips[-2] = clips[-2], clips[-1]
    elif variant == "renamed":
        m.document["nodes"][door]["name"] = "RepairedDoor"
        parent = m.node("Hinge", children=[door])
        m.document["nodes"][rig]["children"][0] = parent
    elif variant != "original":
        raise ValueError(variant)
    return m.glb()


def stage_import_model():
    m = Model()
    m.document["extensionsUsed"] = ["KHR_materials_unlit"]
    # Distinct colors and non-overlapping interiors make every imported
    # primitive independently measurable instead of counting red pixels.
    def tile(name, color, position):
        mesh = m.quad(m.material(name + "Paint", color))
        return m.node(name, mesh, translation=position, scale=[0.4, 0.4, 1])

    a = tile("A", [1, 0, 0, 1], [0, 0, 0])
    b = tile("B", [0, 1, 0, 1], [-2, 0, 0])
    c = tile("C", [0, 0, 1, 1], [2, 0, 0])
    d = tile("D", [1, 1, 0, 1], [0, 2, 0])
    child = tile("Child", [1, 0, 1, 1], [0, 0, 0])
    parent = m.node("DescendantOnly", children=[child], translation=[0, -2, 0])
    perspective = m.add("cameras", {
        "type": "perspective", "perspective": {"yfov": math.pi / 3, "znear": 0.1},
    })
    ortho = m.add("cameras", {
        "type": "orthographic", "orthographic": {"xmag": 2, "ymag": 2,
                                                 "znear": 0.1, "zfar": 200},
    })
    p = m.node("Perspective", camera=perspective)
    o = m.node("Ortho", camera=ortho)
    cameras = m.node("CameraParent", children=[p, o], translation=[0, 0, 7])
    m.document["scenes"] = [{"name": "Main", "nodes": [a, b, c, d, parent, cameras]}]
    m.document["scene"] = 0
    m.clip("Coupled", [a, b], "translation", [0, 0, 0, 1, 0, 0])
    # The two coupled roots have different rest positions. A shared sampler
    # would collapse both onto A at the start, concealing a missing draw.
    coupled = m.document["animations"][-1]
    coupled["samplers"].append({
        "input": coupled["samplers"][0]["input"],
        "output": m.floats([-2, 0, 0, -1, 0, 0], "VEC3"),
        "interpolation": "LINEAR",
    })
    coupled["channels"][1]["sampler"] = 1
    m.clip("Independent", [d], "translation", [0, 2, 0, 0, 3, 0])
    m.clip("ChildOnly", [child], "translation", [0, 0, 0, 1, 0, 0])
    m.clip("CameraMotion", [cameras], "translation", [0, 0, 7, 0, 0, 8])
    return m.glb()


def assets():
    return {
        "assets/models/static-multimaterial.glb": static_model(),
        "assets/models/articulated-rigid.glb": articulated_model(),
        "assets/models/stage-import.glb": stage_import_model(),
        "assets/images/paint.png": stripes((255, 0, 0), (0, 255, 0)),
        "assets/images/paint-fr.png": stripes((0, 0, 255), (255, 255, 0)),
        "assets/images/transparent-green.png": png([[(0, 255, 0, 192)] * 4] * 4, True),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    for name, content in assets().items():
        path = ROOT / name
        if args.check:
            if not path.is_file() or path.read_bytes() != content:
                raise SystemExit(f"Generated asset differs: {name}")
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)


if __name__ == "__main__":
    main()
