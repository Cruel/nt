#!/usr/bin/env python3
"""Fetch pinned third-party test inputs into a user-wide, content-addressed cache."""

import argparse
import contextlib
import hashlib
import http.client
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time
import urllib.error
import urllib.request


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "tests/assets/models.lock.json"
MAX_BYTES = 256 * 1024 * 1024
DOWNLOAD_ATTEMPTS = 4
RETRYABLE_HTTP_STATUSES = frozenset({408, 429, 500, 502, 503, 504})
MAX_RETRY_AFTER_SECONDS = 60.0
# Keep the branded Cesium Man source certification-only until a public
# debranded derivative is reviewed. The other originals are redistributable.
FEATURE_LAB_MODELS = ("fox", "constraint-twist", "seed-san", "pink-claw-clip-girl", "idle-talking")


def cache_root():
    override = os.environ.get("NOVELTEA_MODEL_CACHE_ROOT")
    if override:
        return Path(override).expanduser()
    if sys.platform == "win32":
        return Path(os.environ.get("LOCALAPPDATA", Path.home() / "AppData/Local")) / "NovelTea/model-cache"
    if sys.platform == "darwin":
        return Path.home() / "Library/Caches/NovelTea/model-cache"
    return Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "noveltea/model-cache"


def read_manifest(path=MANIFEST):
    document = json.loads(path.read_text(encoding="utf-8"))
    if document["version"] != 1:
        raise ValueError("Unsupported model manifest version")
    models = document["models"]
    for name, model in models.items():
        if not re.fullmatch(r"[a-z0-9-]+", name) or not re.fullmatch(r"[0-9a-f]{64}", model["sha256"]):
            raise ValueError(f"Invalid model identifier or SHA-256: {name}")
        if not re.fullmatch(r"[A-Za-z0-9_.-]+\.(glb|gltf|vrm|vrma)", model["filename"]):
            raise ValueError(f"Invalid model filename: {name}")
        if not model["url"].startswith("https://") or not all(model[k] for k in ("license", "licenseUrl", "attribution")):
            raise ValueError(f"Missing HTTPS URL or licensing metadata: {name}")
        derivation = model.get("derivation")
        if derivation is not None and (derivation["kind"] != "fit-vrm-model-budgets" or
                                       not re.fullmatch(r"[0-9a-f]{64}", derivation["sourceSha256"])):
            raise ValueError(f"Invalid model derivation: {name}")
    return models


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


@contextlib.contextmanager
def lock(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    # Never unlink lock files: waiters may already hold an open descriptor.
    with path.open("a+b") as stream:
        if sys.platform == "win32":
            import msvcrt
            if path.stat().st_size == 0:
                stream.write(b"\0")
                stream.flush()
            deadline = time.monotonic() + 300
            while True:
                stream.seek(0)
                try:
                    msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(0.2)
            try:
                yield
            finally:
                stream.seek(0)
                msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl
            fcntl.flock(stream, fcntl.LOCK_EX)
            try:
                yield
            finally:
                fcntl.flock(stream, fcntl.LOCK_UN)


def retry_delay(attempt, error):
    if isinstance(error, urllib.error.HTTPError) and error.headers:
        header = error.headers.get("Retry-After")
        if header is not None:
            try:
                seconds = float(header.strip())
                if seconds >= 0:
                    return min(seconds, MAX_RETRY_AFTER_SECONDS)
            except ValueError:
                pass
    return min(float(2 ** (attempt - 1)), MAX_RETRY_AFTER_SECONDS)


def is_retryable_download_error(error):
    if isinstance(error, urllib.error.HTTPError):
        return error.code in RETRYABLE_HTTP_STATUSES
    return isinstance(error, (urllib.error.URLError, TimeoutError, http.client.IncompleteRead,
                              ConnectionError))


def download_to_path(url, destination, filename):
    request = urllib.request.Request(url, headers={"User-Agent": "NovelTea-test-model-cache/1"})
    for attempt in range(1, DOWNLOAD_ATTEMPTS + 1):
        try:
            with urllib.request.urlopen(request, timeout=60) as source, destination.open("wb") as output:
                total = 0
                while block := source.read(1024 * 1024):
                    total += len(block)
                    if total > MAX_BYTES:
                        raise RuntimeError(f"Model exceeds download budget: {filename}")
                    output.write(block)
                output.flush()
                os.fsync(output.fileno())
            return
        except Exception as error:
            if attempt >= DOWNLOAD_ATTEMPTS or not is_retryable_download_error(error):
                raise
            delay = retry_delay(attempt, error)
            print(f"Model cache: transient download error for {filename} ({error}); "
                  f"retrying in {delay:g}s ({attempt}/{DOWNLOAD_ATTEMPTS - 1})", file=sys.stderr)
            time.sleep(delay)


def derive_model(source):
    spec = importlib.util.spec_from_file_location("fit_vrm_model_budgets", ROOT / "scripts/fit_vrm_model_budgets.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.fit_model_budgets(source.read_bytes())


def ensure_model(model, root, offline=False, import_dir=None):
    sha = model["sha256"]
    destination = root / "blobs" / sha
    with lock(root / "locks" / f"{sha}.lock"):
        if destination.is_file() and digest(destination) == sha:
            return destination
        local = import_dir / model["filename"] if import_dir else None
        # `sha256` pins the derived result; the untouched original is cached under its own hash.
        original = None
        if "derivation" in model:
            original = ensure_model({"filename": model["filename"], "url": model["url"],
                                     "sha256": model["derivation"]["sourceSha256"]},
                                    root, offline, import_dir)
        if not original and offline and not (local and local.is_file()):
            raise RuntimeError(f"Offline cache miss or corrupt blob: {model['filename']} ({sha})")
        destination.parent.mkdir(parents=True, exist_ok=True)
        fd, temporary = tempfile.mkstemp(prefix=f".{sha}.", dir=destination.parent)
        os.close(fd)
        temp_path = Path(temporary)
        try:
            if original:
                temp_path.write_bytes(derive_model(original))
            elif local and local.is_file():
                with local.open("rb") as source, temp_path.open("wb") as output:
                    total = 0
                    while block := source.read(1024 * 1024):
                        total += len(block)
                        if total > MAX_BYTES:
                            raise RuntimeError(f"Model exceeds download budget: {model['filename']}")
                        output.write(block)
                    output.flush()
                    os.fsync(output.fileno())
            else:
                download_to_path(model["url"], temp_path, model["filename"])
            if digest(temp_path) != sha:
                raise RuntimeError(f"SHA-256 mismatch: {model['filename']}")
            os.replace(temp_path, destination)
        finally:
            temp_path.unlink(missing_ok=True)
    return destination


def materialize(blob, destination):
    """Private copy, never a writable hard link to the shared cache."""
    destination.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix=f".{destination.name}.", dir=destination.parent)
    os.close(fd)
    try:
        shutil.copyfile(blob, temporary)
        os.replace(temporary, destination)
    finally:
        Path(temporary).unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("models", nargs="*", help="IDs from the lockfile; default: all")
    parser.add_argument("--offline", action="store_true", help="Never access the network")
    parser.add_argument("--import-dir", type=Path, help="Seed cache from verified local downloads")
    parser.add_argument("--materialize", type=Path, help="Copy verified inputs into a private directory")
    parser.add_argument("--feature-lab", nargs="?", type=Path,
                        const=ROOT / "tests/projects/feature-lab",
                        help="Populate the Feature Lab Project (optionally a staged Project root)")
    parser.add_argument("--cache-root", type=Path, default=cache_root())
    args = parser.parse_args()
    try:
        models = read_manifest()
        if args.feature_lab is not None:
            if args.models or args.materialize:
                raise ValueError("--feature-lab selects its own model IDs and destination")
            if not (args.feature_lab / "project.yaml").is_file():
                raise ValueError("Feature Lab destination must be an existing Project")
        selected = FEATURE_LAB_MODELS if args.feature_lab is not None else args.models or list(models)
        destination_root = (args.feature_lab / "assets/models" if args.feature_lab is not None
                            else args.materialize)
        report = {}
        for name in selected:
            model = models[name]
            blob = ensure_model(model, args.cache_root.resolve(), args.offline, args.import_dir)
            destination = blob
            if destination_root is not None:
                destination = destination_root.resolve() / model["filename"]
                # Do not allow a caller to overwrite a content-addressed cache path.
                if destination.is_relative_to(args.cache_root.resolve()):
                    raise ValueError("Materialize outside the model cache")
                if args.feature_lab is not None and destination.exists():
                    if not destination.is_file() or digest(destination) != model["sha256"]:
                        raise ValueError(f"Feature Lab model differs from pinned original: {destination}; move it aside before retrying")
                else:
                    materialize(blob, destination)
            report[name] = {**model, "path": str(destination)}
        print(json.dumps(report, indent=2))
    except (OSError, RuntimeError, ValueError, KeyError) as error:
        parser.exit(1, f"Model cache: {error}\n")


if __name__ == "__main__":
    main()
