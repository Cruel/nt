"""Prepared Model geometry/image parity across native packaging and focused staging."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile

from focused_render import decode_png


cli, focused, repo = map(lambda path: Path(path).resolve(), sys.argv[1:4])
env = {**os.environ, "NOVELTEA_NO_DAEMON": "1"}


def invoke(command, json_output=True, request=None):
    result = subprocess.run(list(map(str, command)), capture_output=True, text=True,
                            env=env, timeout=120, input=json.dumps(request) if request else None)
    assert result.returncode == 0, (command, result.stdout[-4000:], result.stderr[-4000:])
    return json.loads(result.stdout) if json_output else result.stdout


def verify_triangle(path, both_slots=False, colors=None):
    width, height, pixels = decode_png(path)
    assert width == 320 and height > 0
    background = pixels[:4]
    coverage = sum(pixels[i:i+4] != background for i in range(0, len(pixels), 4))
    assert 100 < coverage < width * height // 2, (path, coverage)
    # The same Image is sampled at u=1.125. Repeat selects blue, clamp selects orange.
    if colors is None:
        colors = [(35, 165, 205), (225, 135, 40)] if both_slots else [(35, 165, 205)]
    for rgb in colors:
        count = sum(all(abs(pixels[i+c] - rgb[c]) <= 3 for c in range(3))
                    for i in range(0, len(pixels), 4))
        assert count > 100, (path, rgb, count)


with tempfile.TemporaryDirectory(prefix="noveltea-model-staging-") as folder:
    root = Path(folder)
    project = root / "project"
    shutil.copytree(repo / "tests/projects/spatial-reference-a", project,
                    ignore=shutil.ignore_patterns(".noveltea"))
    image = (repo / "tests/projects/feature-lab/assets/images/ui-pattern.png").read_bytes()
    positions = struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
    (root / "mesh.bin").write_bytes(positions)
    (root / "color.png").write_bytes(image)
    source = root / "triangle.gltf"
    source.write_text(json.dumps({
        "asset": {"version": "2.0"},
        "scenes": [{"name": "First", "nodes": [0]}, {"name": "Second", "nodes": [1]}],
        "nodes": [{"name": "Triangle", "mesh": 0}, {"name": "Other", "mesh": 1, "translation": [-1.1, 0, 0]}],
        "buffers": [{"byteLength": 36, "uri": "mesh.bin"}],
        "bufferViews": [{"buffer": 0, "byteLength": 36}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                       "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": i}]}
                   for i in range(2)],
        # This witness measures exact display color and UV wrapping, not lighting.
        "extensionsUsed": ["KHR_texture_transform", "KHR_materials_unlit"],
        "materials": [{"name": name, "extensions": {"KHR_materials_unlit": {}}, "pbrMetallicRoughness": {
            "baseColorTexture": {"index": i, "extensions": {
                "KHR_texture_transform": {"offset": [1.125, 0.64]}}}}}
            for i, name in enumerate(("Paint", "Trim"))],
        "samplers": [{"wrapS": 10497}, {"wrapS": 33071}],
        "textures": [{"source": 0, "sampler": i} for i in range(2)],
        "images": [{"uri": "color.png"}],
    }), encoding="utf-8")
    if "--audition-only" in sys.argv:
        # One second of translation in the first scene. The second scene
        # deliberately does not own this clip.
        animated = json.loads(source.read_text())
        times = struct.pack("<2f", 0, 1)
        values = struct.pack("<6f", 0, 0, 0, 1, 0, 0)
        (root / "mesh.bin").write_bytes(positions + times + values)
        animated["buffers"][0]["byteLength"] = len(positions + times + values)
        animated["bufferViews"].extend([
            {"buffer": 0, "byteOffset": len(positions), "byteLength": len(times)},
            {"buffer": 0, "byteOffset": len(positions + times), "byteLength": len(values)},
        ])
        animated["accessors"].extend([
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "SCALAR",
             "min": [0], "max": [1]},
            {"bufferView": 2, "componentType": 5126, "count": 2, "type": "VEC3"},
        ])
        animated["animations"] = [{
            "name": "Slide", "samplers": [{"input": 1, "output": 2}],
            "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}],
        }]
        source.write_text(json.dumps(animated), encoding="utf-8")
    base = [cli, "--json", "--project", project]
    imported = invoke([*base, "asset", "import", source])
    asset = next(item for item in imported["assets"] if item["kind"] == "model")
    asset_id = asset["assetId"]
    if "--audition-only" in sys.argv:
        inspected = invoke([*base, "asset", "inspect", asset_id])["model"]
        stage = project / "records/stages/model-world.yaml"
        original = f"""id: model-world
label: Model World
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {{position: [0, 0, 6]}}
      camera: {{projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}}
    - id: first
      model: {{asset: {asset_id}, scene: First}}
"""
        stage.write_text(original, encoding="utf-8")
        request = {"nodePath": ["first"], "assetId": asset_id,
                   "sourceRevision": inspected["sourceRevision"], "clip": "Slide"}
        stage_args = [focused, "--model-audition-witness", project, "stage", "model-world", "en"]
        result = invoke(stage_args, request=request)
        assert result["ok"], result
        occurrences = [node["model"] for stage_doc in result["document"]["data"]["stages"]
                       for node in stage_doc["nodes"] if "model" in node]
        assert occurrences[0]["clips"][0]["clip"] == 0
        assert stage.read_text() == original
        assert not invoke(stage_args, request={**request, "sourceRevision": "sha256:" + "0" * 64})["ok"]
        stage.write_text(original.replace("scene: First", "scene: First, excludedClips: [Slide]"))
        denied = invoke(stage_args, request=request)
        assert not denied["ok"], denied
        composition = project / "records/compositions/model-prop.yaml"
        composition.write_text(f"""id: model-prop
label: Model Prop
data:
  nodes:
    - id: first
      model: {{asset: {asset_id}, scene: First}}
""", encoding="utf-8")
        composition_args = [focused, "--model-audition-witness", project, "composition", "model-prop", "en"]
        composition_result = invoke(composition_args, request=request)
        assert composition_result["ok"], composition_result
        occurrences = [node["model"] for comp_doc in composition_result["document"]["data"]["compositions"]
                       for node in comp_doc["nodes"] if "model" in node]
        assert occurrences[0]["clips"][0]["clip"] == 0
        composition.write_text(composition.read_text().replace("scene: First", "scene: First, excludedClips: [Slide]"))
        assert not invoke(composition_args, request=request)["ok"]
        asset_args = [focused, "--model-audition-witness", project, "model", asset_id, "en"]
        asset_request = {"sceneIndex": 0, "clipIndex": 0,
                         "sourceRevision": inspected["sourceRevision"]}
        assert invoke(asset_args, request=asset_request)["ok"]
        assert not invoke(asset_args, request={**asset_request, "sceneIndex": 1})["ok"]
        web = os.environ.get("NOVELTEA_MODEL_WASM_ROOT")
        if web:
            stage.write_text(original, encoding="utf-8")
            for subject, args, inputs in (("stage", stage_args, request),
                                          ("asset", asset_args, asset_request)):
                witness = root / ("audition-" + subject)
                witness.mkdir()
                result = invoke([*args, witness], request=inputs)
                assert result["ok"], result
                invoke(["xvfb-run", "-a", repo / "editor/node_modules/.bin/electron",
                        "--no-sandbox", repo / "editor/scripts/certify-stage-transform-delta.cjs",
                        web, witness, "--native-prepared-only", "--model-audition"],
                       json_output=False)
        print("Model Asset and Stage audition source pins, scene ownership, exclusions, and non-mutation passed.")
        sys.exit(0)
    if "--inspector-only" in sys.argv:
        web = os.environ.get("NOVELTEA_MODEL_WASM_ROOT")
        # A separate static GLB with two visible scenes and no default: the
        # inspector's source-revision-pinned scene ordinal is not an authored
        # selector. Both private projections must stage and apply independently.
        glb_document = json.loads(source.read_text())
        glb_document["buffers"][0].pop("uri")
        glb_document["bufferViews"].append({
            "buffer": 0, "byteOffset": len(positions), "byteLength": len(image)})
        glb_document["buffers"][0]["byteLength"] = len(positions) + len(image)
        glb_document["images"] = [{"bufferView": 1, "mimeType": "image/png"}]
        glb_json = json.dumps(glb_document).encode("utf-8")
        glb_json += b" " * (-len(glb_json) % 4)
        glb_bin = positions + image
        glb_bin += b"\0" * (-len(glb_bin) % 4)
        chunks = (struct.pack("<II", len(glb_json), 0x4E4F534A) + glb_json
                  + struct.pack("<II", len(glb_bin), 0x004E4942) + glb_bin)
        glb_path = root / "inspector.glb"
        glb_path.write_bytes(struct.pack("<III", 0x46546C67, 2, 12 + len(chunks)) + chunks)
        inspector_asset = invoke([*base, "asset", "import", glb_path])["assets"][0]["assetId"]
        inspected = invoke([*base, "asset", "inspect", inspector_asset])
        inspector = inspected["model"]
        assert inspector["defaultScene"] is None
        extracted = root / "extracted.png"
        invoke([cli, "__editor-native", "extract-model-texture"], request={
            "projectRoot": str(project), "record": inspected["record"],
            "sourceRevision": inspector["sourceRevision"], "material": 0,
            "output": str(extracted)})
        assert extracted.read_bytes() == image
        width, height = struct.unpack(">II", image[16:24])
        result = invoke([focused, "--model-texture-journal", project], request={
            "assetId": inspector_asset, "extractedFile": str(extracted),
            "image": {"id": "inspector-extracted", "label": "Extracted",
                      "data": {"kind": "image", "source": {"type": "project-file",
                               "path": "assets/images/inspector-extracted.png"},
                               "aliases": [], "extension": ".png", "mimeType": "image/png",
                               "byteSize": len(image), "contentHash": "sha256:" + hashlib.sha256(image).hexdigest(),
                               "imageMetadata": {"width": width, "height": height,
                                                 "hasAlpha": inspector["images"][0]["hasAlpha"],
                                                 "orientation": 1}}},
            "binding": {"kind": "material", "bindingKey": "paint",
                        "sourceMaterial": {"name": "Paint"},
                        "textureOverrides": {"baseColor": {"$ref": {"collection": "assets", "id": "inspector-extracted"}}}}})
        assert result["ok"]
        print("Native journal rejected stale extraction and published, undid and redid exact bytes.")
        revisions = []
        for index in range(2):
            scene_witness = root / f"inspector-{index}"
            scene_witness.mkdir()
            invoke([focused, "--emit-interactive-witness", project, "model", inspector_asset, "en",
                    scene_witness, "essl-300" if web else "glsl-330",
                    index, inspector["sourceRevision"]], json_output=False)
            scene_envelope = json.loads((scene_witness / "focused-document.json").read_text())
            assert scene_envelope["kind"] == "model-preview"
            occurrences = [node["model"] for stage in scene_envelope["data"]["stages"]
                           for node in stage["nodes"] if "model" in node]
            assert len(occurrences) == 1 and occurrences[0]["scene"] == index
            revisions.append(scene_envelope["revision"])
        assert len(set(revisions)) == 2
        if web:
            invoke(["xvfb-run", "-a", repo / "editor/node_modules/.bin/electron", "--no-sandbox",
                    repo / "editor/scripts/certify-stage-transform-delta.cjs", web,
                    root / "inspector-0", root / "inspector-1",
                    "--native-prepared-only"], json_output=False)
            print("Both Model Asset scenes applied in the same WASM preview widget.")
        print("Both no-default Model Asset scenes staged with distinct document revisions.")
        sys.exit(0)
    stage = project / "records/stages/model-world.yaml"
    stage.write_text(f"""id: model-world
label: Model World
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {{position: [0, 0, 6]}}
      camera: {{projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}}
    - id: first
      model: {{asset: {asset_id}, scene: First}}
    - id: second
      model: {{asset: {asset_id}, scene: Second}}
""", encoding="utf-8")
    room = project / "records/rooms/hall.yaml"
    text = room.read_text(encoding="utf-8")
    room.write_text(text.replace("  stages:\n", "  stages:\n    - {slotId: model, stage: model-world}\n"),
                    encoding="utf-8")

    package = root / "model.ntpkg"
    invoke([*base, "package", "export", "--output", package])
    prefix = f"assets/.prepared-models/{asset_id}/"
    geometry_path = prefix + "model.ntpm"
    image_path = prefix + "image-0.png"
    with ZipFile(package) as archive:
        paths = set(archive.namelist())
        assert geometry_path in paths and image_path in paths
        assert asset["projectRelativePath"] not in paths
        # The importer may also create an independently referenced Image Asset.
        assert not any(path.endswith("mesh.bin") for path in paths)
        geometry = archive.read(geometry_path)
        assert geometry.startswith(b"NTPM")
        assert image not in geometry
        assert archive.read(image_path) == image
        compiled = json.loads(archive.read("game"))
        model = next(item for item in compiled["resources"]["assets"] if item["id"] == asset_id)
        assert model["path"] == geometry_path
        assert "model-3d" in json.loads(archive.read("manifest.json"))["required_features"]

    admitted = invoke([cli, "__editor-native", "native-project-commands"], request={
        "action": "runtime-package-preparation", "projectRoot": str(project)})
    assert admitted["ok"], admitted.get("projectDiagnostics")
    authoring = admitted["project"]
    models = [node["model"] for node in authoring["stages"]["model-world"]["data"]["nodes"]
              if "model" in node]
    play = invoke([cli, "__editor-native", "prepare-models"], request={
        "projectRoot": str(project), "project": {"assets": authoring["assets"]},
        "sourceRevisions": admitted["sourceRevisions"], "attachments": models})
    assert [item["scene"] for item in play["attachments"]] == [0, 1]
    slots = [item["textures"][0] for item in play["attachments"]]
    assert [slot["slot"] for slot in slots] == [0, 1]
    assert slots[0]["image"] == slots[1]["image"]
    assert {item["packagePath"]: Path(item["source"]).read_bytes() for item in play["files"]} == {
        geometry_path: geometry, image_path: image}

    web = os.environ.get("NOVELTEA_MODEL_WASM_ROOT")
    witness = root / "focused"
    witness.mkdir()
    invoke([focused, "--emit-interactive-witness", project, "stage", "model-world", "en",
            witness, "essl-300" if web else "glsl-330"], json_output=False)
    envelope = json.loads((witness / "focused-document.json").read_text())
    prepared = {}
    for index, entry in enumerate(envelope["resources"]):
        if entry["logicalPath"] in (f"project:/{geometry_path}", f"project:/{image_path}"):
            payload = (witness / "__focused-prepared" / ("a" * 32) / str(index)).read_bytes()
            assert entry["contentHash"] == "sha256:" + hashlib.sha256(payload).hexdigest()
            prepared[entry["logicalPath"]] = payload
    assert prepared == {f"project:/{geometry_path}": geometry, f"project:/{image_path}": image}
    print("Prepared Model package and focused staging bytes match.")

    if web:
        invoke(["xvfb-run", "-a", repo / "editor/node_modules/.bin/electron", "--no-sandbox",
                repo / "editor/scripts/certify-stage-transform-delta.cjs", web, witness,
                "--native-prepared-only"], json_output=False)
        print("Model Stage applied in the WASM preview widget.")

    if len(sys.argv) > 4:
        player = Path(sys.argv[4]).resolve(strict=True)
        image_output = root / "stage.png"
        invoke([*base, "render", "stage", "model-world", "--output", image_output,
                "--width", "320", "--backend", "software"])
        verify_triangle(image_output, both_slots=True)
        single = json.loads(source.read_text())
        single["scene"] = 0
        standalone = root / "single.gltf"
        standalone.write_text(json.dumps(single))
        imported = invoke([*base, "asset", "import", standalone])
        selected = next(item for item in imported["assets"] if item["kind"] == "model")
        asset_output = root / "model.png"
        invoke([*base, "render", "model", selected["assetId"], "--output", asset_output,
                "--width", "320", "--backend", "software"])
        verify_triangle(asset_output)

        # Both slots override their imported binding with the same logical Image.
        # Locale resolution must precede GPU cache-key construction, without
        # collapsing the repeat and clamp samplers into one texture lease.
        localized_pattern = root / "localized-pattern.png"
        localized_pattern.write_bytes(image)
        imported = invoke([*base, "asset", "import", localized_pattern])
        localized_id = next(item["assetId"] for item in imported["assets"] if item["kind"] == "image")
        stage.write_text(stage.read_text().replace(
            "scene: First}", "scene: First, materialOverrides: {Paint: {textureOverrides: {baseColor: blue}}}}"
        ).replace(
            "scene: Second}", "scene: Second, materialOverrides: {Trim: {textureOverrides: {baseColor: blue}}}}"
        ), encoding="utf-8")
        locale_config = project / "i18n/project.yaml"
        with locale_config.open("a", encoding="utf-8") as file:
            file.write("  fr:\n    supported: true\n    parentLocale: null\n    fontStack: null\n")
        variants = project / "i18n/assets"
        variants.mkdir(exist_ok=True)
        (variants / "fr.yaml").write_text(f"""blue:
  asset: {localized_id}
  origin: human
  review: needs-review
  sourceFingerprint: fnv1a:00000000000000000000000000000000
""", encoding="utf-8")
        for locale in ("en", "fr"):
            output = root / f"stage-{locale}.png"
            invoke([*base, "render", "stage", "model-world", "--output", output,
                    "--locale", locale, "--width", "320", "--backend", "software"])
            if locale == "fr":
                verify_triangle(output, both_slots=True)
            else:
                # spatial-reference-a's solid blue RGB8 fixture.
                verify_triangle(output, colors=[(32, 32, 224)])
        print("Localized Image overrides preserve distinct Model slot samplers.")
        shutil.rmtree(project)
        smoke = subprocess.run(["cmake", f"-DPLAYER={player}", f"-DPACKAGE={package}",
                                f"-DWORK_DIR={root / 'player-smoke'}",
                                f"-DXVFB_RUN={shutil.which('xvfb-run')}", "-P",
                                repo / "tests/cmake/player_runtime_package_smoke.cmake"],
                               cwd=root, capture_output=True, text=True, timeout=90,
                               env={**env, "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1"})
        assert smoke.returncode == 0 and "NOVELTEA_PLAYER_READY" in smoke.stdout + smoke.stderr, smoke.stderr
        print("Headless Model and Stage renders and isolated package boot passed.")
