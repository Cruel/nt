"""Certify Controller resource inference through the native Project and package paths."""

import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile


cli, source = (Path(value).resolve() for value in sys.argv[1:3])


def main():
    with TemporaryDirectory(prefix="nt-stage-controller-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def invoke(*args, expected=0):
            result = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root), *map(str, args)],
                text=True, capture_output=True, timeout=120)
            assert result.returncode == expected, (result.returncode, result.stdout, result.stderr)
            return json.loads(result.stdout)

        def script(module, text):
            (root / "records/scripts" / (module + ".yaml")).write_text(
                f"id: {module}\nlabel: {module}\ndata:\n"
                f"  source: {{kind: project-file, path: scripts/{module}.lua}}\n",
                encoding="utf-8")
            (root / "scripts" / (module + ".lua")).write_text(text, encoding="utf-8")

        def image(name):
            record = root / "records/assets" / (name + ".yaml")
            record.write_text(
                (root / "records/assets/white.yaml").read_text(encoding="utf-8").replace("white", name),
                encoding="utf-8")
            shutil.copyfile(root / "assets/images/white.png",
                            root / "assets/images" / (name + ".png"))

        script("controller", 'local helper = import("helper")\nreturn {}\n')
        script("helper", 'return function(ctx) ctx:spawn_sprite({asset = "controller-image"}); '
                         'ctx:spawn_mesh({primitive = "plane"}) end\n')
        for name in ("controller-image", "dynamic-image", "unrelated-image"):
            image(name)
        stage = root / "records/stages/layered.yaml"
        stage.write_text(stage.read_text(encoding="utf-8") +
                         "    - id: controller-root\n"
                         "      controller:\n"
                         "        script: controller\n"
                         "        fixedStepMs: 16\n"
                         "        dependencies:\n"
                         "          assets: [dynamic-image]\n", encoding="utf-8")

        invoke("validate")
        output = Path(temp) / "controller.ntpkg"

        def export():
            invoke("package", "export", "--output", output)
            with ZipFile(output) as package:
                game = json.loads(package.read("game"))
                manifest = json.loads(package.read("manifest.json"))
                paths = set(package.namelist())
            controller = next(node["controller"] for stage in game["stages"]
                              for node in stage["nodes"] if "controller" in node)
            return game, controller, manifest, paths

        if "--package" in sys.argv[3:]:
            game, controller, manifest, paths = export()
            assert controller["inferredDependencies"] == {
                "assets": [{"kind": "asset", "id": "controller-image"}]}
            assert controller["dependencies"] == {
                "assets": [{"kind": "asset", "id": "dynamic-image"}]}
            assert controller["requiresSpatial3D"] is True
            assert manifest["required_features"] == ["spatial-3d"]
            assert game["saveContract"].startswith("sc2:")
            baseline_hash = game["saveContract"]
            assert {"controller", "helper"} <= {s["id"] for s in game["resources"]["scripts"]}
            assert {"assets/images/controller-image.png", "assets/images/dynamic-image.png"} <= paths
            assert "assets/images/unrelated-image.png" not in paths

        helper = root / "scripts/helper.lua"
        helper.write_text('return function(ctx) ctx:spawn_sprite({asset = "absent-image"}) end\n',
                          encoding="utf-8")
        rejected = invoke("validate", expected=4)
        assert any("absent-image" in d["message"] for d in rejected["diagnostics"]), rejected

        # Primitive-only spawning derives a feature without manufacturing an Asset ID.
        helper.write_text('return function(ctx) ctx:spawn_mesh({primitive = "box"}) end\n',
                          encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            game, controller, manifest, paths = export()
            assert "inferredDependencies" not in controller
            assert controller["requiresSpatial3D"] is True
            assert manifest["required_features"] == ["spatial-3d"]
            assert "assets/images/controller-image.png" not in paths
            assert "assets/images/dynamic-image.png" in paths
            assert game["saveContract"] != baseline_hash

        # Transient Colliders and spawned Canvas Compositions add no feature, even through a helper.
        compositions = root / "records/compositions"
        compositions.mkdir(exist_ok=True)
        (compositions / "barrier.yaml").write_text(
            "id: barrier\nlabel: Barrier\ndata:\n  nodes:\n    - id: post\n      colliders:\n"
            "        - {id: post, shape: {kind: circle, radius: 8}}\n", encoding="utf-8")
        helper.write_text('return function(ctx)\n'
                          '  ctx:spawn_collider({id = "wall", shape = "rectangle", size = {x = 4, y = 4}})\n'
                          '  ctx:spawn_composition({composition = "barrier"})\nend\n',
                          encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            game, controller, manifest, _ = export()
            assert controller["inferredDependencies"] == {
                "compositions": [{"kind": "composition", "id": "barrier"}]}
            assert "requiresSpatial3D" not in controller
            assert manifest.get("required_features", []) == []
            assert any(composition["id"] == "barrier" for composition in game["compositions"])

        helper.write_text("return {}\n", encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            _, controller, manifest, paths = export()
            assert "inferredDependencies" not in controller
            assert "requiresSpatial3D" not in controller
            assert "spatial-3d" not in manifest.get("required_features", [])
            assert "assets/images/controller-image.png" not in paths
            assert "assets/images/dynamic-image.png" in paths

        # A Model with no authored occurrence must derive the feature closure
        # and include its bound Image plus its literal/explicit roots. Exercise
        # Ozz when that optional converter is present in this build.
        animated = "--model-ozz" in sys.argv[3:]
        model_features = {"spatial-3d", "model-3d"}
        if animated:
            model_features.add("model-3d-ozz")
        image("binding-image")
        model_path = root / "assets/models/door.glb"
        model_path.parent.mkdir(parents=True, exist_ok=True)
        png = (root / "assets/images/white.png").read_bytes()
        payload = struct.pack("<23f", 0, 0, 0, 1, 0, 0, 0, 1, 0,
                              0, 0, 1, 0, 0, 1,
                              0, 1, 0, 0, 0, 1, 0, 0) + png
        gltf = {
            "asset": {"version": "2.0"}, "scene": 0,
            "scenes": [{"name": "Main", "nodes": [0]}],
            "nodes": [{"name": "Door", "mesh": 0, "children": [1]}, {"name": "Knob"}],
            "buffers": [{"byteLength": len(payload)}],
            "bufferViews": [{"buffer": 0, "byteLength": 36},
                            {"buffer": 0, "byteOffset": 36, "byteLength": 24},
                            {"buffer": 0, "byteOffset": 60, "byteLength": 8},
                            {"buffer": 0, "byteOffset": 68, "byteLength": 24},
                            {"buffer": 0, "byteOffset": 92, "byteLength": len(png)}],
            "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                           "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                          {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"},
                          {"bufferView": 2, "componentType": 5126, "count": 2,
                           "type": "SCALAR", "min": [0], "max": [1]},
                          {"bufferView": 3, "componentType": 5126, "count": 2, "type": "VEC3"}],
            "images": [{"bufferView": 4, "mimeType": "image/png"}],
            "textures": [{"source": 0}],
            "materials": [{"name": "Paint", "pbrMetallicRoughness": {
                "baseColorTexture": {"index": 0}}}],
            "meshes": [{"extras": {"targetNames": ["flex"]},
                        "primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1},
                                        "targets": [{"POSITION": 0}], "material": 0}]}],
            "animations": [{"name": "Open", "samplers": [{"input": 2, "output": 3}],
                            "channels": [{"sampler": 0, "target": {
                                "node": 0, "path": "translation"}}]}],
        }
        if not animated:
            del gltf["animations"]
        payload += b"\x00" * (-len(payload) % 4)
        header = json.dumps(gltf).encode("utf-8")
        header += b" " * (-len(header) % 4)
        chunks = (struct.pack("<II", len(header), 0x4e4f534a) + header
                  + struct.pack("<II", len(payload), 0x004e4942) + payload)
        model_path.write_bytes(struct.pack("<III", 0x46546c67, 2, 12 + len(chunks)) + chunks)
        (root / "records/assets/door.yaml").write_text("""id: door
label: Door
data:
  kind: model
  source: {type: project-file, path: assets/models/door.glb}
  mimeType: model/gltf-binary
  extension: .glb
  imageMetadata: null
  modelBindings:
    - {bindingKey: door-node, kind: node, scene: {name: Main}, path: [{name: Door}]}
    - {bindingKey: paint, kind: material, sourceMaterial: {name: Paint}, textureOverrides: {baseColor: binding-image}}
""", encoding="utf-8")
        helper.write_text('return function(ctx) ctx:spawn_model({asset="door", '
                          'scene="Main", roots={"door-node"}, '
                          'textureOverrides={paint={baseColor="controller-image"}}}) end\n',
                          encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            game, controller, manifest, paths = export()
            assert controller["inferredDependencies"] == {
                "assets": [{"kind": "asset", "id": "controller-image"}],
                "models": [{"kind": "asset", "id": "door"}]}
            assert set(manifest["required_features"]) == model_features
            asset = next(asset for asset in game["resources"]["assets"] if asset["id"] == "door")
            assert asset["modelSpawn"]["sourceRevision"] == invoke("asset", "inspect", "door")["model"]["sourceRevision"]
            scene = asset["modelSpawn"]["scenes"][0]
            assert scene["model"]["activeNodeCount"] == 2
            assert {entry["node"]: entry.get("mesh") for entry in scene["nodeMaterials"]} == {
                0: 0, 1: None}
            assert scene["model"]["playbackCatalog"]["morphKeys"]["flex"] == [
                {"node": 0, "target": 0}]
            assert scene["rootKeys"]["door-node"] == 0 and scene["textureKeys"]["paint"] == 0
            assert scene["model"]["textures"] == [{"slot": 0, "channel": "baseColor", "image": {
                "kind": "asset", "id": "binding-image"}}]
            assert {"assets/.prepared-models/door/model.ntpm",
                    "assets/images/binding-image.png", "assets/images/controller-image.png"} <= paths
            assert "assets/images/unrelated-image.png" not in paths
        # Dynamic IDs require explicit declarations, and the Model is still
        # included when there are no literal Model occurrences.
        stage.write_text(stage.read_text(encoding="utf-8").replace(
            "          assets: [dynamic-image]\n",
            "          assets: [dynamic-image]\n          models: [door]\n"), encoding="utf-8")
        helper.write_text('return function(ctx, id) ctx:spawn_model({asset=id}) end\n',
                          encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            _, controller, manifest, paths = export()
            assert "inferredDependencies" not in controller
            assert controller["dependencies"]["models"] == [{"kind": "asset", "id": "door"}]
            assert set(manifest["required_features"]) == model_features
            assert "assets/.prepared-models/door/model.ntpm" in paths
            assert "assets/images/binding-image.png" in paths
            assert "assets/images/controller-image.png" not in paths


if __name__ == "__main__":
    main()
