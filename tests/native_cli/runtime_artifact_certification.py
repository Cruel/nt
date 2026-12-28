"""Native cold artifact certification of resource closure and package invariants.

Source authority is admitted by the native C++ Project owner. Independent
native assembly and runtime decoding verify the published artifact.
"""
import json
from copy import deepcopy
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from zipfile import ZipFile

binary, source = map(lambda p: Path(p).resolve(), sys.argv[1:3])


def invoke(command, input_text=None, cwd=None):
    process = subprocess.run(command, input=input_text, text=True,
                             capture_output=True, cwd=cwd, timeout=240)
    if process.returncode:
        raise AssertionError(f"{command} failed: {process.stderr[-3500:]}")
    return json.loads(process.stdout)


def difference(expected, actual, path=""):
    if type(expected) is not type(actual):
        return path, expected, actual
    if isinstance(expected, dict):
        for key in sorted(expected.keys() | actual.keys()):
            if key not in expected or key not in actual:
                return f"{path}/{key}", expected.get(key, "<absent>"), actual.get(key, "<absent>")
            found = difference(expected[key], actual[key], f"{path}/{key}")
            if found:
                return found
    elif isinstance(expected, list):
        if len(expected) != len(actual):
            return f"{path}/length", len(expected), len(actual)
        for index, (left, right) in enumerate(zip(expected, actual)):
            found = difference(left, right, f"{path}/{index}")
            if found:
                return found
    elif expected != actual:
        return path, expected, actual
    return None


def verify_native_artifact(name, result, profile):
    """Assert published logical package invariants independently of the compiler."""
    assert result["status"] == "prepared", (name, result.get("diagnostics", [])[:8])
    artifact = result["artifact"]
    wire = artifact["compiledProject"]
    assert artifact["schema"] == "noveltea.prepared-runtime-artifact", name
    assert artifact["profile"] == profile, name
    assert artifact["gameplayJson"] == json.dumps(wire, ensure_ascii=False,
                                                  sort_keys=True, separators=(",", ":")), name
    verified = invoke([str(binary), "--verify-compiled-stdin"], artifact["gameplayJson"])
    assert verified["verified"], (name, verified.get("diagnostics", [])[:8])
    options, preview = artifact["packageOptions"], artifact["manifestPreview"]
    for key in ("projectName", "projectVersion", "display", "accessibility", "platform",
                "shaderVariants", "requiredShaderBinaryPaths"):
        assert options[key] == preview[key], (name, key)
    assert options["projectName"] == wire["project"]["name"], name
    assert options["projectVersion"] == wire["project"]["version"], name
    for key in ("kind", "includeChecksums", "stripShaderSources"):
        assert options[key] == profile[key], (name, key)
    files = artifact["fileEntries"]
    assert preview["assetCount"] == len(files), name
    assert options["fileEntries"] == [
        {key: value for key, value in entry.items() if key not in ("assetId", "kind")}
        for entry in files], name
    package_paths = [entry["packagePath"] for entry in files + options["textEntries"]]
    assert len(package_paths) == len(set(package_paths)), name
    assert preview["entryCount"] == 1 + len(package_paths) + int(
        "shaderMaterialMetadata" in options), name
    assert artifact["requiredShaderBinaryPaths"] == options["requiredShaderBinaryPaths"], name
    assert not any(d["severity"] == "error" for d in artifact["diagnostics"]), name
    assert artifact["sourceFingerprint"], name
    localization = artifact["localization"]
    assert localization["defaultLocale"] in localization["includedLocales"], name


def compile_pinned(project, native, root):
    return invoke([str(binary), "--compile-admitted-stdin"], json.dumps({
        "admittedProject": project,
        "sourceRevisions": native["sourceRevisions"],
        "projectRoot": str(root),
    }))

def verify_repeatable_artifact(name, request, result):
    profile = request["profile"]
    verify_native_artifact(name, result, profile)
    compile_request = request["project"]
    if "sourceRevisions" in request:
        compile_request = {
            "admittedProject": request["project"],
            "sourceRevisions": request["sourceRevisions"],
            "projectRoot": request["projectRoot"],
        }
    compiled = invoke([str(binary), "--compile-admitted-stdin"], json.dumps(compile_request))
    assembly_request = {key: value for key, value in request.items()
                        if key not in ("sourceRevisions", "projectRoot")}
    repeated = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
        **assembly_request, "compiledProject": compiled,
    }))
    verify_native_artifact(name + " repeat", repeated, profile)
    mismatch = difference(result["artifact"], repeated["artifact"])
    assert mismatch is None, (name, mismatch)


def check_input_region_export():
    native = invoke([str(binary), str(source / "tests/projects/spatial-reference-a"),
                     "--emit-native-prepared"])
    assert native["status"] == "prepared", native.get("diagnostics", [])[:5]
    # Isolate the Feature Contract Graph from the ordinary authoring reference
    # inventory: none of these new assets appears in that inventory.
    project = deepcopy(native["project"])
    for asset_id in ("region-export-mask", "region-export-interactable-mask", "profile-export-gallery",
                     "region-export-unused", "icon-export-stage"):
        record = deepcopy(project["assets"]["white"])
        record["id"] = asset_id
        record["label"] = asset_id
        record["data"]["aliases"] = []
        record["data"]["sampling"] = "nearest"
        record["data"]["source"]["path"] = f"assets/images/{asset_id}.png"
        project["assets"][asset_id] = record
    def asset_ref(id):
        return {"$ref": {"collection": "assets", "id": id}}

    project["unlocks"] = {"gallery": {"kind": "cg", "asset": asset_ref("profile-export-gallery")}}
    project["stages"]["layered"]["data"]["nodes"].append({
        "id": "icon-only-label",
        "text": {"bounds": {"x": 0, "y": 0, "width": 100, "height": 40},
                 "content": {"markup": "active-text",
                             "source": {"kind": "inline", "text": "[icon=icon-export-stage]"}}},
    })
    node = project["compositions"]["layers"]["data"]["nodes"][0]
    node["inputRegions"] = [{
        "id": "export-region", "shape": "bounds", "alphaMask": asset_ref("region-export-mask"),
        "maskMode": "indexed", "maskIndex": 2, "hitTolerance": 4,
        "highlight": {"kind": "default"},
    }]
    project.setdefault("interactables", {})["export-interactable"] = {
        "id": "export-interactable", "label": "Export Interactable",
        "archetype": None, "archetypeOverrides": {}, "traits": [], "defaultProperties": [],
        "data": {
            "displayName": "Export Interactable", "stackable": False, "stackLimit": None,
            "features": [], "inventories": [],
            "presentation": {
                "visual": {"kind": "image", "image": asset_ref("white")},
                "materialApplication": None, "inputRegions": [],
                "inputRegions": [{
                    "id": "export-region", "label": "Export region",
                    "condition": {"kind": "always"}, "inputOrder": 0,
                    "target": {"kind": "owner"}, "highlight": {"kind": "default"},
                    "shape": {"kind": "rect", "bounds": {"x": 0, "y": 0, "width": 1, "height": 1}},
                    "alphaMask": asset_ref("region-export-interactable-mask"),
                    "maskMode": "indexed", "maskIndex": 2, "hitTolerance": 4,
                }],
            },
        },
    }
    compiled = invoke([str(binary), "--compile-admitted-stdin"], json.dumps(project))
    assert "definitions" in compiled, compiled.get("diagnostics")
    prepared = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
        "project": project, "compiledProject": compiled,
        "referencedAssetIds": native["referencedAssetIds"],
        "materialEffectiveInputs": native["materialEffectiveInputs"],
        "profile": {**native["artifact"]["profile"], "excludeUnusedAssets": True},
    }))
    assert prepared["status"] == "prepared", prepared.get("diagnostics", [])[:5]
    artifact = prepared["artifact"]
    retained = {asset["id"] for asset in artifact["compiledProject"]["resources"]["assets"]}
    payload = {entry["assetId"] for entry in artifact["fileEntries"]}
    for ids in (retained, payload):
        assert "region-export-mask" in ids, "Input Region mask was pruned"
        assert "region-export-interactable-mask" in ids, "Reusable Interactable mask was pruned"
        assert "profile-export-gallery" in ids, "Unlock-only gallery Asset was pruned"
        assert "icon-export-stage" in ids, "Stage Text icon-only Asset was pruned"
        assert "region-export-unused" not in ids, "Unreferenced control was retained"
    verified = invoke([str(binary), "--verify-compiled-stdin"], artifact["gameplayJson"])
    assert verified["verified"], verified.get("diagnostics", [])[:8]


def check_inline_icon_export():
    """Prove authored Message and Lua-only icon assets survive exact locale projection."""
    with tempfile.TemporaryDirectory(prefix="nt-icon-export-") as directory:
        fixture = Path(directory) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", fixture)
        assets = fixture / "records/assets"
        images = fixture / "assets/images"
        for asset_id in ("icon-source", "icon-french", "icon-lua", "icon-unused",
                         "icon-shared", "icon-shared-fr"):
            (assets / f"{asset_id}.yaml").write_text(
                (assets / "white.yaml").read_text().replace("white", asset_id))
            shutil.copyfile(images / "white.png", images / f"{asset_id}.png")
        message_id = "79100000-0000-4000-8000-000000000001"
        (fixture / "i18n/messages.yaml").write_text(
            f"""messages:
  {message_id}:
    kind: named
    key: test.icon
    source: "[icon=icon-source][icon=icon-shared]"
structuredMessageIds: {{}}
""")
        with (fixture / "i18n/project.yaml").open("a") as stream:
            stream.write("  fr:\n    supported: true\n    parentLocale: en\n    fontStack: null\n")
        locales = fixture / "i18n/locales"
        locales.mkdir(exist_ok=True)
        (locales / "fr.yaml").write_text(
            f"""{message_id}:
  origin: human
  review: reviewed
  sourceFingerprint: fnv1a:00000000000000000000000000000000
  text: "[icon=icon-french][icon=icon-shared]"
""")
        mappings = fixture / "i18n/assets"
        mappings.mkdir(exist_ok=True)
        (mappings / "fr.yaml").write_text("""icon-shared:
  asset: icon-shared-fr
  origin: human
  review: reviewed
  sourceFingerprint: fnv1a:00000000000000000000000000000000
""")
        with (fixture / "records/stages/layered.yaml").open("a") as stream:
            stream.write("""    - id: icon-only-label
      text:
        bounds: {x: 0, "y": 0, width: 100, height: 40}
        content: {localized: test.icon, markup: active-text}
""")
        scenes = fixture / "records/scenes"
        scenes.mkdir(exist_ok=True)
        (scenes / "icon-proof.yaml").write_text("""id: icon-proof
label: Icon proof
data:
  displayName: Icon proof
  stage: {kind: inherited}
  events:
    - id: localized
      label: Localized
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      type: show-text
      text: {localized: test.icon, markup: active-text}
      speaker: null
      wait: input
    - id: dynamic
      label: Dynamic
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      type: show-text
      text:
        markup: active-text
        lua: "return '[icon=' .. 'icon-lua' .. ']'"
        additionalDependencies:
          targets:
            - {kind: record, collection: assets, id: icon-lua}
      speaker: null
      wait: input
  terminal: {kind: return, outcome: null}
""")
        native = invoke([str(binary), str(fixture), "--emit-native-prepared"])
        assert native["status"] == "prepared", (native.get("error"), native.get("diagnostics", [])[:8])
        assert "icon-lua" in native["referencedAssetIds"], "Lua dependency was not admitted"
        compiled = invoke([str(binary), "--compile-admitted-stdin"], json.dumps(native["project"]))
        assert "definitions" in compiled, compiled.get("diagnostics", [])
        for selected in (["en"], ["fr"], ["en", "fr"]):
            prepared = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
                "project": native["project"], "compiledProject": compiled,
                "referencedAssetIds": native["referencedAssetIds"],
                "materialEffectiveInputs": native["materialEffectiveInputs"],
                "profile": {**native["artifact"]["profile"], "excludeUnusedAssets": True,
                            "localization": {"locales": selected, "defaultLocale": selected[0],
                                             "quality": "development"}},
            }))
            assert prepared["status"] == "prepared", prepared.get("diagnostics", [])[:8]
            artifact = prepared["artifact"]
            wire = artifact["compiledProject"]
            expected = ({"icon-source"} if "en" in selected else set()) | (
                {"icon-french"} if "fr" in selected else set())
            excluded = {"icon-source", "icon-french"} - expected
            retained = {asset["id"] for asset in wire["resources"]["assets"]}
            payload = {entry["assetId"] for entry in artifact["fileEntries"]}
            predicted = {dep["asset"]["id"] for group in wire["flowPrediction"]["dependencyGroups"]
                         for dep in group if dep["kind"] == "asset"}
            for ids in (retained, payload):
                assert expected | {"icon-lua"} <= ids, (selected, ids)
                assert not (excluded | {"icon-unused"}) & ids, (selected, ids)
            assert expected <= predicted and not excluded & predicted, (selected, predicted)
            assert "icon-shared" in retained and "icon-shared" in predicted
            assert ("icon-shared" in payload) == ("en" in selected), (selected, payload)
            assert ("icon-shared-fr" in retained) == ("fr" in selected), (selected, retained)
            assert ("icon-shared-fr" in payload) == ("fr" in selected), (selected, payload)
            verified = invoke([str(binary), "--verify-compiled-stdin"], artifact["gameplayJson"])
            assert verified["verified"], verified.get("diagnostics", [])[:8]
        # Removing the declaration leaves the constructed icon string opaque
        # to static inclusion. It must not retain the otherwise unused Asset.
        scene_path = scenes / "icon-proof.yaml"
        authored = scene_path.read_text()
        declaration = ("        additionalDependencies:\n"
                       "          targets:\n"
                       "            - {kind: record, collection: assets, id: icon-lua}\n")
        assert authored.count(declaration) == 1
        scene_path.write_text(authored.replace(declaration, ""))
        undeclared = invoke([str(binary), str(fixture), "--emit-native-prepared"])
        assert undeclared["status"] == "prepared", undeclared.get("diagnostics", [])
        assert "icon-lua" not in undeclared["referencedAssetIds"]
        assert "icon-lua" not in {
            item["id"] for item in undeclared["artifact"]["compiledProject"]["resources"]["assets"]}


def check_voice_locale_export(native):
    """Voice-only variants survive filtering without inventing Source mappings."""
    project = deepcopy(native["project"])
    localization = project["localization"]
    localization["audioLocales"] = ["ko"]
    localization["assets"].setdefault("fr", {})
    localization["assets"]["ko"] = {}

    def variant(base, locale):
        variant_id = f"{base}-{locale}-761"
        record = deepcopy(project["assets"][base])
        record["id"] = variant_id
        record["label"] = variant_id
        record["data"]["aliases"] = []
        record["data"]["source"]["path"] = f"assets/audio/{variant_id}.mp3"
        project["assets"][variant_id] = record
        localization["assets"][locale][base] = {
            "asset": {"$ref": {"collection": "assets", "id": variant_id}},
            "origin": "human", "review": "reviewed",
            "sourceFingerprint": "fnv1a:" + "0" * 32,
        }
        return variant_id

    voice = "pilot-voice-audio"
    cue = "pilot-cue-audio"
    music = "music-loop"
    voice_fr = variant(voice, "fr")
    cue_fr = variant(cue, "fr")
    music_fr = variant(music, "fr")
    voice_ko = variant(voice, "ko")
    localization["assets"]["ko"][cue] = {"useSource": True}
    # music has no ko realization and therefore must remain absent.
    profile = {**native["artifact"]["profile"],
               "localization": {"locales": ["fr"], "defaultLocale": "fr",
                                "quality": "development"}}
    referenced = sorted(set(native["referencedAssetIds"]) | {voice, cue, music})
    compiled = compile_pinned(project, native, source / "tests/projects/feature-lab")
    assert compiled["localization"]["audioLocales"] == ["ko"]
    artifact = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
        "project": project, "compiledProject": compiled,
        "referencedAssetIds": referenced,
        "materialEffectiveInputs": native["materialEffectiveInputs"],
        "profile": profile,
    }))
    assert artifact["status"] == "prepared", artifact.get("diagnostics", [])[:6]
    verify_repeatable_artifact("voice-only locale", {
        "project": project, "referencedAssetIds": referenced,
        "materialEffectiveInputs": native["materialEffectiveInputs"],
        "profile": profile,
        "sourceRevisions": native["sourceRevisions"],
        "projectRoot": str(source / "tests/projects/feature-lab"),
    }, artifact)
    wire = artifact["artifact"]["compiledProject"]
    assert wire["localization"]["audioLocales"] == ["ko"]
    assert [locale["locale"] for locale in wire["localization"]["locales"]] == ["fr"]
    assets = {item["id"]: item for item in wire["resources"]["assets"]}
    for base, localized in (
        (voice, {"fr": voice_fr, "ko": voice_ko}),
        (cue, {"fr": cue_fr, "ko": None}),
        (music, {"fr": music_fr}),
    ):
        actual = {mapping["locale"]: mapping for mapping in assets[base]["localized"]}
        assert set(actual) == set(localized), actual
        for locale, target in localized.items():
            assert actual[locale]["state"] == ("source" if target is None else "variant")
            if target is not None:
                assert actual[locale]["asset"]["id"] == target
                assert target in assets
    verified = invoke([str(binary), "--verify-compiled-stdin"], artifact["artifact"]["gameplayJson"])
    assert verified["verified"], verified.get("diagnostics", [])[:8]


def check_voice_locale_source_admission():
    with tempfile.TemporaryDirectory(prefix="nt-761-voice-locale-") as temp:
        fixture = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/feature-lab", fixture)
        policy = fixture / "i18n/project.yaml"
        original_policy = policy.read_text()
        policy.write_text(original_policy + "\naudioLocales: [ko]\n")
        mapping = fixture / "i18n/assets/ko.yaml"
        mapping.write_text(
            "pilot-voice-audio:\n"
            "  asset: pilot-cue-audio\n"
            "  origin: human\n"
            "  review: reviewed\n"
            "  sourceFingerprint: fnv1a:00000000000000000000000000000000\n"
        )
        def prepare():
            return invoke([str(binary), str(fixture), "--emit-native-prepared"])

        valid = prepare()
        assert valid["status"] == "prepared", valid.get("diagnostics", [])[:6]
        assert valid["project"]["localization"]["audioLocales"] == ["ko"]
        assert valid["artifact"]["compiledProject"]["localization"]["audioLocales"] == ["ko"]
        assert all(locale["locale"] != "ko"
                   for locale in valid["artifact"]["compiledProject"]["localization"]["locales"])
        original_mapping = mapping.read_text()
        mapping.write_text(original_mapping.replace("pilot-cue-audio", "ui-pattern"))
        wrong_kind = prepare()
        assert wrong_kind["status"] == "blocked", wrong_kind.get("diagnostics", [])[:6]
        assert any(d["path"].startswith("/localization/assets/ko/pilot-voice-audio")
                   for d in wrong_kind["diagnostics"]), wrong_kind["diagnostics"][:6]
        mapping.unlink()
        missing = prepare()
        assert missing["status"] == "blocked", missing.get("diagnostics", [])[:6]
        assert any(d["path"].startswith("/localization/audioLocales")
                   for d in missing["diagnostics"]), missing["diagnostics"][:6]


def check_simulation_material_export():
    with tempfile.TemporaryDirectory(prefix="nt-simulation-material-") as folder:
        project = Path(folder) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", project,
                        ignore=shutil.ignore_patterns(".noveltea"))
        (project / "shaders" / "field.fs.sc").write_text(
            """$input v_texcoord0
#include "bgfx_shader.sh"
#include "simulation/simulation_inputs.sc"
SAMPLER2D(s_prevState1, 1);
uniform vec4 u_scale;
void main()
{
    vec4 previous = texture2D(s_prevState1, v_texcoord0);
    gl_FragData[0] = previous * u_scale;
    gl_FragData[1] = vec4(-simulationImpulse(v_texcoord0)) + u_impulseDir[0];
}
""", encoding="utf-8")
        presets = {
            "water-field": "simulation-shallow-water",
            "trail-field": "simulation-trail-fade",
            "custom-field": "simulation-trail-fade",
        }
        for name, preset in presets.items():
            shader = ("  shader: {fragment: {kind: project, path: shaders/field.fs.sc}}\n"
                      if name == "custom-field" else "")
            (project / "records" / "materials" / f"{name}.yaml").write_text(
                f"id: {name}\nlabel: {name}\ndata:\n  displayName: {name}\n"
                f"  base: {{kind: preset, preset: {preset}}}\n{shader}"
                "  parameters: {}\n  textures: {}\n", encoding="utf-8")

        prepared = invoke([str(binary), str(project), "--emit-native-physical"])
        assert prepared["status"] == "prepared", prepared.get("diagnostics", [])[:8]
        artifact = prepared["artifact"]
        verified = invoke([str(binary), "--verify-compiled-stdin"], artifact["gameplayJson"])
        assert verified["verified"], verified.get("diagnostics", [])[:8]
        package = Path(folder) / "simulation.ntpkg"
        written = invoke([str(binary), "--write-native-package-stdin"], json.dumps({
            "project": artifact["compiledProject"],
            "options": artifact["packageOptions"],
            "outputPath": str(package),
        }))
        assert written.get("success"), written

        with ZipFile(package) as archive:
            metadata = json.loads(archive.read("shader-materials.json"))
            variants = {"glsl-330", "essl-300", "metal"}
            for name, preset in presets.items():
                material = metadata["materials"][name]
                assert material["role"] == "simulation" and "shaderOutput" not in material
                shader = metadata["shaders"][material["shader"]]
                assert shader["roles"] == ["simulation"]
                for stage in ("vertex", "fragment"):
                    compiled = shader["stages"][stage]["compiled"]
                    assert set(compiled) == variants
                    suffix = "vs" if stage == "vertex" else "fs"
                    for variant, entry in compiled.items():
                        path = entry["runtimePath"]
                        if name == "custom-field":
                            assert path.startswith("project:/")
                            assert path.removeprefix("project:/") in archive.namelist()
                        else:
                            program = preset.replace("-", "_")
                            assert path == f"system:/shaders/bgfx/{variant}/{program}.{suffix}.bin"
                if name == "custom-field":
                    assert set(shader["uniforms"]) == {"u_scale"}
                    assert shader["samplers"]["s_prevState1"]["stage"] == 1
        print("Simulation Material presets and custom raw MRT shader packaged across three variants")


def main():
    check_simulation_material_export()
    if "--inline-icons-only" in sys.argv[3:]:
        check_inline_icon_export()
        print("Inline icon locale projection and dynamic dependency admission passed")
        return
    if "--voice-locales-only" in sys.argv[3:]:
        native = invoke([str(binary), str(source / "tests/projects/feature-lab"),
                         "--emit-native-prepared"])
        assert native["status"] == "prepared", native.get("diagnostics", [])[:5]
        check_voice_locale_export(native)
        check_voice_locale_source_admission()
        print("Voice-only locale export passed")
        return
    check_input_region_export()
    if "--input-region-only" in sys.argv[3:]:
        print("Input Region package mask inclusion and unused-asset pruning passed")
        return
    check_inline_icon_export()
    for name, fixture in (("feature-lab", source / "tests/projects/feature-lab"),):
        native = invoke([str(binary), str(fixture), "--emit-native-prepared"])
        assert native["status"] == "prepared", (name, native.get("diagnostics", [])[:5])
        check_voice_locale_export(native)
        check_voice_locale_source_admission()
        compiled = compile_pinned(native["project"], native, fixture)
        assert "localization" in compiled, "Native compiled input is invalid"
        verify_repeatable_artifact(name, {
            "project": native["project"],
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": native["artifact"]["profile"],
            "sourceRevisions": native["sourceRevisions"],
            "projectRoot": str(fixture),
        }, native)
        assert native["artifact"]["gameplayJson"] == json.dumps(
            native["artifact"]["compiledProject"], separators=(",", ":"), ensure_ascii=False)
        # Custom shaders have not been reflected at this logical seam. Their
        # admitted ActiveText declarations must survive into gameplay wire.
        material = next(item for item in native["artifact"]["compiledProject"]["resources"]
                        ["materialInterfaces"] if item["id"] == "lab-text")
        assert {parameter["name"] for parameter in material["parameters"]} >= {"u_amount", "u_tint"}, material
        physical = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
            "project": native["project"], "compiledProject": compiled,
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": native["artifact"]["profile"], "projectRoot": str(fixture),
        }))
        assert physical["status"] == "prepared", physical.get("diagnostics", [])[:4]
        assert physical["artifact"]["fileEntries"], "Missing physical file entries"
        for entry in physical["artifact"]["fileEntries"]:
            assert Path(entry["source"]).is_relative_to(fixture), entry
        assert physical["artifact"]["sourceFingerprint"] == native["artifact"]["sourceFingerprint"]
        decoded = invoke([str(binary), "--verify-compiled-stdin"],
                         native["artifact"]["gameplayJson"])
        assert decoded["verified"], decoded.get("diagnostics", [])
        exercised = invoke([str(binary), "--exercise-compiled-stdin"],
                           native["artifact"]["gameplayJson"])
        assert exercised["dialogueExecuted"] and exercised["interactionExecuted"], (
            "Prepared gameplay JSON does not execute in the native engine")
        alternate_profile = {**native["artifact"]["profile"],
                             "excludeUnusedAssets": False, "stripShaderSources": False,
                             "localization": {"locales": ["fr", "fr-CA", "en"],
                                              "defaultLocale": "fr", "quality": "reviewed-release"}}
        alternate = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
            "project": native["project"], "compiledProject": compiled,
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": alternate_profile,
        }))
        assert alternate["status"] == "prepared", alternate.get("diagnostics", [])[:5]
        verify_repeatable_artifact(name + " alternate", {
            "project": native["project"], "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": alternate_profile,
            "sourceRevisions": native["sourceRevisions"], "projectRoot": str(fixture),
        }, alternate)

        # Quality diagnostics must not silently omit stale but otherwise valid
        # authored translations or localized Asset variants.
        stale_project = deepcopy(native["project"])
        stale_project["localization"]["translations"]["fr"]["25700000-0000-4000-8000-000000000001"][
            "sourceFingerprint"] = "fnv1a:" + "0" * 32
        stale_project["localization"]["translations"]["fr"]["f0b75a61-85b2-53fd-9d5f-5b43eb6bb8f1"][
            "sourceFingerprint"] = "fnv1a:" + "0" * 32
        stale_project["localization"]["assets"]["fr"]["ui-pattern"]["sourceFingerprint"] = (
            "fnv1a:" + "0" * 32)
        stale_compiled = compile_pinned(stale_project, native, fixture)
        stale = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
            "project": stale_project, "compiledProject": stale_compiled,
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": alternate_profile,
        }))
        verify_repeatable_artifact(name + " stale", {
            "project": stale_project, "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": alternate_profile,
            "sourceRevisions": native["sourceRevisions"], "projectRoot": str(fixture),
        }, stale)
        warning_codes = [item["code"] for item in stale["artifact"]["diagnostics"]]
        assert "localization.export.message_outdated" in warning_codes, warning_codes[-4:]
        assert any(item["code"] == "localization.export.message_outdated" and
                   item["path"].endswith("/f0b75a61-85b2-53fd-9d5f-5b43eb6bb8f1")
                   for item in stale["artifact"]["diagnostics"])
        assert "localization.export.asset_outdated" in warning_codes, warning_codes[-4:]

        blocked = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
            "project": native["project"],
            "compiledProject": compiled,
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": {**native["artifact"]["profile"], "localization": {
                "locales": ["unknown"], "defaultLocale": "unknown", "quality": "release"}},
        }))
        assert blocked["status"] == "blocked" and "artifact" not in blocked
        assert any(d["code"] == "localization.export.locale_not_supported" for d in blocked["diagnostics"])
        malformed = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
            "project": native["project"], "compiledProject": {},
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": native["artifact"]["profile"],
        }))
        assert malformed["status"] == "blocked" and "artifact" not in malformed
        assert any(d["code"] == "runtime-artifact.compiled.invalid" for d in malformed["diagnostics"])
        no_entrypoint = deepcopy(native["project"])
        no_entrypoint["entrypoint"] = None
        entrypoint_block = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
            "project": no_entrypoint, "compiledProject": compiled,
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": native["artifact"]["profile"],
        }))
        assert entrypoint_block["status"] == "blocked" and "artifact" not in entrypoint_block
        assert any(d["code"] == "runtime-package.entrypoint.required"
                   for d in entrypoint_block["diagnostics"])

        # Inputs are never permitted to smuggle an external physical package
        # source through an otherwise valid compiled authoring wire.
        traversal_project = deepcopy(native["project"])
        traversal_project["scripts"][next(iter(traversal_project["scripts"]))]["data"][
            "source"] = {"kind": "project-file", "path": "../outside.lua"}
        unsafe = invoke([str(binary), "--assemble-admitted-stdin"], json.dumps({
            "project": traversal_project, "compiledProject": compiled,
            "referencedAssetIds": native["referencedAssetIds"],
            "materialEffectiveInputs": native["materialEffectiveInputs"],
            "profile": native["artifact"]["profile"], "projectRoot": "/tmp/project",
        }))
        assert unsafe["status"] == "blocked" and "artifact" not in unsafe
        assert any(d["code"] == "runtime-artifact.preparation.invalid" for d in unsafe["diagnostics"])
        print(f"{name}: native artifact, locale, source closure and runtime execution certified")


if __name__ == "__main__":
    main()
