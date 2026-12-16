#!/usr/bin/env python3
"""Render unmodified, pinned real-world glTF/VRM models with the public CLI.

This deliberately complements analytical unit tests; it retains full-resolution
captures for human review and treats admission failures as failures, not skips.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from focused_render import decode_png

ROOT = Path(__file__).resolve().parents[2]
TEMPLATE = ROOT / "tests/projects/humanoid-character-reference"
WIDTH, HEIGHT = 1280, 720
MODELS = ("cesium-man", "fox", "constraint-twist", "seed-san")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_record(project, collection, id_, label, data):
    path = project / "records" / collection / f"{id_}.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    # JSON is a YAML subset. No third-party Python YAML dependency is needed.
    path.write_text(json.dumps({"id": id_, "label": label, "data": data}, indent=2) + "\n",
                    encoding="utf-8")


def model_asset(project, model_id, metadata, record_id="model"):
    filename = metadata["filename"]
    extension = Path(filename).suffix
    target = project / "assets/models" / filename
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(metadata["path"], target)
    assert sha256(target) == metadata["sha256"], target
    data = {"kind": "model", "source": {"type": "project-file", "path": f"assets/models/{filename}"},
            "mimeType": "model/gltf-binary", "extension": extension, "imageMetadata": None}
    if model_id == "cesium-man":
        # The only upstream animation is unnamed. Use an ordinal binding
        # pinned to the original source, without renaming its GLB contents.
        data["modelBindings"] = [{"bindingKey": "walk", "kind": "clip",
                                  "clip": {"name": "", "occurrence": 0},
                                  "sourceRevision": f"sha256:{metadata['sha256']}"}]
    write_record(project, "assets", record_id, model_id, data)


def make_project(output, model_id, metadata):
    project = output / "project"
    shutil.copytree(TEMPLATE, project, ignore=shutil.ignore_patterns(".noveltea", "*.vrm", "*.vrma", "*.glb"))
    for collection in ("characters", "materials", "stages", "rooms", "assets"):
        shutil.rmtree(project / "records" / collection, ignore_errors=True)
    (project / "records/scripts/runtime-control.yaml").unlink()
    (project / "scripts/runtime-control.lua").unlink()
    model_asset(project, model_id, metadata)
    write_record(project, "rooms", "humanoid", "Sample room", {
        "displayName": "Sample room", "description": "Practical model smoke fixture",
        "stages": [{"slotId": "actors", "stage": "humanoid"}]})
    return project


def stage(project, model_id, model_options=None, angle=0):
    fox = model_id == "fox"
    scale, center = (0.012, 0.5) if fox else (1, 0.8)
    if fox:
        angle += 45
    write_record(project, "stages", "humanoid", "Practical model", {
        "space": "world-3d", "toneMapping": "none", "nodes": [
            {"id": "camera", "transform": {"position": [0, center, 5]},
             "camera": {"projection": "orthographic-3d", "verticalSize": 2.1, "near": 0.1, "far": 100}},
            {"id": "fill", "light": {"kind": "hemisphere", "skyColor": "#ffffff",
                                      "groundColor": "#b0b0b0", "intensity": 0.35}},
            {"id": "key", "transform": {"rotationDeg": [-20, -30, 0]},
             "light": {"kind": "directional", "color": "#ffffff", "intensity": 0.65}},
            {"id": "sample", "transform": {"scale": [scale] * 3, "rotationDeg": [0, angle, 0]},
             "model": {"asset": "model", **(model_options or {})}}],
        "outputs": [{"camera": {"compositionInstances": [], "terminal": ["camera"]},
                     "target": {"kind": "viewport"}}]})


def command(cli, project, output, label, *args):
    result = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(project), *map(str, args)],
                            env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
                            capture_output=True, text=True, timeout=180)
    (output / f"{label}.json").write_text(result.stdout, encoding="utf-8")
    (output / f"{label}.log").write_text(result.stderr, encoding="utf-8")
    response = json.loads(result.stdout)
    if result.returncode or not response["success"]:
        raise RuntimeError(f"{label}: {response.get('diagnostics')}")
    return response


def inspect(cli, project, output, model_id):
    response = command(cli, project, output, "inspect", "asset", "inspect", "model")
    model = response["model"]
    assert model["meshes"] and model["skins"] and model["images"], model_id
    if model_id in ("constraint-twist", "seed-san"):
        assert any(d["code"] == "model.vrm_first_person_ignored" and d["severity"] == "warning"
                   for d in response["diagnostics"]), response["diagnostics"]
        assert model["humanoid"]["bones"] and model["springBones"] and model["constraints"]
        assert any(m.get("mtoon") for m in model["materials"])
        assert model["lookAt"]["type"] == ("bone" if model_id == "constraint-twist" else "expression")
        assert "happy" in {e["name"] for e in model["expressions"]}
    else:
        assert len(model["clips"]) == (1 if model_id == "cesium-man" else 3)
    return model


def capture(cli, project, output, label, time_ms):
    path = output / f"{label}.png"
    response = command(cli, project, output, label, "render", "stage", "humanoid", "--backend", "software",
                       "--locale", "en", "--width", WIDTH, "--height", HEIGHT,
                       "--time-ms", time_ms, "--output", path)
    w, h, pixels = decode_png(path)
    assert (w, h) == (WIDTH, HEIGHT)
    background = pixels[:3]
    foreground = 0
    colors = set()
    for i in range(0, len(pixels), 4):
        rgb = pixels[i:i + 3]
        if max(abs(a - b) for a, b in zip(rgb, background)) > 8:
            foreground += 1
            colors.add(rgb)
    # Independent sanity bounds: reject blank, full-frame or flat-color renders.
    assert 5000 < foreground < w * h * 0.8 and len(colors) > 100, (label, foreground, len(colors))
    return pixels, {"file": path.name, "sha256": sha256(path), "foregroundPixels": foreground,
                    "distinctForegroundColors": len(colors), "renderer": response["render"]}


def changes(first, second):
    return sum(max(abs(a - b) for a, b in zip(first[i:i+3], second[i:i+3])) > 8
               for i in range(0, len(first), 4))


def exercise(cli, output, model_id, metadata, evidence, animation=None):
    project = make_project(output, model_id, metadata)
    stage(project, model_id)
    inspect(cli, project, output, model_id)
    captures = evidence["captures"]
    rest, captures["rest"] = capture(cli, project, output, "rest", 0)
    if model_id in ("constraint-twist", "seed-san"):
        stage(project, model_id, {"expressionWeights": {"happy": 1}})
        pose, captures["happy"] = capture(cli, project, output, "happy", 0)
        assert changes(rest, pose) > 100, "Happy expression did not change visible pixels"
        repeated, captures["happy-repeat"] = capture(cli, project, output, "happy-repeat", 0)
        assert pose == repeated, "Repeated expression render differed"
        stage(project, model_id, {"expressionWeights": {"happy": 1}}, angle=35)
        _, captures["three-quarter"] = capture(cli, project, output, "three-quarter", 0)
        model_asset(project, "idle-talking", animation, "motion")
        command(cli, project, output, "inspect-vrma", "asset", "inspect", "motion")
        stage(project, model_id, {"clips": [{"clip": "Idle_Talking_Loop", "clipAsset": "motion",
                                           "layer": 0, "loopMode": "loop"}]}, angle=20)
        start, captures["talking-0"] = capture(cli, project, output, "talking-0", 0)
        animated, captures["talking-500"] = capture(cli, project, output, "talking-500", 500)
        assert changes(start, animated) > 100, "VRMA retargeted clip did not move"
        repeated, captures["talking-500-repeat"] = capture(cli, project, output, "talking-500-repeat", 500)
        assert animated == repeated, "VRMA repeat scrub differed"
    else:
        clips = ("walk",) if model_id == "cesium-man" else ("Survey", "Walk", "Run")
        for clip in clips:
            label = clip.lower()
            stage(project, model_id, {"clips": [{"clip": clip, "layer": 0, "loopMode": "loop"}]})
            start, captures[f"{label}-0"] = capture(cli, project, output, f"{label}-0", 0)
            animated, captures[f"{label}-500"] = capture(cli, project, output, f"{label}-500", 500)
            assert changes(start, animated) > 100, f"{clip} did not move"
            repeated, captures[f"{label}-500-repeat"] = capture(cli, project, output, f"{label}-500-repeat", 500)
            assert animated == repeated, f"{clip} repeat scrub differed"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--output-root", type=Path, required=True)
    parser.add_argument("--model", choices=MODELS, action="append")
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    selected = args.model or MODELS
    args.output_root.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="practical-", dir=args.output_root.resolve()))
    print(f"Practical model evidence: {output}", flush=True)
    fetch = [sys.executable, str(ROOT / "scripts/fetch-test-models.py"), *selected]
    if any(model in ("constraint-twist", "seed-san") for model in selected):
        fetch.append("idle-talking")
    if args.offline:
        fetch.append("--offline")
    metadata = json.loads(subprocess.check_output(fetch, text=True))
    report = {"scope": "practical-model-native-render", "cliSha256": sha256(cli),
              "checkoutRevision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
              "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
              "visualReview": "required; automated sanity assertions are not visual approval", "models": {}}
    for model_id in selected:
        print(f"  {model_id}", flush=True)
        directory = output / model_id
        directory.mkdir()
        evidence = {"source": metadata[model_id], "captures": {}, "passed": False}
        animation = metadata.get("idle-talking") if model_id in ("constraint-twist", "seed-san") else None
        if animation:
            evidence["animationSource"] = animation
        report["models"][model_id] = evidence
        try:
            exercise(cli, directory, model_id, metadata[model_id], evidence, animation)
            evidence["passed"] = True
        except (AssertionError, RuntimeError, OSError, ValueError, subprocess.SubprocessError) as error:
            evidence["error"] = str(error)
            print(f"    FAIL: {error}", flush=True)
        report["passed"] = all(item["passed"] for item in report["models"].values())
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
