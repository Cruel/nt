"""Public Model Asset admission, inspection, texture extraction and dependency transactions."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


binary, repo = map(lambda path: Path(path).resolve(), sys.argv[1:3])
env = {**os.environ, "NOVELTEA_NO_DAEMON": "1"}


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
            "baseColorTexture": {"index": 0}}}],
        "textures": [{"source": 0}],
    }


with tempfile.TemporaryDirectory(prefix="noveltea-model-cli-") as directory:
    root = Path(directory)
    project = root / "project"
    invoke("project", "create", project, "--name", "Model Import")

    def command(*args, **kwargs):
        return invoke("--project", project, *args, **kwargs)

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
    assert '"defaultScene": null' in command("asset", "inspect", model["assetId"], json_output=False)

    record = project / "records/assets" / (model["assetId"] + ".yaml")
    before = record.read_bytes()
    planned = command("asset", "import", source_path, "--extract-textures", "--dry-run")
    assert len(planned["assets"]) == 2 and record.read_bytes() == before
    assert not (project / next(asset["projectRelativePath"] for asset in planned["assets"]
                               if asset["kind"] == "image")).exists()
    extracted = command("asset", "import", source_path, "--extract-textures")
    assert len(extracted["assets"]) == 2, extracted
    linked = command("asset", "inspect", model["assetId"])["model"]["bindings"]
    assert len(linked) == 1 and linked[0]["resolvedIndex"] == 0, linked
    image_id = linked[0]["image"]["$ref"]["id"]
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
    print("Model Asset import, dependency revision, inspection and extraction passed.")
