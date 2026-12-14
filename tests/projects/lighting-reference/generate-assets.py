"""Generate deterministic source assets for Lighting Reference (no external tooling)."""
import argparse
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parent
helpers = runpy.run_path(str(ROOT.parent / "model-reference/generate-assets.py"))
Model, png, stripes = (helpers[name] for name in ("Model", "png", "stripes"))


def grid():
    model = Model()
    model.document["asset"]["generator"] = "NovelTea Lighting Reference"
    model.document["extensionsUsed"] = ["KHR_materials_emissive_strength"]
    white = [1, 1, 1, 1]
    albedo = model.texture(stripes((220, 20, 20), (20, 220, 20)))
    mr = model.texture(stripes((255, 45, 0), (255, 220, 255)))
    normal = model.texture(stripes((64, 128, 238), (192, 128, 238)))
    ao = model.texture(stripes((0, 255, 255), (255, 255, 255)))
    emissive = model.texture(stripes((255, 0, 0), (0, 255, 0)))
    mask = model.texture(stripes((255, 220, 0, 0), (255, 220, 0, 255), True))
    roots = []

    def tile(name, x, y, *, color=white, base=None, metallic=0, roughness=.7,
             extra=None, tangent=False, scale=(.9, .9, 1), alpha="OPAQUE",
             rotation=None, double_sided=False, unlit=False):
        index = model.material(name, color, alpha=alpha, texture=base,
                               double_sided=double_sided, unlit=unlit)
        material = model.document["materials"][index]
        material["pbrMetallicRoughness"].update(
            metallicFactor=metallic, roughnessFactor=roughness)
        if extra:
            material.update(extra)
        mesh = model.quad(index)
        attrs = model.document["meshes"][mesh]["primitives"][0]["attributes"]
        attrs["NORMAL"] = model.floats([0, 0, 1] * 6, "VEC3")
        if tangent:
            attrs["TANGENT"] = model.floats([1, 0, 0, -1] * 6, "VEC4")
        fields = {"translation": [x, y, 0], "scale": list(scale)}
        if rotation:
            fields["rotation"] = rotation
        node = model.node(name, mesh, **fields)
        roots.append(node)
        return mesh

    tile("Albedo", -6, 3, base=albedo)
    ramp = tile("MetalRough", -2, 3, metallic=1, roughness=1)
    material_index = model.document["meshes"][ramp]["primitives"][0]["material"]
    model.document["materials"][material_index]["pbrMetallicRoughness"]["metallicRoughnessTexture"] = {"index": mr}
    tile("AuthoredTangent", 2, 3, extra={"normalTexture": {"index": normal}}, tangent=True)
    tile("GeneratedTangent", 6, 3, extra={"normalTexture": {"index": normal}})
    tile("Occlusion", -6, 0, extra={"occlusionTexture": {"index": ao}})
    tile("Emission", -2, 0, color=[0, 0, 0, 1], extra={
        "emissiveTexture": {"index": emissive}, "emissiveFactor": [.4, .4, .4],
        "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 2}}})
    mask_mesh = tile("Mask", 2, 0, base=mask, alpha="MASK")
    blend_mesh = tile("Blend", 6, 0, color=[1, 0, 0, .5], alpha="BLEND")
    tile("Ordinary", -6, -3, color=[.2, .6, .2, 1])
    tile("Mirrored", -2, -3, color=[.2, .6, .2, 1], scale=(-.9, .9, 1))
    tile("DoubleSided", 2, -3, color=[.2, .6, .8, 1], rotation=[0, 1, 0, 0],
         double_sided=True)
    white_mesh = tile("White", 6, -3)
    model.document["scenes"] = [
        {"name": "PBR", "nodes": roots},
        {"name": "Mask", "nodes": [model.node("MaskCaster", mask_mesh)]},
        {"name": "Blend", "nodes": [model.node("BlendNonCaster", blend_mesh),
                                   model.node("OutsideCaster", white_mesh, translation=[1000, 0, 0])]},
        {"name": "BlendOnly", "nodes": [model.node("BlendOnly", blend_mesh)]},
        {"name": "Custom", "nodes": [model.node("CustomTile", white_mesh)]},
    ]
    model.document["scene"] = 0
    return model.glb()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    assets = {
        ROOT / "assets/models/pbr-grid.glb": grid(),
        ROOT / "assets/images/green.png": png([[(0, 255, 0)] * 4] * 4),
        ROOT / "assets/images/red.png": png([[(255, 0, 0)] * 4] * 4),
    }
    for path, content in assets.items():
        if args.check:
            if not path.is_file() or path.read_bytes() != content:
                raise SystemExit(f"Stale generated asset: {path}")
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)


if __name__ == "__main__":
    main()
