"""Native-only witnesses for the #805 compiler discrepancy (#829)."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


binary, source = (Path(value).resolve() for value in sys.argv[1:3])


def compile_project(root, mode="--emit-native-runtime-semantic"):
    result = subprocess.run(
        [binary, root, mode],
        capture_output=True, text=True, timeout=180, check=True,
    )
    response = json.loads(result.stdout)
    assert response.get("ok"), response
    return response["compiledProject"]


def material(wire):
    return next(item for item in wire["resources"]["materialInterfaces"]
                if item["id"] == "lab-world-pbr")


with tempfile.TemporaryDirectory(prefix="noveltea-native-prediction-") as temporary:
    root = Path(temporary) / "project"
    shutil.copytree(source / "tests/projects/feature-lab", root,
                    ignore=shutil.ignore_patterns(".noveltea", "node_modules"),
                    symlinks=True)
    wire = compile_project(root)
    prediction = wire["flowPrediction"]
    point = {
        "kind": "dialogue-position", "dialogue": {"kind": "dialogue", "id": "active-text"},
        "blockId": "notice", "stage": "present-segment", "segmentId": "diff", "cursor": 0,
    }
    matches = [item for item in prediction["slices"] if item["point"] == point]
    assert len(matches) == 1, matches
    dependencies = [dependency for index in matches[0]["dependencyGroups"]
                    for dependency in prediction["dependencyGroups"][index]]
    icon = {"kind": "asset", "asset": {"kind": "asset", "id": "pilot-button-sprite"}}
    # The three inline icons in this segment must resolve to a single asset
    # dependency at the actual presentation point, not merely somewhere in
    # the compiled resource table.
    assert dependencies.count(icon) == 1, dependencies
    assert set(material(wire)["modelTextureChannels"]) == {
        "baseColor", "metallicRoughness", "normal", "occlusion", "emissive",
    }
    assert material(wire)["textureAssets"] == []
    # Preset interfaces and the Save Contract must be identical at the
    # logical compiler and runtime semantic boundaries. Physical package
    # profile filtering is a separate operation, not a compiler input.
    logical = compile_project(root, "--emit-native-compiled")
    assert wire["flowPrediction"] == logical["flowPrediction"]
    assert wire["saveContract"] == logical["saveContract"]

    record = root / "records/materials/lab-world-pbr.yaml"
    with record.open("a", encoding="utf-8") as output:
        output.write("  textures:\n    s_baseColor:\n      source: pilot-button-sprite\n")
    modified = compile_project(root)
    assert material(modified)["textureAssets"] == [icon["asset"]]
    assert modified["saveContract"] != wire["saveContract"]

    # Use a real custom Engine3D shader whose reflected optional sampler set
    # differs from the base preset, without changing any existing Model slot.
    fragment = root / "shaders/semantic-model.fs.sc"
    shutil.copyfile(source / "engine/shaders/bgfx/world/noveltea_3d_lighting.sc",
                    root / "shaders/noveltea_3d_lighting.sc")
    shader = (source / "engine/shaders/bgfx/world/fs_engine_3d_pbr.sc").read_text()
    fragment.write_text(shader.replace("SAMPLER2D(s_emissive, 4);", "").replace(
        "texture2D(s_emissive, uv).rgb * u_emissiveFactor.rgb * u_emissiveFactor.a",
        "vec3(0.0)"), encoding="utf-8")
    custom = root / "records/materials/semantic-model.yaml"
    custom.write_text("""id: semantic-model
label: Semantic model reflection
data:
  base: {kind: preset, preset: engine-3d-pbr}
  shader:
    fragment: {kind: project, path: shaders/semantic-model.fs.sc}
""", encoding="utf-8")
    reflected = compile_project(root)
    reflected_interface = next(item for item in reflected["resources"]["materialInterfaces"]
                               if item["id"] == "semantic-model")
    assert set(reflected_interface["modelTextureChannels"]) == {
        "baseColor", "metallicRoughness", "normal", "occlusion",
    }, reflected_interface
    assert reflected["saveContract"] != modified["saveContract"]
    assert compile_project(root)["saveContract"] == reflected["saveContract"]

print("Native prediction and Engine3D material evidence witnesses passed.")
