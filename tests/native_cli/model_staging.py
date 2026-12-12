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
        "extensionsUsed": ["KHR_texture_transform"],
        "materials": [{"name": name, "pbrMetallicRoughness": {
            "baseColorTexture": {"index": i, "extensions": {
                "KHR_texture_transform": {"offset": [1.125, 0.64]}}}}}
            for i, name in enumerate(("Paint", "Trim"))],
        "samplers": [{"wrapS": 10497}, {"wrapS": 33071}],
        "textures": [{"source": 0, "sampler": i} for i in range(2)],
        "images": [{"uri": "color.png"}],
    }), encoding="utf-8")
    base = [cli, "--json", "--project", project]
    imported = invoke([*base, "asset", "import", source])
    asset = next(item for item in imported["assets"] if item["kind"] == "model")
    asset_id = asset["assetId"]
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
            "scene: First}", "scene: First, textureOverrides: {Paint: blue}}"
        ).replace(
            "scene: Second}", "scene: Second, textureOverrides: {Trim: blue}}"
        ), encoding="utf-8")
        locale_config = project / "i18n/project.yaml"
        with locale_config.open("a", encoding="utf-8") as file:
            file.write("  fr:\n    supported: true\n    parentLocale: null\n    fontStack: null\n")
        variants = project / "i18n/assets"
        variants.mkdir(exist_ok=True)
        (variants / "fr.yaml").write_text(f"""blue:
  asset:
    $ref:
      collection: assets
      id: {localized_id}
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
