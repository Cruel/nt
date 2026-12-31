#!/usr/bin/env python3
"""Reproduce the #653/#662 pre/post-refactor 2D benchmark workload."""

import argparse
import hashlib
import json
import math
from pathlib import Path
import platform
import re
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
ROOM_STAGE_REVISION = "06bdc3eb2f76bdf946318af1e1e27000ee8d2324"
BARE_REFERENCE_REVISION = "b37488dbbed4f5157f3f3db61d95465b6db33d2a"
CANONICAL_YAML_REVISION = "6137b607bba82d68167e846fc5e7b6393a4b039a"
SPATIAL_BINDING_REVISION = "5eb98a03f4c1dd762e4fa3481b398f60adf03629"
CUE_POSITION_REVISION = "e24fbce545b7b198d6203eb85d9206a7c944c8b8"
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
# Preserve the pinned historical generator. The canonical projection adapter
# converts it only for candidates after the atomic YAML cutover. Early
# canonical reports generated this exact shorthand directly instead.
CANONICAL_DIALOGUE = DIALOGUE.replace(
    "          text:\n"
    "            source:\n"
    "              kind: inline\n"
    "              text: Spatial benchmark.\n"
    "            markup: plain\n",
    "          text: Spatial benchmark.\n",
)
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


def prepare_canonical_yaml(source, revision):
    """Convert only source spelling after the pinned historical migrations.

    No contemporary Feature Lab content enters the workload. The strict
    schema reader identifies the old reference/text wrappers; the adapter
    records exact before/after hashes and proves each conversion reversible.
    """
    bare = subprocess.run(
        ["git", "merge-base", "--is-ancestor", BARE_REFERENCE_REVISION, revision], cwd=ROOT)
    if bare.returncode == 1:
        return None
    bare.check_returncode()
    canonical = subprocess.run(
        ["git", "merge-base", "--is-ancestor", CANONICAL_YAML_REVISION, revision], cwd=ROOT)
    if canonical.returncode == 1:
        raise RuntimeError("Intermediate canonical YAML revision is not a supported benchmark candidate")
    canonical.check_returncode()
    adapter = ROOT / "editor/scripts/prepare-spatial-baseline-yaml.mjs"
    report = subprocess.check_output(["node", str(adapter), str(source)], cwd=ROOT, text=True)
    return {"mode": "canonical-reference-text-v1",
            "adapter_sha256": digest(adapter.read_bytes()),
            "files": json.loads(report)}


def prepare_spatial_binding(source, revision):
    """Rename the audio cue field `panSource`. Its value and the measured Scene are unchanged."""
    renamed = subprocess.run(
        ["git", "merge-base", "--is-ancestor", SPATIAL_BINDING_REVISION, revision], cwd=ROOT)
    if renamed.returncode == 1:
        return None
    renamed.check_returncode()
    files = []
    for target in sorted((source / "records/scenes").glob("*.yaml")):
        before = target.read_bytes()
        after = re.sub(rb"(?m)^( +)panSource:", rb"\1spatialBinding:", before)
        if before != after:
            target.write_bytes(after)
            files.append({"path": str(target.relative_to(source)),
                          "before_sha256": digest(before), "after_sha256": digest(after)})
    return {"mode": "spatial-binding-v1", "files": files}


def prepare_current_schema(source, revision):
    """Apply pinned authoring cutovers to an exact historical archive.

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
    room_stage = subprocess.run(
        ["git", "merge-base", "--is-ancestor", ROOM_STAGE_REVISION, revision], cwd=ROOT)
    if room_stage.returncode not in (0, 1):
        room_stage.check_returncode()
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
    if room_stage.returncode == 0:
        # The atomic Room/Hotspot cutover modifies existing records and one
        # script; no other evolving Feature Lab content enters the benchmark.
        cutover_paths = subprocess.check_output(
            ["git", "diff", "--name-only", "--no-renames", "-z",
             PREPARATION_REVISION, ROOM_STAGE_REVISION, "--", FIXTURE_PATH], cwd=ROOT
        ).decode().rstrip("\0").split("\0")
        for full_path in cutover_paths:
            path = Path(full_path).relative_to(FIXTURE_PATH)
            target = source / path
            before = fixture_blob(PREPARATION_REVISION, path)
            after = fixture_blob(ROOM_STAGE_REVISION, path)
            if (not target.is_file() or target.read_bytes() != before or
                    before == after or any(target == t for t, _, _ in changes)):
                raise RuntimeError(f"Pinned Room/Stage preparation precondition failed: {path}")
            changes.append((target, before, after))
    # Check every precondition before making any change.
    for target, before, after in changes:
        target.write_bytes(after)
    return {
        "mode": "room-stage-v1" if room_stage.returncode == 0 else "typography-bbcode-v1",
        "revision": ROOM_STAGE_REVISION if room_stage.returncode == 0 else PREPARATION_REVISION,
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


def prepare_cue_positions(fixture, revision):
    """Rename code-point Cue offsets to grapheme starts for candidates after the cutover.

    Every Cue in the pinned Feature Lab sits at zero or in ASCII text without markup, so both
    spellings give the same number.
    """
    cutover = subprocess.run(
        ["git", "merge-base", "--is-ancestor", CUE_POSITION_REVISION, revision], cwd=ROOT)
    if cutover.returncode == 1:
        return None
    cutover.check_returncode()
    files = []
    for path in sorted((fixture / "records/dialogues").glob("*.yaml")):
        before = path.read_bytes()
        after = re.sub(rb"(?m)^( {14}position:\n {16})offset: (\d+)$", rb"\1start: \2", before)
        if re.search(rb"(?m)^ +offset: \d+$", after):
            raise RuntimeError(f"Pinned Cue position preparation precondition failed: {path.name}")
        if after != before:
            path.write_bytes(after)
            files.append({"path": str(path.relative_to(fixture)),
                          "before_sha256": digest(before), "after_sha256": digest(after)})
    if not files:
        raise RuntimeError("Pinned Cue position preparation found no Cues")
    return {"mode": "displayed-grapheme-start-v1", "revision": CUE_POSITION_REVISION,
            "files": files}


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
    parser.add_argument("--check-phase4-gates", action="store_true",
                        help="Require matched #653 timing and zero idle Controller or morph work")
    parser.add_argument("--matched-baseline", type=Path,
                        help="Fresh historical #653 report directory for Room–Stage parity")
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
    if args.check_phase4_gates and not args.matched_baseline:
        parser.error("Phase 4 gates require --matched-baseline with a clean historical #653 report")
    if args.matched_baseline and (args.prepare_only or args.workload != "all" or
                                  args.frames != 300 or args.repeats != 3 or not args.require_clean):
        parser.error("Matched parity requires --workload all --frames 300 --repeats 3 --require-clean")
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
                "host": {"node": platform.node(), "system": platform.system(),
                         "release": platform.release(), "machine": platform.machine(),
                         "processor": platform.processor()},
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
                binding = prepare_spatial_binding(fixture, revision)
                if binding is not None:
                    manifest.setdefault("spatial_binding_preparation", {})[name] = binding
                cues = prepare_cue_positions(fixture, revision)
                if cues is not None:
                    manifest.setdefault("cue_position_preparation", {})[name] = cues
                canonical = prepare_canonical_yaml(fixture, revision)
                if canonical is not None:
                    manifest.setdefault("canonical_yaml_preparation", {})[name] = canonical
                    # Retain the conversion provenance even if package export fails.
                    (output / "manifest.json").write_text(
                        json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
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
    if args.matched_baseline:
        check_matched_baseline(output, manifest, args.matched_baseline.resolve(strict=True),
                               phase4=args.check_phase4_gates)


def matched_dialogue_provenance(candidate, historical):
    """Admit only the exact known plain-inline spelling change, not new content."""
    evidence = {}
    for name, suffix in (("static", ""), ("active", CUE)):
        key = f"{name}_dialogue_sha256"
        old, new = historical[key], candidate[key]
        if new == old:
            continue
        projection = candidate.get("canonical_yaml_preparation", {}).get(name, {})
        if (old != digest((DIALOGUE + suffix).encode()) or
                new != digest((CANONICAL_DIALOGUE + suffix).encode()) or
                projection.get("mode") != "canonical-reference-text-v1"):
            raise RuntimeError(f"Unmatched baseline provenance: {key}")
        evidence[name] = {
            "mode": "exact-plain-inline-shorthand",
            "historical_sha256": old,
            "candidate_sha256": new,
        }
    return evidence


def check_matched_baseline(output, candidate, baseline_dir, *, phase4=False):
    """Compare fresh clean timings; require candidate counters and the merge workload."""
    historical = json.loads((baseline_dir / "manifest.json").read_text())
    if historical["revision"] != FIXTURE_REVISION or historical["schema_preparation"]["mode"] != "historical":
        raise RuntimeError("Matched baseline must be the unconverted historical revision")
    if candidate["schema_preparation"]["mode"] != "room-stage-v1":
        raise RuntimeError("Matched candidate must contain the Room–Stage conversion")
    for key in ("host", "fixture_revision", "fixture_tree", "viewport", "clock", "vsync",
                "warmup_seconds", "preparation_frames", "sample_frames", "repeats",
                "scene_sha256"):
        if candidate[key] != historical[key]:
            raise RuntimeError(f"Unmatched baseline provenance: {key}")
    dialogue_provenance = matched_dialogue_provenance(candidate, historical)
    failures = []
    metrics = {}

    def read_trials(directory, manifest, name, profile):
        package = manifest["packages"][name]
        if digest((directory / package["path"]).read_bytes()) != package["sha256"]:
            raise RuntimeError(f"{name}: package hash mismatch")
        report = json.loads((directory / f"{name}-{profile}.json").read_text())
        build = report["build"]
        settings = report["configuration"]["settings"]
        if (report["outcome"] != "complete" or build["revision"] != manifest["revision"] or
                build["tracked_source_dirty"] is not False or build["type"] != "Debug" or
                report["configuration"]["clock_policy"] != "fixed-step" or
                any(settings[k] != v for k, v in {"width": 1280, "height": 720, "vsync": False,
                    "measurement_frames": 300, "repeats": 3, "warmup_seconds": 0,
                    "raw_samples": True, "profile": profile, "no_ui": True}.items())):
            raise RuntimeError(f"{name}/{profile}: incomplete or incompatible report")
        trials = report["scenarios"][0]["trials"]
        if len(trials) != 3 or any(t["outcome"] != "complete" or t["measured_frames"] != 300 or
                                   len(t["raw_samples"]) != 300 for t in trials):
            raise RuntimeError(f"{name}/{profile}: incomplete trials")
        return report, trials

    for name in ("static", "active", "motion"):
        metrics[name] = {}
        for profile in ("clean", "diagnostic"):
            report, trials = read_trials(output, candidate, name, profile)
            if name != "motion":
                old_report, old_trials = read_trials(baseline_dir, historical, name, profile)
                if (report["graphics"] != old_report["graphics"] or
                        any(report["build"][k] != old_report["build"][k] for k in ("compiler", "devtools"))):
                    raise RuntimeError(f"{name}/{profile}: graphics or compiler mismatch")
                if profile == "clean":
                    for field, ratio in (("p50_ms", 1.05), ("p95_ms", 1.10)):
                        old = statistics.median(t["frame_wall_ms"][field] for t in old_trials)
                        new = statistics.median(t["frame_wall_ms"][field] for t in trials)
                        metrics[name][field] = {"baseline": old, "candidate": new, "limit": old * ratio}
                        if (not all(math.isfinite(v) and v > 0 for v in (old, new)) or
                                new > old * ratio):
                            failures.append(f"{name}: {field} outside tolerance")
            if profile == "diagnostic":
                # Historical instrumented #653 limits (the original clean build
                # does not expose these counters). The merge workload is separate.
                limits = {"spatial_depth_allocations": 0, "spatial_color_allocations": 1,
                          "spatial_passes": 14}
                if name == "static":
                    limits.update(unchanged_structure_rebuilds=0, unchanged_batch_rebuilds=0)
                if phase4:
                    limits.update(spatial_passes=4, unchanged_structure_rebuilds=0,
                                  controller_callbacks_invoked=0,
                                  controller_transient_nodes_allocated=0,
                                  dynamic_morph_allocations=0)
                    # The separate motion fixture intentionally rebuilds moving batches;
                    # zero unchanged rebuilds applies to the pinned #653 workloads.
                    if name != "motion":
                        limits["unchanged_batch_rebuilds"] = 0
                for key, limit in limits.items():
                    values = [t["diagnostic"].get(key) for t in trials]
                    if any(v is None or v.get("max") is None for v in values):
                        failures.append(f"{name}: {key} missing")
                        metrics[name][key] = None
                        continue
                    metrics[name][key] = max(v["max"] for v in values)
                    if any(v.get("snapshots") != 300 or not 0 <= v["max"] <= limit
                           for v in values):
                        failures.append(f"{name}: {key} exceeds {limit} or lacks samples")
                if name == "motion":
                    merges = [t["diagnostic"]["spatial_merged_quads"] for t in trials]
                    metrics[name]["spatial_merged_quads_min"] = min(v["min"] for v in merges)
                    if any(v["snapshots"] != 300 or v["min"] < 63 for v in merges):
                        failures.append("motion: 64 compatible quads no longer merge")
    evidence = {"baseline_revision": historical["revision"], "candidate_revision": candidate["revision"],
                "baseline_packages": historical["packages"], "candidate_packages": candidate["packages"],
                "workloads": metrics, "failures": failures, "passed": not failures}
    if dialogue_provenance:
        evidence["dialogue_source_projection"] = dialogue_provenance
    filename = "phase4-gates.json" if phase4 else "room-stage-gates.json"
    (output / filename).write_text(json.dumps(evidence, indent=2) + "\n")
    print(json.dumps(evidence, indent=2))
    if failures:
        raise RuntimeError("Phase 4 performance gate failed" if phase4
                           else "Room–Stage performance gate failed")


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
