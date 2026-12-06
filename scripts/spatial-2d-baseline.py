#!/usr/bin/env python3
"""Reproduce the #653/#662 pre/post-refactor 2D benchmark workload."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile


ROOT = Path(__file__).resolve().parents[1]
FIXTURE_REVISION = "c1c7a9667812106ca9ae496bea812ad50d6c01b7"
FIXTURE_PATH = "tests/projects/feature-lab"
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
    parser.add_argument("--cli", type=Path, required=True, help="Compiler from the measured revision")
    parser.add_argument("--benchmark", type=Path, help="Benchmark app from the measured revision")
    parser.add_argument("--revision", default="HEAD", help="Expected benchmark build revision")
    parser.add_argument("--frames", type=int, default=300)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--workload", choices=["baseline", "motion", "all"], default="baseline",
                        help="Pinned #653 workloads, Phase 2 64-node stagger, or both")
    parser.add_argument("--require-clean", action="store_true",
                        help="Reject dirty benchmark builds for final certification")
    parser.add_argument("--prepare-only", action="store_true")
    args = parser.parse_args()
    if not args.prepare_only and args.benchmark is None:
        parser.error("--benchmark is required unless --prepare-only is supplied")
    if args.frames < 1 or args.repeats < 1:
        parser.error("--frames and --repeats must be positive")
    cli = args.cli.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    revision = subprocess.check_output(
        ["git", "rev-parse", f"{args.revision}^{{commit}}"], cwd=ROOT, text=True).strip()
    fixture_tree = f"{FIXTURE_REVISION}:{FIXTURE_PATH}"
    tree = subprocess.check_output(
        ["git", "rev-parse", fixture_tree], cwd=ROOT, text=True).strip()
    manifest = {"revision": revision, "fixture": "Feature Lab staged dialogue-presentation-stage",
                "fixture_revision": FIXTURE_REVISION, "fixture_tree": tree,
                "cli_sha256": hashlib.sha256(cli.read_bytes()).hexdigest(),
                "viewport": [1280, 720], "clock": "fixed-step (1/60 s)",
                "vsync": False, "warmup_seconds": 0, "preparation_frames": 4,
                "sample_frames": args.frames, "repeats": args.repeats,
                "packages": {}, "reports": {}}
    if args.workload != "motion":
        with tempfile.TemporaryDirectory(prefix="noveltea-spatial-baseline-") as tmp:
            archive = Path(tmp) / "fixture.tar"
            run("git", "archive", "--format=tar", "-o", archive, fixture_tree)
            source = Path(tmp) / "source"
            with tarfile.open(archive) as tar:
                tar.extractall(source)
            for name in ("static", "active"):
                package = output / f"{name}.ntpkg"
                fixture = output / name
                make_fixture(source, fixture, name == "active")
                run(cli, "--project", fixture, "package", "export", "--output", package,
                    "--include-unused-assets", "--allow-localization-warnings")
                manifest["packages"][name] = {
                    "path": package.name,
                    "sha256": hashlib.sha256(package.read_bytes()).hexdigest(),
                }

    if args.workload != "baseline":
        run("python3", ROOT / "scripts/spatial-reference-fixtures.py", "package",
            "--fixture", "c-motion-perf", "--output", output, "--cli", cli)
        run("python3", ROOT / "scripts/spatial-reference-fixtures.py", "readback",
            "--fixture", "c-motion-perf", "--output", output)
        package = output / "c-motion-perf" / "fixture.ntpkg"
        manifest["packages"]["motion"] = {
            "path": str(package.relative_to(output)),
            "sha256": hashlib.sha256(package.read_bytes()).hexdigest(),
            "fixture": "64 Canvas2D nodes, staggered additive ping-pong, two markers",
        }

    manifest_path = output / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    for name in manifest["packages"]:
        package = output / manifest["packages"][name]["path"]
        if args.prepare_only:
            continue
        for profile in ("clean", "diagnostic"):
            report = output / f"{name}-{profile}.json"
            run(args.benchmark.resolve(), "--scenario", "engine-feature-lab", "--feature-lab-package",
                package, "--width", 1280, "--height", 720, "--clock-policy", "fixed-step",
                "--warmup-seconds", 0, "--frames", args.frames, "--repeats", args.repeats, "--raw-samples",
                "--profile", profile, "--output", report)
            result = json.loads(report.read_text(encoding="utf-8"))
            if result["outcome"] != "complete" or result["build"]["revision"] != revision:
                raise RuntimeError(f"incomplete or wrong-revision benchmark: {report}")
            if args.require_clean and result["build"]["tracked_source_dirty"] is not False:
                raise RuntimeError(f"dirty benchmark build: {report}")
            manifest["reports"][f"{name}-{profile}"] = {
                "path": report.name, "build": result["build"], "graphics": result["graphics"]
            }
            manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
