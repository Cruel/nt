#!/usr/bin/env python3
"""Reproduce the #653/#662 pre/post-refactor 2D benchmark workload."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import statistics
import subprocess
import tarfile
import tempfile


ROOT = Path(__file__).resolve().parents[1]
FIXTURE_REVISION = "c1c7a9667812106ca9ae496bea812ad50d6c01b7"
FIXTURE_PATH = "tests/projects/feature-lab"
# Pin the three atomic authoring migrations, not the evolving Feature Lab tree.
TYPOGRAPHY_REVISION = "d3b027336697e3541ecfededf1953e3ae649b1d9"
PREPARATION_REVISION = "8b56e5107d7ef8db510d324576a605e87a58cac1"
PREPARATION_PATHS = (
    "project.yaml", "typography.yaml",
    "records/dialogues/active-text.yaml", "records/dialogues/stress-text.yaml",
    "records/scenes/presentation-effects.yaml", "shaders/lab-text.fs.sc",
)
PRESET_MATERIALS = ("fade-across", "fade", "glow-pulse", "nod", "pop", "shake", "tremble")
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


def fixture_blob(revision, path):
    return subprocess.check_output(
        ["git", "show", f"{revision}:{FIXTURE_PATH}/{path}"], cwd=ROOT)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def prepare_current_schema(source, revision):
    """Apply only the pinned typography cutover to an exact historical archive.

    The migrated blobs are the reviewed #720–722 conversion, including the
    retired effects' Material equivalents and custom R8 shader ABI. No current
    working-tree records or assets can leak into the measured workload.
    """
    current = subprocess.run(
        ["git", "merge-base", "--is-ancestor", TYPOGRAPHY_REVISION, revision], cwd=ROOT)
    if current.returncode == 1:
        return {"mode": "historical", "files": []}
    current.check_returncode()
    migrated = subprocess.run(
        ["git", "merge-base", "--is-ancestor", PREPARATION_REVISION, revision], cwd=ROOT)
    if migrated.returncode == 1:
        raise RuntimeError("Intermediate typography revision is not a supported benchmark candidate")
    migrated.check_returncode()
    paths = PREPARATION_PATHS + tuple(
        f"records/materials/lab-{name}.yaml" for name in PRESET_MATERIALS)
    changes = []
    for path in paths:
        target = source / path
        before = (fixture_blob(FIXTURE_REVISION, path)
                  if path in PREPARATION_PATHS and path != "typography.yaml" else None)
        after = fixture_blob(PREPARATION_REVISION, path)
        actual = target.read_bytes() if target.exists() else None
        if actual != before or before == after:
            raise RuntimeError(f"Pinned schema preparation precondition failed: {path}")
        changes.append((target, before, after))
    # Check every precondition before making any change.
    for target, before, after in changes:
        target.write_bytes(after)
    return {
        "mode": "typography-bbcode-v1",
        "revision": PREPARATION_REVISION,
        "files": [{"path": str(target.relative_to(source)),
                   "before_sha256": digest(before) if before is not None else None,
                   "after_sha256": digest(after)} for target, before, after in changes],
        "modified_count": sum(before is not None for _, before, _ in changes),
        "added_count": sum(before is None for _, before, _ in changes),
        "font_stack": ["dejavusans", "ipag"],
        "measured_room": "dialogue-presentation-stage",
        "measured_dialogue": "Spatial benchmark.",
        "measured_dialogue_markup": "plain",
        "measured_content_changed": False,
    }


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
    parser.add_argument("--workload", choices=["baseline", "motion", "all", "text", "phase3"], default="baseline",
                        help="Pinned #653, Phase 2 stagger, Fixture D text, or Phase 3 baseline + text")
    parser.add_argument("--require-clean", action="store_true",
                        help="Reject dirty benchmark builds for final certification")
    parser.add_argument("--check-phase2-gates", action="store_true",
                        help="Enforce #653 timing/counter thresholds on the matched host")
    parser.add_argument("--check-phase3-gates", action="store_true",
                        help="Require Phase 3 spatial parity and text frame budget")
    parser.add_argument("--prepare-only", action="store_true")
    args = parser.parse_args()
    if not args.prepare_only and args.benchmark is None:
        parser.error("--benchmark is required unless --prepare-only is supplied")
    if args.frames < 1 or args.repeats < 1:
        parser.error("--frames and --repeats must be positive")
    if args.check_phase2_gates and (args.prepare_only or args.workload != "all" or
                                   args.frames != 300 or args.repeats != 3 or
                                   not args.require_clean):
        parser.error("Phase 2 gates require --workload all --frames 300 --repeats 3 --require-clean")
    if args.check_phase3_gates and (args.prepare_only or args.workload != "phase3" or
                                   args.frames != 300 or args.repeats != 3 or
                                   not args.require_clean):
        parser.error("Phase 3 gates require --workload phase3 --frames 300 --repeats 3 --require-clean")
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
    if args.workload in ("baseline", "all", "phase3"):
        with tempfile.TemporaryDirectory(prefix="noveltea-spatial-baseline-") as tmp:
            archive = Path(tmp) / "fixture.tar"
            run("git", "archive", "--format=tar", "-o", archive, fixture_tree)
            source = Path(tmp) / "source"
            with tarfile.open(archive) as tar:
                tar.extractall(source)
            manifest["schema_preparation"] = prepare_current_schema(source, revision)
            manifest["static_dialogue_sha256"] = digest(DIALOGUE.encode())
            manifest["active_dialogue_sha256"] = digest((DIALOGUE + CUE).encode())
            manifest["scene_sha256"] = digest(SCENE.encode())
            # Preserve the provenance even when candidate package admission fails.
            (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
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

    if args.workload in ("motion", "all"):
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

    if args.workload in ("text", "phase3"):
        for phase in ("package", "readback"):
            command = ["python3", ROOT / "scripts/spatial-reference-fixtures.py", phase,
                       "--fixture", "d-perf", "--output", output]
            if phase == "package":
                command.extend(("--cli", cli))
            run(*command)
        package = output / "d-perf" / "fixture.ntpkg"
        manifest["packages"]["text"] = {
            "path": str(package.relative_to(output)),
            "sha256": digest(package.read_bytes()),
            "fixture": "Fixture D dense multilingual text and animated glyph effects",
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
    if args.check_phase2_gates:
        check_phase2_gates(output, manifest)
    if args.check_phase3_gates:
        check_phase3_gates(output, manifest)


def check_phase2_gates(output, manifest):
    """Use the documented medians of trials, not pooled frame quantiles."""
    baseline = {"static": (59.14, 92.25), "active": (59.03, 92.25)}
    failures = []
    summary = {}
    for name in ("static", "active", "motion"):
        entry = {}
        summary[name] = entry
        for profile in ("clean", "diagnostic"):
            report = json.loads((output / f"{name}-{profile}.json").read_text())
            settings = report["configuration"]["settings"]
            graphics = report["graphics"]
            if (report["build"]["type"] != "Debug" or report["build"]["compiler"] != "GNU 12.2.0" or
                    report["build"]["devtools"] is not False or
                    graphics["renderer"] != "OpenGL 4.3" or graphics["platform"] != "Linux" or
                    graphics["video_driver"] != "x11" or graphics["gpu_vendor_id"] != 0 or
                    graphics["gpu_device_id"] != 0 or
                    report["configuration"]["clock_policy"] != "fixed-step" or
                    any(settings[k] != v for k, v in {"width": 1280, "height": 720,
                        "vsync": False, "measurement_frames": 300, "repeats": 3,
                        "warmup_seconds": 0, "raw_samples": True, "profile": profile, "no_ui": True}.items())):
                failures.append(f"{name}/{profile}: incompatible baseline configuration")
            trials = report["scenarios"][0]["trials"]
            if len(trials) != 3 or any(t["outcome"] != "complete" or
                                      t["measured_frames"] != 300 or len(t["raw_samples"]) != 300
                                      for t in trials):
                failures.append(f"{name}/{profile}: incomplete trials")
                continue
            p50 = statistics.median(t["frame_wall_ms"]["p50_ms"] for t in trials)
            p95 = statistics.median(t["frame_wall_ms"]["p95_ms"] for t in trials)
            result = {"p50_ms": p50, "p95_ms": p95}
            entry[profile] = result
            if profile == "clean" and name in baseline:
                limit50, limit95 = baseline[name][0] * 1.05, baseline[name][1] * 1.10
                result.update({"limit_p50_ms": limit50, "limit_p95_ms": limit95})
                if p50 > limit50 or p95 > limit95:
                    failures.append(f"{name}: timing regression")
            if profile == "diagnostic":
                limits = {"spatial_depth_allocations": 0, "spatial_color_allocations": 1,
                          "spatial_passes": 14}
                if name == "static":
                    limits.update(unchanged_structure_rebuilds=0, unchanged_batch_rebuilds=0)
                if name == "motion":
                    limits.update(unchanged_structure_rebuilds=0)
                counters = {}
                for key, limit in limits.items():
                    values = [t["diagnostic"][key] for t in trials]
                    counters[key] = max(v["max"] for v in values)
                    if any(v["snapshots"] != 300 or v["max"] > limit for v in values):
                        failures.append(f"{name}: {key} exceeds {limit} or lacks samples")
                merges = [t["diagnostic"]["spatial_merged_quads"] for t in trials]
                counters["spatial_merged_quads_min"] = min(v["min"] for v in merges)
                if name == "motion" and any(v["snapshots"] != 300 or v["min"] < 63 for v in merges):
                    failures.append("motion: 64 compatible quads no longer merge")
                result["counters"] = counters
    evidence = {"revision": manifest["revision"], "workloads": summary,
                "failures": failures, "passed": not failures,
                "qualification": "Matched host required; independent quad batching CTest also required."}
    (output / "phase2-gates.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print(json.dumps(evidence, indent=2))
    if failures:
        raise RuntimeError("Phase 2 performance gate failed")



def check_phase3_gates(output, manifest):
    """Keep spatial counters separate from the text workload's wall-time budget."""
    failures = []
    workloads = {}
    for name in ("static", "active", "text"):
        workloads[name] = {}
        for profile in ("clean", "diagnostic"):
            report = json.loads((output / f"{name}-{profile}.json").read_text())
            trials = report["scenarios"][0]["trials"]
            if len(trials) != 3 or any(t["outcome"] != "complete" or
                                      t["measured_frames"] != 300 or len(t["raw_samples"]) != 300
                                      for t in trials):
                failures.append(f"{name}/{profile}: incomplete trials")
                continue
            metrics = {"p50_ms": statistics.median(t["frame_wall_ms"]["p50_ms"] for t in trials),
                       "p95_ms": statistics.median(t["frame_wall_ms"]["p95_ms"] for t in trials)}
            workloads[name][profile] = metrics
            if name == "text" and profile == "clean":
                if metrics["p95_ms"] > 16.67:
                    failures.append("text: median trial p95 exceeds 16.67 ms")
            if name != "text" and profile == "diagnostic":
                expected = {"spatial_passes": 4, "spatial_depth_allocations": 0,
                            "unchanged_structure_rebuilds": 0, "unchanged_batch_rebuilds": 0}
                counters = {}
                for key, value in expected.items():
                    samples = [t["diagnostic"][key] for t in trials]
                    counters[key] = {"min": min(v["min"] for v in samples),
                                     "max": max(v["max"] for v in samples)}
                    if any(v["snapshots"] != 300 or v["min"] != value or v["max"] != value
                           for v in samples):
                        failures.append(f"{name}: expected {key}={value} throughout")
                metrics["counters"] = counters
    evidence = {"revision": manifest["revision"], "workloads": workloads,
                "failures": failures, "passed": not failures,
                "qualification": "1920x1080 authored, 1280x720 viewport; text budget is median trial p95."}
    (output / "phase3-gates.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print(json.dumps(evidence, indent=2))
    if failures:
        raise RuntimeError("Phase 3 performance gate failed")

if __name__ == "__main__":
    main()
