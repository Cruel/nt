#!/usr/bin/env python3
"""Measure the same native animation workloads against exact pre/post-migration sources."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
BASELINE = "cb8d8d561deb01e3bbf070d4f38caf4bb3fd99ea"
LEGACY_TWINK = "6ea7d7a6816fd80c4d25d8c2d20711595201fc2b"
PRE_OPTIMIZATION_TWINK = "5b2c7bfc3a001bf791d4c1fba559dd8f1a0595ee"
FIRST_OPTIMIZATION_TWINK = "ede964ff3c47127c8c92ea1c131c4e4f43e1561e"
CURRENT_TWINK = "63db875f21eae5373c6fdc9c6fe0d13705bcebc4"
SOURCES = (
    "engine/src/animation/tween_service.cpp",
    "engine/src/core/motion_track.cpp",
    "engine/src/core/reactive_driver.cpp",
    "engine/src/core/spatial_math.cpp",
)


def archive(repository, revision, destination, paths):
    destination.mkdir()
    with subprocess.Popen(
        ["git", "-C", str(repository), "archive", revision, *paths], stdout=subprocess.PIPE
    ) as git:
        subprocess.run(["tar", "-x", "-C", str(destination)], stdin=git.stdout, check=True)
        git.stdout.close()
        if git.wait():
            raise RuntimeError(f"Could not extract {revision} from {repository}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--twink-source", type=Path, default=ROOT / "build/linux-debug/_deps/twink-src")
    parser.add_argument("--repetitions", type=int, default=3)
    parser.add_argument("--current-only", action="store_true")
    parser.add_argument("--reactive-only", action="store_true", help="Run mixed, spring-only and damping-only frame workloads")
    parser.add_argument("--include-v020", action="store_true", help="Compare the current adapter against certified v0.2.0 as well")
    parser.add_argument("--include-v021", action="store_true", help="Compare the current adapter against certified v0.2.1 as well")
    parser.add_argument("--sanitize", action="store_true", help="ASan/UBSan correctness, not timing evidence")
    args = parser.parse_args()
    if args.repetitions < 1:
        parser.error("--repetitions must be positive")
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++20", "-fno-exceptions", "-fno-rtti", "-pthread"]
    flags += (["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
              if args.sanitize else ["-O2", "-DNDEBUG"])
    print("# Compiler:", subprocess.check_output([*compiler, "--version"], text=True).splitlines()[0], flush=True)
    print("# Flags:", shlex.join(flags), flush=True)
    print("# Current NovelTea:", subprocess.check_output(["git", "-C", str(ROOT), "rev-parse", "HEAD"], text=True).strip(), flush=True)
    print("# Baseline NovelTea:", BASELINE, flush=True)
    print("# Twink old/new:", LEGACY_TWINK, CURRENT_TWINK, flush=True)
    if args.include_v020:
        print("# Pre-optimization Twink:", PRE_OPTIMIZATION_TWINK, flush=True)
    if args.include_v021:
        print("# First optimization Twink:", FIRST_OPTIMIZATION_TWINK, flush=True)
    print("# Current source is the working checkout; use a clean tree for final certification.", flush=True)
    with tempfile.TemporaryDirectory(prefix="noveltea-twink-benchmark-") as directory:
        temp = Path(directory)
        versions = []
        if not args.current_only:
            legacy = temp / "legacy-nt"
            archive(ROOT, BASELINE, legacy, ["engine/include", *SOURCES])
            versions.append(("legacy", legacy, LEGACY_TWINK))
        if args.include_v020:
            versions.append(("v020", ROOT, PRE_OPTIMIZATION_TWINK))
        if args.include_v021:
            versions.append(("v021", ROOT, FIRST_OPTIMIZATION_TWINK))
        versions.append(("current", ROOT, CURRENT_TWINK))
        executables = []
        for label, source, sha in versions:
            twink = temp / f"{label}-twink"
            archive(args.twink_source, sha, twink, ["include", "src"])
            twink_sources = sorted((twink / "src").glob("*.cpp")) if label == "legacy" else sorted(
                path for component in ("math", "evaluation") for path in (twink / "src" / component).glob("*.cpp")
            )
            output = temp / label
            command = [*compiler, *flags, "-I", str(source / "engine/include"), "-I", str(twink / "include"),
                       "-include", str(source / "engine/include/noveltea/core/compiler_policy.hpp")]
            if label == "legacy":
                command.append("-DNOVELTEA_BENCH_LEGACY=1")
            command += [str(ROOT / "tests/core/animation_migration_benchmark.cpp"),
                        *(str(source / path) for path in SOURCES), *(str(path) for path in twink_sources),
                        "-o", str(output)]
            subprocess.run(command, check=True)
            executables.append((label, output))
        print("revision,repetition,workload,iterations,ns_per_iteration,cpp_allocations,checksum", flush=True)
        for repetition in range(1, args.repetitions + 1):
            for label, executable in executables:
                output = subprocess.check_output([str(executable), *(["reactive"] if args.reactive_only else [])], text=True)
                for line in output.splitlines()[1:]:
                    print(f"{label},{repetition},{line}", flush=True)


if __name__ == "__main__":
    main()
