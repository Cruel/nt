#!/usr/bin/env python3
"""Verify the pinned archive preparation without a build or renderer."""

import importlib.util
import contextlib
import io
import json
from pathlib import Path
import subprocess
import shutil
import tarfile
import tempfile
import unittest


spec = importlib.util.spec_from_file_location("baseline", Path(__file__).with_name("spatial-2d-baseline.py"))
baseline = importlib.util.module_from_spec(spec)
spec.loader.exec_module(baseline)


class Preparation(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        archive = self.root / "fixture.tar"
        subprocess.run(["git", "archive", "--format=tar", "-o", archive,
                        f"{baseline.FIXTURE_REVISION}:{baseline.FIXTURE_PATH}"],
                       cwd=baseline.ROOT, check=True)
        self.source = self.root / "source"
        with tarfile.open(archive) as fixture:
            fixture.extractall(self.source)

    def hashes(self):
        return {str(p.relative_to(self.source)): baseline.digest(p.read_bytes())
                for p in self.source.rglob("*") if p.is_file()}

    def test_historical_archive_is_not_modified(self):
        before = self.hashes()
        self.assertEqual(baseline.prepare_current_schema(self.source, baseline.FIXTURE_REVISION),
                         {"mode": "historical", "files": []})
        self.assertEqual(self.hashes(), before)

    def test_current_preparation_is_exact_and_audited(self):
        before = self.hashes()
        report = baseline.prepare_current_schema(self.source, baseline.PREPARATION_REVISION)
        after = self.hashes()
        changes = {p for p in before.keys() | after.keys() if before.get(p) != after.get(p)}
        self.assertEqual(changes, {entry["path"] for entry in report["files"]})
        self.assertEqual((report["modified_count"], report["added_count"]), (5, 8))
        for entry in report["files"]:
            self.assertEqual(entry["before_sha256"], before.get(entry["path"]))
            self.assertEqual(entry["after_sha256"], after[entry["path"]])
        for name, active in (("static", False), ("active", True)):
            dest = self.root / name
            baseline.make_fixture(self.source, dest, active)
            self.assertEqual((dest / "records/scenes/spatial-benchmark.yaml").read_text(), baseline.SCENE)
            self.assertEqual((dest / "records/dialogues/spatial-benchmark.yaml").read_text(),
                             baseline.DIALOGUE + (baseline.CUE if active else ""))

    def test_audio_binding_rename_is_audited_and_leaves_the_measured_scene(self):
        self.assertIsNone(baseline.prepare_spatial_binding(self.source, baseline.ROOM_STAGE_REVISION))
        fixture = self.root / "static"
        baseline.make_fixture(self.source, fixture, False)
        scenes = {str(p.relative_to(fixture)): p.read_text()
                  for p in (fixture / "records/scenes").glob("*.yaml")}
        report = baseline.prepare_spatial_binding(fixture, baseline.SPATIAL_BINDING_REVISION)
        expected = {path for path, text in scenes.items() if "panSource:" in text}
        self.assertEqual({entry["path"] for entry in report["files"]}, expected)
        self.assertTrue(expected)
        for path, text in scenes.items():
            self.assertEqual((fixture / path).read_text(), text.replace("panSource:", "spatialBinding:"))
        self.assertEqual((fixture / "records/scenes/spatial-benchmark.yaml").read_text(), baseline.SCENE)

    def test_cue_positions_are_renamed_only_after_the_grapheme_cutover(self):
        self.assertIsNone(
            baseline.prepare_cue_positions(self.source, baseline.SPATIAL_BINDING_REVISION))
        fixture = self.root / "active"
        baseline.make_fixture(self.source, fixture, True)
        dialogues = {str(p.relative_to(fixture)): p.read_text()
                     for p in (fixture / "records/dialogues").glob("*.yaml")}
        report = baseline.prepare_cue_positions(fixture, baseline.CUE_POSITION_REVISION)
        self.assertIn("records/dialogues/spatial-benchmark.yaml",
                      {entry["path"] for entry in report["files"]})
        for path, text in dialogues.items():
            self.assertEqual((fixture / path).read_text(),
                             text.replace("                offset: ", "                start: "))

    def test_modified_archive_rejected_before_writing(self):
        p = self.source / "shaders/lab-text.fs.sc"
        p.write_bytes(p.read_bytes() + b"\n")
        before = self.hashes()
        with self.assertRaisesRegex(RuntimeError, "precondition failed"):
            baseline.prepare_current_schema(self.source, baseline.PREPARATION_REVISION)
        self.assertEqual(self.hashes(), before)

    def test_room_stage_preparation_is_exact_and_audited(self):
        before = self.hashes()
        report = baseline.prepare_current_schema(self.source, baseline.ROOM_STAGE_REVISION)
        after = self.hashes()
        self.assertEqual(report["mode"], "room-stage-v1")
        self.assertEqual((report["modified_count"], report["added_count"]), (68, 8))
        changes = {p for p in before.keys() | after.keys() if before.get(p) != after.get(p)}
        self.assertEqual(changes, {entry["path"] for entry in report["files"]})
        for entry in report["files"]:
            self.assertEqual(entry["before_sha256"], before.get(entry["path"]))
            self.assertEqual(entry["after_sha256"], after[entry["path"]])
            if entry["path"].startswith("records/rooms/"):
                self.assertEqual((self.source / entry["path"]).read_bytes(),
                                 baseline.fixture_blob(baseline.ROOM_STAGE_REVISION, entry["path"]))
        self.assertIn(b"inline:", (self.source / "records/rooms/dialogue-presentation-stage.yaml").read_bytes())
        self.assertEqual(after["assets/images/bedroom.webp"],
                         before["assets/images/bedroom.webp"])

    def test_modified_room_archive_rejected_before_writing(self):
        p = self.source / "records/rooms/dialogue-presentation-stage.yaml"
        p.write_bytes(p.read_bytes() + b"\n")
        before = self.hashes()
        with self.assertRaisesRegex(RuntimeError, "Room/Stage preparation precondition failed"):
            baseline.prepare_current_schema(self.source, baseline.ROOM_STAGE_REVISION)
        self.assertEqual(self.hashes(), before)


@unittest.skipUnless(shutil.which("node") and
                     (baseline.ROOT / "editor/node_modules/zod").exists(),
                     "canonical YAML preparation requires Editor schema dependencies")
class CanonicalPreparation(unittest.TestCase):
    def test_schema_only_conversion_and_idempotence(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp)
            (source / "records/dialogues").mkdir(parents=True)
            (source / "i18n").mkdir()
            project = source / "project.yaml"
            project.write_text(
                "project: {id: feature-lab}\n"
                "bootstrapModule: {$ref: {collection: scripts, id: boot}}\n")
            (source / "typography.yaml").write_text("{}\n")
            dialogue = source / "records/dialogues/witness.yaml"
            dialogue.write_text(
                "id: witness\nlabel: Witness\ndata:\n"
                "  entryBlockId: start\n  blocks:\n"
                "    - id: start\n      type: sequence\n      segments:\n"
                "        - id: line\n          type: line\n"
                "          text: {source: {kind: inline, text: 'Held line'}, markup: plain}\n")
            before = {p: baseline.digest(p.read_bytes()) for p in (project, dialogue)}
            self.assertIsNone(baseline.prepare_canonical_yaml(source, baseline.ROOM_STAGE_REVISION))
            self.assertEqual(before, {p: baseline.digest(p.read_bytes()) for p in before})
            report = baseline.prepare_canonical_yaml(source, baseline.CANONICAL_YAML_REVISION)
            self.assertEqual(report["mode"], "canonical-reference-text-v1")
            changes = {x["path"]: x for x in report["files"]}
            self.assertEqual(set(changes), {"project.yaml", "records/dialogues/witness.yaml"})
            self.assertEqual(changes["project.yaml"]["converted_paths"], ["/bootstrapModule"])
            self.assertIn("bootstrapModule: boot", project.read_text())
            self.assertIn("text: Held line", dialogue.read_text())
            for p in before:
                entry = changes[str(p.relative_to(source))]
                self.assertEqual(entry["before_sha256"], before[p])
                self.assertEqual(entry["after_sha256"], baseline.digest(p.read_bytes()))
            self.assertEqual(baseline.prepare_canonical_yaml(
                source, baseline.CANONICAL_YAML_REVISION)["files"], [])

    def test_wrong_reference_target_rejected_without_writes(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp)
            (source / "records").mkdir()
            (source / "i18n").mkdir()
            project = source / "project.yaml"
            original = "project: {id: feature-lab}\nbootstrapModule: {$ref: {collection: rooms, id: boot}}\n"
            project.write_text(original)
            (source / "typography.yaml").write_text("{}\n")
            with self.assertRaises(subprocess.CalledProcessError):
                baseline.prepare_canonical_yaml(source, baseline.CANONICAL_YAML_REVISION)
            self.assertEqual(project.read_text(), original)


class MatchedParity(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def reports(self, name, historical, p50=10, merge=63):
        directory = self.root / name
        directory.mkdir()
        revision = baseline.FIXTURE_REVISION if historical else baseline.ROOM_STAGE_REVISION
        manifest = {key: "same" for key in ("host", "fixture_revision", "fixture_tree",
                    "viewport", "clock", "vsync", "warmup_seconds", "preparation_frames",
                    "sample_frames", "repeats", "static_dialogue_sha256",
                    "active_dialogue_sha256", "scene_sha256")}
        manifest.update(revision=revision, packages={},
                        schema_preparation={"mode": "historical" if historical else "room-stage-v1"})
        for workload in ("static", "active") if historical else ("static", "active", "motion"):
            package = directory / f"{workload}.ntpkg"
            package.write_bytes(f"{name}-{workload}".encode())
            manifest["packages"][workload] = {"path": package.name,
                                             "sha256": baseline.digest(package.read_bytes())}
            for profile in ("clean", "diagnostic"):
                counters = {key: {"min": value, "max": value, "snapshots": 300}
                            for key, value in (("spatial_depth_allocations", 0),
                                               ("spatial_color_allocations", 1),
                                               ("spatial_passes", 4),
                                               ("unchanged_structure_rebuilds", 0),
                                               ("unchanged_batch_rebuilds", 0),
                                               ("controller_callbacks_invoked", 0),
                                               ("controller_transient_nodes_allocated", 0),
                                               ("dynamic_morph_allocations", 0),
                                               ("spatial_merged_quads", merge))}
                trial = {"outcome": "complete", "measured_frames": 300, "raw_samples": [0] * 300,
                         "frame_wall_ms": {"p50_ms": p50, "p95_ms": 20}, "diagnostic": counters}
                report = {"outcome": "complete",
                          "build": {"revision": revision, "tracked_source_dirty": False,
                                    "type": "Debug", "compiler": "GNU 12.2.0", "devtools": False},
                          "graphics": {"renderer": "OpenGL 4.3"},
                          "configuration": {"clock_policy": "fixed-step",
                              "settings": {"width": 1280, "height": 720, "vsync": False,
                                           "measurement_frames": 300, "repeats": 3,
                                           "warmup_seconds": 0, "raw_samples": True,
                                           "profile": profile, "no_ui": True}},
                          "scenarios": [{"trials": [trial] * 3}]}
                (directory / f"{workload}-{profile}.json").write_text(json.dumps(report))
        (directory / "manifest.json").write_text(json.dumps(manifest))
        return directory, manifest

    def test_fresh_matched_reports_pass(self):
        old, _ = self.reports("old", True)
        new, manifest = self.reports("new", False, p50=10.5)
        with contextlib.redirect_stdout(io.StringIO()):
            baseline.check_matched_baseline(new, manifest, old)
        self.assertTrue(json.loads((new / "room-stage-gates.json").read_text())["passed"])

    def test_timing_and_merge_regression_fail(self):
        old, _ = self.reports("old", True)
        new, manifest = self.reports("new", False, p50=10.6, merge=62)
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaisesRegex(RuntimeError, "gate failed"):
            baseline.check_matched_baseline(new, manifest, old)
        failures = json.loads((new / "room-stage-gates.json").read_text())["failures"]
        self.assertIn("static: p50_ms outside tolerance", failures)
        self.assertIn("motion: 64 compatible quads no longer merge", failures)

    def test_different_host_fails_closed(self):
        old, _ = self.reports("old", True)
        new, manifest = self.reports("new", False)
        manifest["host"] = "different"
        with self.assertRaisesRegex(RuntimeError, "Unmatched baseline provenance: host"):
            baseline.check_matched_baseline(new, manifest, old)

    def test_exact_canonical_dialogue_spelling_preserves_provenance(self):
        old, historical = self.reports("old", True)
        new, candidate = self.reports("new", False)
        candidate["canonical_yaml_preparation"] = {}
        for name, suffix in (("static", ""), ("active", baseline.CUE)):
            key = f"{name}_dialogue_sha256"
            historical[key] = baseline.digest((baseline.DIALOGUE + suffix).encode())
            candidate[key] = baseline.digest((baseline.CANONICAL_DIALOGUE + suffix).encode())
            candidate["canonical_yaml_preparation"][name] = {
                "mode": "canonical-reference-text-v1"}
        (old / "manifest.json").write_text(json.dumps(historical))
        with contextlib.redirect_stdout(io.StringIO()):
            baseline.check_matched_baseline(new, candidate, old, phase4=True)
        result = json.loads((new / "phase4-gates.json").read_text())
        self.assertTrue(result["passed"])
        self.assertEqual(set(result["dialogue_source_projection"]), {"static", "active"})
        # A changed active cue or a different line is not a spelling change.
        candidate["active_dialogue_sha256"] = baseline.digest(
            (baseline.CANONICAL_DIALOGUE + baseline.CUE.replace("frequencyHz: 12",
                                                                  "frequencyHz: 13")).encode())
        with self.assertRaisesRegex(RuntimeError, "Unmatched baseline provenance: active_dialogue_sha256"):
            baseline.check_matched_baseline(new, candidate, old, phase4=True)
        candidate["active_dialogue_sha256"] = baseline.digest(
            (baseline.CANONICAL_DIALOGUE + baseline.CUE).encode())
        del candidate["canonical_yaml_preparation"]["static"]
        with self.assertRaisesRegex(RuntimeError, "Unmatched baseline provenance: static_dialogue_sha256"):
            baseline.check_matched_baseline(new, candidate, old, phase4=True)

    def test_phase4_matched_gate(self):
        old, _ = self.reports("old", True)
        new, manifest = self.reports("new", False, p50=10.5)
        with contextlib.redirect_stdout(io.StringIO()):
            baseline.check_matched_baseline(new, manifest, old, phase4=True)
        evidence = json.loads((new / "phase4-gates.json").read_text())
        self.assertTrue(evidence["passed"])
        self.assertEqual(evidence["workloads"]["active"]["controller_callbacks_invoked"], 0)

    def test_phase4_rejects_idle_work_and_missing_counters(self):
        old, _ = self.reports("old", True)
        new, manifest = self.reports("new", False, p50=10.6)
        path = new / "active-diagnostic.json"
        report = json.loads(path.read_text())
        diagnostic = report["scenarios"][0]["trials"][0]["diagnostic"]
        diagnostic["spatial_passes"]["max"] = 5
        diagnostic["unchanged_batch_rebuilds"]["max"] = 1
        diagnostic["controller_callbacks_invoked"]["max"] = 1
        del diagnostic["controller_transient_nodes_allocated"]
        path.write_text(json.dumps(report))
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaisesRegex(RuntimeError, "gate failed"):
            baseline.check_matched_baseline(new, manifest, old, phase4=True)
        failures = json.loads((new / "phase4-gates.json").read_text())["failures"]
        for counter in ("spatial_passes", "unchanged_batch_rebuilds",
                        "controller_callbacks_invoked", "controller_transient_nodes_allocated"):
            self.assertTrue(any(f"active: {counter}" in failure for failure in failures), failures)
        self.assertIn("active: p50_ms outside tolerance", failures)


if __name__ == "__main__":
    unittest.main()
