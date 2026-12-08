"""Narrow #734 validation, package closure and optional static pixel witnesses.

Use a disposable copy of the existing V1 spatial-reference fixture. None of
these mutations introduce the future Room/Interactable authoring schema.
"""

import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zipfile
import zlib

from focused_render import decode_png, verify_pixels


def write_image(project, name, rgb):
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data +
                struct.pack(">I", zlib.crc32(kind + data)))

    path = f"assets/images/{name}.png"
    pixels = (b"\0" + bytes(rgb) * 8) * 8
    (project / path).write_bytes(
        b"\x89PNG\r\n\x1a\n" +
        chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) +
        chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))
    record = project / "records/assets" / f"{name}.yaml"
    record.write_text(f"""id: {name}
label: {name}
data:
  kind: image
  source: {{type: project-file, path: {path}}}
  sampling: nearest
  mimeType: image/png
  extension: .png
  imageMetadata: {{width: 8, height: 8, hasAlpha: false, orientation: 1}}
""")
    return record, path


def witness(cli, source, render, package):
    with tempfile.TemporaryDirectory(prefix="nt-stage-preparation-") as temp:
        root = Path(temp).resolve()
        project = root / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", project)
        env = {**os.environ, "NOVELTEA_NO_DAEMON": "1", "LIBGL_ALWAYS_SOFTWARE": "1"}
        for key in ("DISPLAY", "WAYLAND_DISPLAY", "NOVELTEA_ENGINE_WORKER",
                    "NOVELTEA_ENGINE_WORKER_SYSTEM_ASSET_ROOT"):
            env.pop(key, None)

        def call(*args, expected=0):
            result = subprocess.run(
                [str(cli), "--json", "--no-daemon", "--project", str(project), *map(str, args)],
                cwd=root, env=env, capture_output=True, text=True, timeout=90)
            assert result.returncode == expected, (args, result.stdout, result.stderr)
            assert not result.stderr, (args, result.stderr)
            response = json.loads(result.stdout)
            assert response["exitCode"] == expected and response["success"] == (expected == 0)
            return response

        def rejected(*args, fragment):
            response = call(*args, expected=4)
            assert any(d["severity"] == "error" and fragment.lower() in
                       (d["code"] + " " + d["message"] + " " + d["path"]).lower()
                       for d in response["diagnostics"]), response
            return response

        stage = project / "records/stages/layered.yaml"
        room = project / "records/rooms/hall.yaml"
        composition = project / "records/compositions/layers.yaml"
        manifest = project / "project.yaml"
        baseline_stage = stage.read_text()
        baseline_room = room.read_text()
        baseline_composition = composition.read_text()
        baseline_manifest = manifest.read_text()
        continuous_stage = baseline_stage.replace("  space: canvas-2d",
                                                  "  space: canvas-2d\n  continuity: continuous")
        stage.write_text(continuous_stage)
        mask_record, mask_path = write_image(project, "input-mask", (240, 0, 0))
        _, drop_path = write_image(project, "drop-mask", (251, 251, 251))
        _, depth_path = write_image(project, "depth-mask", (173, 173, 173))
        _, transition_path = write_image(project, "transition-rule", (83, 83, 83))
        _, unused_path = write_image(project, "unused-witness", (7, 13, 19))
        mask_source = mask_record.read_text()
        # A dependency through a nested Composition is deliberately not a
        # visible Sprite asset. Drop geometry likewise is not rendered.
        region = """      inputRegions:
        - id: selectable
          shape: bounds
          alphaMask: input-mask
          maskMode: indexed
          maskIndex: 240
"""
        authored_composition = baseline_composition.replace(
            "      visual: {kind: image, image: red}\n",
            "      visual: {kind: image, image: red}\n" + region, 1)
        composition.write_text(authored_composition)
        authored_stage = continuous_stage + """    - id: drop
      dropSurface:
        kind: canvas-region
        bounds: {x: 0, "y": 0, width: 100, height: 100}
        mask: drop-mask
        depthMask: {image: depth-mask, minScale: 0.5, maxScale: 1}
"""
        stage.write_text(authored_stage)
        room.write_text(baseline_room.replace("  exits:", """  dropSurfaces:
    - slotId: canvas
      node: {compositionInstances: [], terminal: [drop]}
  exits:"""))
        material = project / "records/materials/wipe.yaml"
        material.write_text("""id: wipe
label: Wipe
data:
  displayName: Wipe
  base: {kind: preset, preset: transition-rule-mask}
  parameters: {}
  textures:
    s_rule: {source: transition-rule}
""")
        manifest.write_text(baseline_manifest.replace(
            "      kind: cut\n      durationMs: 0\n      color: null",
            "      kind: material\n      durationMs: 300\n      color: null\n"
            "      material: {$ref: {collection: materials, id: wipe}}",
            1))

        call("validate")
        room_source = room.read_text()
        room.write_text(room_source.replace("  dropSurfaces:",
                                            "    - {slotId: duplicate, stage: layered}\n  dropSurfaces:"))
        rejected("validate", fragment="continuous")
        room.write_text(room_source)
        stage.write_text(authored_stage.replace("continuity: continuous", "continuity: invalid"))
        rejected("validate", fragment="continuity")
        stage.write_text(authored_stage)
        mask_record.write_text(mask_source.replace("sampling: nearest", "sampling: linear"))
        rejected("validate", fragment="nearest")
        mask_record.write_text(mask_source)
        stage.write_text(authored_stage.replace("maxScale: 1", "maxScale: 0.25"))
        rejected("validate", fragment="drop")
        stage.write_text(authored_stage)
        project_source = manifest.read_text()
        manifest.write_text(project_source.replace("collection: materials, id: wipe",
                                                   "collection: materials, id: tint", 1))
        rejected("validate", fragment="transition")
        manifest.write_text(project_source)
        call("validate")

        if package:
            for name, profile in (("default", ()), ("profile", ("--profile", "runtime-default"))):
                archive = root / f"{name}.ntpkg"
                call("package", "export", "--output", archive, *profile)
                with zipfile.ZipFile(archive) as exported:
                    names = set(exported.namelist())
                    assert {mask_path, drop_path, depth_path, transition_path} <= names, names
                    assert unused_path not in names, names
                    game = json.loads(exported.read("game"))
                    assert next(s for s in game["stages"] if s["id"] == "layered")["continuity"] == "continuous"
                    assert game["settings"]["roomNavigationTransition"]["material"]["id"] == "wipe"

        if render:
            output = root / "frame.png"
            extent = (320, 180)

            def frame(subject, identity, expected=0):
                return call("render", subject, identity, "--backend", "software",
                            "--width", extent[0], "--height", extent[1],
                            "--output", output, expected=expected)

            frame("stage", "layered")
            pixels = verify_pixels(output, "layered", extent)
            first = output.read_bytes()
            frame("stage", "layered")
            assert output.read_bytes() == first, "Fixed Stage render changed"
            frame("room", "hall")
            assert verify_pixels(output, "layered", extent) == pixels, "Static Room diverged"
            frame("composition", "layers")
            composition_png = output.read_bytes()
            frame("composition", "layers")
            assert output.read_bytes() == composition_png, "Fixed Composition render changed"
            mask_record.write_text(mask_source.replace("sampling: nearest", "sampling: linear"))
            failure = frame("stage", "layered", expected=4)
            assert any("nearest" in d["message"].lower() for d in failure["diagnostics"]), failure
            assert output.read_bytes() == composition_png, "Failed render replaced output"
            mask_record.write_text(mask_source)
            # Stage resolve runs in a detached Room snapshot, never for a
            # standalone Stage render. Use a direct authored node so the hook
            # does not rely on inherited Composition-private identity.
            stage.write_text(authored_stage + """    - id: witness
      bounds: {x: 0, "y": 0, width: 400, height: 400}
      visual: {kind: image, image: red}
""")
            bootstrap = project / "scripts/bootstrap.lua"
            bootstrap.write_text("""hooks.register('stage', 'resolve', 'layered', 'stage-hooks', 'resolve')
return {}
""")
            (project / "records/scripts/stage-hooks.yaml").write_text("""id: stage-hooks
label: Stage hooks
data:
  source: {kind: project-file, path: scripts/stage-hooks.lua}
""")
            (project / "scripts/stage-hooks.lua").write_text("""return { resolve = function(ctx, stage)
    assert(stage.set_node_visible(ctx.slot, 'witness', false))
end }
""")
            frame("stage", "layered")
            assert decode_png(output)[2] != pixels, "Direct Stage witness is not visible"
            frame("room", "hall")
            assert verify_pixels(output, "layered", extent) == pixels, "Stage resolve did not hide witness"
            resolved = output.read_bytes()
            frame("room", "hall")
            assert output.read_bytes() == resolved, "Static Room resolve is not deterministic"
    print("Stage preparation CLI witness passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("cli", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("--render", action="store_true")
    parser.add_argument("--package", action="store_true")
    args = parser.parse_args()
    witness(args.cli.resolve(), args.source.resolve(), args.render, args.package)
