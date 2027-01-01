#!/usr/bin/env python3
"""Measure one >64-morph VRM avatar speaking, smiling, blinking and shifting its gaze.

Copies Feature Lab, adds a Stage with only the Pink avatar, exports it and runs it in
noveltea-benchmark-app. `speaking` animates all frames; `settled` is the same Stage at rest.
"""

import argparse
import hashlib
import json
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LAB = ROOT / "tests/projects/feature-lab"
BUDGET_MS = 16.67
VOICE_REPEATS = 40  # About two and a half minutes, longer than a software-rendered trial.

STAGE = """id: avatar-benchmark
label: Avatar benchmark
data:
  space: world-3d
  toneMapping: none
  nodes:
    - id: camera
      transform: {position: [-0.5, 1.27, 5]}
      camera: {projection: orthographic-3d, verticalSize: 0.75, near: 0.1, far: 100}
    - id: fill
      light: {kind: hemisphere, skyColor: "#ffffff", groundColor: "#b0b0b0", intensity: 0.35}
    - id: key
      transform: {rotationDeg: [-20, -30, 0]}
      light: {kind: directional, color: "#ffffff", intensity: 0.65}
    - id: performers
%s      children:
        - id: pink
        - id: look
          transform: {position: [0, 1.4, 4]}
  cast:
    - {id: pink, node: [performers, pink], character: expressive-pink, condition: always,
       profileId: world, poseId: rest, expressionId: %s}
  outputs:
    - camera: {compositionInstances: [], terminal: [camera]}
      target: {kind: viewport}
"""
ROOM = """id: avatar-benchmark
label: Avatar benchmark
data:
  displayName: Avatar benchmark
  stages:
    - {slotId: actors, stage: avatar-benchmark}
  lifecycle:
    afterEnter:
      - {id: hold, kind: call-dialogue, dialogue: avatar-benchmark}
"""
DIALOGUE = """id: avatar-benchmark
label: Avatar benchmark
data:
  displayName: Avatar benchmark
  defaultSpeaker: expressive-pink
  entryBlockId: intro
  blocks:
    - id: intro
      type: sequence
      label: Introduction
      defaultSpeaker: expressive-pink
      segments:
        - id: hold
          type: line
          speaker: expressive-pink
          text: Avatar benchmark.
"""
VOICE_CUE = """          cues:
            - {id: voice, kind: voice, asset: avatar-benchmark-voice, pausePolicy: owner, gain: 0.8, speechSync: true}
"""
VOICE_ASSET = """id: avatar-benchmark-voice
label: Avatar benchmark voice
data:
  kind: audio
  source: {type: project-file, path: assets/audio/avatar-benchmark-voice.mp3}
  aliases: []
  mimeType: audio/mpeg
  extension: .mp3
  imageMetadata: null
"""
SCRIPT_RECORD = """id: avatar-benchmark
label: Avatar benchmark driver
data:
  source: {kind: project-file, path: scripts/avatar-benchmark.lua}
"""
SCRIPT = """local frame = 0
return {
    on_update = function(ctx)
        local pink = assert(ctx:node("pink"))
        if frame % 90 == 0 then
            local side = frame % 180 == 0 and 3 or -4
            assert(assert(ctx:node("look")):set_position(side, 1.4, 4))
        end
        if frame % 45 == 0 then assert(pink:trigger_blink()) end
        frame = frame + 1
    end,
}
"""


def run(*command):
    subprocess.run([str(part) for part in command], cwd=ROOT, check=True)


def make_fixture(destination, cli, speaking):
    def ignored(directory, names):
        return [name for name in names if name in (".noveltea", "build")]

    shutil.copytree(LAB, destination, ignore=ignored)
    records = destination / "records"
    stage = STAGE % ("      controller: {script: avatar-benchmark}\n" if speaking else "",
                     "joy" if speaking else "neutral")
    (records / "stages/avatar-benchmark.yaml").write_text(stage)
    (records / "rooms/avatar-benchmark.yaml").write_text(ROOM)
    (records / "dialogues/avatar-benchmark.yaml").write_text(DIALOGUE + (VOICE_CUE if speaking else ""))
    project = destination / "project.yaml"
    source = project.read_text()
    entry = "entrypoint:\n  kind: room\n  id: feature-lab-home\n"
    if source.count(entry) != 1:
        raise RuntimeError("Feature Lab entrypoint changed; update this workload")
    project.write_text(source.replace(entry, entry.replace("feature-lab-home", "avatar-benchmark")))
    # The Lab's own HUD opens a menu over the avatar.
    source = project.read_text()
    hud = "      game-hud: feature-lab-hud\n"
    if source.count(hud) != 1:
        raise RuntimeError("Feature Lab HUD changed; update this workload")
    project.write_text(source.replace(hud, ""))
    if not speaking:
        # At rest nothing may move: no idle clip, no blinking, no springs left to settle.
        character = records / "characters/expressive-pink.yaml"
        text = character.read_text()
        idle = ",\n            clip: Idle_Talking_Loop,\n            clipAsset: lab-idle-talking"
        if text.count(idle) != 1:
            raise RuntimeError("Pink avatar record changed; update this workload")
        text = text.replace(idle, "")
        start, end = text.index("        blink: {"), text.index("        speaking:")
        character.write_text(text[:start] + text[end:])
        return
    character = records / "characters/expressive-pink.yaml"
    text = character.read_text()
    gaze = "          kind: activeCamera,\n"
    if text.count(gaze) != 1:
        raise RuntimeError("Pink avatar gaze changed; update this workload")
    character.write_text(text.replace(gaze, "          kind: stageNode,\n          address: {compositionInstances: [], "
                                            "terminal: [performers, look]},\n          eyeOffsetDeg: {yaw: 5, pitch: -4},\n"))
    (records / "scripts/avatar-benchmark.yaml").write_text(SCRIPT_RECORD)
    (destination / "scripts/avatar-benchmark.lua").write_text(SCRIPT)
    (records / "assets/avatar-benchmark-voice.yaml").write_text(VOICE_ASSET)
    audio = destination / "assets/audio"
    run("ffmpeg", "-v", "error", "-stream_loop", VOICE_REPEATS - 1, "-i", audio / "expressive-voice-en.mp3",
        "-map_metadata", "-1", "-c:a", "libmp3lame", "-b:a", "48k", audio / "avatar-benchmark-voice.mp3")
    run(cli, "--project", destination, "--no-daemon", "speech", "generate-visemes", "avatar-benchmark-voice")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--benchmark", type=Path)
    parser.add_argument("--output", type=Path, required=True, help="New report directory")
    parser.add_argument("--frames", type=int, default=300)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--require-clean", action="store_true")
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True)
    names = ("speaking", "settled")

    def export(name):
        with tempfile.TemporaryDirectory(prefix="noveltea-avatar-benchmark-") as temporary:
            fixture = Path(temporary) / "fixture"
            make_fixture(fixture, cli, name == "speaking")
            run(cli, "--project", fixture, "--no-daemon", "package", "export", "--output",
                output / f"{name}.ntpkg", "--allow-localization-warnings")

    # Exports may overlap; measurements must not.
    with ThreadPoolExecutor(2) as pool:
        list(pool.map(export, names))
    evidence = {"host": platform.node(), "frames": args.frames, "repeats": args.repeats, "workloads": {}}
    failures = []
    for name in names:
        package = output / f"{name}.ntpkg"
        result = {"package_sha256": hashlib.sha256(package.read_bytes()).hexdigest()}
        evidence["workloads"][name] = result
        if not args.benchmark:
            continue
        for profile in ("clean", "diagnostic"):
            path = output / f"{name}-{profile}.json"
            measured = subprocess.run([str(part) for part in (args.benchmark.resolve(), "--scenario", "engine-feature-lab", "--feature-lab-package", package,
                "--feature-lab-audio", "--width", 1280, "--height", 720, "--clock-policy", "fixed-step",
                "--warmup-seconds", 2, "--frames", args.frames, "--repeats", args.repeats, "--raw-samples",
                "--profile", profile, "--output", path)], cwd=ROOT, check=True, text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            (output / f"{name}-{profile}.log").write_text(measured.stdout)
            if "controller_fault" in measured.stdout or (name == "speaking" and "started voice" not in measured.stdout):
                raise RuntimeError(f"the workload did not run as authored: {path.with_suffix('.log')}")
            report = json.loads(path.read_text())
            build = report["build"]
            if report["outcome"] != "complete" or (args.require_clean and build["tracked_source_dirty"] is not False):
                raise RuntimeError(f"incomplete or dirty benchmark: {path}")
            trials = report["scenarios"][0]["trials"]
            result[profile] = {metric: {q: statistics.median(t[metric][q] for t in trials) for q in ("p50_ms", "p95_ms")}
                               for metric in ("frame_wall_ms", "cpu_operation_ms")}
            evidence.update(revision=build["revision"], build_type=build["type"], graphics=report["graphics"])
            if profile == "diagnostic":
                counts = [t["diagnostic"]["dynamic_morph_allocations"] for t in trials]
                result["dynamic_morph_allocations"] = [[c["min"], c["max"]] for c in counts]
                if any(c["snapshots"] != args.frames or c["min"] != c["max"] for c in counts):
                    failures.append(f"{name}: morph buffers were allocated during measurement")
                if any(c["max"] < 1 for c in counts):
                    failures.append(f"{name}: the avatar was not drawn")
    if args.benchmark:
        speaking = evidence["workloads"]["speaking"]["clean"]["cpu_operation_ms"]["p95_ms"]
        if speaking > BUDGET_MS:
            failures.append(f"speaking: cpu_operation_ms p95 {speaking:.2f} exceeds {BUDGET_MS}")
    evidence.update(failures=failures, passed=not failures)
    (output / "avatar-gates.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print(json.dumps(evidence, indent=2))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
