#!/usr/bin/env python3
"""Log Linux resource pressure periodically without masking the build's exit status."""

import datetime
import os
from pathlib import Path
import shutil
import subprocess
import sys


def read(path):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return None


def cgroup_memory_path():
    for line in (read("/proc/self/cgroup") or "").splitlines():
        if line.startswith("0::"):
            candidate = Path("/sys/fs/cgroup") / line[3:].lstrip("/")
            if (candidate / "memory.events").is_file():
                return candidate
    return Path("/sys/fs/cgroup")


def report():
    print(f"[build resources] {datetime.datetime.now(datetime.timezone.utc).isoformat()}", flush=True)
    meminfo = read("/proc/meminfo") or ""
    for line in meminfo.splitlines():
        if line.split(":")[0] in ("MemTotal", "MemAvailable", "SwapTotal", "SwapFree"):
            print(line, flush=True)
    pressure = read("/proc/pressure/memory")
    if pressure:
        print(f"memory pressure: {pressure}", flush=True)
    cgroup = cgroup_memory_path()
    for name in ("memory.current", "memory.max", "memory.peak", "memory.events"):
        value = read(cgroup / name)
        if value is not None:
            print(f"cgroup {name}: {value.replace(chr(10), '; ')}", flush=True)
    disk = shutil.disk_usage(os.getcwd())
    print(f"workspace disk free: {disk.free / 2**30:.2f} GiB", flush=True)


def main():
    if len(sys.argv) < 2:
        raise SystemExit("usage: monitor-build-resources.py COMMAND [ARG ...]")
    report()
    with subprocess.Popen(sys.argv[1:]) as build:
        while True:
            try:
                status = build.wait(timeout=30)
                break
            except subprocess.TimeoutExpired:
                report()
    report()
    return status if status >= 0 else 128 - status


if __name__ == "__main__":
    sys.exit(main())
