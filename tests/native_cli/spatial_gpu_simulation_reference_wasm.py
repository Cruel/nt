#!/usr/bin/env python3
"""Compare the GPU Simulation Reference between the native CLI and the Editor's WebGL2 preview."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

from focused_render import decode_png
from spatial_compositing_deformation_reference import HEIGHT, MATCH_FRACTION, TOLERANCE, WIDTH, Capture, call_cli, compare
from spatial_compositing_deformation_reference_wasm import digest, file_inventory
from spatial_gpu_simulation_reference import (
    GRAY, REGIONS, ROOT, TALLY, WORKERS, YARD, copy_project, coverage, disturbed, dots, edit, near, semantic_checks,
    steps,
)
from spatial_hdr_postprocess_reference_wasm import web

STAGES = ("tide-pools", "rain-yard", "lantern-hall", "forge")
# Hides every float target, or only the full-float one so that every field falls back to RGBA16F.
NO_FLOAT, HALF_FLOAT = "--hide-float-targets", "--hide-full-float-targets"

# A drop that meets the floor within a rounding error bounces one step apart in the two renderers.
# This region is reported as belowTolerance and compared by the area its drops cover instead.
DIVERGING = {"bounce-low"}


def native(cli, project, stage, png):
    call_cli(cli, project, "render", "stage", stage, "--output", png, "--time-ms", 0,
             "--width", WIDTH, "--height", HEIGHT, "--locale", "en", "--backend", "software")
    width, height, pixels = decode_png(png)
    return Capture(pixels, width, height)


def warnings(directory, code):
    return (directory / "electron.log").read_text().count(f"[{code}]")


def without_float_targets(stage, capture):
    """Every field samples the zero texture and no particle is drawn."""
    region = REGIONS[stage]
    if stage == "tide-pools":
        return {f"{name}-is-zero": len(set(capture.region(region[name]))) == 1 for name in
                ("pool-left", "pool-right", "export-nearest", "export-linear", "wake", "tub", "trail")} \
            | {"no-steps": [steps(capture, f"steps-{name}") for name in ("gameplay", "unscaled", "frozen")]
               == [0, 0, 0]}
    return {"no-particles": dots(capture) == 0
            and all(coverage(capture, box, YARD) == 0 for box in region.values())}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    for name in ("cli", "preparation", "web"):
        setattr(args, name, getattr(args, name).resolve(strict=True))
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    # The preparation tool copies its Project, so it must not see the CLI writing a cache there.
    project, pristine = output / "work/project", output / "work/pristine"
    copy_project(project)
    copy_project(pristine)
    # A linear reader makes a field half-float, and devices round those differently. Parity therefore
    # compares full-float copies, while the half-float shots keep the authored readers.
    exact = output / "work/exact"
    copy_project(exact)
    for copy in (project, exact):
        edit(copy, "records/stages/tide-pools.yaml", "filter: linear", "filter: nearest", 2)
    report = {
        "revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
        "sha256": {"cli": digest(args.cli), "preparation": digest(args.preparation),
                   **file_inventory(args.web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data"))},
        "tolerance": {"maxChannelError": TOLERANCE, "minimumMatchingFraction": MATCH_FRACTION},
        "checks": {}, "parity": {}, "captures": {},
    }

    def shot(kind, record, name, *flags, source=pristine):
        captures, evidence = web(args, source, kind, record, output / name, (0,), *flags)
        report["webRenderer"] = {key: evidence[key] for key in ("electron", "chrome", "gpu")}
        return captures[0]

    pool = ThreadPoolExecutor(WORKERS)
    references = {stage: native(args.cli, project, stage, output / f"native-{stage}.png") for stage in STAGES}
    full = {stage: pool.submit(shot, "stage", stage, stage, source=exact) for stage in STAGES}
    half = {stage: pool.submit(shot, "stage", stage, f"half-{stage}", HALF_FLOAT) for stage in STAGES}
    zero = {stage: pool.submit(shot, "stage", stage, f"zero-{stage}", NO_FLOAT)
            for stage in ("tide-pools", "rain-yard")}
    live = pool.submit(shot, "room", "tide-pools", "live-tide-pools")

    for stage, reference in references.items():
        shown = full[stage].result()
        regions = dict(REGIONS[stage])
        if stage == "rain-yard":
            regions |= {f"dot-{i}": box for i, box in enumerate(TALLY)}
        if stage == "lantern-hall":
            regions["lanterns"] = (60, 60, 1240, 340)
        report["captures"][stage] = {"native": hashlib.sha256(reference.pixels).hexdigest(),
                                     "web": hashlib.sha256(shown.pixels).hexdigest()}
        report["parity"][stage] = {name: compare(reference, shown, box) for name, box in regions.items()}
        checks = semantic_checks(stage, shown)
        checks.pop("linear-export-is-smoothed", None)
        report["checks"][stage] = checks
        if stage == "rain-yard":
            drawn, expected = (coverage(picture, regions["bounce-low"], YARD) for picture in (shown, reference))
            checks["bounce-covers-the-same-area"] = abs(drawn - expected) < .02 * expected
        report["checks"][f"half-{stage}"] = semantic_checks(stage, half[stage].result())
    report["checks"]["half-float"] = {
        "pictures-differ": half["rain-yard"].result().pixels != full["rain-yard"].result().pixels,
        "not-the-zero-fallback": all(warnings(output / f"half-{stage}", "stage.simulation_float_unavailable") == 0
                                     for stage in STAGES),
    }
    for stage, run in zero.items():
        report["checks"][f"zero-{stage}"] = without_float_targets(stage, run.result()) | {
            "warned-once": warnings(output / f"zero-{stage}", "stage.simulation_float_unavailable") == 1}
    running = live.result()
    report["checks"]["live"] = {
        "steps-advance": min(steps(running, "steps-gameplay"), steps(running, "steps-unscaled")) > 60,
        "time-scale-zero-holds": steps(running, "steps-frozen") == 60,
        "untouched-fields-are-still": disturbed(running, "tub") <= 1,
        "shore-stays-dry": near(running.mean(REGIONS["tide-pools"]["left-shore"]), GRAY, 1),
    }
    failed = [f"{group}/{name}" for group, checks in report["checks"].items()
              for name, passed in checks.items() if not passed]
    below = [(stage, name) for stage, areas in report["parity"].items()
             for name, area in areas.items() if not area["passed"]]
    failed += [f"{stage}/{name}" for stage, name in below if name not in DIVERGING]
    report["belowTolerance"] = [f"{stage}/{name}" for stage, name in below]
    report["failed"] = failed
    report["passed"] = not failed
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    shutil.rmtree(output / "work")
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))
    print(f"Passed {sum(map(len, report['checks'].values()))} checks and "
          f"{sum(map(len, report['parity'].values()))} region comparisons. Below tolerance: "
          f"{', '.join(report['belowTolerance']) or 'none'}.")


if __name__ == "__main__":
    main()
