#!/usr/bin/env python3
"""Verify the pinned archive preparation without a build or renderer."""

import importlib.util
from pathlib import Path
import subprocess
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

    def test_modified_archive_rejected_before_writing(self):
        p = self.source / "shaders/lab-text.fs.sc"
        p.write_bytes(p.read_bytes() + b"\n")
        before = self.hashes()
        with self.assertRaisesRegex(RuntimeError, "precondition failed"):
            baseline.prepare_current_schema(self.source, baseline.PREPARATION_REVISION)
        self.assertEqual(self.hashes(), before)


if __name__ == "__main__":
    unittest.main()
