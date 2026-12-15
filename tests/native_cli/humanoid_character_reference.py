#!/usr/bin/env python3
"""Public CLI admission and package witnesses for the permanent humanoid Project."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from zipfile import ZipFile

from procedural_vrm_fixtures import generate, glb, negative_avatar
from model_reference_player import prepare_package, verify_template_rejection

SOURCE = Path(__file__).resolve().parents[1] / "projects/humanoid-character-reference"


def command(cli, project, *args, success=True):
    result = subprocess.run(
        [str(cli), "--no-daemon", "--json", "--project", str(project), *map(str, args)],
        env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=120)
    assert (result.returncode == 0) == success, (args, result.stdout, result.stderr)
    response = json.loads(result.stdout)
    assert response["success"] == success, response
    return response


def diagnostic(response, code, severity=None):
    assert any(d["code"] == code and (severity is None or d["severity"] == severity)
               for d in response["diagnostics"]), response


def inspect(cli, project):
    authored = {p: p.read_bytes() for p in project.rglob("*") if p.is_file()}
    for asset, mode, outline in (("avatar", "expression", "worldCoordinates"),
                                 ("bone-gaze", "bone", "screenCoordinates")):
        response = command(cli, project, "asset", "inspect", asset)
        diagnostic(response, "model.vrm_first_person_ignored", "warning")
        model = response["model"]
        assert len(model["humanoid"]["bones"]) == 55 and not model["animationOnly"], model
        assert abs(model["humanoid"]["restHipsHeight"] - 1) < 1e-6
        assert model["meta"]["authors"] == ["NovelTea"]
        assert model["meta"]["licenseUrl"] == "https://vrm.dev/licenses/1.0/"
        assert model["meta"]["thumbnailDataUrl"].startswith("data:image/png;base64,")
        assert model["lookAt"]["type"] == mode
        material = model["materials"][0]
        assert not material["unlit"], material
        assert material["mtoon"]["outlineMode"] == outline, material
        assert len(material["mtoon"]["textureSlots"]) == 6
        expressions = {e["name"]: e for e in model["expressions"]}
        assert expressions["happy"]["morphBindCount"] == 2
        assert all(expressions["happy"][k] == 1 for k in ("colorBindCount", "textureBindCount"))
        assert len(model["skins"]) == 1 and len(model["skins"][0]["joints"]) == 2
        assert expressions["blink"]["isBinary"] and "aa" in expressions
        assert model["springBones"]["interactionCount"] == 8, model["springBones"]
        assert model["constraints"] == [{"node": 18, "source": 2, "type": "rotation", "weight": .5}]
    motion = command(cli, project, "asset", "inspect", "motion")["model"]
    assert motion["animationOnly"] and not motion["scenes"] and not motion["meshes"]
    assert len(motion["humanoid"]["bones"]) == 55
    assert abs(motion["humanoid"]["restHipsHeight"] - 1.4) < 1e-6
    clips = {c["name"]: c for c in motion["vrmaClips"]}
    for name, interpolation in (("ExpressionStep", "step"), ("ExpressionCubic", "cubic-spline"),
                                ("Mixed", "linear"), ("ExpressionLinear", "linear")):
        assert clips[name]["expressions"] == [
            {"name": "happy", "interpolation": interpolation, "keyCount": 2}], clips[name]
    assert clips["Mixed"]["lookAt"]["keyCount"] == 2
    assert clips["GazeBaseline"]["lookAt"]["keyCount"] == 2
    assert clips["Retarget"]["hasBoneTracks"]
    assert all(path.read_bytes() == content for path, content in authored.items())


def export(cli, project, package):
    response = command(cli, project, "package", "export", "--output", package)
    attribution = [d for d in response["diagnostics"] if d["code"] == "model.vrm_attribution"]
    assert len(attribution) == 2 and all(d["severity"] == "info" for d in attribution), response
    assert any("Humanoid Character Reference" in d["message"] and "NovelTea" in d["message"]
               for d in attribution)
    with ZipFile(package) as archive:
        manifest = json.loads(archive.read("manifest.json"))
        assert {"model-3d", "model-3d-ozz", "model-3d-vrm"} <= set(manifest["required_features"])
        for asset in ("avatar", "bone-gaze", "motion", "plain"):
            assert f"assets/.prepared-models/{asset}/model.ntpm" in archive.namelist()


def negatives(cli, project):
    path = project / "assets/models/reference.vrm"
    original = path.read_bytes()
    try:
        for case, code, success in (
            ("legacy", "model.unsupported_vrm_version", False),
            ("scale", "model.invalid_source", False),
            ("cycle", "model.invalid_source", False),
            ("pairs", "model.budget_exceeded", False),
            ("limit-required", "model.unsupported_extension", False),
            ("limit-optional", "model.ignored_extension", True),
        ):
            path.write_bytes(glb(*negative_avatar(case)))
            response = command(cli, project, "validate", success=success)
            diagnostic(response, code)
    finally:
        path.write_bytes(original)
    stage = project / "records/stages/humanoid.yaml"
    original = stage.read_bytes()
    try:
        stage.write_text(original.decode().replace("model: {asset: bone-gaze}", "model: {asset: motion}"))
        diagnostic(command(cli, project, "validate", success=False), "model.animation_only_asset")
    finally:
        stage.write_bytes(original)
    stage = project / "records/stages/runtime.yaml"
    original = stage.read_bytes()
    try:
        stage.write_text(original.decode().replace("modelNode: head", "modelNode: hairTip"))
        diagnostic(command(cli, project, "validate", success=False), "model.tracked_region_target")
    finally:
        stage.write_bytes(original)
    command(cli, project, "validate")


GATE_MODELS = {
    "avatar": "model: {asset: avatar}",
    "vrma": """model:
        asset: avatar
        clips:
          - {clip: Retarget, clipAsset: motion}""",
    "mtoon": "mesh: {primitive: box, size: [1, 1, 1], materialApplication: {material: mtoon}}",
    "explicit-ik": """model:
        asset: plain
        ik:
          - binding: {start: leftUpperArm, mid: leftLowerArm, end: leftHand}
            target: {kind: worldPoint, position: [0.4, 1.4, 0.3]}
            poleVector: [0, 0, 1]""",
    "non-vrm": "model: {asset: plain}",
}


def gate_packages(cli, root, disabled_player=None):
    for case, attachment in GATE_MODELS.items():
        directory = root / case
        directory.mkdir()
        project = directory / "project"
        shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
            ".noveltea", "*.vrm", "*.vrma", "*.glb"))
        generate(project / "assets/models", reference=True)
        (project / "records/characters/hero.yaml").unlink()
        (project / "records/stages/runtime.yaml").unlink()
        (project / "records/rooms/runtime.yaml").unlink()
        room = project / "records/rooms/humanoid.yaml"
        room.write_text(room.read_text().split("  exits:")[0] + "  exits: []\n")
        if case == "avatar":
            # Compatible VRMA libraries become dynamic dependencies of a VRM
            # target even without an initial clip. Remove the library record
            # only in this leg to isolate the avatar trigger.
            (project / "records/assets/motion.yaml").unlink()
        (project / "records/stages/humanoid.yaml").write_text(f"""id: humanoid
label: Feature gate witness
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {{position: [0, 1, 6]}}
      camera: {{projection: orthographic-3d, verticalSize: 4, near: 0.1, far: 100}}
    - id: witness
      {attachment}
  outputs:
    - camera: {{compositionInstances: [], terminal: [camera]}}
      target: {{kind: viewport}}
""")
        command(cli, project, "validate")
        package = directory / "fixture.ntpkg"
        command(cli, project, "package", "export", "--output", package)
        with ZipFile(package) as archive:
            manifest = json.loads(archive.read("manifest.json"))
            features = set(manifest["required_features"])
            assert "model-3d" in features, (case, features)
            assert ("model-3d-vrm" in features) == (case != "non-vrm"), (case, features)
            assert ("model-3d-ozz" in features) == (case in ("vrma", "explicit-ik")), (case, features)
            # The non-VRM control intentionally keeps the unused VRM/VRMA
            # library records. They must not leak into the prepared package.
            for asset in ("avatar", "motion", "bone-gaze", "plain"):
                expected = {
                    "avatar": {"avatar"}, "vrma": {"avatar", "motion"}, "mtoon": set(),
                    "explicit-ik": {"plain"}, "non-vrm": {"plain"},
                }[case]
                assert (f"assets/.prepared-models/{asset}/model.ntpm" in archive.namelist()) == (
                    asset in expected), (case, asset)
        if disabled_player:
            output = directory / "player"
            if case != "non-vrm":
                verify_template_rejection(disabled_player, package, output, "model-3d-vrm")
            else:
                config, evidence = prepare_package(disabled_player, package, output)
                env = {k: v for k, v in os.environ.items() if not k.startswith("NOVELTEA_PLAYER_SMOKE_")}
                env.update({"XDG_DATA_HOME": str(output / "profile"),
                            "SDL_AUDIODRIVER": "dummy", "LIBGL_ALWAYS_SOFTWARE": "1",
                            "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1", "NOVELTEA_PLAYER_SMOKE_FRAMES": "5"})
                result = subprocess.run([str(disabled_player), "--player-config", str(config),
                                         "--smoke-run-runtime"], env=env,
                                        capture_output=True, text=True, timeout=60)
                log = result.stdout + result.stderr
                (output / "admission.log").write_text(log)
                assert result.returncode == 0, log
                evidence.update({"passed": True, "exitCode": result.returncode})
                (output / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")
        print(f"Feature gate package: {case} passed.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--disabled-player", type=Path,
                        help="Actual Model/Ozz-enabled, VRM-disabled player (requires a display)")
    parser.add_argument("--gate-output", type=Path,
                        help="Retain individual feature gate packages and player evidence here")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="noveltea-humanoid-reference-") as folder:
        root = Path(folder)
        project = root / "project"
        shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(".noveltea", "*.vrm", "*.vrma", "*.glb"))
        generate(project / "assets/models", reference=True)
        command(args.cli.resolve(), project, "validate")
        inspect(args.cli.resolve(), project)
        export(args.cli.resolve(), project, root / "reference.ntpkg")
        negatives(args.cli.resolve(), project)
        gate_root = args.gate_output.resolve() if args.gate_output else root / "gates"
        gate_root.mkdir(parents=True, exist_ok=False)
        gate_packages(args.cli.resolve(), gate_root,
                      args.disabled_player.resolve(strict=True) if args.disabled_player else None)
    print("Humanoid reference admission, read-only inspection, export and negative witnesses passed.")


if __name__ == "__main__":
    main()
