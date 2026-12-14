"""Native-only witnesses for the #805 compiler discrepancy (#829)."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


binary, source = (Path(value).resolve() for value in sys.argv[1:3])


def compile_project(root):
    result = subprocess.run(
        [binary, root, "--emit-native-compiled"],
        capture_output=True, text=True, timeout=180, check=True,
    )
    response = json.loads(result.stdout)
    assert response["ok"], response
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

    record = root / "records/materials/lab-world-pbr.yaml"
    with record.open("a", encoding="utf-8") as output:
        output.write("  textures:\n    s_baseColor:\n      source: pilot-button-sprite\n")
    modified = compile_project(root)
    assert material(modified)["textureAssets"] == [icon["asset"]]
    assert modified["saveContract"] != wire["saveContract"]

print("Native prediction and Engine3D material evidence witnesses passed.")
