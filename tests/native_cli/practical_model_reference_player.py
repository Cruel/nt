#!/usr/bin/env python3
"""Package and run pinned upstream models in the actual Debug player."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from animated_model_reference_player import capture, observe
from model_reference_player import equal, prepare_package
from practical_model_reference import (ROOT, MODELS, make_project, model_asset, stage,
                                       command, sha256)
from focused_render import decode_png


def model(record):
    assert not record["diagnostics"], record["diagnostics"]
    output = next(item for item in record["outputs"] if item["stage"] == "humanoid")
    return next(item for item in output["models"] if item["node"] == "sample")


def phase(record):
    return model(record)["clips"][0]["sample"]


def verify_live(records, screenshot, vrm, start):
    assert phase(records[start + 12]) != phase(records[start]), "Clip phase did not advance"
    assert model(records[start + 12])["pose"] != model(records[start])["pose"], "No animated pose change"
    assert any(draw["skinJointCount"] > 0 for draw in model(records[start + 12])["draws"])
    assert records[start + 15]["paused"] and records[start + 30]["paused"]
    equal(phase(records[start + 15]), phase(records[start + 30]), 0)
    equal(model(records[start + 15])["pose"], model(records[start + 30])["pose"], 1e-6)
    assert phase(records[start + 42]) != phase(records[start + 30]), "Clip failed to resume"
    if vrm:
        assert "visualPose" in model(records[start + 15]), "Missing Stage 5 observation"
        equal(model(records[start + 15])["mtoonTime"], model(records[start + 30])["mtoonTime"], 0)
        assert model(records[start + 42])["mtoonTime"] > model(records[start + 30])["mtoonTime"]
    width, height, pixels = decode_png(screenshot)
    assert (width, height) == (1280, 720)
    background = pixels[:3]
    foreground = sum(max(abs(a-b) for a,b in zip(pixels[i:i+3], background)) > 8
                     for i in range(0, len(pixels), 4))
    assert 5000 < foreground < width * height * .8, foreground
    return foreground


def run(cli, player, directory, name, metadata):
    directory.mkdir()
    project = make_project(directory, name, metadata[name])
    vrm = name in ("constraint-twist", "seed-san")
    clip = {"clip": "walk" if name == "cesium-man" else "Run", "layer": 0, "loopMode": "loop"}
    options = {"clips": [clip]}
    if vrm:
        model_asset(project, "idle-talking", metadata["idle-talking"], "motion")
        clip.update({"clip": "Idle_Talking_Loop", "clipAsset": "motion"})
        options["expressionWeights"] = {"happy": .5}
    stage(project, name, options, angle=20 if vrm else 0)
    package = directory / "fixture.ntpkg"
    command(cli, project, directory, "validate", "validate")
    command(cli, project, directory, "export", "package", "export", "--output", package)
    config, evidence = prepare_package(player, package, directory / "player",
                                       project_name=f"Practical {name}",
                                       application_id="org.noveltea.practical-model")
    # Admission runs asynchronously on the real player. A slow host can reach
    # the first scheduled observation before it has an input resource frame.
    # Only retry that initial admission miss, once, with a bounded larger
    # window. Never retry a failed observation after a model was observed,
    # pause/resume failure, diagnostic, or any semantic/visual assertion.
    start = 120 if vrm else 36
    attempts = []
    for attempt, name_suffix in enumerate(("live", "live-admission-retry")):
        attempts.append({"startFrame": start, "log": f"{name_suffix}.log"})
        try:
            records = capture(player, config, name_suffix, observe([start, start + 12]) +
                              [(start + 13, "pause")] + observe([start + 15, start + 30]) +
                              [(start + 31, "resume")] + observe([start + 42]), start + 44)
        except AssertionError:
            log = config.parent / f"{name_suffix}.log"
            if attempt or not log.is_file():
                raise
            lines = log.read_text().splitlines()
            actions = [line for line in lines if line.startswith("NOVELTEA_SMOKE_ACTION ")]
            if (actions != [f"NOVELTEA_SMOKE_ACTION frame={start} action=observe-models accepted=0"]
                    or any(line.startswith("NOVELTEA_SMOKE_MODELS ") for line in lines)):
                raise
            attempts[-1]["initialAdmissionMiss"] = True
            start = 360
            continue
        screenshot = config.parent / f"{name_suffix}.png"
        foreground = verify_live(records, screenshot, vrm, start)
        attempts[-1]["passed"] = True
        break
    evidence.update({"passed": True, "source": metadata[name], "foregroundPixels": foreground,
                     "clipPhases": {frame: phase(record) for frame, record in records.items()},
                     "admissionAttempts": attempts,
                     "cliSha256": sha256(cli), "screenshotSha256": sha256(screenshot)})
    (config.parent / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")
    return evidence


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--player", type=Path, required=True)
    parser.add_argument("--output-root", type=Path, required=True)
    parser.add_argument("--model", choices=MODELS, action="append")
    args = parser.parse_args()
    selected = args.model or MODELS
    metadata = json.loads(subprocess.check_output([sys.executable, str(ROOT / "scripts/fetch-test-models.py"),
                                                  "--offline"], text=True))
    args.output_root.mkdir(parents=True, exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix="practical-player-", dir=args.output_root.resolve()))
    print(f"Evidence: {directory}", flush=True)
    report = {"models": {}, "checkoutRevision": subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT))}
    for name in selected:
        print(name, flush=True)
        try:
            report["models"][name] = run(args.cli.resolve(strict=True), args.player.resolve(strict=True),
                                         directory / name, name, metadata)
        except (AssertionError, RuntimeError, OSError, ValueError, KeyError, StopIteration,
                subprocess.SubprocessError) as error:
            report["models"][name] = {"passed": False, "error": str(error)}
            print(f"FAIL: {error}", flush=True)
        report["passed"] = all(item["passed"] for item in report["models"].values())
        (directory / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
