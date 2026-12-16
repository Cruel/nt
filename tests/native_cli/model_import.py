"""Public Model Asset admission, inspection, texture extraction and dependency transactions."""
import base64
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from zipfile import ZipFile

from procedural_vrm_fixtures import generate


binary, repo = map(lambda path: Path(path).resolve(), sys.argv[1:3])
env = {**os.environ, "NOVELTEA_NO_DAEMON": "1"}
compiler_identity = os.environ.get("NOVELTEA_TEST_COMPILER_IDENTITY", "")


def invoke(*args, success=True, json_output=True):
    command = [str(binary)] + (["--json"] if json_output else []) + list(map(str, args))
    result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=60)
    assert (result.returncode == 0) == success, (command, result)
    if json_output:
        assert not result.stderr, result
    else:
        assert all(line.startswith("[warning]") for line in result.stderr.splitlines()), result
    return json.loads(result.stdout) if json_output else result.stdout


def glb(document, payload=b""):
    text = json.dumps(document).encode("utf-8")
    text += b" " * (-len(text) % 4)
    payload += b"\0" * (-len(payload) % 4)
    chunks = struct.pack("<II", len(text), 0x4E4F534A) + text
    if payload:
        chunks += struct.pack("<II", len(payload), 0x004E4942) + payload
    return struct.pack("<III", 0x46546C67, 2, 12 + len(chunks)) + chunks


def scene_document():
    return {
        "asset": {"version": "2.0"},
        "scenes": [{"name": "First", "nodes": [0]}, {"name": "Second", "nodes": [1]}],
        "nodes": [{"name": "Triangle", "mesh": 0}, {"name": "Other"}],
        "buffers": [{"byteLength": 36}],
        "bufferViews": [{"buffer": 0, "byteLength": 36}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                       "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
        "materials": [{"name": "Surface", "pbrMetallicRoughness": {
            "baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 0}},
            "normalTexture": {"index": 0}, "occlusionTexture": {"index": 0},
            "emissiveTexture": {"index": 0}}],
        "textures": [{"source": 0}],
    }


with tempfile.TemporaryDirectory(prefix="noveltea-model-cli-") as directory:
    root = Path(directory)
    project = root / "project"
    invoke("project", "create", project, "--name", "Model Import")

    def command(*args, **kwargs):
        return invoke("--project", project, *args, **kwargs)

    fixtures = root / "vrm-fixtures"
    generate(fixtures)
    for name in ("avatar.vrm", "animation.vrma"):
        result = command("asset", "import", fixtures / name)
        imported = result["assets"][0]
        assert imported["kind"] == "model", imported
        inspection = command("asset", "inspect", imported["assetId"])["model"]
        assert len(inspection["humanoid"]["bones"]) == 15, inspection
        assert inspection["animationOnly"] == (name == "animation.vrma")
        if name == "avatar.vrm":
            assert any(d["code"] == "model.vrm_first_person_ignored" for d in result["diagnostics"])
            assert inspection["meta"]["name"] == "Procedural Avatar"
            assert inspection["meta"]["thumbnailDataUrl"].startswith("data:image/png;base64,")
            assert base64.b64decode(inspection["meta"]["thumbnailDataUrl"].split(",", 1)[1]) == base64.b64decode(
                "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==")
            assert inspection["materials"][0]["mtoon"]["outlineMode"] == "none"
            assert len(inspection["materials"][0]["mtoon"]["textureSlots"]) == 6
            assert inspection["springBones"]["interactionCount"] == 2
            assert len(inspection["constraints"]) == 1
        else:
            assert not inspection["scenes"]
            assert [clip["hasBoneTracks"] for clip in inspection["vrmaClips"]] == [False, False, True]
        assert '"animationOnly"' in command("asset", "inspect", imported["assetId"], json_output=False)

    # Use the existing export-ready spatial fixture rather than relying on
    # the empty starter Project's unrelated runtime prerequisites.
    export_project = root / "vrm-export"
    shutil.copytree(repo / "tests/projects/spatial-reference-a", export_project,
                    ignore=shutil.ignore_patterns(".noveltea"))

    def export_command(*args, **kwargs):
        return invoke("--project", export_project, *args, **kwargs)

    avatar_id = export_command("asset", "import", fixtures / "avatar.vrm")["assets"][0]["assetId"]
    motion_id = export_command("asset", "import", fixtures / "animation.vrma")["assets"][0]["assetId"]
    stage = export_project / "records/stages/vrm-world.yaml"
    stage.write_text(f"""id: vrm-world
label: VRM World
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {{position: [0, 0, 6]}}
      camera: {{projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}}
    - id: avatar
      model: {{asset: {avatar_id}}}
""", encoding="utf-8")
    room = export_project / "records/rooms/hall.yaml"
    room.write_text(room.read_text().replace("  stages:\n", "  stages:\n    - {slotId: vrm, stage: vrm-world}\n"),
                    encoding="utf-8")
    package = root / "vrm.ntpkg"
    if compiler_identity:
        exported = export_command("package", "export", "--output", package)
        attribution = [d for d in exported["diagnostics"] if d["code"] == "model.vrm_attribution"]
        assert len(attribution) == 1 and attribution[0]["severity"] == "info", exported
        assert "Procedural Avatar" in attribution[0]["message"] and "NovelTea" in attribution[0]["message"]
        with ZipFile(package) as archive:
            features = json.loads(archive.read("manifest.json"))["required_features"]
            assert "model-3d-vrm" in features and "model-3d" in features, features
            assert "model-3d-ozz" not in features, features
            assert f"assets/.prepared-models/{avatar_id}/model.ntpm" in archive.namelist()
            assert f"assets/.prepared-models/{motion_id}/model.ntpm" not in archive.namelist()
        base_stage = stage.read_text()
        stage.write_text(base_stage.replace(
            f"model: {{asset: {avatar_id}}}",
            f"""model:
        asset: {avatar_id}
        clips:
          - {{clip: ExpressionStep, clipAsset: {motion_id}, layer: 1}}
          - {{clip: Mixed, clipAsset: {motion_id}, layer: 7}}"""),
            encoding="utf-8")
        animated_package = root / "vrma.ntpkg"
        export_command("validate")
        export_command("package", "export", "--output", animated_package)
        with ZipFile(animated_package) as archive:
            features = json.loads(archive.read("manifest.json"))["required_features"]
            assert "model-3d-vrm" in features and "model-3d-ozz" in features, features
            assert f"assets/.prepared-models/{motion_id}/model.ntpm" in archive.namelist()
        stage.write_text(base_stage, encoding="utf-8")
    else:
        blocked = export_command("package", "export", "--output", package, success=False)
        assert any(d["code"] == "CLI_NATIVE_RUNTIME_COMPILER_UNBOUND" for d in blocked["diagnostics"])
    stage.write_text(stage.read_text().replace(f"asset: {avatar_id}", f"asset: {motion_id}"),
                     encoding="utf-8")
    rejected = export_command("validate", success=False)
    assert any(d["code"] == "model.animation_only_asset" for d in rejected["diagnostics"]), rejected

    # The standalone preset must derive VRM even without a reachable Model Asset.
    # Export also exercises the physical shader-metadata rebuild of the interface.
    (export_project / "records/materials/vrm-standalone.yaml").write_text(
        """id: vrm-standalone
label: Standalone MToon
data:
  base: {kind: preset, preset: engine-3d-mtoon}
  parameters: {}
  textures: {}
""", encoding="utf-8")
    stage.write_text(stage.read_text().replace(
        f"model: {{asset: {motion_id}}}",
        "mesh: {primitive: box, size: [1, 1, 1], materialApplication: {material: vrm-standalone}}"),
        encoding="utf-8")
    if compiler_identity:
        standalone = root / "mtoon.ntpkg"
        export_command("package", "export", "--output", standalone)
        with ZipFile(standalone) as archive:
            features = json.loads(archive.read("manifest.json"))["required_features"]
            assert "model-3d-vrm" in features and "model-3d" in features, features
            assert "model-3d-ozz" not in features, features
            assert f"assets/.prepared-models/{avatar_id}/model.ntpm" not in archive.namelist()
            assert f"assets/.prepared-models/{motion_id}/model.ntpm" not in archive.namelist()

        # Replacing the surface fragment must not discard bindings used by
        # the built-in outline (even though they are absent in reflection).
        shader_dir = export_project / "shaders"
        shader_dir.mkdir(exist_ok=True)
        (shader_dir / "custom-mtoon.fs.sc").write_text(
            """$input v_texcoord0, v_color0, v_worldPos, v_worldNormal, v_worldTangent
#include "bgfx_shader.sh"
#define NOVELTEA_3D_UNLIT
#include "world/noveltea_3d_lighting.sc"
uniform vec4 u_baseColorFactor;
void main()
{
    gl_FragColor = noveltea_3d_output(u_baseColorFactor.rgb, u_baseColorFactor.a);
}
""", encoding="utf-8")
        material = export_project / "records/materials/vrm-standalone.yaml"
        material.write_text(
            material.read_text().replace(
                "  parameters: {}",
                """  shader:
    fragment: {kind: project, path: shaders/custom-mtoon.fs.sc}
  parameters:
    u_mtoonPipeline: {value: [0, 0, 1, 0.1]}
    u_mtoonOutlineColor: {value: [0, 0, 1, 0]}"""),
            encoding="utf-8")
        custom_package = root / "custom-mtoon.ntpkg"
        export_command("package", "export", "--output", custom_package)
        with ZipFile(custom_package) as archive:
            metadata = json.loads(archive.read("shader-materials.json"))
            custom = metadata["materials"]["vrm-standalone"]
            shader = metadata["shaders"][custom["shader"]]
            assert custom["uniforms"]["u_mtoonPipeline"] == [0, 0, 1, 0.1]
            assert shader["uniforms"]["u_mtoonOutlineColor"]["type"] == "vec4"
            assert shader["samplers"]["s_mtoonOutlineWidth"]["stage"] == 9
            assert shader["samplers"]["s_mtoonUvMask"]["stage"] == 10
            assert "model-3d-vrm" in json.loads(archive.read("manifest.json"))["required_features"]

    image = (repo / "tests/projects/feature-lab/assets/images/ui-pattern.png").read_bytes()
    positions = struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
    document = scene_document()
    document["images"] = [{"bufferView": 1, "mimeType": "image/png"}]
    document["bufferViews"].append({"buffer": 0, "byteOffset": len(positions),
                                    "byteLength": len(image)})
    document["buffers"][0]["byteLength"] = len(positions) + len(image)
    embedded = root / "embedded.glb"
    embedded.write_bytes(glb(document, positions + image))

    initial = command("asset", "import", embedded)
    assert len(initial["assets"]) == 1, initial
    model = initial["assets"][0]
    assert model["kind"] == "model", model
    source_path = project / model["projectRelativePath"]
    inspected = command("asset", "inspect", model["assetId"])
    metadata = inspected["model"]
    assert metadata["defaultScene"] is None and len(metadata["scenes"]) == 2, metadata
    assert metadata["nodes"][0]["localBounds"] == {"min": [0, 0, 0], "max": [1, 1, 0]}
    assert metadata["materials"][0]["baseColorTexture"]["colorSpace"] == "srgb"
    channels = ("baseColor", "metallicRoughness", "normal", "occlusion", "emissive")
    for channel in channels:
        assert metadata["materials"][0][channel + "Texture"]["colorSpace"] == (
            "srgb" if channel in ("baseColor", "emissive") else "linear")
    assert '"defaultScene": null' in command("asset", "inspect", model["assetId"], json_output=False)

    record = project / "records/assets" / (model["assetId"] + ".yaml")
    before = record.read_bytes()
    private_image = root / "editor-extracted.png"
    private_request = {
        "projectRoot": str(project), "record": inspected["record"],
        "output": str(private_image), "sourceRevision": metadata["sourceRevision"],
        "material": 0,
    }
    response = subprocess.run(
        [str(binary), "__editor-native", "extract-model-texture"],
        input=json.dumps(private_request), env=env, capture_output=True, text=True, timeout=60,
    )
    assert response.returncode == 0, response.stderr
    assert json.loads(response.stdout)["mimeType"] == "image/png"
    assert private_image.read_bytes() == image and record.read_bytes() == before
    private_image.unlink()
    private_request["sourceRevision"] = "sha256:" + "0" * 64
    response = subprocess.run(
        [str(binary), "__editor-native", "extract-model-texture"],
        input=json.dumps(private_request), env=env, capture_output=True, text=True, timeout=60,
    )
    assert response.returncode != 0 and not private_image.exists()
    planned = command("asset", "import", source_path, "--extract-textures", "--dry-run")
    assert len(planned["assets"]) == 2 and record.read_bytes() == before
    assert not (project / next(asset["projectRelativePath"] for asset in planned["assets"]
                               if asset["kind"] == "image")).exists()
    extracted = command("asset", "import", source_path, "--extract-textures")
    assert len(extracted["assets"]) == 2, extracted
    linked = command("asset", "inspect", model["assetId"])["model"]["bindings"]
    assert len(linked) == 1 and linked[0]["resolvedIndex"] == 0, linked
    image_id = linked[0]["textureOverrides"]["baseColor"]["$ref"]["id"]
    assert set(linked[0]["textureOverrides"]) == set(channels)
    assert {ref["$ref"]["id"] for ref in linked[0]["textureOverrides"].values()} == {image_id}
    assert command("asset", "inspect", image_id)["record"]["data"]["kind"] == "image"
    repeated = command("asset", "import", source_path, "--extract-textures")
    assert len(repeated["assets"]) == 1 and repeated["assets"][0]["alreadyImported"]
    direct = command("asset", "import", embedded, "--extract-textures")
    assert len(direct["assets"]) == 2, direct

    external = root / "external.gltf"
    document = scene_document()
    document["buffers"][0]["uri"] = "mesh.bin"
    document["images"] = [{"uri": "tex/color.png"}]
    external.write_text(json.dumps(document), encoding="utf-8")
    (root / "mesh.bin").write_bytes(positions)
    (root / "tex").mkdir()
    (root / "tex/color.png").write_bytes(image)
    imported = command("asset", "import", external)
    model = next(asset for asset in imported["assets"] if asset["kind"] == "model")
    imported_path = project / model["projectRelativePath"]
    first = command("asset", "inspect", model["assetId"])
    assert len(first["model"]["dependencies"]) == 2, first
    assert len(first["model"]["bindings"]) == 1, first
    assert (imported_path.parent / "tex/color.png").read_bytes() == image
    assert command("asset", "audit")["untrackedFiles"] == []
    changed = struct.pack("<9f", 0, 0, 0, .5, 0, 0, 0, 1, 0)
    (imported_path.parent / "mesh.bin").write_bytes(changed)
    second = command("asset", "inspect", model["assetId"])
    assert first["model"]["sourceRevision"] != second["model"]["sourceRevision"], second

    # Two in-Project models can consume the same physical buffer and image in
    # one import transaction, including a separately requested Image Asset.
    shared = project / "assets/models/shared"
    (shared / "tex").mkdir(parents=True)
    (shared / "mesh.bin").write_bytes(positions)
    (shared / "tex/color.png").write_bytes(image)
    for name in ("a.gltf", "b.gltf"):
        (shared / name).write_text(json.dumps(document), encoding="utf-8")
    batch = command("asset", "import", shared / "a.gltf", shared / "b.gltf",
                    shared / "tex/color.png")
    images = [entry for entry in batch["assets"] if entry["kind"] == "image"]
    models = [entry for entry in batch["assets"] if entry["kind"] == "model"]
    assert len(images) == 1 and len(models) == 2, batch
    for entry in models:
        binding = command("asset", "inspect", entry["assetId"])["model"]["bindings"][0]
        assert binding["textureOverrides"]["baseColor"]["$ref"]["id"] == images[0]["assetId"], binding
    assert command("asset", "audit")["untrackedFiles"] == []

    # Skin and morph inspection is graphics-free, including fan-out bindings
    # and exact scalar clip metadata.
    skin_payload = (positions + bytes(12) + struct.pack("<12f", *([1, 0, 0, 0] * 3))
                    + struct.pack("<9f", 0, 0, 0, 2, 0, 0, 0, 0, 0)
                    + struct.pack("<4f", 0, 1, 0, 1))
    skin_doc = {
        "asset": {"version": "2.0"}, "scene": 0,
        "scenes": [{"name": "Head", "nodes": [0, 1, 2]}],
        "nodes": [{"name": "Face", "mesh": 0, "skin": 0, "weights": [.25]},
                  {"name": "Lashes", "mesh": 1, "skin": 0}, {"name": "Joint"}],
        "skins": [{"name": "Rig", "joints": [2]}],
        "buffers": [{"byteLength": len(skin_payload)}],
        "bufferViews": [{"buffer": 0, "byteOffset": offset, "byteLength": length}
                        for offset, length in ((0, 36), (36, 12), (48, 48), (96, 36),
                                               (132, 8), (140, 8))],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
             "min": [0, 0, 0], "max": [1, 1, 0]},
            {"bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4"},
            {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
            {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC3"},
            {"bufferView": 4, "componentType": 5126, "count": 2, "type": "SCALAR",
             "min": [0], "max": [1]},
            {"bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR"}],
        "meshes": [{"extras": {"targetNames": ["blink"]}, "weights": [.5],
                    "primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2},
                                    "targets": [{"POSITION": 3}]}]} for _ in range(2)],
        "animations": [{"name": "Blink", "samplers": [{"input": 4, "output": 5,
                                                       "interpolation": "STEP"}],
                        "channels": [{"sampler": 0, "target": {"node": n, "path": "weights"}}
                                     for n in (0, 1)]}],
    }
    skin_file = root / "skin.glb"
    skin_file.write_bytes(glb(skin_doc, skin_payload))
    skin_asset = command("asset", "import", skin_file)["assets"][0]
    skin_record = project / "records/assets" / (skin_asset["assetId"] + ".yaml")
    with skin_record.open("a", encoding="utf-8") as stream:
        stream.write("  modelBindings: " + json.dumps([
            {"bindingKey": "eyes", "kind": "morph", "target": {"name": "blink"}}
        ]) + "\n")
    skin_metadata = command("asset", "inspect", skin_asset["assetId"])["model"]
    assert skin_metadata["skins"][0]["joints"][0]["node"] == 2, skin_metadata
    assert skin_metadata["nodes"][0]["morphWeights"] == [.25]
    assert skin_metadata["meshes"][0]["morphTargets"][0] == {
        "name": "blink", "defaultWeight": .5, "sparseDeltaCount": 1}
    assert skin_metadata["bindings"][0]["resolvedMorphTargets"] == [
        {"node": 0, "target": 0}, {"node": 1, "target": 0}]
    assert [track["interpolation"] for track in skin_metadata["clips"][0]["morphChannels"]] == [
        "step", "step"]
    human = json.loads(command("asset", "inspect", skin_asset["assetId"], json_output=False))
    assert human["model"]["skins"] == skin_metadata["skins"]
    assert human["model"]["meshes"] == skin_metadata["meshes"]

    # Shared mesh geometry is not shared morph playback state. Preserve
    # independent node weights and conflicting (but valid) node curves.
    shared_doc = json.loads(json.dumps(skin_doc))
    shared_doc["nodes"][1]["mesh"] = 0
    shared_doc["nodes"][1]["weights"] = [.75]
    shared_doc["meshes"] = shared_doc["meshes"][:1]
    shared_payload = skin_payload + struct.pack("<2f", 1, 0)
    shared_doc["buffers"][0]["byteLength"] = len(shared_payload)
    shared_doc["bufferViews"].append(
        {"buffer": 0, "byteOffset": len(skin_payload), "byteLength": 8})
    shared_doc["accessors"].append(
        {"bufferView": 6, "componentType": 5126, "count": 2, "type": "SCALAR"})
    shared_doc["animations"][0]["samplers"].append(
        {"input": 4, "output": 6, "interpolation": "STEP"})
    shared_doc["animations"][0]["channels"][1]["sampler"] = 1
    shared_file = root / "shared-morph.glb"
    shared_file.write_bytes(glb(shared_doc, shared_payload))
    shared_asset = command("asset", "import", shared_file)["assets"][0]
    shared_meta = command("asset", "inspect", shared_asset["assetId"])["model"]
    assert len(shared_meta["meshes"]) == 1
    assert [n["morphWeights"] for n in shared_meta["nodes"][:2]] == [[.25], [.75]]
    assert [(c["node"], c["target"]) for c in shared_meta["clips"][0]["morphChannels"]] == [
        (0, 0), (1, 0)]
    assert shared_meta["clips"][0]["sceneRoots"] == [[0, 1]]
    # A clip writing only one of those nodes must not couple the other root
    # merely because it uses the same immutable mesh.
    shared_doc["animations"][0]["channels"] = shared_doc["animations"][0]["channels"][:1]
    single_file = root / "shared-single-morph.glb"
    single_file.write_bytes(glb(shared_doc, shared_payload))
    single_asset = command("asset", "import", single_file)["assets"][0]
    single_meta = command("asset", "inspect", single_asset["assetId"])["model"]
    assert single_meta["clips"][0]["sceneRoots"] == [[0]], single_meta
    assert [(c["node"], c["target"]) for c in single_meta["clips"][0]["morphChannels"]] == [(0, 0)]

    # Interrupt extraction on both sides of YAML publication. Recovery must
    # distinguish the old Model record revision from the committed one.
    crash_input = root / "crash.glb"
    crash_input.write_bytes(embedded.read_bytes())
    crash_model = command("asset", "import", crash_input)["assets"][0]
    crash_source = project / crash_model["projectRelativePath"]
    crash_record = project / "records/assets" / (crash_model["assetId"] + ".yaml")
    old_source = crash_record.read_bytes()
    extraction = command("asset", "import", crash_source, "--extract-textures", "--dry-run")
    expected_image = next(entry for entry in extraction["assets"] if entry["kind"] == "image")
    extracted_file = project / expected_image["projectRelativePath"]
    extracted_record = project / "records/assets" / (expected_image["assetId"] + ".yaml")
    for phase in ("after-output", "after-commit"):
        crash_env = {**env, "NOVELTEA_TEST_ONLY": "1", "NOVELTEA_TEST_MODEL_IMPORT_EXIT_AT": phase}
        result = subprocess.run([str(binary), "--json", "--project", str(project),
                                 "asset", "import", str(crash_source), "--extract-textures"],
                                env=crash_env, capture_output=True, text=True, timeout=60)
        assert result.returncode == 93, result
        command("asset", "import", crash_source)
        assert not (project / ".noveltea/asset-import.lock").exists()
        if phase == "after-output":
            assert crash_record.read_bytes() == old_source
            assert not extracted_file.exists() and not extracted_record.exists()
        else:
            assert crash_record.read_bytes() != old_source
            assert extracted_file.read_bytes() == image and extracted_record.exists()
            assert command("asset", "inspect", crash_model["assetId"])["model"]["bindings"]

    # Reject before creating any visible project file or record.
    before = {path.relative_to(project) for path in project.rglob("*") if path.is_file()
              and ".noveltea" not in path.relative_to(project).parts}
    for bad_uri in ("missing.bin", "%2e%2e/mesh.bin", "https://example.invalid/mesh.bin"):
        document["buffers"][0]["uri"] = bad_uri
        external.write_text(json.dumps(document), encoding="utf-8")
        command("asset", "import", external, success=False)
    bad_glb = root / "external-uri.glb"
    document["buffers"][0]["uri"] = "mesh.bin"
    bad_glb.write_bytes(glb(document))
    command("asset", "import", bad_glb, success=False)
    after = {path.relative_to(project) for path in project.rglob("*") if path.is_file()
             and ".noveltea" not in path.relative_to(project).parts}
    assert before == after, (before, after)
    # A plausible signature and intact CRCs do not prove that an image can be
    # decoded. Reject bad compressed data and a tiny decompression bomb before
    # either the model or dependency records are installed.
    def png_chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload
                + struct.pack(">I", zlib.crc32(kind + payload)))

    document["buffers"][0]["uri"] = "mesh.bin"
    external.write_text(json.dumps(document), encoding="utf-8")
    for width, height, payload in ((1, 1, b"not zlib"),
                                   (16384, 16384, zlib.compress(b"\0"))):
        bad_png = (b"\x89PNG\r\n\x1a\n"
                   + png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
                   + png_chunk(b"IDAT", payload)
                   + png_chunk(b"IEND", b""))
        (root / "tex/color.png").write_bytes(bad_png)
        command("asset", "import", external, success=False)
        assert before == {path.relative_to(project) for path in project.rglob("*") if path.is_file()
                          and ".noveltea" not in path.relative_to(project).parts}

    # Exercise source revision pinning through the public inspection and full
    # validation commands, not just the standalone binding resolver.
    clip_data = struct.pack("<8f", 0, 1, 0, 0, 0, 1, 0, 0)
    clip_doc = {
        "asset": {"version": "2.0"},
        "scenes": [{"name": "Left", "nodes": [0]}, {"name": "Right", "nodes": [1]}],
        "nodes": [{"name": "Door"}, {"name": "Door"}],
        "buffers": [{"byteLength": len(clip_data)}],
        "bufferViews": [{"buffer": 0, "byteLength": 8},
                        {"buffer": 0, "byteOffset": 8, "byteLength": 24}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 2,
                       "type": "SCALAR", "min": [0], "max": [1]},
                      {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"}],
        "animations": [
            {"name": "Open", "samplers": [{"input": 0, "output": 1}],
             "channels": [{"sampler": 0, "target": {"node": node, "path": "translation"}}]}
            for node in (0, 1)
        ],
    }
    clips_file = root / "clips.glb"
    clips_file.write_bytes(glb(clip_doc, clip_data))
    clips_asset = command("asset", "import", clips_file)["assets"][0]
    clips_path = project / clips_asset["projectRelativePath"]
    clips_record = project / "records/assets" / (clips_asset["assetId"] + ".yaml")
    clip_revision = clips_asset["sourceRevision"]
    authored = [{"bindingKey": "open-left", "kind": "clip",
                 "clip": {"name": "Open", "occurrence": 0}, "sourceRevision": clip_revision}]
    with clips_record.open("a", encoding="utf-8") as stream:
        stream.write("  modelBindings: " + json.dumps(authored) + "\n")
    admitted = command("asset", "inspect", clips_asset["assetId"])
    assert admitted["model"]["bindings"][0]["resolvedIndex"] == 0
    clip_doc["animations"].reverse()
    clips_path.write_bytes(glb(clip_doc, clip_data))
    stale = command("asset", "inspect", clips_asset["assetId"], success=False)
    assert any(item["code"] == "model.binding_stale" for item in stale["diagnostics"]), stale
    assert stale["model"]["sourceRevision"] != clip_revision, stale
    assert "resolvedIndex" not in stale["model"]["bindings"][0], stale
    invalid = command("validate", success=False)
    assert any(item["code"] == "model.binding_stale" for item in invalid["diagnostics"]), invalid
    print("Model Asset import, dependency revision, inspection and extraction passed.")
