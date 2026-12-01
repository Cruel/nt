#!/usr/bin/env python3
"""Reproduce the #653/#662 pre/post-refactor 2D benchmark workload."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess


ROOT = Path(__file__).resolve().parents[1]
ENTRYPOINT = "entrypoint:\n  kind: room\n  id: feature-lab-home\n"
SCENE = """id: spatial-benchmark
label: Spatial benchmark
data:
  displayName: Spatial benchmark
  stage:
    kind: staged-room
    room: dialogue-presentation-stage
  events:
    - id: benchmark-dialogue
      label: Benchmark dialogue
      timeline:
        trackId: main
        startMs: 0
        durationMs: 0
      type: call-dialogue
      dialogue: spatial-benchmark
      startBlockId: null
  terminal:
    kind: complete-game
"""
DIALOGUE = """id: spatial-benchmark
label: Spatial benchmark
data:
  displayName: Spatial benchmark
  defaultSpeaker: pilot-guide
  entryBlockId: intro
  blocks:
    - id: intro
      type: sequence
      label: Introduction
      defaultSpeaker: pilot-guide
      segments:
        - id: hold
          type: line
          speaker: pilot-guide
          text:
            source:
              kind: inline
              text: Spatial benchmark.
            markup: plain
"""
CUE = """          cues:
            - id: shake
              kind: camera
              position:
                offset: 0
                order: 0
              emphasis:
                kind: shake
                amplitude:
                  x: 18
                  "y": 8
                frequencyHz: 12
                durationMs: 600000
                skippable: false
                waitForCompletion: false
"""


def run(*command):
    subprocess.run([str(arg) for arg in command], cwd=ROOT, check=True)


def make_fixture(source, destination, active):
    if destination.exists():
        raise RuntimeError(f"fixture directory already exists: {destination}")
    shutil.copytree(source, destination, ignore=shutil.ignore_patterns(".noveltea", ".git"))
    project = destination / "project.yaml"
    content = project.read_text(encoding="utf-8")
    if content.count(ENTRYPOINT) != 1:
        raise RuntimeError("Feature Lab entrypoint changed; benchmark fixture must be reviewed")
    project.write_text(content.replace(ENTRYPOINT, "entrypoint:\n  kind: scene\n  id: spatial-benchmark\n"), encoding="utf-8")
    (destination / "records/scenes/spatial-benchmark.yaml").write_text(SCENE, encoding="utf-8")
    (destination / "records/dialogues/spatial-benchmark.yaml").write_text(
        DIALOGUE + (CUE if active else ""), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="New report directory")
    parser.add_argument("--cli", type=Path, default=ROOT / "build/cli/linux/noveltea")
    parser.add_argument("--benchmark", type=Path, required=True)
    parser.add_argument("--packages-from", type=Path,
                        help="Reuse previously exported packages without changing the workload")
    parser.add_argument("--prepare-only", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    manifest = {"revision": revision, "fixture": "Feature Lab staged dialogue-presentation-stage",
                "viewport": [1280, 720], "clock": "fixed-step (1/60 s)",
                "vsync": False, "warmup_seconds": 0, "preparation_frames": 4,
                "sample_frames": 300, "repeats": 3, "packages": {}, "reports": {}}
    for name in ("static", "active"):
        package = output / f"{name}.ntpkg"
        if args.packages_from:
            shutil.copyfile(args.packages_from / package.name, package)
        else:
            fixture = output / name
            make_fixture(ROOT / "tests/projects/feature-lab", fixture, name == "active")
            run(args.cli.resolve(), "--project", fixture, "package", "export", "--output", package,
                "--include-unused-assets", "--allow-localization-warnings")
        manifest["packages"][name] = {"path": package.name,
                                      "sha256": hashlib.sha256(package.read_bytes()).hexdigest()}
        if args.prepare_only:
            continue
        for profile in ("clean", "diagnostic"):
            report = output / f"{name}-{profile}.json"
            run(args.benchmark.resolve(), "--scenario", "engine-feature-lab", "--feature-lab-package",
                package, "--width", 1280, "--height", 720, "--clock-policy", "fixed-step",
                "--warmup-seconds", 0, "--frames", 300, "--repeats", 3, "--raw-samples",
                "--profile", profile, "--output", report)
            result = json.loads(report.read_text(encoding="utf-8"))
            if result["outcome"] != "complete" or result["build"]["revision"] != revision:
                raise RuntimeError(f"incomplete or wrong-revision benchmark: {report}")
            manifest["reports"][f"{name}-{profile}"] = {
                "path": report.name, "build": result["build"], "graphics": result["graphics"]
            }
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
