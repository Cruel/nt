"""Cold native compiler certification: admission, determinism, wire and execution.

Two independent native lowerings use normal and reversed object insertion order.
The native decoder, execution probes and pinned hashes check semantics separately.
Neither compilation reads warmed runtime artifacts.
"""

import json
import copy
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


binary, source = map(lambda s: Path(s).resolve(), sys.argv[1:3])
fixture = source / "tests/projects/feature-lab"


def invoke(*command, stdin=None):
    result = subprocess.run(command, text=True, input=stdin, capture_output=True,
                            timeout=180, check=False)
    if result.returncode != 0:
        raise AssertionError(f"{' '.join(map(str, command))} exited {result.returncode}:\n"
                             f"{result.stderr}\n{result.stdout[:3000]}")
    return json.loads(result.stdout)


def difference(expected, actual, path=""):
    """First deterministic JSON pointer difference, including array ordering."""
    if type(expected) is not type(actual):
        return path or "/", expected, actual
    if isinstance(expected, dict):
        for key in sorted(expected.keys() | actual.keys()):
            pointer = path + "/" + key.replace("~", "~0").replace("/", "~1")
            if key not in expected or key not in actual:
                return pointer, expected.get(key, "<absent>"), actual.get(key, "<absent>")
            mismatch = difference(expected[key], actual[key], pointer)
            if mismatch:
                return mismatch
    elif isinstance(expected, list):
        if len(expected) != len(actual):
            return path + "/length", len(expected), len(actual)
        for index, (left, right) in enumerate(zip(expected, actual)):
            mismatch = difference(left, right, f"{path}/{index}")
            if mismatch:
                return mismatch
    elif expected != actual:
        return path or "/", expected, actual
    return None


def compare(case, family, expected, actual):
    mismatch = difference(expected, actual, "/" + family.replace(".", "/"))
    if mismatch:
        pointer, left, right = mismatch
        if os.environ.get("NOVELTEA_PARITY_INSPECT"):
            print(f"MISMATCH {case}: {pointer}: reference={str(left)[:200]!r}, native={str(right)[:200]!r}", flush=True)
        raise AssertionError(f"{case}: {family} mismatch at {pointer}: "
                             f"reference={str(left)[:350]!r}, native={str(right)[:350]!r}")


def reverse_object_order(value):
    """Change object insertion order without changing ordered authoring arrays."""
    if isinstance(value, dict):
        return {key: reverse_object_order(value[key]) for key in reversed(value)}
    if isinstance(value, list):
        return [reverse_object_order(item) for item in value]
    return value


def compile_admitted(data, reverse=False):
    request = {"admittedProject": data["project"],
               "sourceRevisions": data.get("sourceRevisions", {}),
               "projectRoot": data.get("projectRoot", "")}
    return invoke(binary, "--compile-admitted-stdin", stdin=json.dumps(
        reverse_object_order(request) if reverse else request, ensure_ascii=False))


def copy_project(destination):
    shutil.copytree(fixture, destination,
                    ignore=shutil.ignore_patterns(".noveltea", "node_modules"),
                    symlinks=True)
    assert not (destination / ".noveltea/cache/runtime").exists()


def create_small(destination, with_entrypoint=True):
    assert invoke(binary, destination, "--create-small")["created"]
    if with_entrypoint:
        with (destination / "project.yaml").open("a", encoding="utf-8") as output:
            output.write("\nentrypoint:\n  kind: room\n  id: starting-room\n")


def edit(path, before, after):
    text = path.read_text(encoding="utf-8")
    assert before in text, f"Missing fixture edit anchor in {path}"
    path.write_text(text.replace(before, after, 1), encoding="utf-8")

def make_prediction_hints():
    """Synthetic *normalized* Project metadata; not valid project.yaml source yet."""
    def ref(collection, identity):
        return {"$ref": {"collection": collection, "id": identity}}

    return {
        "hint-scene": {
            "id": "hint-scene",
            "target": {"kind": "asset", "asset": ref("assets", "pilot-button-sprite")},
            "attachment": {"kind": "point", "point": {
                "kind": "scene-step", "scene": ref("scenes", "localized-story"),
                "stepId": "realize"}},
        },
        "hint-room-path": {
            "id": "hint-room-path",
            "target": {"kind": "scene", "scene": ref("scenes", "background-broken-clock")},
            "attachment": {"kind": "room", "room": ref("rooms", "active-text"),
                           "scope": "entry-path"},
        },
        "hint-room-resident": {
            "id": "hint-room-resident",
            "target": {"kind": "layout", "layout": ref("layouts", "lab-pause")},
            "attachment": {"kind": "room", "room": ref("rooms", "active-text"),
                           "scope": "resident"},
        },
        "hint-mounted-layout": {
            "id": "hint-mounted-layout",
            "target": {"kind": "dialogue", "dialogue": ref("dialogues", "active-text")},
            "attachment": {"kind": "point", "point": {
                "kind": "resident-layout", "layout": ref("layouts", "feature-lab-hud")}},
        },
    }


def verify_speaking_save_contract():
    # Same historical wire fixture and pinned baseline as the TS regression.
    # Exercise both the native decoder and the production sc2 projection.
    golden = source / "editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json"
    wire = json.loads(golden.read_text(encoding="utf-8"))
    profile = wire["definitions"]["characters"][0]["profiles"][0]
    profile["animationClips"] = [
        {"id": "talk", "clock": "gameplay",
         "frames": [{"durationMs": 100, "layers": [{"layerId": "body", "visible": True}]}]}
    ]
    profile["automaticAnimations"] = {"blink": None, "speaking": {"clipId": "talk", "role": "body"}}
    for fields, expected in (
        ({}, "sc2:45125e134c371ed112734043fdb402a5"),
        ({"syncMode": "auto", "voiceThreshold": 0.04}, "sc2:45125e134c371ed112734043fdb402a5"),
        ({"syncMode": "voice"}, "sc2:3c805ef79738a7a9ca2d00c7c9e9ea5d"),
        ({"voiceThreshold": 0.1}, "sc2:a787abc7a7630ec1d67758b77983101d"),
    ):
        profile["automaticAnimations"]["speaking"] = {"clipId": "talk", "role": "body", **fields}
        verified = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
        assert verified["verified"], verified.get("diagnostics")
        compare("speech-speaking", "saveContract", expected, verified["saveContract"])
    print("speech-speaking: PASS pinned native speaking Save Contract normalization")
    # Combined #770/#772 cue fields must coexist, without making explicit
    # speaking defaults change the Save Contract for a timed Voice.
    cue = wire["definitions"]["scenes"][1]["program"]["events"][6]["instruction"]
    cue.update(startMs=125, speaker={"kind": "character", "id": "hero"}, speechSync=False)
    for fields, expected in (
        ({}, "sc2:5924c560d1625df611312b70a7c329aa"),
        ({"syncMode": "auto", "voiceThreshold": 0.04}, "sc2:5924c560d1625df611312b70a7c329aa"),
        ({"syncMode": "voice"}, "sc2:6df3a394f2f00d6e8e5ae6c4ad2762c2"),
    ):
        profile["automaticAnimations"]["speaking"] = {"clipId": "talk", "role": "body", **fields}
        verified = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
        assert verified["verified"], verified.get("diagnostics")
        compare("timed-speech-speaking", "saveContract", expected, verified["saveContract"])
    print("timed-speech-speaking: PASS combined cue timing and speech Save Contract")


def verify_model_save_contract():
    golden = source / "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"
    wire = json.loads(golden.read_text(encoding="utf-8"))
    baseline = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert baseline["verified"], baseline.get("diagnostics")
    compare("model-free", "saveContract", "sc2:d10b8a2c1704d33e625412fc2e6cb69a",
            baseline["saveContract"])
    wire["resources"]["assets"] = [{"id": "prop", "kind": "model", "aliases": [],
                                      "path": "assets/.prepared-models/prop/model.ntpm"}]
    model = {"asset": {"kind": "asset", "id": "prop"}, "scene": 0,
             "structureHash": "a" * 64, "ozzClipCount": 1}
    wire["stages"] = [{"id": "world", "space": "world-3d", "nodes": [
        {"id": "door", "model": model},
        {"id": "camera", "camera": {"projection": "perspective-3d"}},
    ]}]
    wire["roomStageMounts"] = {"start": []}
    for fingerprint, expected in (("a", "sc2:1812777a8439b9a87e2f974adf69cae4"),
                                  ("b", "sc2:69b596baece395e8390d078a5a301224")):
        model["structureHash"] = fingerprint * 64
        verified = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
        assert verified["verified"], verified.get("diagnostics")
        compare("model-structure", "saveContract", expected, verified["saveContract"])
    print("model-structure: PASS pinned native/TypeScript Save Contract projection")

    # The layer extension must preserve the exact rigid playback contract.
    model["structureHash"] = "a" * 64
    model["playbackCatalog"] = {
        "nodeCount": 1, "writableNodes": [0],
        "clips": [{"duration": 1, "channels": [{"node": 0, "property": "translation"}]}],
    }
    model["clips"] = [{"clip": 0}]
    rigid = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert rigid["verified"], rigid.get("diagnostics")
    compare("model-rigid", "saveContract", "sc2:1e55bd84c01f283a732a24d4a47cf97e",
            rigid["saveContract"])
    model["clips"] = [{"clip": 0, "layer": 0, "mode": "override", "weight": 1, "mask": []}]
    model["nodeVisibility"] = []
    model["morphWeights"] = {}
    defaults = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert defaults["verified"], defaults.get("diagnostics")
    compare("model-layer-defaults", "saveContract", rigid["saveContract"], defaults["saveContract"])
    model["clips"] = [{"clip": 0, "layer": 2}]
    layered = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert layered["verified"], layered.get("diagnostics")
    compare("model-layer", "saveContract", "sc2:7b7fb6dbc6cbaabde04c14eb60d22209",
            layered["saveContract"])
    model["nodeVisibility"] = [{"node": 0, "visible": False}]
    visibility = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert visibility["verified"], visibility.get("diagnostics")
    compare("model-visibility", "saveContract", "sc2:e30337e0898906f6f2ba94504856b75a",
            visibility["saveContract"])
    model["clips"].append({"clip": 0, "layer": 2})
    invalid = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert not invalid["verified"]
    print("model-layer-defaults: PASS native Save Contract and writer admission")

    # Exercise actual pinned-source lowering, not just synthetic compiled metadata.
    # The authored binding and Stage records remain identical during re-export.
    with tempfile.TemporaryDirectory(prefix="noveltea-model-save-contract-") as temporary:
        project = Path(temporary) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", project,
                        ignore=shutil.ignore_patterns(".noveltea"))
        model_path = project / "assets/models/door.glb"
        model_path.parent.mkdir(parents=True, exist_ok=True)
        (project / "records/assets/door.yaml").write_text("""id: door
label: Door
data:
  kind: model
  source: {type: project-file, path: assets/models/door.glb}
  mimeType: model/gltf-binary
  extension: .glb
  imageMetadata: null
  modelBindings:
    - {bindingKey: door-node, kind: node, scene: {name: Main}, path: [{name: Door}]}
    - {bindingKey: door-open, kind: clip, clip: {name: Open}}
""", encoding="utf-8")
        (project / "records/stages/model-world.yaml").write_text("""id: model-world
label: Model World
data:
  space: world-3d
  nodes:
    - id: camera
      camera: {projection: perspective-3d}
    - id: prop
      model: {asset: door, scene: Main, roots: [door-node]}
""", encoding="utf-8")
        edit(project / "records/rooms/hall.yaml", "  stages:\n",
             "  stages:\n    - {slotId: model, stage: model-world}\n")

        def reexport(rest_x, end_x):
            payload = struct.pack("<17f", 0, 0, 0, 1, 0, 0, 0, 1, 0,
                                  0, 1, 0, 0, 0, end_x, 0, 0)
            gltf = {"asset": {"version": "2.0"}, "scene": 0,
                    "scenes": [{"name": "Main", "nodes": [0]}],
                    "nodes": [{"name": "Door", "mesh": 0, "translation": [rest_x, 0, 0]}],
                    "buffers": [{"byteLength": len(payload)}],
                    "bufferViews": [{"buffer": 0, "byteLength": 36},
                                    {"buffer": 0, "byteOffset": 36, "byteLength": 8},
                                    {"buffer": 0, "byteOffset": 44, "byteLength": 24}],
                    "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                                   "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                                  {"bufferView": 1, "componentType": 5126, "count": 2,
                                   "type": "SCALAR", "min": [0], "max": [1]},
                                  {"bufferView": 2, "componentType": 5126, "count": 2,
                                   "type": "VEC3"}],
                    "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
                    "animations": [{"name": "Open", "samplers": [{"input": 1, "output": 2}],
                                    "channels": [{"sampler": 0, "target": {
                                        "node": 0, "path": "translation"}}]}]}
            header = json.dumps(gltf).encode("utf-8")
            header += b" " * (-len(header) % 4)
            chunks = (struct.pack("<II", len(header), 0x4e4f534a) + header
                      + struct.pack("<II", len(payload), 0x004e4942) + payload)
            model_path.write_bytes(struct.pack("<III", 0x46546c67, 2, 12 + len(chunks)) + chunks)
            compiled = invoke(binary, project, "--emit-native-compiled")
            assert compiled["ok"], compiled.get("diagnostics")
            wire = compiled["compiledProject"]
            lowered = next(stage for stage in wire["stages"] if stage["id"] == "model-world")
            attachment = next(node["model"] for node in lowered["nodes"] if "model" in node)
            assert attachment["ozzClipCount"] == 1 and attachment["roots"] == [0]
            verified = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
            assert verified["verified"], verified.get("diagnostics")
            return attachment["structureHash"], verified["saveContract"]

        original = reexport(0, 1)
        changed_rest = reexport(0.5, 1)
        changed_clip = reexport(0, 2)
        assert len({item[0] for item in (original, changed_rest, changed_clip)}) == 3
        assert len({item[1] for item in (original, changed_rest, changed_clip)}) == 3
        assert reexport(0, 1) == original
    print("model-structure: PASS real glTF re-export invalidates rest/clip Save Contract")


def verify_stage_output_save_contract():
    golden = source / "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json"
    wire = json.loads(golden.read_text(encoding="utf-8"))
    camera = {"compositionInstances": [], "terminal": ["cam"]}
    wire["stages"] = [{"id": "world", "space": "world-3d", "nodes": [
        {"id": "cam", "camera": {"projection": "perspective-3d"}},
    ], "outputs": [
        {"camera": camera, "target": {"kind": "viewport"}},
        {"camera": camera, "target": {"kind": "surface", "surface": "feed"}},
    ]}]
    wire["roomStageMounts"] = {"start": []}
    # Pinned before viewport IDs existed. Leaving the ID out must never change it.
    verified = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert verified["verified"], verified.get("diagnostics")
    compare("unnamed-stage-output", "saveContract", "sc2:f5f6b37de54d4e9f26c77cedbf9e08fb",
            verified["saveContract"])
    wire["stages"][0]["outputs"][0]["id"] = "feed"
    assert not invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))["verified"]
    wire["stages"][0]["outputs"][0]["id"] = "view"
    verified = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
    assert verified["verified"], verified.get("diagnostics")
    print("stage-outputs: PASS unnamed outputs keep their Save Contract")


def main():
    verify_stage_output_save_contract()
    verify_speaking_save_contract()
    verify_model_save_contract()
    with tempfile.TemporaryDirectory(prefix="noveltea-compiled-parity-") as temporary:
        root = Path(temporary)
        cases = {}
        requested = (set(os.environ["NOVELTEA_PARITY_CASES"].split(","))
                     if os.environ.get("NOVELTEA_PARITY_CASES") else None)
        if requested is not None:
            case_names = [
                n for n in ("feature-lab", "prediction-hints", "extended-locales",
                            "unicode-label", "ordering", "duplicate-text",
                            "metadata-edge", "audio-loop-plain", "audio-loop-marked",
                            "source-drift", "lua-spacing", "rml-arguments", "selector-order",
                            "scene-control-flow",
                            "missing-entrypoint", "invalid-asset", "invalid-message",
                            "invalid-locale", "invalid-lua-arguments",
                            "invalid-scene-instruction", "invalid-scene-target",
                            "invalid-dialogue-target", "invalid-interaction-verb")
                if n in requested
            ]
        else:
            # Combine non-overlapping valid Feature Lab edits (source-drift,
            # rml-arguments, selector-order, scene-control-flow) into a single
            # copy/compile witness, and reuse the admitted feature-lab payload
            # for pure in-memory projections (prediction-hints, extended-locales).
            case_names = [
                "feature-lab", "prediction-hints", "extended-locales",
                "unicode-label", "ordering", "duplicate-text",
                "metadata-edge", "audio-loop-plain", "audio-loop-marked",
                "feature-lab-variants", "lua-spacing",
                "missing-entrypoint", "invalid-asset", "invalid-message",
                "invalid-locale", "invalid-lua-arguments",
                "invalid-scene-instruction", "invalid-scene-target",
                "invalid-dialogue-target", "invalid-interaction-verb",
            ]
        invalid_feature_lab = None
        for name in case_names:
            target = root / name
            if name in ("prediction-hints", "extended-locales") and "feature-lab" in cases:
                admitted = copy.deepcopy(cases["feature-lab"])
                if name == "prediction-hints" and admitted["ok"]:
                    admitted["project"]["prefetchHints"] = make_prediction_hints()
                if name == "extended-locales" and admitted["ok"]:
                    for locale in ("bn", "en-IN", "hi", "mr", "ru", "pl", "pt-PT",
                                   "fa", "sd", "zh-Hant", "ar-EG", "es-MX", "de-CH",
                                   "sr-Latn", "uk"):
                        admitted["project"]["localization"]["locales"][locale] = {
                            "fontStack": None, "parentLocale": None, "supported": True}
                cases[name] = admitted
                continue
            restore_file = None
            if name in ("invalid-lua-arguments", "invalid-scene-instruction",
                        "invalid-scene-target", "invalid-dialogue-target",
                        "invalid-interaction-verb"):
                if invalid_feature_lab is None:
                    invalid_feature_lab = root / "feature-lab-invalid"
                    copy_project(invalid_feature_lab)
                target = invalid_feature_lab
                rel_map = {
                    "invalid-lua-arguments": "records/scenes/localized-story.yaml",
                    "invalid-scene-instruction": "records/scenes/localized-story.yaml",
                    "invalid-scene-target": "records/scenes/localized-story.yaml",
                    "invalid-dialogue-target": "records/dialogues/conversation-paths.yaml",
                    "invalid-interaction-verb": "records/interactions/use-gate-lever.yaml",
                }
                restore_path = target / rel_map[name]
                restore_file = (restore_path, restore_path.read_text(encoding="utf-8"))
            elif name in ("feature-lab", "prediction-hints", "extended-locales",
                          "feature-lab-variants", "source-drift", "lua-spacing",
                          "rml-arguments", "selector-order", "scene-control-flow"):
                copy_project(target)
            else:
                create_small(target, with_entrypoint=name != "missing-entrypoint")
            if name in ("audio-loop-plain", "audio-loop-marked"):
                asset_path = target / "records/assets/pilot-voice-audio.yaml"
                asset_path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(fixture / "records/assets/pilot-voice-audio.yaml", asset_path)
                physical_path = target / "assets/audio/you_did_it.mp3"
                physical_path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(fixture / "assets/audio/you_did_it.mp3", physical_path)
                if name == "audio-loop-marked":
                    with asset_path.open("a", encoding="utf-8") as output:
                        output.write("  audioLoop:\n    startMs: 125\n    endMs: 1500\n")
            if name == "unicode-label":
                variable = target / "records/variables/alpha.yaml"
                edit(variable, "label: Variable alpha", 'label: "Unicode ☕ 漢字 😀"')
                edit(target / "records/rooms/starting-room.yaml", "displayName: Room starting-room",
                     'displayName: "ユニコード ☕ 😀"')
            # Normalized-Project prediction-hint coverage is injected only after
            # source admission: current project.yaml does not permit that field.
            if name == "ordering":
                # Creation order is zeta then alpha; compilation sorts by id.
                assert (target / "records/variables/zeta.yaml").is_file()
                assert (target / "records/variables/alpha.yaml").is_file()
            if name == "duplicate-text":
                source_room = target / "records/rooms/starting-room.yaml"
                duplicate = target / "records/rooms/second-room.yaml"
                duplicate.write_text(source_room.read_text(encoding="utf-8")
                                     .replace("id: starting-room", "id: second-room")
                                     .replace("label: Room starting-room", "label: Second Room"),
                                     encoding="utf-8")
            if name == "metadata-edge":
                # Small, independently admitted metadata witness: no warmed cache
                # and no unrelated Feature Lab gameplay definitions.
                (target / "traits.yaml").write_text(
                    "map-reader:\n  id: map-reader\n  label: Map reader\n"
                    "  ownerKinds:\n    - room\n  properties: []\n", encoding="utf-8")
                (target / "records/archetypes").mkdir(parents=True)
                shutil.copy2(fixture / "records/archetypes/runtime-workshop-room.yaml",
                             target / "records/archetypes/runtime-workshop-room.yaml")
                (target / "records/materials").mkdir(parents=True)
                shutil.copy2(fixture / "records/materials/lab-decorator.yaml",
                             target / "records/materials/lab-decorator.yaml")
                (target / "records/assets").mkdir(parents=True)
                shutil.copy2(fixture / "records/assets/pilot-room-backdrop.yaml",
                             target / "records/assets/pilot-room-backdrop.yaml")
                background = target / "assets/images/bedroom.webp"
                background.parent.mkdir(parents=True)
                shutil.copy2(fixture / "assets/images/bedroom.webp", background)
                layout = target / "records/layouts/effects-panel"
                layout.mkdir(parents=True)
                for source_file in (fixture / "records/layouts/effects-panel").iterdir():
                    shutil.copy2(source_file, layout / source_file.name)
                room = target / "records/rooms/starting-room.yaml"
                edit(room, "traits: []", "traits:\n  - map-reader")
                edit(room, "        nodes: []\n",
                     "        nodes:\n"
                     "          - id: camera\n"
                     "            camera: {projection: canvas-2d, referenceSize: [1920, 1080]}\n"
                     "          - id: background\n"
                     "            plane: world-background\n"
                     "            visual: {kind: image, image: pilot-room-backdrop}\n"
                     "            bounds: {x: 0, \"y\": 0, width: 1920, height: 1080}\n"
                     "            inputRegions:\n"
                     "              - id: strip-hit\n"
                     "                shape: rect\n"
                     "                rect: {x: 192, \"y\": 216, width: 576, height: 216}\n"
                     "                inputOrder: 0\n"
                     "                highlight: {kind: default}\n")
                with room.open("a", encoding="utf-8") as output:
                    output.write(
                        "  features:\n"
                        "    - id: strip\n      label: Status strip\n"
                        "      traits: []\n      localProperties: []\n"
                        "      defaultProperties: []\n      inventories: []\n"
                        "  regionBindings:\n"
                        "    - slotId: default\n"
                        "      node: {compositionInstances: [], terminal: [background]}\n"
                        "      regionId: strip-hit\n"
                        "      target: {kind: owner-feature, featureId: strip}\n"
                    )
                edit(target / "records/maps/overview.yaml", "data: {}",
                     "data:\n  locations:\n"
                     "    - id: start\n      room: starting-room\n      regions: []")
            if name in ("source-drift", "feature-lab-variants"):
                edit(target / "records/scenes/localized-story.yaml",
                     "Managed letter for {name}", "Révisé 😀 letter for {name}")
            if name == "lua-spacing":
                edit(target / "records/scenes/localized-story.yaml",
                     "Text.tr('Managed letter for {name}'",
                     "Text . tr('Managed letter for {name}'")
            if name in ("rml-arguments", "feature-lab-variants"):
                rml = target / "records/layouts/language-board/layout.rml"
                edit(rml, "</section></body></rml>",
                     '<p><nt-tr arg-name="Ada">New message {name}</nt-tr></p>'
                     "</section></body></rml>")
            if name in ("selector-order", "feature-lab-variants"):
                edit(target / "records/scenes/localized-story.yaml",
                     "Text.select('sealed'",
                     "Text.select('a', {A='Upper', a='Lower', other='Open'})); "
                     "noveltea.notify(Text.select('sealed'")
            if name == "invalid-lua-arguments":
                edit(target / "records/scenes/localized-story.yaml",
                     "Text.msg('lab.greeting', {name='Ada'})",
                     "Text.msg('lab.greeting', {wrong='Ada'})")
            if name == "invalid-scene-instruction":
                edit(target / "records/scenes/localized-story.yaml",
                     "type: show-text", "type: unrecognized-scene-instruction")
            if name == "invalid-scene-target":
                edit(target / "records/scenes/localized-story.yaml",
                     "targetStepId: end", "targetStepId: missing-instruction")
            if name == "invalid-dialogue-target":
                edit(target / "records/dialogues/conversation-paths.yaml",
                     "toBlockId: menu", "toBlockId: missing-dialogue-block")
            if name == "invalid-interaction-verb":
                edit(target / "records/interactions/use-gate-lever.yaml",
                     "verb: use", "verb: missing-verb")
            if name in ("scene-control-flow", "feature-lab-variants"):
                # Exercise authoring-only set-variable lowering, branch targets,
                # disabled-step elision and timeline/event order independently of
                # the base Feature Lab compilation corpus.
                edit(target / "records/scenes/localized-story.yaml", "    - id: end\n",
                     "    - id: branch-to-end\n"
                     "      label: Branch to final text\n"
                     "      timeline:\n"
                     "        trackId: main\n        startMs: 0\n        durationMs: 0\n"
                     "      type: conditional-branch\n"
                     "      branches:\n"
                     "        - id: permitted\n          condition: always\n"
                     "          targetStepId: end\n"
                     "      fallbackStepId: end\n"
                     "    - id: skipped-assignment\n"
                     "      label: Disabled mutation\n"
                     "      enabled: false\n"
                     "      timeline:\n"
                     "        trackId: main\n        startMs: 0\n        durationMs: 0\n"
                     "      type: set-variable\n"
                     "      variable: story-count\n      value: 5\n"
                     "    - id: active-assignment\n"
                     "      label: Assign global property\n"
                     "      timeline:\n"
                     "        trackId: main\n        startMs: 0\n        durationMs: 0\n"
                     "      type: set-variable\n"
                     "      variable: story-count\n      value: 3\n"
                     "    - id: end\n")
            if name == "invalid-message":
                edit(target / "records/variables/alpha.yaml", "type: boolean\n  value: false",
                     "type: message\n  value:\n    $message: missing.key")
            if name == "invalid-locale":
                edit(target / "i18n/project.yaml", "sourceLocale: en", "sourceLocale: zz-Invalid")
            if name == "invalid-asset":
                for asset_id in ("zz-bad", "aa-bad"):
                    asset = target / "records/assets" / f"{asset_id}.yaml"
                    asset.parent.mkdir(parents=True, exist_ok=True)
                    source_text = (fixture / "records/assets/ui-pattern.yaml").read_text()
                    asset.write_text(source_text.replace("id: ui-pattern", f"id: {asset_id}")
                                     .replace("kind: image", "kind: invalid-kind"))

            admitted = invoke(binary, str(target), "--emit-parity")
            if restore_file is not None:
                restore_file[0].write_text(restore_file[1], encoding="utf-8")
            if name == "prediction-hints" and admitted["ok"]:
                # Project YAML does not currently serialize this normalized
                # compiler field; compare both compilers using the same typed
                # in-memory projection rather than silently extending the
                # owner schema under the runtime compiler ticket.
                admitted["project"]["prefetchHints"] = make_prediction_hints()
            if name == "extended-locales" and admitted["ok"]:
                # Compiler-only locale projections cover pinned CLDR cardinal,
                # BCP 47 region/script fallback, RTL and non-Latin digits.
                # Do not change source locale or require translations from disk.
                for locale in ("bn", "en-IN", "hi", "mr", "ru", "pl", "pt-PT",
                               "fa", "sd", "zh-Hant", "ar-EG", "es-MX", "de-CH",
                               "sr-Latn", "uk"):
                    admitted["project"]["localization"]["locales"][locale] = {
                        "fontStack": None, "parentLocale": None, "supported": True}
            admitted["projectRoot"] = str(target)
            cases[name] = admitted
            assert not (target / ".noveltea/cache/runtime").exists(), (
                f"{name}: cold parity may not create or consume runtime cache")

        required = {"feature-lab", "unicode-label", "ordering", "missing-entrypoint"}
        if requested is not None:
            required &= requested
        missing = required - {name for name, data in cases.items()
                              if data["ok"] or name == "missing-entrypoint"}
        assert not missing, {name: cases[name].get("diagnostics", []) for name in sorted(missing)}
        # Independently lower the admitted input with reversed object order.
        # The normal lowering, source-backed compiler and decoder below
        # must agree; semantic assertions and pinned hashes remain separate.
        reordered = {name: compile_admitted(data, reverse=True)
                     for name, data in cases.items() if data["ok"]}
        checked = 0
        for name, data in cases.items():
            target = root / name
            if not data["ok"]:
                assert name in {"missing-entrypoint", "invalid-asset", "invalid-message",
                                "invalid-locale", "invalid-lua-arguments",
                                "invalid-scene-instruction", "invalid-scene-target",
                                "invalid-dialogue-target", "invalid-interaction-verb"}, (name, data)
                assert data["diagnostics"], (name, data)
                if name == "missing-entrypoint":
                    assert any(item["path"] == "/entrypoint" and
                               item["severity"] == "error" and
                               item["code"] == "COMPILER_ENTRYPOINT_REQUIRED"
                               for item in data["diagnostics"]), data["diagnostics"]
                    rejected = invoke(binary, target, "--emit-native-compiled")
                    assert rejected["ok"] is False and any(
                        item["path"] == "/entrypoint"
                        for item in rejected["diagnostics"]), rejected
                    assert not (target / ".noveltea/cache/runtime").exists(), name
                elif name == "invalid-asset":
                    invalid_asset_paths = [diagnostic["path"] for diagnostic in data["diagnostics"]
                                           if diagnostic.get("code") == "schema.enum"]
                    assert invalid_asset_paths == ["/assets/aa-bad/data/kind",
                                                   "/assets/zz-bad/data/kind"], data["diagnostics"]
                    cold = invoke(binary, target, "--emit-native-compiled")
                    assert not cold["ok"] and cold["diagnostics"] == data["diagnostics"], (
                        name, cold)
                elif name == "invalid-message":
                    assert any("/variables/alpha" in item.get("path", "")
                               for item in data["diagnostics"]), data["diagnostics"]
                elif name == "invalid-lua-arguments":
                    assert any("/scenes/localized-story" in item.get("path", "")
                               for item in data["diagnostics"]), data["diagnostics"]
                elif name == "invalid-scene-instruction":
                    assert any("/scenes/localized-story/data/events/" in item.get("path", "")
                               for item in data["diagnostics"]), data["diagnostics"]
                elif name == "invalid-scene-target":
                    assert any("/scenes/localized-story/data/events/" in item.get("path", "")
                               for item in data["diagnostics"]), data["diagnostics"]
                elif name == "invalid-dialogue-target":
                    assert any("/dialogues/conversation-paths/" in item.get("path", "")
                               for item in data["diagnostics"]), data["diagnostics"]
                elif name == "invalid-interaction-verb":
                    assert any("/interactions/use-gate-lever/" in item.get("path", "")
                               for item in data["diagnostics"]), data["diagnostics"]
                else:
                    assert any("localization" in item.get("path", "")
                               for item in data["diagnostics"]), data["diagnostics"]
                first_error = next((item for item in data["diagnostics"]
                                    if item.get("severity") == "error"), data["diagnostics"][0])
                print(f"{name}: native admission/lowering rejected with {first_error}")
                continue
            assert data["sourceGeneration"] and data["sourceRevisions"], name
            assert "project.yaml" in data["sourceRevisions"], name
            if name == "feature-lab":
                assert any(path.startswith("assets/") for path in data["sourceRevisions"]), (
                    "Native source proof lost physical Asset authority")
                assert data["referencedAssetIds"], (
                    "Native source proof lost external Asset reference closure")
            wire, partial = reordered[name], data["native"]
            # Independently admitted native source, compiled without a warm cache
            # or reference-provided gameplay families, must match the complete
            # canonical wire including prediction graphs and Save Contract.
            compiled = compile_admitted(data)
            compare(name, "compiledProject", wire, compiled)
            if name == "ordering":
                ids = [item["id"] for item in compiled["properties"]
                       if item["scope"] == "global"]
                assert ids == ["alpha", "zeta"], ids
            if name == "prediction-hints":
                assert len(compiled["flowPrediction"]["supplementalHints"]) == 4
                assert any(hint["potentialExpansionSlices"]
                           for hint in compiled["flowPrediction"]["supplementalHints"]), name
            if name == "extended-locales":
                assert len(compiled["localization"]["locales"]) == 20, name
            if name == "feature-lab":
                cold = invoke(binary, target, "--emit-native-compiled")
                assert cold["ok"], cold
                compare(name, "cold.compiledProject", wire, cold["compiledProject"])
                assert cold["sourceGeneration"] == data["sourceGeneration"], name
                assert cold["sourceRevisions"] == data["sourceRevisions"], name
                assert cold["canonicalJson"] == json.dumps(cold["compiledProject"],
                        ensure_ascii=False, sort_keys=True, separators=(",", ":")), name
                assert not (target / ".noveltea/cache/runtime").exists(), name
                invalid = copy.deepcopy(data["project"])
                invalid["bootstrapModule"]["$ref"]["id"] = "never-existent-script"
                failure = subprocess.run([str(binary), "--compile-admitted-stdin"],
                                         input=json.dumps({
                                             "admittedProject": invalid,
                                             "sourceRevisions": data["sourceRevisions"],
                                             "projectRoot": data["projectRoot"],
                                         }), text=True,
                                         capture_output=True, timeout=90)
                assert failure.returncode != 0 and "/resources/scripts" in failure.stderr, (
                    name, failure.stderr)
            for family in ("project", "bootstrapModule", "entrypoint"):
                compare(name, family, wire[family], partial[family])
            for family in ("assets", "animations", "scripts"):
                reference = copy.deepcopy(wire["resources"][family])
                if family == "assets":
                    # Native compilation attaches physically inspected VRM
                    # metadata. Logical TS projection cannot synthesize it.
                    for asset in reference:
                        asset.pop("modelVrm", None)
                        asset.pop("modelSpawn", None)
                compare(name, "resources." + family, reference,
                        partial["resources"][family])
            global_properties = [property for property in wire["properties"]
                                 if property["scope"] == "global"]
            compare(name, "properties.global", global_properties, partial["globalProperties"])
            shared = partial["shared"]
            # The staged draft must not accidentally acquire a publishable wire header.
            assert "schema" not in shared and "schemaVersion" not in shared and \
                   "saveContract" not in shared, name
            if name == "metadata-edge":
                assert shared["traits"] and shared["archetypes"], name
                assert shared["resources"]["layouts"] and \
                       shared["resources"]["materialInterfaces"], name
                assert wire["roomStageMounts"]["starting-room"][0]["regionBindings"], name
                stage = next(s for s in wire["stages"] if s["id"] == "room:starting-room:default")
                assert any(n.get("inputRegions") for n in stage["nodes"]), name
                assert shared["definitions"]["maps"][0]["locations"], name
                assert shared["inventories"] == [] and shared["settings"]["inventory"], name
            if name == "feature-lab":
                unpublished = invoke(binary, "--verify-compiled-stdin",
                                     stdin=json.dumps(shared))
                assert unpublished["verified"] is False and unpublished["diagnostics"], unpublished
            for family in ("settings", "traits", "archetypes", "inventories",
                           "interactableInstances"):
                compare(name, family, wire[family], shared[family])
            for family in ("layouts", "materialInterfaces"):
                compare(name, "resources." + family, wire["resources"][family],
                        shared["resources"][family])
            for family in ("characters", "rooms", "interactables", "verbs",
                           "interactions", "scenes", "dialogues", "maps"):
                rows = []
                for source in wire["definitions"][family]:
                    value = dict(source)
                    if family == "rooms":
                        value["lifecycle"] = dict(value["lifecycle"])
                        value["lifecycle"].pop("hooks", None)
                    rows.append(value)
                compare(name, "definitions." + family, rows, shared["definitions"][family])
            # A reference-compiled wire decoding successfully cannot certify
            # native programs. Replace every native-lowered gameplay definition
            # and run the native runtime decoder on the composed wire.
            native_program_wire = copy.deepcopy(wire)
            for family in ("rooms", "scenes", "dialogues", "verbs", "interactions"):
                native_program_wire["definitions"][family] = shared["definitions"][family]
            native_program_wire["archetypes"] = shared["archetypes"]
            if "undefinedInteractionProgram" in shared:
                native_program_wire["undefinedInteractionProgram"] = shared["undefinedInteractionProgram"]
            compare(name, "undefinedInteractionProgram",
                    wire.get("undefinedInteractionProgram"),
                    shared.get("undefinedInteractionProgram"))
            native_verified = invoke(binary, "--verify-compiled-stdin",
                                     stdin=json.dumps(native_program_wire))
            assert native_verified["verified"], (
                name, "Native Room/Scene/Dialogue/Interaction programs failed runtime decoding",
                native_verified.get("diagnostics"))
            if name == "feature-lab":
                executed = invoke(binary, "--exercise-compiled-stdin",
                                  stdin=json.dumps(native_program_wire))
                assert executed == {"dialogueExecuted": True, "interactionExecuted": True}, executed
                full_executed = invoke(binary, "--exercise-compiled-stdin",
                                       stdin=json.dumps(compiled))
                assert full_executed == executed, full_executed
            compare(name, "properties", wire["properties"], shared["properties"])
            native_messages = partial["messages"]
            source = wire["localization"]["sourceLocale"]
            reference_catalogs = {catalog["locale"]: catalog["entries"]
                                  for catalog in wire["localization"]["catalogs"]}
            compare(name, "messages.source", reference_catalogs[source],
                    native_messages["sourceEntries"])
            # Synthetic locale coverage is injected into the in-memory
            # admitted project only; the earlier disk-backed staged lowering
            # has no reason to contain those additional catalogs.
            staged_catalogs = (dict((locale, reference_catalogs[locale])
                                    for locale in native_messages["catalogs"])
                               if name == "extended-locales" else reference_catalogs)
            compare(name, "messages.catalogs", staged_catalogs,
                    native_messages["catalogs"])
            if name in ("feature-lab", "feature-lab-variants", "source-drift", "lua-spacing",
                        "rml-arguments", "selector-order"):
                # The global Message Variable is now a numeric runtime value,
                # not an unresolved authored key or a warmed runtime-cache ref.
                property = next(item for item in wire["properties"]
                                if item["id"] == "story-message" and item["scope"] == "global")
                message = property["defaultValue"]
                assert message["kind"] == "message" and type(message["id"]) is int
                assert any(entry["messageId"] == message["id"]
                           for catalog in wire["localization"]["catalogs"]
                           for entry in catalog["entries"]), message
                scene = next(item for item in wire["definitions"]["scenes"]
                             if item["id"] == "localized-story")
                events = {item["id"]: item["instruction"]
                          for item in scene["program"]["events"]}
                prefix = "/scenes/localized-story/data/events/"
                for path, expected_lua in (
                    (prefix + "0/source", events["realize"]["source"]),
                    (prefix + "1/text/source/source", events["story"]["text"]["source"]["source"]),
                    (prefix + "2/source", events["read-count"]["source"]),
                ):
                    compare(name, "messages.managedLua." + path, expected_lua,
                            native_messages["managedSources"][path])
                for path, compiled in (
                    (prefix + "@story/text", events["story"]["text"]),
                    (prefix + "@choice/options/@read/label",
                     events["choice"]["options"][0]["label"]),
                    (prefix + "@end/text", events["end"]["text"]),
                ):
                    compare(name, "messages.structuredText." + path, compiled,
                            native_messages["compiledTexts"][path])
                layouts = {item["id"]: item for item in wire["resources"]["layouts"]}
                for layout_id in ("lab-pause", "language-board"):
                    path = f"/layouts/{layout_id}/data/rml/sourceText"
                    compare(name, "messages.rml." + path,
                            layouts[layout_id]["rml"]["text"], native_messages["rmlSources"][path])
                path = "/layouts/language-board/data/lua/sourceText"
                compare(name, "messages.layoutLua." + path,
                        layouts["language-board"]["lua"]["text"],
                        native_messages["managedSources"][path])
                if name in ("source-drift", "feature-lab-variants"):
                    assert any("Révisé 😀 letter for {name}" == entry["value"]
                               for entry in native_messages["sourceEntries"]), name
            if name in ("rml-arguments", "feature-lab-variants"):
                assert any(entry["value"] == "New message {name}" and
                           entry.get("arguments") == [{"name": "name", "type": "printable"}]
                           for entry in native_messages["sourceEntries"]), name
            if name in ("selector-order", "feature-lab-variants"):
                assert any(entry.get("pattern", {}).get("nodes", [{}])[0].get("cases", [])[:2] ==
                           [{"key": "A", "node": 1}, {"key": "a", "node": 2}]
                           for entry in native_messages["sourceEntries"]), name
            if name == "duplicate-text":
                source_text = [entry for entry in native_messages["sourceEntries"]
                               if entry["value"] == "Room starting-room"]
                assert len(source_text) == 2 and source_text[0]["messageId"] != source_text[1]["messageId"]
            if name == "unicode-label":
                assert any(entry["value"] == "ユニコード ☕ 😀"
                           for entry in native_messages["sourceEntries"]), name
            assert not any(item["severity"] == "error" for item in data["loweringDiagnostics"]), (
                name, data["loweringDiagnostics"])
            verified = invoke(binary, "--verify-compiled-stdin", stdin=json.dumps(wire))
            assert verified["verified"], (name, verified.get("diagnostics"))
            compare(name, "saveContract", wire["saveContract"], verified["saveContract"])
            if name in ("audio-loop-plain", "audio-loop-marked"):
                audio = next(asset for asset in wire["resources"]["assets"]
                             if asset["id"] == "pilot-voice-audio")
                if name == "audio-loop-marked":
                    assert audio["audioLoop"] == {"startMs": 125, "endMs": 1500}, audio
                    if "audio-loop-plain" in reordered:
                        assert wire["saveContract"] != reordered["audio-loop-plain"]["saveContract"]
                else:
                    assert "audioLoop" not in audio, audio
            if name == "feature-lab":
                malformed_wire = {**wire, "schemaVersion": -1}
                rejected = invoke(binary, "--verify-compiled-stdin",
                                  stdin=json.dumps(malformed_wire))
                assert rejected["verified"] is False and rejected["diagnostics"], rejected
                assert rejected["diagnostics"][0]["path"] == "/schemaVersion", rejected
            missing = data["unsupportedFamilies"]
            assert "programs.room-scene" not in missing and "programs.dialogue-interaction" not in missing
            assert "properties.message" not in missing
            print(f"{name}: PASS full native Compiled Project, Flow Prediction, localization, "
                  f"Save Contract, and staged gameplay families (native determinism); "
                  f"staged-draft omissions {', '.join(missing)}; "
                  f"source messages={len(reference_catalogs[source])}, save={wire['saveContract']}")
            checked += 1
        # A focused selection can intentionally contain only rejected inputs;
        # still exercise all their diagnostic assertions without requiring a
        # successful compilation that was not requested.
        expected_successes = (
            1 if any(case.get("ok") for case in cases.values())
            else 0
        ) if os.environ.get("NOVELTEA_PARITY_CASES") else 5
        assert checked >= expected_successes
        # An edited Lua literal may change its source text, but tracked source
        # identity must not silently receive a new package-local ID.
        drift_case = "source-drift" if "source-drift" in cases else "feature-lab-variants"
        if drift_case in cases and "feature-lab" in cases:
            stable = "48d01321-b758-5fcd-8380-42872aef0bd1"
            assert cases["feature-lab"]["native"]["messages"]["ids"][stable] == \
                   cases[drift_case]["native"]["messages"]["ids"][stable]
        # Verify mismatch reporting pinpoints the actual family and ordered index.
        assert difference(["a", "b"], ["b", "a"], "/resources/assets")[0] == "/resources/assets/0"
        print(f"Native complete Compiled Project cold determinism PASSED: {checked} complete-wire cases; "
              "staged-draft omissions never publish.")


if __name__ == "__main__":
    main()
