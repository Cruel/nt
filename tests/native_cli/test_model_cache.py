#!/usr/bin/env python3
"""Cache tests use local bytes and a mock HTTP response, never the network."""
from email.message import Message
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import urllib.error

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/fetch-test-models.py"
spec = importlib.util.spec_from_file_location("model_cache", SCRIPT)
cache = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cache)

VCPKG_FETCH_SCRIPT = ROOT / "scripts/ci/vcpkg-fetch-asset.py"
vcpkg_spec = importlib.util.spec_from_file_location("vcpkg_fetch_asset", VCPKG_FETCH_SCRIPT)
vcpkg_fetch = importlib.util.module_from_spec(vcpkg_spec)
vcpkg_spec.loader.exec_module(vcpkg_fetch)


class ModelCacheTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "cache"
        self.source = Path(self.temp.name) / "source"
        self.source.mkdir()
        self.data = b"pinned model bytes"
        self.model = {"filename": "sample.glb", "sha256": hashlib.sha256(self.data).hexdigest(),
                      "url": "https://example.invalid/sample.glb"}
        (self.source / "sample.glb").write_bytes(self.data)

    def test_download_once_offline_reuse_and_private_copy(self):
        with patch.object(cache.urllib.request, "urlopen", return_value=io.BytesIO(self.data)) as fetch:
            blob = cache.ensure_model(self.model, self.root)
            self.assertEqual(blob.read_bytes(), self.data)
            self.assertEqual(cache.ensure_model(self.model, self.root, offline=True), blob)
            self.assertEqual(fetch.call_count, 1)
        copy = Path(self.temp.name) / "worktree/assets/sample.glb"
        cache.materialize(blob, copy)
        copy.write_bytes(b"mutated fixture")
        self.assertEqual(blob.read_bytes(), self.data)

    def test_corrupt_offline_cache_fails_and_import_repairs(self):
        blob = cache.ensure_model(self.model, self.root, offline=True, import_dir=self.source)
        blob.write_bytes(b"corrupt")
        with self.assertRaisesRegex(RuntimeError, "Offline cache miss or corrupt"):
            cache.ensure_model(self.model, self.root, offline=True)
        self.assertEqual(cache.ensure_model(self.model, self.root, offline=True, import_dir=self.source), blob)
        self.assertEqual(blob.read_bytes(), self.data)

    def test_invalid_download_is_not_published(self):
        with patch.object(cache.urllib.request, "urlopen", return_value=io.BytesIO(b"wrong")):
            with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch"):
                cache.ensure_model(self.model, self.root)
        self.assertEqual(list((self.root / "blobs").iterdir()), [])

    def test_concurrent_importers_share_one_blob(self):
        code = """
import importlib.util, json, pathlib, sys
spec = importlib.util.spec_from_file_location('cache', sys.argv[1])
cache = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cache)
print(cache.ensure_model(json.loads(sys.argv[2]), pathlib.Path(sys.argv[3]),
                         offline=True, import_dir=pathlib.Path(sys.argv[4])))
"""
        args = [sys.executable, "-c", code, str(SCRIPT), json.dumps(self.model), str(self.root), str(self.source)]
        processes = [subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                     for _ in range(4)]
        try:
            results = [process.communicate(timeout=30) for process in processes]
            self.assertEqual([process.returncode for process in processes], [0] * 4, results)
            self.assertEqual(len({stdout.strip() for stdout, _ in results}), 1)
            self.assertEqual(list((self.root / "blobs").iterdir()), [self.root / "blobs" / self.model["sha256"]])
        finally:
            for process in processes:
                if process.poll() is None:
                    process.kill()
                    process.communicate()

    def test_checked_in_manifest(self):
        self.assertEqual(
            set(cache.read_manifest()),
            {
                "cesium-man",
                "fox",
                "constraint-twist",
                "seed-san",
                "idle-talking",
                "walk-loop",
                "sprint-loop",
                "pink-claw-clip-girl",
            },
        )

    def test_feature_lab_staged_project_is_verified_and_preserves_local_edits(self):
        project = Path(self.temp.name) / "staged-lab"
        project.mkdir()
        (project / "project.yaml").write_text("project: {}\n", encoding="utf-8")
        cache.ensure_model(self.model, self.root, offline=True, import_dir=self.source)
        args = [str(SCRIPT), "--feature-lab", str(project), "--offline", "--cache-root", str(self.root)]
        destination = project / "assets/models/sample.glb"
        with patch.object(cache, "FEATURE_LAB_MODELS", ("sample",)), \
                patch.object(cache, "read_manifest", return_value={"sample": self.model}), \
                patch.object(sys, "argv", args), patch.object(sys, "stdout", io.StringIO()), \
                patch.object(sys, "stderr", io.StringIO()):
            cache.main()
            self.assertEqual(destination.read_bytes(), self.data)
            cache.main()
            destination.write_bytes(b"local edit")
            with self.assertRaises(SystemExit) as failure:
                cache.main()
            self.assertEqual(failure.exception.code, 1)
            self.assertEqual(destination.read_bytes(), b"local edit")

    def test_transient_http_503_retries_and_non_retryable_404_fails_fast(self):
        headers = Message()
        headers["Retry-After"] = "3"
        transient = urllib.error.HTTPError(
            self.model["url"], 503, "Backend.max_conn reached", headers, None)
        with patch.object(cache.urllib.request, "urlopen",
                          side_effect=[transient, io.BytesIO(self.data)]) as fetch, \
                patch.object(cache.time, "sleep") as sleep, \
                patch.object(sys, "stderr", io.StringIO()):
            blob = cache.ensure_model(self.model, self.root)
            self.assertEqual(blob.read_bytes(), self.data)
            self.assertEqual(fetch.call_count, 2)
            sleep.assert_called_once_with(3.0)

        missing = urllib.error.HTTPError(self.model["url"], 404, "Not Found", Message(), None)
        other_root = Path(self.temp.name) / "cache-404"
        with patch.object(cache.urllib.request, "urlopen", side_effect=missing) as fetch, \
                patch.object(cache.time, "sleep") as sleep:
            with self.assertRaises(urllib.error.HTTPError):
                cache.ensure_model(self.model, other_root)
            self.assertEqual(fetch.call_count, 1)
            sleep.assert_not_called()

    def test_vcpkg_asset_fetcher_retries_429_and_verifies_sha512(self):
        payload = b"freetype tarball bytes"
        sha512 = hashlib.sha512(payload).hexdigest()
        destination = Path(self.temp.name) / "vcpkg-downloads/freetype.tar.gz"
        headers = Message()
        headers["Retry-After"] = "4"
        rate_limited = urllib.error.HTTPError(
            "https://example.invalid/freetype.tar.gz", 429, "Too Many Requests", headers, None)
        with patch.object(vcpkg_fetch.urllib.request, "urlopen",
                          side_effect=[rate_limited, io.BytesIO(payload)]) as fetch, \
                patch.object(vcpkg_fetch.time, "sleep") as sleep, \
                patch.object(sys, "stderr", io.StringIO()):
            result = vcpkg_fetch.fetch_asset(
                "https://example.invalid/freetype.tar.gz", destination, sha512)
            self.assertEqual(result, destination)
            self.assertEqual(destination.read_bytes(), payload)
            self.assertEqual(fetch.call_count, 2)
            sleep.assert_called_once_with(4.0)

        bad_destination = Path(self.temp.name) / "vcpkg-downloads/bad.tar.gz"
        bad_headers = Message()
        bad_headers["Content-Type"] = "text/html"
        bad_response = io.BytesIO(b"bad")
        bad_response.status = 200
        bad_response.headers = bad_headers
        with patch.object(vcpkg_fetch.urllib.request, "urlopen", return_value=bad_response), \
                patch.object(vcpkg_fetch.time, "sleep") as sleep:
            with self.assertRaisesRegex(
                RuntimeError,
                r"SHA-512 mismatch.*3 bytes, HTTP 200, Content-Type: text/html",
            ):
                vcpkg_fetch.fetch_asset(
                    "https://example.invalid/freetype.tar.gz", bad_destination, sha512)
            self.assertFalse(bad_destination.exists())
            sleep.assert_not_called()


if __name__ == "__main__":
    unittest.main()
