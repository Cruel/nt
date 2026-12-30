#!/usr/bin/env python3
"""Retry-capable vcpkg x-script asset fetcher for CI builds."""

import argparse
import hashlib
import http.client
import os
from pathlib import Path
import re
import sys
import tempfile
import time
import urllib.error
import urllib.request


DOWNLOAD_ATTEMPTS = 6
BACKOFF_SECONDS = (2.0, 5.0, 10.0, 20.0, 35.0)
RETRYABLE_HTTP_STATUSES = frozenset({408, 429, 500, 502, 503, 504})
MAX_RETRY_AFTER_SECONDS = 60.0
ALL_ZERO_SHA512 = "0" * 128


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
    index = min(max(attempt - 1, 0), len(BACKOFF_SECONDS) - 1)
    return BACKOFF_SECONDS[index]


def is_retryable(error):
    if isinstance(error, urllib.error.HTTPError):
        return error.code in RETRYABLE_HTTP_STATUSES
    return isinstance(error, (urllib.error.URLError, TimeoutError, http.client.IncompleteRead,
                              ConnectionError))


def sha512_file(path):
    digest = hashlib.sha512()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch_asset(url, destination, expected_sha512=None):
    expected = expected_sha512.lower() if expected_sha512 else None
    if expected and expected != ALL_ZERO_SHA512 and not re.fullmatch(r"[0-9a-f]{128}", expected):
        raise ValueError(f"Invalid SHA-512 digest: {expected_sha512}")
    destination = Path(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    request = urllib.request.Request(url, headers={"User-Agent": "NovelTea-vcpkg-asset-fetch/1"})
    fd, temporary = tempfile.mkstemp(prefix=f".{destination.name}.", dir=destination.parent)
    os.close(fd)
    temp_path = Path(temporary)
    try:
        for attempt in range(1, DOWNLOAD_ATTEMPTS + 1):
            try:
                with urllib.request.urlopen(request, timeout=90) as source, temp_path.open("wb") as output:
                    status = getattr(source, "status", None)
                    headers = getattr(source, "headers", None)
                    content_type = headers.get("Content-Type") if headers else None
                    while block := source.read(1024 * 1024):
                        output.write(block)
                    output.flush()
                    os.fsync(output.fileno())
                if expected and expected != ALL_ZERO_SHA512:
                    actual = sha512_file(temp_path)
                    if actual != expected:
                        details = [f"{temp_path.stat().st_size} bytes"]
                        if status is not None:
                            details.append(f"HTTP {status}")
                        if content_type:
                            details.append(f"Content-Type: {content_type}")
                        raise RuntimeError(
                            f"SHA-512 mismatch for {url} ({', '.join(details)}): "
                            f"{actual} != {expected}"
                        )
                os.replace(temp_path, destination)
                return destination
            except Exception as error:
                if attempt >= DOWNLOAD_ATTEMPTS or not is_retryable(error):
                    raise
                delay = retry_delay(attempt, error)
                print(f"vcpkg asset fetch: transient error for {url} ({error}); "
                      f"retrying in {delay:g}s ({attempt}/{DOWNLOAD_ATTEMPTS - 1})",
                      file=sys.stderr, flush=True)
                time.sleep(delay)
    finally:
        temp_path.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", required=True)
    parser.add_argument("--sha512", default="")
    parser.add_argument("--dst", required=True, type=Path)
    args = parser.parse_args()
    try:
        fetch_asset(args.url, args.dst, args.sha512)
    except (OSError, RuntimeError, ValueError) as error:
        parser.exit(1, f"vcpkg asset fetch failed: {error}\n")


if __name__ == "__main__":
    main()
