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
from procedural_vrm_fixtures import generate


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


def verify_humanoid_render(root, project, base):
    character_dir = project / "records/characters"
    character_dir.mkdir(exist_ok=True)
    # Humanoid CLI overrides must pin external libraries and affect only the
    # selected private occurrence, including semantic Stage cast.
    vrm_fixtures = root / "vrm-fixtures"
    generate(vrm_fixtures)
    avatar_id = invoke([*base, "asset", "import", vrm_fixtures / "avatar.vrm"])["assets"][0]["assetId"]
    motion_id = invoke([*base, "asset", "import", vrm_fixtures / "animation.vrma"])["assets"][0]["assetId"]
    humanoid_record = character_dir / "humanoid-hero.yaml"
    humanoid_record.write_text(f"""id: humanoid-hero
label: Humanoid Hero
data:
  displayName: Humanoid Hero
  defaults: {{profileId: world, expressionId: neutral}}
  profiles:
    - id: world
      label: World
      kind: model-3d
      asset: {avatar_id}
      defaultPoseId: rest
      poses:
        - {{id: rest, label: Rest}}
      layerMasks: {{face: [head]}}
  expressions:
    - {{id: neutral, label: Neutral, profiles: []}}
    - id: happy
      label: Happy
      profiles:
        - {{profileId: world, expressionWeights: {{happy: 0.25}}}}
  inventories: []
""", encoding="utf-8")
    humanoid_stage = project / "records/stages/humanoid-world.yaml"
    humanoid_stage.write_text(f"""id: humanoid-world
label: Humanoid World
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {{position: [0, 1.5, 6]}}
      camera: {{projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}}
    - id: actors
      children:
        - id: hero
        - id: other
          transform: {{position: [-1.5, 0, 0]}}
          model: {{asset: {avatar_id}}}
  cast:
    - {{id: hero-slot, node: [actors, hero], character: humanoid-hero, condition: {{kind: always}}}}
""", encoding="utf-8")
    composition = project / "records/compositions/humanoid-instance.yaml"
    composition.write_text(f"""id: humanoid-instance
label: Humanoid instance
data:
  nodes:
    - id: avatar
      model: {{asset: {avatar_id}}}
""", encoding="utf-8")
    nested_stage = project / "records/stages/humanoid-nested.yaml"
    nested_stage.write_text("""id: humanoid-nested
label: Humanoid nested
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {position: [0, 1.5, 6]}
      camera: {projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}
    - id: left
      transform: {position: [-1.5, 0, 0]}
      composition: humanoid-instance
    - id: right
      composition: humanoid-instance
""", encoding="utf-8")
    records = (humanoid_record, humanoid_stage, composition, nested_stage)
    authored = tuple(record.read_bytes() for record in records)

    inspected = invoke([*base, "asset", "inspect", avatar_id])["model"]
    common_inputs = {
        "sampleTimeMs": 500,
        "springBonePreview": "live",
        "expressionWeights": {"happy": 0.75},
        "externalVrma": {"assetId": motion_id, "clip": "Mixed"},
    }
    for subject, identity, selection in [
        ("model", avatar_id, {"sceneIndex": 0, "sourceRevision": inspected["sourceRevision"]}),
        ("character", "humanoid-hero",
         {"characterId": "humanoid-hero", "profileId": "world", "poseId": "rest",
          "expressionId": "happy"}),
    ]:
        args = [focused, "--humanoid-audition-witness", project, subject, identity, "en"]
        request = {**selection, **common_inputs}
        result = invoke(args, request=request)
        assert result["ok"], result
        data = result["document"]["data"]
        assert data["sampleTimeMs"] == 500
        assert data["previewInputs"]["springBonePreview"] == "live"
        assert "expressionWeights" in json.dumps(data) and "0.75" in json.dumps(data)
        assert any(motion_id in resource["logicalPath"]
                   for resource in result["document"]["resources"]), result
        for patch in [{"expressionWeights": {"happy": 1.1}},
                      {"expressionWeights": {"missing-expression": 1}},
                      {"externalVrma": {"assetId": motion_id, "clip": "absent"}},
                      {"springBonePreview": "automatic"}]:
            rejected = invoke(args, request={**request, **patch})
            assert not rejected["ok"], (subject, patch, rejected)
    # Character head framing focuses the humanoid head bone while default/full
    # framing preserves the full-body sphere camera.
    def preview_camera(doc):
        nodes = doc["document"]["data"]["stages"][0]["nodes"]
        return next(node for node in nodes if node["id"] == "camera")

    char_args = [focused, "--humanoid-audition-witness", project, "character", "humanoid-hero", "en"]
    char_base = {"characterId": "humanoid-hero", "profileId": "world", "poseId": "rest",
                 "expressionId": "happy", "sampleTimeMs": 0}
    default_doc = invoke(char_args, request=char_base)
    full_doc = invoke(char_args, request={**char_base, "framing": "full"})
    head_doc = invoke(char_args, request={**char_base, "framing": "head"})
    assert default_doc["ok"] and full_doc["ok"] and head_doc["ok"]
    assert not invoke(char_args, request={**char_base, "framing": "waist"})["ok"]
    full_cam = preview_camera(full_doc)
    assert preview_camera(default_doc) == full_cam
    head_cam = preview_camera(head_doc)
    assert full_cam["camera"]["fovDeg"] == 50
    assert head_cam["camera"]["fovDeg"] == 35
    assert head_cam["transform"]["position"][1] > full_cam["transform"]["position"][1]
    assert head_cam["transform"]["position"][2] < full_cam["transform"]["position"][2]
    assert 0 < head_cam["camera"]["near"] < head_cam["camera"]["far"]
    # Profile transform position and yaw rotation must be reflected by head framing.
    transformed_record = character_dir / "humanoid-hero-turned.yaml"
    transformed_record.write_text(
        humanoid_record.read_text(encoding="utf-8")
        .replace("id: humanoid-hero\n", "id: humanoid-hero-turned\n", 1)
        .replace("      asset: " + avatar_id + "\n",
                 f"      asset: {avatar_id}\n"
                 "      transform: {position: [0.5, 0, 0], rotationDeg: [0, -15, 0], scale: [1, 1, 1]}\n", 1),
        encoding="utf-8",
    )
    turned_args = [focused, "--humanoid-audition-witness", project, "character", "humanoid-hero-turned", "en"]
    turned_doc = invoke(turned_args, request={**char_base, "characterId": "humanoid-hero-turned", "framing": "head"})
    assert turned_doc["ok"], turned_doc
    turned_cam = preview_camera(turned_doc)
    assert turned_cam["transform"]["position"][0] < 0.5
    assert turned_cam["transform"].get("rotationDeg", [0, 0, 0])[1] < 0
    transformed_record.unlink()
    print("Detached humanoid audition admission and isolation passed.")
    if "--humanoid-audition-only" in sys.argv:
        return

    def render_humanoid(subject, identity, name, *args):
        output = root / f"{name}.png"
        result = invoke([*base, "render", subject, identity, "--width", "320", "--backend", "software",
                         "--time-ms", "500", "--output", output, *args])
        assert result["render"]["subject"] == subject, result
        return decode_png(output)

    for subject, identity, extra in [("model", avatar_id, []),
                                     ("character", "humanoid-hero", ["--profile", "world", "--expression", "happy"]),
                                     ("stage", "humanoid-world", ["--target-node", "actors/hero", "--camera", "camera"])]:
        args = ["--vrma", f"{motion_id}:Mixed", "--gaze-target", "camera", *extra]
        first = render_humanoid(subject, identity, f"humanoid-{subject}-a", *args)
        second = render_humanoid(subject, identity, f"humanoid-{subject}-b", *args)
        assert first == second, f"Non-deterministic humanoid {subject} render"
        _, _, pixels = first
        assert any(pixels[i:i+4] != pixels[:4] for i in range(0, len(pixels), 4)), subject
    render_humanoid("stage", "humanoid-nested", "humanoid-nested-left", "--target-node", "left::avatar",
                    "--vrma", motion_id, "--gaze-target", "node:right::avatar")
    full_still = render_humanoid("character", "humanoid-hero", "humanoid-character-full")
    head_still_a = render_humanoid("character", "humanoid-hero", "humanoid-character-head-a", "--framing", "head")
    head_still_b = render_humanoid("character", "humanoid-hero", "humanoid-character-head-b", "--framing", "head")
    assert head_still_a == head_still_b, "Non-deterministic head-framed character render"
    assert head_still_a != full_still, "Head framing did not change character render"
    for subject, identity, extra in [("model", avatar_id, ["--vrma", f"{motion_id}:absent"]),
                                     ("character", "humanoid-hero", ["--framing", "waist"]),
                                     ("stage", "humanoid-world", ["--gaze-target", "camera"]),
                                     ("stage", "humanoid-world", ["--camera", "missing"]),
                                     ("stage", "humanoid-world", ["--target-node", "actors/missing", "--vrma", motion_id])]:
        rejected = root / "humanoid-rejected.png"
        result = subprocess.run(list(map(str, [*base, "render", subject, identity, "--output", rejected, *extra])),
                                capture_output=True, text=True, env=env, timeout=120)
        assert result.returncode != 0 and not rejected.exists(), result.stdout
    assert tuple(record.read_bytes() for record in records) == authored
    print("Humanoid CLI override determinism and source isolation passed.")


with tempfile.TemporaryDirectory(prefix="noveltea-model-staging-") as folder:
    root = Path(folder)
    project = root / "project"
    shutil.copytree(repo / "tests/projects/spatial-reference-a", project,
                    ignore=shutil.ignore_patterns(".noveltea"))
    if "--humanoid-only" in sys.argv or "--humanoid-audition-only" in sys.argv:
        verify_humanoid_render(root, project, [cli, "--json", "--project", project])
        sys.exit(0)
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
        morph = struct.pack("<9f", 0, 0, 0, .5, 0, 0, 0, .25, 0)
        (root / "mesh.bin").write_bytes(positions + times + values + morph)
        animated["bufferViews"].append({"buffer": 0, "byteOffset": len(positions + times + values),
                                        "byteLength": len(morph)})
        animated["accessors"].append({"bufferView": 3, "componentType": 5126, "count": 3,
                                       "type": "VEC3"})
        animated["buffers"][0]["byteLength"] += len(morph)
        animated["meshes"][0]["extras"] = {"targetNames": ["stretch"]}
        animated["meshes"][0]["weights"] = [0]
        animated["meshes"][0]["primitives"][0]["targets"] = [{"POSITION": 3}]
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
        layered_request = {key: value for key, value in request.items() if key != "clip"}
        layered_request["layers"] = [
            {"layer": 2, "clip": "Slide", "fadeMs": 250, "mode": "additive",
             "weight": 0.75, "clock": "ambient", "loopMode": "loop"}]
        staged = invoke(stage_args, request=layered_request)
        assert staged["ok"], staged
        assert staged["document"]["data"]["previewInputs"] == {
            "modelTarget": ["first"], "modelLayers": [{"layer": 2, "clip": 0, "fadeMs": 250}]}
        model = next(node["model"] for stage_doc in staged["document"]["data"]["stages"]
                     for node in stage_doc["nodes"] if "model" in node)
        assert model["clips"] == [{"clip": 0, "layer": 2, "mode": "additive", "weight": 0.75,
                                  "clock": "ambient", "loopMode": "loop"}]
        assert stage.read_text() == original
        assert not invoke(stage_args, request={**layered_request, "nodePath": ["camera"]})["ok"]
        assert not invoke(stage_args, request={**layered_request, "clip": "Slide"})["ok"]
        assert not invoke(stage_args, request={**layered_request, "layers": [
            {**layered_request["layers"][0], "fadeMs": 10001}]})["ok"]
        assert not invoke(stage_args, request={**request, "sourceRevision": "sha256:" + "0" * 64})["ok"]
        stage.write_text(original.replace("scene: First", "scene: First, excludedClips: [Slide]"))
        denied = invoke(stage_args, request=request)
        assert not denied["ok"], denied
        assert not invoke(stage_args, request=layered_request)["ok"]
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
        original_composition = composition.read_text()
        composed = invoke(composition_args, request=layered_request)
        assert composed["ok"], composed
        assert composed["document"]["data"]["previewInputs"] == {
            "modelTarget": ["first"], "modelLayers": [{"layer": 2, "clip": 0, "fadeMs": 250}]}
        assert composition.read_text() == original_composition
        composition.write_text(composition.read_text().replace("scene: First", "scene: First, excludedClips: [Slide]"))
        assert not invoke(composition_args, request=request)["ok"]
        assert not invoke(composition_args, request=layered_request)["ok"]
        asset_args = [focused, "--model-audition-witness", project, "model", asset_id, "en"]
        asset_request = {"sceneIndex": 0, "clipIndex": 0,
                         "sourceRevision": inspected["sourceRevision"]}
        assert invoke(asset_args, request=asset_request)["ok"]
        assert not invoke(asset_args, request={**asset_request, "sceneIndex": 1})["ok"]
        layered = {**asset_request, "clipIndex": None, "layers": [
            {"layer": 1, "clip": "Slide", "mode": "additive", "weight": 0.5,
             "fadeMs": 250, "loopMode": "loop", "rate": 2, "paused": True}]}
        admitted = invoke(asset_args, request=layered)
        assert admitted["ok"], admitted
        doc = admitted["document"]["data"]
        assert doc["previewInputs"]["modelLayers"] == [{"layer": 1, "clip": 0, "fadeMs": 250}]
        model = next(node["model"] for stage_doc in doc["stages"]
                     for node in stage_doc["nodes"] if "model" in node)
        assert model["clips"] == [{"clip": 0, "layer": 1, "mode": "additive", "weight": 0.5,
                                   "loopMode": "loop", "rate": 2, "paused": True}]
        assert not invoke(asset_args, request={**layered, "nodeVisibility": {"unknown": False}})["ok"]
        assert not invoke(asset_args, request={**layered, "morphWeights": {"unknown": 1}})["ok"]
        assert not invoke(asset_args, request={**layered, "clipIndex": 0})["ok"]
        assert not invoke(asset_args, request={**layered, "layers": [
            {**layered["layers"][0], "fadeMs": 10001}]})["ok"]
        character_dir = project / "records/characters"
        character_dir.mkdir(exist_ok=True)
        character = character_dir / "audition-hero.yaml"
        character.write_text(f"""id: audition-hero
label: Audition Hero
data:
  displayName: Audition Hero
  defaults: {{profileId: world, expressionId: neutral}}
  profiles:
    - id: world
      label: World
      kind: model-3d
      asset: {asset_id}
      scene: First
      defaultPoseId: rest
      poses:
        - {{id: rest, label: Rest}}
        - {{id: slide, label: Slide, clip: Slide, loopMode: once}}
  expressions:
    - {{id: neutral, label: Neutral, profiles: []}}
    - id: stretch
      label: Stretch
      profiles:
        - {{profileId: world, morphWeights: {{stretch: 1}}}}
  appearances:
    - id: hidden
      label: Hidden
      profiles:
        - {{profileId: world, nodeVisibility: {{Triangle: false}}}}
  gestures:
    - id: wave
      label: Wave
      profiles:
        - {{profileId: world, clip: Slide, fadeInMs: 100, fadeOutMs: 100}}
  idles:
    - id: idle
      label: Idle
      kind: bob
      amplitude: 0
      periodMs: 1000
      clock: gameplay
      profiles:
        - {{profileId: world, clip: Slide, mode: additive, weight: 0.25}}
  inventories: []
""", encoding="utf-8")
        original_character = character.read_bytes()
        character_args = [focused, "--model-audition-witness", project, "character", "audition-hero", "en"]
        character_request = {"characterId": "audition-hero", "profileId": "world",
                             "poseId": "slide", "expressionId": "neutral", "idleId": "idle",
                             "gestureId": "wave", "sampleTimeMs": 500, "speechPreviewLevel": 0.5}
        character_result = invoke(character_args, request=character_request)
        assert character_result["ok"], character_result
        assert character_result["document"]["kind"] == "character-preview"
        data = character_result["document"]["data"]
        assert data["sampleTimeMs"] == 500
        assert data["previewInputs"]["character"]["gestureId"] == "wave"
        assert invoke(character_args, request={**character_request, "appearanceId": "hidden"})["ok"]
        assert not invoke(character_args, request={**character_request, "poseId": "missing"})["ok"]
        assert not invoke(character_args, request={**character_request, "idleId": "missing"})["ok"]
        assert not invoke(character_args, request={**character_request, "gestureId": "missing"})["ok"]
        assert character.read_bytes() == original_character
        native_host = os.environ.get("NOVELTEA_MODEL_NATIVE_HOST_TESTS")
        if native_host:
            witness = root / "character-native"
            witness.mkdir()
            result = invoke([*character_args, witness], request=character_request)
            assert result["ok"], result
            for index, entry in enumerate(result["document"]["resources"]):
                logical = entry["logicalPath"]
                assert logical.startswith("project:/")
                destination = witness / logical[len("project:/"):]
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(witness / "__focused-prepared" / ("a" * 32) / str(index), destination)
            env["NOVELTEA_CHARACTER_FOCUSED"] = str(witness)
            invoke(["xvfb-run", "-a", native_host, "[character-audition]"], json_output=False)
            env.pop("NOVELTEA_CHARACTER_FOCUSED")
        (character_dir / "paper-hero.yaml").write_text("""id: paper-hero
label: Paper Hero
data:
  displayName: Paper Hero
  defaults: {profileId: paper, expressionId: neutral}
  profiles:
    - id: paper
      label: Paper
      kind: layered-2d
      layers: [{id: body, label: Body, role: body}]
      defaultPoseId: rest
      poses:
        - id: rest
          label: Rest
          layers:
            - layerId: body
              visual: {kind: image, image: red}
              offset: {x: 0, "y": -6}
              scale: 24
  expressions:
    - {id: neutral, label: Neutral, profiles: []}
    - id: stretch
      label: Stretch
      profiles:
        - profileId: paper
          layers: [{layerId: body, visual: {kind: image, image: green}}]
""", encoding="utf-8")
        dialogue_dir = project / "records/dialogues"
        dialogue_dir.mkdir(exist_ok=True)
        dialogue = dialogue_dir / "speech.yaml"
        dialogue.write_text("""id: speech
label: Speech
data:
  displayName: Speech
  entryBlockId: intro
  blocks:
    - id: intro
      type: sequence
      label: Intro
      segments:
        - id: model
          type: line
          speaker: audition-hero
          text: {markup: active-text, text: 'ab[say="telephone"]cd[/say]efghij'}
        - id: layered
          type: line
          speaker: paper-hero
          text: {markup: active-text, text: 'ab[say="telephone"]cd[/say]efghij'}
        - id: narration
          type: line
          text: {markup: active-text, text: 'ab[say="telephone"]cd[/say]efghij'}
""", encoding="utf-8")
        speech_args = [focused, "--dialogue-speech-witness", project, "dialogue-speech", "speech", "en"]
        for line, character_id in (("model", "audition-hero"), ("layered", "paper-hero"), ("narration", None)):
            witness = root / line
            witness.mkdir()
            result = invoke([*speech_args, witness], request={"lineId": line})
            assert result["ok"], result
            document = result["document"]
            assert document["kind"] == "dialogue-speech-preview"
            assert document["data"]["textStylePlayback"] and document["data"]["sampleTimeMs"] == 0
            assert len(document["data"]["mounts"]) == (2 if character_id else 1)
            if character_id:
                assert document["data"]["previewInputs"]["character"]["characterId"] == character_id
            else:
                assert "previewInputs" not in document["data"]
            assert not any(entry["kind"] in ("audio", "lua") for entry in document["resources"])
            if native_host:
                for index, entry in enumerate(document["resources"]):
                    destination = witness / entry["logicalPath"].removeprefix("project:/")
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(witness / "__focused-prepared" / ("a" * 32) / str(index), destination)
                env["NOVELTEA_DIALOGUE_SPEECH_FOCUSED"] = str(witness)
                invoke(["xvfb-run", "-a", native_host, "[dialogue-speech-preview]"], json_output=False)
                env.pop("NOVELTEA_DIALOGUE_SPEECH_FOCUSED")
        web = os.environ.get("NOVELTEA_MODEL_WASM_ROOT")
        if web:
            witness = root / "character-wasm"
            witness.mkdir()
            result = invoke([*character_args, witness], request=character_request)
            assert result["ok"], result
            invoke(["xvfb-run", "-a", repo / "editor/node_modules/.bin/electron",
                    "--no-sandbox", repo / "editor/scripts/certify-stage-transform-delta.cjs",
                    web, witness, "--native-prepared-only", "--character-audition"], json_output=False)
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

        # A Character uses the same prepared Model and native Stage realizer,
        # including profile-local Pose and Appearance selection. Add an
        # independent animated source so the preceding static package witness
        # remains unchanged.
        animated = json.loads(json.dumps(single))
        payload = positions + struct.pack("<2f", 0, 1) + struct.pack("<6f", 0, 0, 0, .5, 0, 0)
        animated["bufferViews"] = list(single["bufferViews"]) + [
            {"buffer": 0, "byteOffset": 36, "byteLength": 8},
            {"buffer": 0, "byteOffset": 44, "byteLength": 24}]
        animated["accessors"] = list(single["accessors"]) + [
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "SCALAR",
             "min": [0], "max": [1]},
            {"bufferView": 2, "componentType": 5126, "count": 2, "type": "VEC3"}]
        animated_enabled = "--no-ozz" not in sys.argv
        if animated_enabled:
            # Animate a joint, not the mesh node, so PNG comparisons exercise
            # skin palettes. A named morph independently changes the silhouette.
            animated["nodes"].append({"name": "Joint"})
            animated["nodes"][0]["skin"] = 0
            animated["scenes"][0]["nodes"].append(2)
            animated["skins"] = [{"name": "Rig", "joints": [2]}]
            for data, component, count, kind in (
                (bytes(12), 5121, 3, "VEC4"),
                (struct.pack("<12f", *([1, 0, 0, 0] * 3)), 5126, 3, "VEC4"),
                (struct.pack("<9f", 0, 0, 0, .5, 0, 0, 0, .25, 0), 5126, 3, "VEC3"),
            ):
                view = len(animated["bufferViews"])
                animated["bufferViews"].append({"buffer": 0, "byteOffset": len(payload), "byteLength": len(data)})
                animated["accessors"].append({"bufferView": view, "componentType": component,
                                              "count": count, "type": kind})
                payload += data
            mesh = animated["meshes"][0]
            mesh["extras"] = {"targetNames": ["stretch"]}
            mesh["weights"] = [0]
            mesh["primitives"][0]["attributes"].update({"JOINTS_0": 3, "WEIGHTS_0": 4})
            mesh["primitives"][0]["targets"] = [{"POSITION": 5}]
            animated["animations"] = [{"name": "Slide", "samplers": [{"input": 1, "output": 2}],
                                       "channels": [{"sampler": 0, "target": {"node": 2, "path": "translation"}}]}]
        animated["buffers"] = [{"byteLength": len(payload), "uri": "character.bin"}]
        (root / "character.bin").write_bytes(payload)
        character_source = root / "character.gltf"
        character_source.write_text(json.dumps(animated))
        animated_asset = next(item["assetId"] for item in
                              invoke([*base, "asset", "import", character_source])["assets"]
                              if item["kind"] == "model")
        character_dir = project / "records/characters"
        character_dir.mkdir(exist_ok=True)
        character_record = character_dir / "preview-hero.yaml"
        slide_pose = "        - {id: slide, label: Slide, clip: Slide, loopMode: once}\n" if animated_enabled else ""
        stretch_expression = ("    - id: stretch\n      label: Stretch\n      profiles:\n"
                              "        - {profileId: world, morphWeights: {stretch: 1}}\n"
                              if animated_enabled else "")
        character_record.write_text(f"""id: preview-hero
label: Preview Hero
data:
  displayName: Preview Hero
  defaults: {{profileId: world, expressionId: neutral}}
  profiles:
    - id: world
      label: World
      kind: model-3d
      asset: {animated_asset}
      scene: First
      defaultPoseId: rest
      poses:
        - {{id: rest, label: Rest}}
{slide_pose}  expressions:
    - {{id: neutral, label: Neutral, profiles: []}}
{stretch_expression}  appearances:
    - id: hidden
      label: Hidden
      profiles:
        - profileId: world
          nodeVisibility: {{Triangle: false}}
  inventories: []
""", encoding="utf-8")
        # Project-wide Interactable instances and named cursors are outside a
        # Character preview's closure and must not block it.
        interactables = project / "records/interactables"
        interactables.mkdir(exist_ok=True)
        (interactables / "unrelated-lamp.yaml").write_text(
            "id: unrelated-lamp\nlabel: Unrelated lamp\ndata: {displayName: Lamp}\n")
        images = project / "assets/images"
        images.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(repo / "tests/projects/feature-lab/assets/images/cursor-marked.png",
                        images / "cursor-marked.png")
        shutil.copyfile(repo / "tests/projects/feature-lab/records/assets/cursor-marked.yaml",
                        project / "records/assets/cursor-marked.yaml")
        manifest = project / "project.yaml"
        original_manifest = manifest_text = manifest.read_text()
        for empty, authored in (
                ("interactableInstances: {}\n", "interactableInstances:\n  unrelated-lamp: "
                 "{id: unrelated-lamp, definition: unrelated-lamp, location: {kind: room, room: hall}, "
                 "enabled: true, visible: true, quantity: 1, traits: {add: [], remove: []}, localProperties: [], "
                 "materialApplication: {material: null, parameters: {}, textures: {}}, featureOverrides: []}\n"),
                ("    named: []\n", "    named:\n      - {id: marked, image: cursor-marked, "
                 "hotspotX: 4, hotspotY: 5}\n")):
            assert manifest_text.count(empty) == 1, empty
            manifest_text = manifest_text.replace(empty, authored)
        manifest.write_text(manifest_text)
        original_character = character_record.read_bytes()
        character_args = [focused, "--model-audition-witness", project, "character", "preview-hero", "en"]
        character_inputs = {"characterId": "preview-hero", "profileId": "world",
                            "poseId": "rest", "expressionId": "neutral",
                            "sampleTimeMs": 500, "speechPreviewLevel": 0.5}
        character_witness = invoke(character_args, request=character_inputs)
        assert character_witness["ok"], character_witness
        assert character_witness["document"]["kind"] == "character-preview"
        character_data = character_witness["document"]["data"]
        assert character_data["sampleTimeMs"] == 500
        assert character_data["previewInputs"]["character"]["characterId"] == "preview-hero"
        assert character_data["previewInputs"]["character"]["speechPreviewLevel"] == 0.5
        assert not invoke(character_args, request={**character_inputs, "poseId": "missing"})["ok"]
        assert not invoke(character_args, request={**character_inputs, "gestureId": "missing"})["ok"]
        assert not invoke(character_args, request={**character_inputs, "speechPreviewLevel": 2})["ok"]
        assert not invoke(character_args, request={**character_inputs, "framing": "waist"})["ok"]
        head_compact = invoke(character_args, request={**character_inputs, "framing": "head"})
        assert head_compact["ok"], head_compact
        compact_full_cam = next(n for n in character_data["stages"][0]["nodes"] if n["id"] == "camera")
        compact_head_cam = next(n for n in head_compact["document"]["data"]["stages"][0]["nodes"] if n["id"] == "camera")
        assert compact_head_cam["camera"]["fovDeg"] == 35
        assert compact_head_cam["transform"]["position"][2] < compact_full_cam["transform"]["position"][2]
        # Non-VRM tall figure without head bone falls back to framing the upper head region.
        tall_positions = struct.pack("<9f", -0.25, 0.0, 0.0, 0.25, 0.0, 0.0, 0.0, 1.8, 0.0)
        tall_bin = root / "tall-figure.bin"
        tall_bin.write_bytes(tall_positions)
        tall_gltf = root / "tall-figure.gltf"
        tall_gltf.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "buffers": [{"uri": "tall-figure.bin", "byteLength": len(tall_positions)}],
            "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": len(tall_positions)}],
            "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                           "min": [-0.25, 0.0, 0.0], "max": [0.25, 1.8, 0.0]}],
            "meshes": [{"name": "Body", "primitives": [{"attributes": {"POSITION": 0}}]}],
            "nodes": [{"name": "BodyNode", "mesh": 0},
                      {"name": "CustomHead", "translation": [0.0, 1.5, 0.0]}],
            "scenes": [{"name": "Main", "nodes": [0, 1]}],
            "scene": 0,
        }), encoding="utf-8")
        tall_asset = invoke([*base, "asset", "import", tall_gltf])["assets"][0]["assetId"]
        tall_char = project / "records/characters/tall-non-vrm.yaml"
        tall_char.write_text(f"""id: tall-non-vrm
label: Tall Non-VRM
data:
  displayName: Tall Non-VRM
  defaults: {{profileId: bounds, expressionId: neutral}}
  profiles:
    - id: bounds
      label: Bounds Fallback
      kind: model-3d
      asset: {tall_asset}
      defaultPoseId: rest
      poses: [{{id: rest, label: Rest}}]
    - id: gaze
      label: Gaze Binding Head
      kind: model-3d
      asset: {tall_asset}
      gazeBinding: {{head: CustomHead}}
      defaultPoseId: rest
      poses: [{{id: rest, label: Rest}}]
  expressions: [{{id: neutral, label: Neutral}}]
  inventories: []
""", encoding="utf-8")
        tall_args = [focused, "--model-audition-witness", project, "character", "tall-non-vrm", "en"]
        tall_full = invoke(tall_args, request={"characterId": "tall-non-vrm", "profileId": "bounds",
                                               "poseId": "rest", "expressionId": "neutral", "sampleTimeMs": 0})
        tall_head_bounds = invoke(tall_args, request={"characterId": "tall-non-vrm", "profileId": "bounds",
                                                      "poseId": "rest", "expressionId": "neutral",
                                                      "sampleTimeMs": 0, "framing": "head"})
        tall_head_gaze = invoke(tall_args, request={"characterId": "tall-non-vrm", "profileId": "gaze",
                                                    "poseId": "rest", "expressionId": "neutral",
                                                    "sampleTimeMs": 0, "framing": "head"})
        assert tall_full["ok"] and tall_head_bounds["ok"] and tall_head_gaze["ok"]
        tf_cam = next(n for n in tall_full["document"]["data"]["stages"][0]["nodes"] if n["id"] == "camera")
        tb_cam = next(n for n in tall_head_bounds["document"]["data"]["stages"][0]["nodes"] if n["id"] == "camera")
        tg_cam = next(n for n in tall_head_gaze["document"]["data"]["stages"][0]["nodes"] if n["id"] == "camera")
        assert tb_cam["transform"]["position"][1] > 1.4 and tb_cam["transform"]["position"][2] < tf_cam["transform"]["position"][2]
        assert tg_cam["transform"]["position"][1] > 1.5 and tg_cam["transform"]["position"][2] < tf_cam["transform"]["position"][2]
        tall_char.unlink()
        (project / "records/assets" / f"{tall_asset}.yaml").unlink()
        hidden_inputs = {**character_inputs, "appearanceId": "hidden"}
        assert invoke(character_args, request=hidden_inputs)["ok"]
        assert character_record.read_bytes() == original_character
        def render_character(name, *args):
            output = root / (name + ".png")
            response = invoke([*base, "render", "character", "preview-hero", "--output", output,
                               "--width", "320", "--backend", "software", *args])
            assert response["render"]["subject"] == "character", response
            return output
        rest = render_character("character-rest")
        verify_triangle(rest)
        if animated_enabled:
            at_zero = render_character("character-zero", "--profile", "world", "--pose", "slide",
                                       "--expression", "neutral", "--time-ms", "0")
            halfway = render_character("character-halfway", "--pose", "slide", "--time-ms", "500")
            repeat = render_character("character-repeat", "--pose", "slide", "--time-ms", "500")
            verify_triangle(halfway)
            assert decode_png(at_zero) != decode_png(halfway), "Character pose did not scrub"
            assert decode_png(halfway) == decode_png(repeat), "Character scrub is nondeterministic"
            model_samples = []
            for index, time_ms in enumerate((0, 500, 500)):
                output = root / f"animated-model-{index}.png"
                invoke([*base, "render", "model", animated_asset, "--output", output,
                        "--width", "320", "--backend", "software", "--time-ms", str(time_ms)])
                model_samples.append(decode_png(output))
            assert model_samples[0] != model_samples[1], "Standalone Model clip did not scrub"
            assert model_samples[1] == model_samples[2], "Standalone Model scrub is nondeterministic"
            stretched = render_character("character-stretched", "--expression", "stretch")
            verify_triangle(stretched)
            assert decode_png(rest) != decode_png(stretched), "Expression morph did not change the silhouette"
        hidden = render_character("character-hidden", "--appearance", "hidden")
        _, _, pixels = decode_png(hidden)
        assert all(pixels[i:i+4] == pixels[:4] for i in range(0, len(pixels), 4)), "Appearance visibility not applied"
        assert character_record.read_bytes() == original_character, "Character render changed source"
        print("Character profile, Appearance and source isolation passed.")
        manifest.write_text(original_manifest)
        (interactables / "unrelated-lamp.yaml").unlink()
        (project / "records/assets/cursor-marked.yaml").unlink()
        if animated_enabled:
            print("Character Pose scrub and deterministic replay passed.")

        if animated_enabled and "--no-vrm" not in sys.argv:
            verify_humanoid_render(root, project, base)

        # Preserve compatibility with sparse layered-2D Profile records whose
        # optional kind discriminator is omitted. Voice-driven animation must
        # be inactive in a static Character render, even at a later time.
        layered_project = root / "layered-project"
        shutil.copytree(repo / "tests/projects/spatial-reference-g", layered_project,
                        ignore=shutil.ignore_patterns(".noveltea"))
        layered_record = layered_project / "records/characters/speaker.yaml"
        layered_original = layered_record.read_bytes()
        layered_samples = []
        for time in (0, 500):
            output = root / f"layered-character-{time}.png"
            invoke([cli, "--json", "--project", layered_project, "render", "character", "speaker",
                    "--profile", "stage", "--pose", "standing", "--expression", "neutral",
                    "--time-ms", str(time), "--width", "320", "--backend", "software", "--output", output])
            layered_samples.append(decode_png(output))
        width, height, pixels = layered_samples[0]
        assert width == 320 and height > 0
        assert sum(pixels[i:i+4] != pixels[:4] for i in range(0, len(pixels), 4)) > 100
        assert layered_samples[0] == layered_samples[1], "Static layered Character speech is not neutral"
        assert layered_record.read_bytes() == layered_original
        # Layered-2D Characters with Animation visual layers must admit their
        # Animation dependencies in the focused Feature Contract.
        (layered_project / "records/animations").mkdir(exist_ok=True)
        (layered_project / "records/animations/speaker-loop.yaml").write_text("""id: speaker-loop
label: Speaker Loop
data:
  canvas: {width: 64, height: 64}
  defaultMotionId: idle
  motions:
    - id: idle
      kind: sprite-sequence
      frames:
        - {image: green, durationMs: 500}
      markers: []
""", encoding="utf-8")
        layered_record.write_text(
            layered_record.read_text(encoding="utf-8").replace(
                "              scale: 30\n",
                "              scale: 30\n"
                "        - id: animated\n"
                "          label: Animated\n"
                "          layers:\n"
                "            - layerId: face\n"
                "              visual:\n"
                "                kind: animation\n"
                "                animation: speaker-loop\n"
                "                motionId: null\n"
                "                playback: null\n",
                1,
            ),
            encoding="utf-8",
        )
        animated_layered = root / "layered-character-animated.png"
        invoke([cli, "--json", "--project", layered_project, "render", "character", "speaker",
                "--profile", "stage", "--pose", "animated", "--expression", "neutral",
                "--width", "320", "--backend", "software", "--output", animated_layered])
        aw, ah, apixels = decode_png(animated_layered)
        assert aw == 320 and ah > 0
        assert sum(apixels[i:i+4] != apixels[:4] for i in range(0, len(apixels), 4)) > 100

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
