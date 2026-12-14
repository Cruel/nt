"""Native validation, binding repair, Stage import and package closure of Model Reference."""
import json
import math
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile

from focused_render import decode_png


def color_bounds(pixels, width, height, color, y_min, y_max):
    """Measure solid-color interiors, not an implementation-derived pose."""
    needle = bytes((*color, 255))
    points = []
    offset = pixels.find(needle, 4 * width * y_min, 4 * width * y_max)
    while offset >= 0:
        if offset % 4 == 0:
            points.append((offset // 4 % width, offset // 4 // width))
        offset = pixels.find(needle, offset + 1, 4 * width * y_max)
    assert points, (color, y_min, y_max)
    xs, ys = zip(*points)
    return (sum(xs) / len(xs) + .5, sum(ys) / len(ys) + .5,
            max(xs) - min(xs) + 1, max(ys) - min(ys) + 1, len(points))


def verify_rigid_scrub(call, directory):
    # Independent geometry oracle for the 9m orthographic camera at 1280x720:
    # 80 pixels/metre, no owning Stage transform or camera change.
    previous = {}
    for time_ms in (0, 500, 1200, 2000, 500):
        output = directory / f"rigid-{time_ms}-{len(previous)}.png"
        call("render", "stage", "articulated-rigid", "--backend", "software",
             "--locale", "en", "--width", 1280, "--height", 720,
             "--time-ms", time_ms, "--output", output)
        width, height, pixels = decode_png(output)
        assert (width, height) == (1280, 720)
        if time_ms in previous:
            assert pixels == previous[time_ms], "Repeated 500ms scrub changed pixels"
        previous[time_ms] = pixels
        t = time_ms / 1000
        angle = math.pi * t / 2
        door_width = 80 * abs(math.cos(angle)) + 120 * abs(math.sin(angle))
        door_height = 80 * abs(math.sin(angle)) + 120 * abs(math.cos(angle))
        for name, color, band, expected in (
            ("door", (255, 0, 0), (270, 450),
             (400 + 160 * t, 360, door_width, door_height, 9600)),
            ("marker", (0, 255, 0), (120, 270),
             (640 + 40 * t, 200, 80, 80, 6400)),
            ("lever", (0, 255, 0), (500, 650), (640, 560, 80, 80, 6400)),
            ("dial", (0, 0, 255), (120, 440),
             (880, 360 - 80 * (t % 2), 80, 80, 6400)),
        ):
            observed = color_bounds(pixels, width, height, color, *band)
            # Rasterization can remove edge pixels, but must not shift the
            # centroid or materially change the transformed extent or area.
            assert all(abs(a - b) <= 1.5 for a, b in zip(observed[:2], expected[:2])), (
                time_ms, name, observed, expected)
            assert all(abs(a - b) <= 6 for a, b in zip(observed[2:4], expected[2:4])), (
                time_ms, name, observed, expected)
            assert .9 * expected[4] <= observed[4] <= 1.05 * expected[4], (
                time_ms, name, observed, expected)
    print("Articulated rigid native static scrub: independent pose oracle and repeat passed.")


def import_playback_stage(stage):
    # Import is the source of all Model occurrence transforms. Select the
    # imported ortho camera and widen its view for the five-object witness;
    # do not modify any imported Model's owning Stage transform.
    stage = json.loads(json.dumps(stage))
    data = stage["data"]
    clips = {("A", "B"): "Coupled", ("D",): "Independent",
             ("DescendantOnly",): "ChildOnly"}
    for node in data["nodes"]:
        if "model" in node:
            clip = clips.get(tuple(node["model"]["roots"]))
            if clip:
                node["model"]["clips"] = [
                    {"clip": clip, "clock": "gameplay", "loopMode": "once"}]
        if node.get("camera", {}).get("projection") == "orthographic-3d":
            node["camera"]["verticalSize"] = 9
            data["outputs"][0]["camera"]["terminal"] = [node["id"]]
    return stage


def verify_import_scrub(call, directory, destination, stage):
    original = destination.read_bytes()
    stage = import_playback_stage(stage)
    try:
        destination.write_text(json.dumps(stage))
        call("validate")
        for time_ms in (0, 500, 1200, 2000):
            output = directory / f"import-{time_ms}.png"
            call("render", "stage", stage["id"], "--backend", "software",
                 "--locale", "en", "--width", 1280, "--height", 720,
                 "--time-ms", time_ms, "--output", output)
            width, height, pixels = decode_png(output)
            assert (width, height) == (1280, 720)
            travel = time_ms / 2000
            for label, color, x, y in (
                ("A", (255, 0, 0), travel, 0),
                ("B", (0, 255, 0), -2 + travel, 0),
                ("C", (0, 0, 255), 2, 0),
                ("D", (255, 255, 0), 0, 2 + travel),
                ("Child", (255, 0, 255), travel, -2),
            ):
                observed = color_bounds(pixels, width, height, color, 0, height)
                expected = (640 + 80 * x, 360 - 80 * y, 64, 64, 4096)
                assert all(abs(a - b) <= 1.5 for a, b in zip(observed[:2], expected[:2])), (
                    time_ms, label, observed, expected)
                # The exact-color interior can lose one antialiased pixel
                # at each edge of the projected quad.
                assert all(abs(a - b) <= 3 for a, b in zip(observed[2:4], expected[2:4])), (
                    time_ms, label, observed, expected)
                assert .9 * expected[4] <= observed[4] <= 1.04 * expected[4], (
                    time_ms, label, observed, expected)
    finally:
        destination.write_bytes(original)
    print("Imported Stage: five distinct animated/promoted object readbacks passed.")


def witness(cli, source, project, package_export, render=False, preparation=None):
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
    if render:
        verify_rigid_scrub(call, project.parent)
    static = inspect("static-multimaterial")
    assert static["defaultScene"] is None
    assert len(static["scenes"]) == 2
    assert "model.unlit_fallback" not in {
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
    if render:
        verify_import_scrub(call, project.parent, destination, imported["stage"])
    # A selected static root under a non-TRS ancestor cannot be promoted.
    # Keep the glTF itself structurally valid and restore the exact source.
    import_source = project / "assets/models/stage-import.glb"
    import_bytes = import_source.read_bytes()
    size = struct.unpack_from("<I", import_bytes, 12)[0]
    sheared = json.loads(import_bytes[20:20 + size])
    c = next(i for i, node in enumerate(sheared["nodes"]) if node["name"] == "C")
    parent = len(sheared["nodes"])
    sheared["nodes"].append({
        "name": "ShearedAncestor", "children": [c],
        "matrix": [1, 0, 0, 0, .5, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1],
    })
    roots = sheared["scenes"][0]["nodes"]
    roots[roots.index(c)] = parent
    encoded = json.dumps(sheared, separators=(",", ":")).encode()
    encoded += b" " * (-len(encoded) % 4)
    body = (struct.pack("<II", len(encoded), 0x4E4F534A) + encoded
            + import_bytes[20 + size:])
    try:
        import_source.write_bytes(struct.pack("<III", 0x46546C67, 2, 12 + len(body)) + body)
        rejected("model.import_ancestor_matrix", *base, "invalid-shear", "--scene", "Main",
                 "--mode", "selected", "--node", c, "--dry-run")
    finally:
        import_source.write_bytes(import_bytes)
    # Negative source witnesses live only in the disposable Project. Restore
    # the exact bytes even if a future validation unexpectedly admits one.
    static_path = project / "assets/models/static-multimaterial.glb"
    original = static_path.read_bytes()
    json_size = struct.unpack_from("<I", original, 12)[0]
    document = json.loads(original[20:20 + json_size])
    binary_chunk = original[20 + json_size:]

    def mutate_source(mutate, code="model.invalid_source"):
        changed = json.loads(json.dumps(document))
        mutate(changed)
        encoded = json.dumps(changed, separators=(",", ":")).encode()
        encoded += b" " * (-len(encoded) % 4)
        body = struct.pack("<II", len(encoded), 0x4E4F534A) + encoded + binary_chunk
        static_path.write_bytes(struct.pack("<III", 0x46546C67, 2, 12 + len(body)) + body)
        rejected(code, "asset", "inspect", "static-multimaterial")

    try:
        static_path.write_bytes(original[:len(original) // 2])
        rejected("model.invalid_source", "asset", "inspect", "static-multimaterial")
        # Skinning and morph targets are supported by the current Model
        # contract. Exercise malformed indices, not their mere presence.
        mutate_source(lambda doc: doc.update(skins=[{"joints": [len(doc["nodes"])]}]))
        mutate_source(lambda doc: doc["meshes"][0]["primitives"][0].update(
            targets=[{"POSITION": len(doc["accessors"])}]))
        mutate_source(lambda doc: doc["extensionsUsed"].append("KHR_draco_mesh_compression"))
        mutate_source(lambda doc: doc["meshes"][0]["primitives"][0].update(mode=1))
        def over_budget(doc):
            # Structurally valid scene with 513 independent nodes. Share the
            # existing mesh so only the scene-node budget is exceeded.
            doc["nodes"] = [{"name": f"Tile{i}", "mesh": 0} for i in range(513)]
            doc["scenes"] = [{"name": "Main", "nodes": list(range(513))}]

        mutate_source(over_budget, "model.budget_exceeded")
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
        def verify_admission(path, manifest, prepared=None):
            if preparation is None:
                return
            request = {"features": manifest.get("required_features", [])}
            if prepared is not None:
                request["preparedModel"] = str(prepared)
            subprocess.run([str(preparation), "--model-package-admission", str(path)],
                           input=json.dumps(request), text=True, check=True, timeout=120)

        # Include the actual imported Stage, with the same authored playback
        # and camera selection used by the independent readback oracle. This
        # makes the runtime witness reachable through an ordinary Room exit.
        destination.write_text(json.dumps(import_playback_stage(imported["stage"])))
        imported_room = project / "records/rooms/imported-stage.yaml"
        imported_room.write_text("""id: imported-stage
label: Imported Stage
data:
  displayName: Imported Stage
  stages:
    - {slotId: imported, stage: generated-stage}
""")
        room = project / "records/rooms/static-multimaterial.yaml"
        room.write_text(room.read_text() +
                        "    - {id: imported, label: Imported Stage, direction: north, target: imported-stage}\n")
        package = project.parent / "fixture.ntpkg"
        # French paint is the localized witness. Other messages and images
        # deliberately exercise the development-quality source fallback.
        call("package", "export", "--output", package, "--allow-localization-warnings")
        with ZipFile(package) as archive:
            manifest = json.loads(archive.read("manifest.json"))
            features = set(manifest["required_features"])
            assert {"spatial-3d", "model-3d", "model-3d-ozz"} <= features, features
            names = set(archive.namelist())
            for asset_id in ("static-multimaterial", "articulated-rigid"):
                assert f"assets/.prepared-models/{asset_id}/model.ntpm" in names, names
            assert not any(name.endswith((".glb", ".gltf")) for name in names), names
            prepared = project.parent / "articulated-rigid.ntpm"
            prepared.write_bytes(archive.read("assets/.prepared-models/articulated-rigid/model.ntpm"))
        verify_admission(package, manifest, prepared)

        # Derive controlled feature-closure variants by removing the other
        # mounted Rooms and Stages, but retain the entire Model Asset library.
        # An unused animated source must not enable the runtime evaluator.
        room = project / "records/rooms/static-multimaterial.yaml"
        static_stage = project / "records/stages/static-multimaterial.yaml"
        room.write_text(room.read_text().split("  exits:")[0])
        (project / "records/rooms/articulated-rigid.yaml").unlink()
        imported_room.unlink()
        stage.unlink()
        destination.unlink()
        (project / "records/motion-tracks/marker-motion.yaml").unlink()
        (project / "records/scripts/articulation.yaml").unlink()
        (project / "scripts/articulation.lua").unlink()

        def feature_package(label, required):
            path = project.parent / f"{label}.ntpkg"
            call("package", "export", "--output", path, "--allow-localization-warnings")
            with ZipFile(path) as archive:
                manifest = json.loads(archive.read("manifest.json"))
                # The canonical manifest omits the field for no requirements.
                actual = set(manifest.get("required_features", [])) & {
                    "spatial-3d", "model-3d", "model-3d-ozz"}
                assert actual == set(required), (label, actual, required)
                geometry = {name for name in archive.namelist() if name.endswith(".ntpm")}
                assert bool(geometry) == ("model-3d" in required), (label, geometry)
            verify_admission(path, manifest)
            return geometry

        assert feature_package("static-only", {"spatial-3d", "model-3d"}) == {
            "assets/.prepared-models/static-multimaterial/model.ntpm"}
        # A static root of an animated source still needs the asset-wide
        # prepared evaluator even though no initial clip is requested.
        base_stage = """id: static-multimaterial
label: Feature closure probe
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {position: [0, 0, 10]}
      camera: {projection: orthographic-3d, verticalSize: 9, near: 0.1, far: 100}
    - id: probe
      {attachment}
  outputs:
    - camera: {compositionInstances: [], terminal: [camera]}
      target: {kind: viewport}
"""
        # format only the placeholder; literal YAML flow mappings use braces.
        static_stage.write_text(base_stage.replace("{attachment}",
            "model: {asset: stage-import, scene: Main, roots: [C]}"))
        assert feature_package("static-root-animated-source",
                               {"spatial-3d", "model-3d", "model-3d-ozz"}) == {
            "assets/.prepared-models/stage-import/model.ntpm"}
        static_stage.write_text(base_stage.replace("{attachment}",
            "mesh: {primitive: box, size: [1, 1, 1]}"))
        feature_package("primitive-only", {"spatial-3d"})
        static_stage.write_text("""id: static-multimaterial
label: Canvas feature closure probe
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d, referenceSize: [1280, 720]}
    - id: probe
      bounds: {x: 0, "y": 0, width: 1280, height: 720}
      visualColor: "#ff0000"
  outputs:
    - camera: {compositionInstances: [], terminal: [camera]}
      target: {kind: viewport}
""")
        feature_package("canvas-only", set())
        print("Model Reference packaged feature closures passed (animated, static, mixed, primitive, canvas).")
    print("Model Reference native binding, Stage import and validation checks passed.")


if __name__ == "__main__":
    cli, repo = map(lambda arg: Path(arg).resolve(strict=True), sys.argv[1:3])
    preparation = None
    if "--preparation" in sys.argv:
        preparation = Path(sys.argv[sys.argv.index("--preparation") + 1]).resolve(strict=True)
    def run(directory):
        witness(cli, repo / "tests/projects/model-reference", directory / "project",
                "--package" in sys.argv, "--render" in sys.argv, preparation)
        if "--player" in sys.argv:
            assert "--package" in sys.argv and "--render" in sys.argv
            player = Path(sys.argv[sys.argv.index("--player") + 1]).resolve(strict=True)
            subprocess.run([sys.executable, str(Path(__file__).with_name("model_reference_player.py")),
                            "--player", str(player), "--package", str(directory / "fixture.ntpkg"),
                            "--output", str(directory / "player"), "--scrub-dir", str(directory)],
                           check=True)

    if "--output" in sys.argv:
        output = Path(sys.argv[sys.argv.index("--output") + 1]).resolve()
        output.mkdir(parents=True, exist_ok=False)
        run(output)
    else:
        with tempfile.TemporaryDirectory(prefix="nt-model-reference-") as temp:
            run(Path(temp))
