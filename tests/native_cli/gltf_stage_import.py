"""One-time Model Stage import, durable selectors, cameras and rendered framing."""
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile

from focused_render import decode_png


cli, repo = map(lambda value: Path(value).resolve(), sys.argv[1:3])
render = "--render" in sys.argv
package_export = "--package" in sys.argv


def glb(document, payload):
    encoded = json.dumps(document).encode()
    encoded += b" " * (-len(encoded) % 4)
    payload += b"\0" * (-len(payload) % 4)
    chunks = struct.pack("<II", len(encoded), 0x4E4F534A) + encoded
    chunks += struct.pack("<II", len(payload), 0x004E4942) + payload
    return struct.pack("<III", 0x46546C67, 2, 12 + len(chunks)) + chunks


def witness(root):
    project = root / "project"
    shutil.copytree(repo / "tests/projects/spatial-reference-a", project,
                    ignore=shutil.ignore_patterns(".noveltea"))
    env = {**os.environ, "NOVELTEA_NO_DAEMON": "1", "LIBGL_ALWAYS_SOFTWARE": "1"}

    def call(*args, expected=0):
        result = subprocess.run([str(cli), "--json", "--no-daemon", "--project", str(project),
                                 *map(str, args)], env=env, capture_output=True, text=True,
                                timeout=90)
        assert result.returncode == expected, (args, result.stdout, result.stderr)
        response = json.loads(result.stdout)
        assert response["success"] == (expected == 0), response
        return response

    def rejected(code, *args):
        response = call(*args, expected=4)
        assert code in {item["code"] for item in response["diagnostics"]}, response

    positions = struct.pack("<9f", -1, -1, 0, 1, -1, 0, 0, 1, 0)
    times = struct.pack("<2f", 0, 1)
    translations = struct.pack("<6f", 10, 0, 0, 12, 0, 0)
    payload = positions + times + translations
    nodes = [
        {"name": "A", "mesh": 0, "translation": [10, 0, 0]},
        {"name": "B", "mesh": 0},
        {"name": "C", "mesh": 0, "translation": [2, 0, 0]},
        {"name": "DescendantOnly", "children": [4], "translation": [3, 0, 0]},
        {"name": "Child", "mesh": 0},
        {"name": "Sheared", "mesh": 0,
         "matrix": [1, 0, 0, 0, .5, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1], "children": [6]},
        {"name": "ShearedChild", "mesh": 0},
        {"name": "SingleAnimated", "mesh": 0, "translation": [10, 0, 0]},
        {"name": "Parent", "translation": [2, 3, 4], "scale": [2, 2, 2], "children": [9]},
        {"name": "Nested", "translation": [1, 2, 3], "mesh": 0},
        {"name": "CameraParent", "children": [11, 12], "translation": [0, 0, 7]},
        {"name": "Perspective", "camera": 0},
        {"name": "Ortho", "camera": 1},
        {"name": "SecondTriangle", "mesh": 0},
        {"name": "Duplicate", "mesh": 0},
        {"name": "Duplicate", "mesh": 0},
    ]
    roots = [0, 1, 2, 3, 5, 7, 8, 10, 14, 15]
    document = {
        "asset": {"version": "2.0"},
        "scenes": [{"name": "First", "nodes": roots},
                   {"name": "Second", "nodes": [13]}, {"nodes": [13]}],
        "nodes": nodes,
        "buffers": [{"byteLength": len(payload)}],
        "bufferViews": [{"buffer": 0, "byteLength": 36},
                        {"buffer": 0, "byteOffset": 36, "byteLength": 8},
                        {"buffer": 0, "byteOffset": 44, "byteLength": 24}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
             "min": [-1, -1, 0], "max": [1, 1, 0]},
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "SCALAR",
             "min": [0], "max": [1]},
            {"bufferView": 2, "componentType": 5126, "count": 2, "type": "VEC3"},
        ],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
        "cameras": [
            {"type": "perspective", "perspective": {"yfov": math.pi / 3, "znear": .1}},
            {"type": "orthographic", "orthographic": {"xmag": 2, "ymag": 2, "znear": .1,
                                                      "zfar": 200}},
        ],
        "animations": [
            {"name": name, "samplers": [{"input": 1, "output": 2}],
             "channels": [{"sampler": 0, "target": {"node": node, "path": "translation"}}
                          for node in targets]}
            for name, targets in [("Coupled", [0, 1]), ("ChildOnly", [4]), ("Single", [7]),
                                  ("Ancestor", [8]), ("CameraMotion", [10])]
        ],
    }
    file = root / "witness.glb"
    file.write_bytes(glb(document, payload))
    imported = call("asset", "import", file)["assets"][0]
    asset = imported["assetId"]
    inspected = call("asset", "inspect", asset)
    revision = inspected["model"]["sourceRevision"]
    record = inspected["record"]

    def editor_operation(operation, **fields):
        response = subprocess.run(
            [str(cli), "__editor-native", operation],
            input=json.dumps({"projectRoot": str(project), "record": record, **fields}),
            env=env, capture_output=True, text=True, timeout=90,
        )
        assert response.returncode == 0, response.stderr
        return json.loads(response.stdout)

    editor_metadata = editor_operation("inspect-model-asset")
    assert editor_metadata["ok"] and editor_metadata["model"] == inspected["model"]
    assert editor_metadata["model"]["defaultScene"] is None
    request = {"assetId": asset, "stageId": "editor-stage", "scene": "First",
               "sourceRevision": revision, "mode": "selected", "selectedNodes": [0, 1],
               "excludedClips": [], "importCameras": False}
    rejected_plan = editor_operation("plan-model-stage-import", request=request,
                                     resolution={"width": 1920, "height": 1080})
    assert not rejected_plan["ok"]
    assert rejected_plan["diagnostics"][0]["code"] == "model.import_split_clip"
    request["excludedClips"] = [0]
    accepted_plan = editor_operation("plan-model-stage-import", request=request,
                                     resolution={"width": 1920, "height": 1080})
    assert accepted_plan["ok"], accepted_plan
    normalized = accepted_plan["fields"]["normalizedStage"]
    assert normalized["id"] == "editor-stage"
    assert normalized["data"]["nodes"][0]["model"]["asset"]["$ref"]["id"] == asset
    assert normalized["data"]["nodes"][0]["model"]["excludedClips"] == ["Coupled"]
    assert not (project / "records/stages/editor-stage.yaml").exists()
    assert call("asset", "inspect", asset)["record"] == record
    base = ("stage", "import-gltf", asset)
    rejected("model.scene_selection", *base, "ambiguous", "--dry-run")
    rejected("model.import_split_clip", *base, "split", "--scene", "First",
             "--mode", "selected", "--node", 0, "--dry-run")
    rejected("model.roots_overlap", *base, "overlap", "--scene", "First",
             "--mode", "selected", "--node", 3, "--node", 4, "--dry-run")
    rejected("model.import_ancestor_matrix", *base, "shear-parent", "--scene", "First",
             "--mode", "selected", "--node", 6, "--dry-run")
    rejected("model.import_split_clip", *base, "nested-rejected", "--scene", "First",
             "--mode", "selected", "--node", 9, "--dry-run")
    rejected("model.source_revision", *base, "stale", "--scene", "First",
             "--mode", "selected", "--node", 9, "--source-revision", "invalid")
    plan = call(*base, "top", "--scene", "First", "--dry-run")
    assert not (project / "records/stages/top.yaml").exists()
    top = call(*base, "top", "--scene", "First")
    assert top["stage"] == plan["stage"]
    assert top["modelBindings"] == plan["modelBindings"]
    def check_lights(result):
        lights = [n for n in result["stage"]["data"]["nodes"] if "light" in n]
        assert [n["id"] for n in lights] == ["default-ambient-light", "default-key-light"]
        ambient, key = lights
        assert ambient["light"]["kind"] == "hemisphere"
        assert ambient["light"]["skyColor"] == "#b8d0ff"
        assert ambient["light"]["groundColor"] == "#38322e"
        assert abs(ambient["light"]["intensity"] - .65) < 1e-6
        assert key["light"]["kind"] == "directional"
        assert key["light"]["color"] == "#fff6e8"
        assert abs(key["light"]["intensity"] - 1.8) < 1e-6
        assert key["light"]["castShadows"] is False
        assert key["transform"]["rotationDeg"] == [-35, -45, 0]
    check_lights(top)
    model_nodes = [n for n in top["stage"]["data"]["nodes"] if "model" in n]
    by_roots = {tuple(n["model"]["roots"]): n for n in model_nodes}
    assert by_roots[("A", "B")]["model"]["rootTransformMode"] == "model-owned"
    assert by_roots[("A", "B")]["transform"]["position"] == [0, 0, 0]
    assert by_roots[("C",)]["model"]["rootTransformMode"] == "stage-owned"
    assert by_roots[("C",)]["transform"]["position"] == [2, 0, 0]
    assert by_roots[("DescendantOnly",)]["model"]["rootTransformMode"] == "stage-owned"
    assert by_roots[("Sheared",)]["model"]["rootTransformMode"] == "model-owned"
    assert by_roots[("SingleAnimated",)]["model"]["rootTransformMode"] == "model-owned"
    assert by_roots[("SingleAnimated",)]["transform"]["position"] == [0, 0, 0]
    assert sum(len(key) for key in by_roots) == len(roots)
    duplicates = [binding for binding in top["modelBindings"] if binding["kind"] == "node"]
    assert len(duplicates) == 2 and all(b["sourceRevision"] == revision for b in duplicates)
    cameras = [n for n in top["stage"]["data"]["nodes"] if "camera" in n]
    assert cameras[0]["camera"]["far"] == 1000
    assert cameras[1]["camera"]["verticalSize"] == 4
    assert cameras[0]["transform"]["position"] == [0, 0, 7]
    codes = {d["code"] for d in top["diagnostics"]}
    assert {"model.import_camera_far", "model.import_camera_aspect",
            "model.import_still_camera"} <= codes
    assert top["stage"]["data"]["outputs"][0]["camera"]["terminal"] == [cameras[0]["id"]]
    before = (project / "records/stages/top.yaml").read_bytes()
    rejected("model.import_stage_exists", *base, "top", "--scene", "First")
    assert (project / "records/stages/top.yaml").read_bytes() == before
    nested = call(*base, "nested", "--scene", "First", "--mode", "selected", "--node", 9,
                  "--exclude-clip", 3, "--no-cameras", "--no-default-lights",
                  "--source-revision", revision)
    assert not any("light" in n for n in nested["stage"]["data"]["nodes"])
    node = nested["stage"]["data"]["nodes"][0]
    assert node["transform"]["position"] == [4, 7, 10]
    assert node["transform"]["scale"] == [2, 2, 2]
    assert node["model"]["rootTransformMode"] == "stage-owned"
    assert node["model"]["excludedClips"] == ["Ancestor"]
    selected = call(*base, "split-accepted", "--scene", "First", "--mode", "selected",
                    "--node", 0, "--node", 1, "--exclude-clip", 0, "--camera", 12,
                    "--source-revision", revision)
    assert all(n["model"]["excludedClips"] == ["Coupled"]
               for n in selected["stage"]["data"]["nodes"] if "model" in n)
    assert selected["stage"]["data"]["outputs"][0]["camera"]["terminal"] == ["camera-2"]
    check_lights(selected)
    whole = call(*base, "whole", "--scene", "Second", "--mode", "whole-scene")
    assert len(whole["stage"]["data"]["nodes"]) == 4
    check_lights(whole)
    for mode, args in (("top-level", ()), ("whole-scene", ()), ("selected", ("--node", 0))):
        unlit = call(*base, "unlit-" + mode, "--scene", "First", "--mode", mode,
                     *args, "--exclude-clip", 0, "--no-default-lights", "--dry-run")
        assert not any("light" in n for n in unlit["stage"]["data"]["nodes"])
    assert whole["stage"]["data"]["nodes"][0]["model"]["rootTransformMode"] == "model-owned"
    ordinal = call(*base, "unnamed-scene", "--scene-index", 2, "--source-revision", revision,
                   "--mode", "whole-scene")
    assert ordinal["stage"]["data"]["nodes"][0]["model"]["sceneOrdinal"] == {
        "index": 2, "sourceRevision": revision}
    rejected("model.source_revision", *base, "stale-ordinal", "--scene-index", 2,
             "--source-revision", "invalid", "--dry-run")
    call("validate")
    if render:
        for stage_id in ("whole", "nested"):
            output = root / (stage_id + ".png")
            call("render", "stage", stage_id, "--output", output, "--width", 320,
                 "--backend", "software")
            width, height, pixels = decode_png(output)
            assert width == 320 and height > 0
            assert sum(pixels[i:i+4] != pixels[:4] for i in range(0, len(pixels), 4)) > 100
    if package_export:
        # Only the static second scene is reachable, but its shared physical
        # Model Asset contains clips in the first scene.
        room = project / "records/rooms/hall.yaml"
        text = room.read_text()
        room.write_text(text.replace("  stages:\n", "  stages:\n    - {slotId: imported, stage: whole}\n"))
        package = root / "static-subtree.ntpkg"
        call("package", "export", "--output", package)
        with ZipFile(package) as archive:
            features = json.loads(archive.read("manifest.json"))["required_features"]
            assert {"model-3d", "model-3d-ozz", "spatial-3d"} <= set(features), features


with tempfile.TemporaryDirectory(prefix="nt-gltf-stage-import-") as temp:
    witness(Path(temp))
