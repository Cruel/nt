#!/usr/bin/env python3
"""Package, play, and inspect the authored spatial reference scenes."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile


ROOT = Path(__file__).resolve().parents[1]
COLORS = {
    "red": (224, 32, 32),
    "green": (32, 224, 32),
    "blue": (32, 32, 224),
    "white": (240, 240, 240),
}

POINTERS = {
    "a-click": [(80, "move", 565, 175), (81, "down", 565, 175), (82, "up", 565, 175)],
    "b-hover": [(80, "move", 870, 165)],
    "b-click": [(80, "move", 870, 165), (81, "down", 870, 165), (82, "up", 870, 165)],
    "b-leave": [(80, "move", 870, 165), (81, "down", 870, 165), (82, "up", 870, 165),
                (100, "move", 640, 600)],
    "b-front": [(80, "move", 840, 360), (81, "down", 840, 360), (82, "up", 840, 360)],
    "b-occluded": [(80, "move", 490, 360), (81, "down", 490, 360), (82, "up", 490, 360)],
}
# Debug-player input schedule: each position goes through the normal queued
# Stage transform command, not a renderer-side override.
POSITIONS = {
    "a-dolly": [(80 + i, "layered", "camera", 6 * i, 0, 0) for i in range(1, 21)],
    "b-cross": [(80 + i, "world", "billboard-behind", -1, 0, -1.5 + 0.15 * i)
                for i in range(1, 21)],
}
POSITIONS["b-cross-staged"] = POSITIONS["b-cross"]
PHASE1_VARIANTS = ("a", "a-pan", "a-click", "a-dolly", "b", "b-staged", "b-hover",
            "b-click", "b-leave", "b-front", "b-occluded", "b-cross", "b-cross-staged")
C_VARIANTS = ("c-base", "c-scene-override")
VARIANTS = PHASE1_VARIANTS + C_VARIANTS


def author_stagger_workload(source):
    """Derive a pure Canvas workload from Fixture C's Project scaffold."""
    records = source / "records"
    # No World3D, Scene, or Material overhead in this bounded motion workload.
    for folder in ("stages", "compositions", "motion-tracks", "scenes", "materials"):
        shutil.rmtree(records / folder)
    (records / "stages").mkdir()
    (records / "motion-tracks").mkdir()
    (records / "rooms/hall.yaml").write_text(
        'id: hall\nlabel: Stagger workload\ndata:\n  displayName: Stagger workload\n'
        '  presentationSpace:\n    size: {width: 1920, height: 1080}\n'
        '    defaultView: {center: {x: 960, "y": 540}}\n'
        '  stages: [{slotId: foreground, stage: foreground}]\n')
    node_ids = [f"marker-{index}" for index in range(64)]
    nodes = "".join(
        f'        - id: {node_id}\n'
        f'          transform: {{position: [{(index % 8) * 230 + 40}, '
        f'{(index // 8) * 125 + 60}, 0]}}\n'
        '          bounds: {x: -15, "y": -15, width: 30, height: 30}\n'
        '          visual: {kind: image, image: white}\n'
        for index, node_id in enumerate(node_ids)
    )
    (records / "stages/foreground.yaml").write_text(
        'id: foreground\nlabel: Stagger workload\ndata:\n  space: canvas-2d\n'
        '  nodes:\n'
        '    - id: camera\n      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}\n'
        '    - id: grid\n      motion: {track: grid-stagger}\n      children:\n' + nodes)
    targets = ", ".join(f"[{node_id}]" for node_id in node_ids)
    (records / "motion-tracks/grid-stagger.yaml").write_text(
        'id: grid-stagger\nlabel: Grid stagger\ndata:\n  durationMs: 1630\n'
        '  loop: ping-pong\n  blend: additive\n'
        '  markers:\n    - {timeMs: 500, name: quarter}\n'
        '    - {timeMs: 1000, name: midpoint}\n'
        '  root:\n    type: stagger\n    durationMs: 1630\n    stepMs: 10\n'
        f'    targets: [{targets}]\n'
        '    children:\n      - type: keyframes\n        durationMs: 1000\n'
        '        target: self\n        property: position\n        frames:\n'
        '          - {timeMs: 0, value: [0, 0, 0]}\n'
        '          - {timeMs: 1000, value: [120, 0, 0]}\n')


def package(output, cli, variant):
    directory = output / variant
    directory.mkdir(parents=True, exist_ok=False)
    source = directory / "source"
    family = variant.split("-")[0]
    shutil.copytree(ROOT / "tests/projects" / f"spatial-reference-{family}", source,
                    ignore=shutil.ignore_patterns(".noveltea"))
    if variant == "c-motion-perf":
        author_stagger_workload(source)
    if variant in ("b-motion", "b-motion-perf"):
        # A certification-only derived Project: the exact same authored track
        # is used by a Stage node and a mounted Composition node. No synthetic
        # renderer override or second, handcrafted compiled representation.
        (source / "records/stages/foreground.yaml").write_text(
            'id: foreground\nlabel: Foreground\ndata:\n  space: canvas-2d\n'
            '  nodes:\n'
            '    - id: camera\n      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}\n'
            '    - id: marker\n      bounds: {x: -40, "y": -40, width: 80, height: 80}\n'
            '      visual: {kind: image, image: white}\n      motion: {track: drift}\n'
            '    - id: mount\n      transform: {position: [0, 400, 0]}\n      composition: panel\n'
            '  outputs:\n    - camera: {compositionInstances: [], terminal: [camera]}\n'
            '      target: {kind: viewport, admitsInput: false}\n')
        compositions = source / "records/compositions"
        compositions.mkdir(exist_ok=True)
        (compositions / "panel.yaml").write_text(
            'id: panel\nlabel: Panel\ndata:\n  nodes:\n'
            '    - id: marker\n      bounds: {x: -40, "y": -40, width: 80, height: 80}\n'
            '      visual: {kind: image, image: white}\n      motion: {track: drift}\n')
        tracks = source / "records/motion-tracks"
        tracks.mkdir(exist_ok=True)
        (tracks / "drift.yaml").write_text(
            'id: drift\nlabel: Drift\ndata:\n  durationMs: 1000\n  loop: once\n'
            '  root:\n    type: keyframes\n    durationMs: 1000\n'
            '    target: self\n    property: position\n    frames:\n'
            '      - {timeMs: 0, value: [300, 200, 0]}\n'
            '      - {timeMs: 1000, value: [1500, 200, 0]}\n')
        if variant == "b-motion-perf":
            # Keep 64 shared-track instances active for every sampled frame,
            # with nonoverlapping screen cells rather than a held endpoint.
            stage = source / "records/stages/foreground.yaml"
            text = stage.read_text()
            start = text.index('    - id: marker\n')
            end = text.index('  outputs:\n', start)
            mounts = ''.join(
                f'    - id: mount-{index}\n'
                f'      transform: {{position: [{(index % 8) * 230}, {(index // 8) * 125}, 0]}}\n'
                '      composition: panel\n'
                for index in range(64)
            )
            stage.write_text(text[:start] + mounts + text[end:])
            panel = compositions / "panel.yaml"
            panel.write_text(panel.read_text().replace(
                'x: -40, "y": -40, width: 80, height: 80',
                'x: -15, "y": -15, width: 30, height: 30'))
            drift = tracks / "drift.yaml"
            drift.write_text(drift.read_text().replace('loop: once', 'loop: ping-pong')
                             .replace('[300, 200, 0]', '[40, 60, 0]')
                             .replace('[1500, 200, 0]', '[160, 60, 0]'))
    if variant in ("a-pan", "b-staged", "b-cross-staged", "c-scene-override"):
        manifest_path = source / "project.yaml"
        manifest = manifest_path.read_text()
        entrypoint = "entrypoint:\n  kind: room\n  id: hall\n"
        if manifest.count(entrypoint) != 1:
            raise RuntimeError("Unexpected authored default entrypoint")
        alternate = ("entrypoint:\n  kind: room\n  id: hall-pan\n"
                     if variant == "a-pan" else
                     "entrypoint:\n  kind: scene\n  id: override\n"
                     if variant == "c-scene-override" else
                     "entrypoint:\n  kind: scene\n  id: staged\n")
        manifest_path.write_text(manifest.replace(entrypoint, alternate))
    package_path = directory / "fixture.ntpkg"
    subprocess.run([cli, "--no-daemon", "--project", source, "validate"], check=True)
    subprocess.run([cli, "--no-daemon", "--project", source, "package", "export",
                    "--output", package_path], check=True)
    config = {
        "format": "noveltea.player-config", "formatVersion": 1,
        "displayName": f"Spatial Reference {variant.upper()}",
        "applicationId": f"org.noveltea.spatial-reference-{variant}",
        "saveNamespace": f"org.noveltea.spatial-reference-{variant}",
        "versionName": "1.0.0", "capabilities": [],
        "package": {"path": package_path.name,
                    "sha256": hashlib.sha256(package_path.read_bytes()).hexdigest()},
        "display": {"referenceResolution": {"width": 1920, "height": 1080},
                    "worldRasterPolicy": "capped", "barColor": "#000000"},
        "accessibility": {"uiScale": {"enabled": True, "minimum": 1, "maximum": 2},
                          "textScale": {"enabled": True, "minimum": 1, "maximum": 2}},
    }
    (directory / "player.json").write_text(json.dumps(config, indent=2) + "\n")


def readback(output, variant):
    directory = output / variant
    config = json.loads((directory / "player.json").read_text())
    package_path = directory / "fixture.ntpkg"
    if hashlib.sha256(package_path.read_bytes()).hexdigest() != config["package"]["sha256"]:
        raise RuntimeError(f"{variant}: package/config hash mismatch")
    with zipfile.ZipFile(package_path) as archive:
        manifest = json.loads(archive.read("manifest.json"))
        game = json.loads(archive.read("game"))
        family = variant.split("-")[0]
        expected = [] if family == "a" or variant == "c-motion-perf" else ["spatial-3d"]
        if manifest.get("required_features", []) != expected:
            raise RuntimeError(f"{variant}: unexpected feature requirements: {manifest}")
        if not game["saveContract"].startswith("sc2:"):
            raise RuntimeError(f"{variant}: unexpected Save Contract")
        room = "hall-pan" if variant == "a-pan" else "hall"
        mounts = game["roomStageMounts"][room]
        expected_stages = (["foreground"] if variant == "c-motion-perf" else
                           ["layered-pan"] if variant == "a-pan" else ["layered"]
                           if family == "a" else ["world", "foreground"])
        if [mount["stage"]["id"] for mount in mounts] != expected_stages:
            raise RuntimeError(f"{variant}: unexpected Stage mounts: {mounts}")
        for name in ("white",) if variant == "c-motion-perf" else COLORS:
            if f"assets/images/{name}.png" not in archive.namelist():
                raise RuntimeError(f"{variant}: missing asset {name}")
        if variant == "c-motion-perf":
            stage = next(s for s in game["stages"] if s["id"] == "foreground")
            grid = next(n for n in stage["nodes"] if n["id"] == "grid")
            track = next(t for t in game["motionTracks"] if t["id"] == "grid-stagger")
            targets = [[f"marker-{index}"] for index in range(64)]
            if (grid["motion"]["track"] != {"kind": "motion-track", "id": "grid-stagger"} or
                    [n["id"] for n in grid["children"]] != [t[0] for t in targets] or
                    track["root"]["type"] != "stagger" or track["root"]["stepMs"] != 10 or
                    track["root"]["targets"] != targets or track["loop"] != "ping-pong" or
                    track["blend"] != "additive" or track["durationMs"] != 1630 or
                    [(m["timeMs"], m["name"]) for m in track["markers"]] !=
                    [(500, "quarter"), (1000, "midpoint")]):
                raise RuntimeError(f"{variant}: incomplete 64-target stagger workload")
        elif family == "c":
            tracks = {track["id"]: track for track in game["motionTracks"]}
            if not {"tile-motion", "scene-move"} <= tracks.keys():
                raise RuntimeError(f"{variant}: missing ambient or Scene-only track")
            composition = next(c for c in game["compositions"] if c["id"] == "tile")
            if set(composition["inputs"]) != {"offset", "color", "speed", "image"}:
                raise RuntimeError(f"{variant}: compiled Composition inputs incomplete")
            scene = next(s for s in game["definitions"]["scenes"] if s["id"] == "override")
            cues = [event["instruction"] for event in scene["program"]["events"]]
            if (cues[0]["set"]["image"] != {"kind": "asset", "id": "blue"} or
                    cues[1]["track"] != {"kind": "record", "id": "scene-move"}):
                raise RuntimeError(f"{variant}: Scene-only operands lost in compilation")
        if variant == "b-motion":
            track = next(track for track in game["motionTracks"] if track["id"] == "drift")
            if track["durationMs"] != 1000 or track["root"]["frames"] != [
                {"timeMs": 0, "value": [300, 200, 0]},
                {"timeMs": 1000, "value": [1500, 200, 0]},
            ]:
                raise RuntimeError(f"{variant}: unexpected compiled Motion Track: {track}")
            for collection, owner in [("stages", "foreground"), ("compositions", "panel")]:
                record = next(record for record in game[collection] if record["id"] == owner)
                marker = next(node for node in record["nodes"] if node["id"] == "marker")
                if marker["motion"]["track"] != {"kind": "motion-track", "id": "drift"}:
                    raise RuntimeError(f"{variant}: {owner} lost the authored motion binding")
            # The Electron witness reads the actual exported package, including
            # the compiled Motion Track and its resource bytes.
            for name in ("game", "assets/images/white.png"):
                archive.extract(name, directory / "compiled")
        if variant == "b-motion-perf":
            track = next(track for track in game["motionTracks"] if track["id"] == "drift")
            stage = next(stage for stage in game["stages"] if stage["id"] == "foreground")
            panel = next(panel for panel in game["compositions"] if panel["id"] == "panel")
            mounts = [node for node in stage["nodes"] if node["id"].startswith("mount-")]
            if (track["loop"] != "ping-pong" or len(mounts) != 64 or
                    any(node["composition"] != {"kind": "composition", "id": "panel"} for node in mounts) or
                    panel["nodes"][0]["motion"]["track"] != {"kind": "motion-track", "id": "drift"}):
                raise RuntimeError(f"{variant}: unexpected compiled performance fixture")
    print(f"{variant}: archive hash, features, Save Contract, Stage mounts and assets: pass")


def capture(output, player, variant):
    directory = output / variant
    screenshot = directory / "frame.ppm"
    screenshot.unlink(missing_ok=True)
    env = {**os.environ, "XDG_DATA_HOME": str(directory / "data"),
           "NOVELTEA_PLAYER_SMOKE_FRAMES": "120",
           "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(screenshot)}
    env.pop("NOVELTEA_PLAYER_SMOKE_POINTERS", None)
    if variant in POINTERS:
        schedule = directory / "pointer-events.txt"
        schedule.write_text("".join(" ".join(map(str, event)) + "\n" for event in POINTERS[variant]))
        env["NOVELTEA_PLAYER_SMOKE_POINTERS"] = str(schedule)
    env.pop("NOVELTEA_PLAYER_SMOKE_STAGE_POSITIONS", None)
    if variant in POSITIONS:
        schedule = directory / "stage-positions.txt"
        schedule.write_text("".join(" ".join(map(str, event)) + "\n"
                                    for event in POSITIONS[variant]))
        env["NOVELTEA_PLAYER_SMOKE_STAGE_POSITIONS"] = str(schedule)
    with (directory / "player-stderr.log").open("w") as log:
        subprocess.run(
            [player, "--player-config", directory / "player.json", "--smoke-run-runtime"],
            env=env, stderr=log, check=True, timeout=90,
        )
    if not screenshot.is_file():
        raise RuntimeError(f"{variant}: no player readback")


def read_ppm(path):
    with path.open("rb") as file:
        if file.readline() != b"P6\n":
            raise RuntimeError(f"{path}: expected binary RGB PPM")
        width, height = map(int, file.readline().split())
        if file.readline().strip() != b"255":
            raise RuntimeError(f"{path}: expected 8-bit channels")
        pixels = file.read()
    if (width, height) != (1280, 720) or len(pixels) != width * height * 3:
        raise RuntimeError(f"{path}: unexpected frame size or payload")
    return width, pixels


def verify_motion_performance_frame(path):
    width, pixels = read_ppm(path)
    # Each 30-reference-pixel marker occupies a 20x20 framebuffer rectangle.
    # Check its entire allowed travel strip, not a hardcoded held pose.
    for row in range(8):
        for col in range(8):
            x0, x1 = (round((col * 230 + x) * 2 / 3) for x in (20, 180))
            y0, y1 = (round((row * 125 + y) * 2 / 3) for y in (40, 80))
            bright = sum(
                all(c > 225 for c in pixels[(y * width + x) * 3:(y * width + x) * 3 + 3])
                for y in range(y0, y1) for x in range(x0, x1)
            )
            if not 360 <= bright <= 440:
                raise RuntimeError(f'{path}: missing or unexpected marker in cell ({row}, {col}): {bright} pixels')


def verify(output, variant):
    if variant in ("b-motion-perf", "c-motion-perf"):
        path = output / variant / "frame.ppm"
        verify_motion_performance_frame(path)
        if variant == "c-motion-perf":
            width, pixels = read_ppm(path)
            # At frame 120, the early targets have reached the held end
            # of the ping-pong leg while late targets are staggered behind.
            # Sample interiors and vacated cells, not merely sprite counts.
            for x, y, expected in [(106, 40, COLORS["white"]),
                                   (1152, 623, COLORS["white"]),
                                   (26, 40, (32, 36, 44)),
                                   (1179, 623, (32, 36, 44))]:
                for row in range(y - 2, y + 3):
                    for col in range(x - 2, x + 3):
                        offset = (row * width + col) * 3
                        actual = pixels[offset:offset + 3]
                        if any(abs(a - e) > 12 for a, e in zip(actual, expected)):
                            raise RuntimeError(
                                f"{variant}: stagger witness at ({col}, {row}): "
                                f"expected {expected}, got {tuple(actual)}")
        print(f"{variant}: all 64 animated marker cells visible: pass")
        return
    width, pixels = read_ppm(output / variant / "frame.ppm")
    if variant == "b-motion":
        # The 120-frame smoke uses a fixed 1/60 second delta. The once track
        # must have reached its held endpoint regardless of admission frame.
        samples = [("Stage Motion Track endpoint", 1000, 133, COLORS["white"]),
                   ("Composition Motion Track endpoint", 1000, 400, COLORS["white"])]
        for x, y in [(200, 133), (200, 400)]:
            offset = (y * width + x) * 3
            if all(channel > 220 for channel in pixels[offset:offset + 3]):
                raise RuntimeError(f"{variant}: stale initial pose at ({x}, {y})")
    elif variant == "c-base":
        # At frame 120, the left instance is near the end of its 2000 ms
        # sequence, while the right has advanced at half the rate. The
        # material multiplies the source by mix(white, [.35, .85, 1], strength).
        samples = [
            ("left green source with animated strength", 390, 120, (11, 191, 32)),
            ("right white resource override with tint, half-rate opacity and strength",
             800, 120, (143, 96, 103)),
            ("left initial position vacated", 160, 120, (32, 36, 44)),
            ("right initial position vacated", 693, 120, (32, 36, 44)),
            ("World backdrop through Canvas", 640, 480, COLORS["red"]),
        ]
    elif variant == "c-scene-override":
        # The Scene commits a +360 reference-unit Y offset on the left
        # instance and replaces its image with the Scene-only blue asset.
        samples = [
            ("Scene-only blue source at committed position", 390, 360, (11, 27, 224)),
            ("left pre-cue position vacated", 390, 120, (32, 36, 44)),
            ("right instance unaffected by Scene override", 800, 120, (143, 96, 103)),
            ("World backdrop through Canvas", 640, 480, COLORS["red"]),
        ]
    elif variant == "a":
        samples = [
            ("far layer", 210, 190, COLORS["blue"]),
            ("near layer", 210, 430, COLORS["red"]),
            ("first composition instance", 565, 175, COLORS["green"]),
            ("second composition instance", 880, 175, COLORS["green"]),
            ("flattened shader output", 530, 390, (60, 120, 240)),
            ("flattened inset", 620, 425, (56, 16, 32)),
        ]
    elif variant == "a-dolly":
        samples = [
            ("same-stage far layer retains right interior", 235, 190, COLORS["blue"]),
            ("same-stage near layer vacates right interior", 235, 430, (32, 36, 44)),
            ("same-stage near layer shifts left", 70, 430, COLORS["red"]),
            ("same-stage far layer vacates right edge", 280, 190, (32, 36, 44)),
            ("first composition instance", 485, 175, COLORS["green"]),
            ("second composition instance", 800, 175, COLORS["green"]),
        ]
    elif variant in ("a-pan", "a-click"):
        # Authored alternate camera: pan 120 reference units, zoom 1.1.
        # The far layer translates by half the camera pan, the near layer
        # by the full pan. Both retain the same authored zoom factor.
        samples = [
            ("far layer, panned and zoomed", 117, 162, COLORS["blue"]),
            ("near layer, panned and zoomed", 73, 426, COLORS["red"]),
            ("first composition instance", 472, 156, COLORS["green"]),
            ("second composition instance", 824, 156, COLORS["green"]),
            ("far layer vacated right edge", 287, 190, (32, 36, 44)),
            ("near layer vacated right edge", 287, 430, (32, 36, 44)),
        ]
    else:
        panel_color = {"b-hover": (56, 16, 32), "b-click": (8, 112, 32),
                       "b-leave": (8, 16, 224)}.get(variant, (60, 120, 240))
        samples = [
            ("foreground canvas", 100, 100, COLORS["white"]),
            ("billboard depth crossing" if variant in ("b-cross", "b-cross-staged")
             else "opaque box occludes rear billboard", 490, 360,
             COLORS["green"] if variant in ("b-cross", "b-cross-staged") else COLORS["red"]),
            ("front billboard occludes plane", 840, 360, COLORS["green"]),
            ("angled LayoutSurface Material output", 870, 165, panel_color),
        ]
        if variant in ("b-staged", "b-cross-staged"):
            samples.append(("screen dialogue background", 1000, 675, (17, 20, 24)))
        else:
            samples.append(("exploration without dialogue", 1000, 675, (32, 36, 44)))
        if variant in ("b-front", "b-occluded"):
            samples.append(("authored interaction marker", 1150, 85,
                            (224, 32, 224) if variant == "b-front" else (32, 36, 44)))
    for label, x, y, expected in samples:
        # Interior 5x5 pixel regions avoid edge coverage and allow small
        # cross-driver color differences without accepting the wrong layer.
        for row in range(y - 2, y + 3):
            for column in range(x - 2, x + 3):
                offset = (row * width + column) * 3
                actual = tuple(pixels[offset:offset + 3])
                if any(abs(a - e) > 12 for a, e in zip(actual, expected)):
                    raise RuntimeError(
                        f"{variant}: {label} at ({column}, {row}): "
                        f"expected {expected} ±12, got {actual}"
                    )
        print(f"{variant}: {label}: pass")
    if variant in POSITIONS:
        log = (output / variant / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_STAGE_POSITIONS_QUEUED={len(POSITIONS[variant])}" not in log:
            raise RuntimeError(f"{variant}: incomplete Stage transform command schedule")
        print(f"{variant}: complete Stage transform command schedule: pass")
    if variant in ("b-hover", "b-click", "b-leave"):
        visible = int(variant == "b-leave")
        log = (output / variant / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_CURSOR_VISIBLE={visible}" not in log:
            raise RuntimeError(f"{variant}: expected cursor visibility {visible}")
        print(f"{variant}: SDL cursor visibility: pass")


def scrub(output, runner):
    directory = output / "c-base"
    readback(output, "c-base")
    compiled = directory / "scrub-compiled"
    compiled.mkdir(exist_ok=True)
    with zipfile.ZipFile(directory / "fixture.ntpkg") as archive:
        archive.extractall(compiled)
        game = json.loads(archive.read("game"))
        materials = json.loads(archive.read("shader-materials.json"))
        resources = []
        for asset in game["resources"]["assets"]:
            if asset["kind"] != "image":
                continue
            data = archive.read(asset["path"])
            resources.append({
                "resourceId": "asset:" + asset["id"],
                "sourceKind": "authoring-asset",
                "logicalPath": "project:/" + asset["path"],
                "contentHash": "sha256:" + hashlib.sha256(data).hexdigest(),
                "byteSize": len(data), "kind": "image",
                "assetId": asset["id"], "sampling": asset["sampling"],
                "width": asset["width"], "height": asset["height"],
            })
        for shader_id, shader in materials["shaders"].items():
            for shader_stage, stage in shader["stages"].items():
                entry = stage["compiled"]["glsl-330"]
                data = archive.read(entry["runtimePath"].removeprefix("project:/"))
                if (len(data) != entry["byteSize"] or
                        "sha256:" + hashlib.sha256(data).hexdigest() != entry["byteHash"]):
                    raise RuntimeError("Fixture C shader output failed manifest verification")
                resources.append({
                    "resourceId": f"shader:{shader_id}:{shader_stage}:glsl-330",
                    "sourceKind": "shader-compiled-output",
                    "logicalPath": entry["runtimePath"],
                    "contentHash": entry["byteHash"], "byteSize": len(data),
                    "kind": "shader-binary", "shaderId": shader_id,
                    "shaderStage": shader_stage,
                })
    (compiled / "focused-resources.json").write_text(json.dumps(resources, indent=2) + "\n")
    subprocess.run([runner], env={**os.environ,
                                   "NOVELTEA_FIXTURE_C_COMPILED": str(compiled)},
                   check=True, timeout=90)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=["package", "readback", "capture", "verify", "scrub"])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--fixture", choices=[*VARIANTS, "both", "all", "c", "b-motion", "b-motion-perf",
                                               "c-motion-perf"],
                        default="both")
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--player", type=Path)
    parser.add_argument("--scrub-runner", type=Path)
    args = parser.parse_args()
    if args.phase == "package" and args.cli is None:
        parser.error("--cli is required for package")
    if args.phase == "capture" and args.player is None:
        parser.error("--player is required for capture")
    if args.phase == "scrub":
        if args.scrub_runner is None or args.fixture != "c-base":
            parser.error("scrub requires --fixture c-base and --scrub-runner")
        scrub(args.output.resolve(), args.scrub_runner.resolve(strict=True))
        return
    variants = (PHASE1_VARIANTS if args.fixture == "both" else
                VARIANTS if args.fixture == "all" else
                C_VARIANTS if args.fixture == "c" else (args.fixture,))
    for variant in variants:
        if args.phase == "package":
            package(args.output.resolve(), args.cli.resolve(strict=True), variant)
        elif args.phase == "readback":
            readback(args.output.resolve(), variant)
        elif args.phase == "capture":
            capture(args.output.resolve(), args.player.resolve(strict=True), variant)
        else:
            verify(args.output.resolve(), variant)


if __name__ == "__main__":
    main()
