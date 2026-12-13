"""Native validation, binding repair, Stage import and package closure of Model Reference."""
import json
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile


def witness(cli, source, project, package_export):
    generator = runpy.run_path(str(source / "generate-assets.py"))
    subprocess.run([sys.executable, str(source / "generate-assets.py"), "--check"], check=True)
    shutil.copytree(source, project, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
    env = {**os.environ, "NOVELTEA_NO_DAEMON": "1"}

    def call(*args, expected=0):
        result = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(project),
                                 *map(str, args)], env=env, capture_output=True, text=True,
                                timeout=90)
        assert result.returncode == expected, (args, result.stdout, result.stderr)
        response = json.loads(result.stdout)
        assert response["success"] == (expected == 0), response
        return response

    def rejected(code, *args):
        response = call(*args, expected=4)
        assert code in {item["code"] for item in response["diagnostics"]}, response
        return response

    def inspect(asset):
        return call("asset", "inspect", asset)["model"]

    def binding(model, key):
        return next(b for b in model["bindings"] if b["bindingKey"] == key)

    call("validate")
    static = inspect("static-multimaterial")
    assert static["defaultScene"] is None
    assert len(static["scenes"]) == 2
    assert "model.unlit_fallback" in {
        d["code"] for d in call("asset", "inspect", "static-multimaterial")["diagnostics"]
    }
    asset = "articulated-rigid"
    glb = project / "assets/models/articulated-rigid.glb"
    record = project / "records/assets/articulated-rigid.yaml"
    initial = record.read_text()
    model = inspect(asset)
    initial_index = binding(model, "door-node")["resolvedIndex"]
    glb.write_bytes(generator["articulated_model"]("reordered"))
    reordered = inspect(asset)
    assert reordered["sourceRevision"] != model["sourceRevision"]
    assert binding(reordered, "door-node")["resolvedIndex"] != initial_index
    call("validate")

    glb.write_bytes(generator["articulated_model"]())
    model = inspect(asset)
    ordinal = {"bindingKey": "open-left", "kind": "clip",
               "clip": {"name": "Open", "occurrence": 0},
               "sourceRevision": model["sourceRevision"]}
    record.write_text(initial + "    - " + json.dumps(ordinal) + "\n")
    assert "resolvedIndex" in binding(inspect(asset), "open-left")
    glb.write_bytes(generator["articulated_model"]("swapped-open"))
    stale = rejected("model.binding_stale", "asset", "inspect", asset)
    assert "resolvedIndex" not in binding(stale["model"], "open-left")
    rejected("model.binding_stale", "validate")
    record.write_text(initial)

    glb.write_bytes(generator["articulated_model"]("renamed"))
    call("asset", "inspect", asset, expected=4)
    record.write_text(initial.replace("{name: Rig}, {name: Door}",
                                      "{name: Rig}, {name: Hinge}, {name: RepairedDoor}"))
    assert "resolvedIndex" in binding(inspect(asset), "door-node")
    call("validate")
    record.write_text(initial)
    glb.write_bytes(generator["articulated_model"]())

    base = ("stage", "import-gltf", "stage-import")
    rejected("model.import_split_clip", *base, "invalid-split", "--scene", "Main",
             "--mode", "selected", "--node", 0, "--dry-run")
    plan = call(*base, "generated-stage", "--scene", "Main", "--dry-run")
    destination = project / "records/stages/generated-stage.yaml"
    assert not destination.exists()
    imported = call(*base, "generated-stage", "--scene", "Main")
    assert imported["stage"] == plan["stage"]
    assert imported["modelBindings"] == plan["modelBindings"]
    nodes = imported["stage"]["data"]["nodes"]
    roots = {tuple(node["model"]["roots"]): node for node in nodes if "model" in node}
    for names, mode in [(("A", "B"), "model-owned"), (("C",), "stage-owned"),
                        (("D",), "model-owned"), (("DescendantOnly",), "stage-owned")]:
        assert roots[names]["model"]["rootTransformMode"] == mode, roots
    assert roots[("C",)]["transform"]["position"] == [2, 0, 0]
    assert roots[("D",)]["transform"]["position"] == [0, 0, 0]
    cameras = [node for node in nodes if "camera" in node]
    assert cameras[0]["camera"]["far"] == 1000
    assert cameras[1]["camera"]["verticalSize"] == 4
    assert {"model.import_camera_far", "model.import_camera_aspect",
            "model.import_still_camera"} <= {d["code"] for d in imported["diagnostics"]}
    before = destination.read_bytes()
    rejected("model.import_stage_exists", *base, "generated-stage", "--scene", "Main")
    assert destination.read_bytes() == before
    call("validate")
    # Negative source witnesses live only in the disposable Project. Restore
    # the exact bytes even if a future validation unexpectedly admits one.
    static_path = project / "assets/models/static-multimaterial.glb"
    original = static_path.read_bytes()
    json_size = struct.unpack_from("<I", original, 12)[0]
    document = json.loads(original[20:20 + json_size])
    binary_chunk = original[20 + json_size:]

    def mutate_source(mutate):
        changed = json.loads(json.dumps(document))
        mutate(changed)
        encoded = json.dumps(changed, separators=(",", ":")).encode()
        encoded += b" " * (-len(encoded) % 4)
        body = struct.pack("<II", len(encoded), 0x4E4F534A) + encoded + binary_chunk
        static_path.write_bytes(struct.pack("<III", 0x46546C67, 2, 12 + len(body)) + body)
        rejected("model.invalid_source", "asset", "inspect", "static-multimaterial")

    try:
        static_path.write_bytes(original[:len(original) // 2])
        rejected("model.invalid_source", "asset", "inspect", "static-multimaterial")
        mutate_source(lambda doc: doc.update(skins=[{"joints": [0]}]))
        mutate_source(lambda doc: doc["meshes"][0]["primitives"][0].update(
            targets=[{"POSITION": 0}]))
        mutate_source(lambda doc: doc["extensionsUsed"].append("KHR_draco_mesh_compression"))
        mutate_source(lambda doc: doc["meshes"][0]["primitives"][0].update(mode=1))
    finally:
        static_path.write_bytes(original)
    stage = project / "records/stages/articulated-rigid.yaml"
    original_stage = stage.read_text()
    try:
        stage.write_text(original_stage.replace("clip: slide, clock: gameplay",
                                                "clip: slide, clock: ambient"))
        rejected("model.ambient_tracked_region", "validate")
        stage.write_text(original_stage.replace("        clips:\n",
                                                "        excludedClips: [slide]\n        clips:\n"))
        rejected("model.clip_unavailable", "validate")
    finally:
        stage.write_text(original_stage)
    call("validate")
    if package_export:
        package = project.parent / "fixture.ntpkg"
        call("package", "export", "--output", package)
        with ZipFile(package) as archive:
            features = set(json.loads(archive.read("manifest.json"))["required_features"])
            assert {"spatial-3d", "model-3d", "model-3d-ozz"} <= features, features
    print("Model Reference native binding, Stage import and validation checks passed.")


if __name__ == "__main__":
    cli, repo = map(lambda arg: Path(arg).resolve(strict=True), sys.argv[1:3])
    with tempfile.TemporaryDirectory(prefix="nt-model-reference-") as temp:
        witness(cli, repo / "tests/projects/model-reference", Path(temp) / "project",
                "--package" in sys.argv)
