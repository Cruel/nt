#!/usr/bin/env python3
"""Compare the HDR and Postprocess Reference between the native CLI and the Editor's WebGL2 preview."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import itertools
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import time

from focused_render import decode_png
from spatial_compositing_deformation_reference import MATCH_FRACTION, TOLERANCE, call_cli, compare
from spatial_compositing_deformation_reference_wasm import bgra_capture, digest, file_inventory
from spatial_hdr_postprocess_reference import (
    HEIGHT, MODELS, REGIONS, ROOT, SWATCH, TIMES, WALLS, WIDTH, WORKERS, Capture, copy_project, edit,
    gallery_color, near, semantic_checks, tick_region,
)

DISPLAYS = itertools.count(1000 + os.getpid() % 3000 * 16)
MODES = ("final", "no-postprocess", "bloom-threshold", "bloom", "hdr-intensity")
# (Stage, output index): the reason each unavailable mode must report.
BLOCKED = {
    ("night-street", 0): {"no-postprocess": "no-postprocess"},
    ("gallery-amber", 0): {},
    ("gallery-cobalt", 0): {},
    ("courtyard", 0): {},
    ("courtyard", 1): {"no-postprocess": "no-postprocess", "bloom-threshold": "sdr-output",
                       "bloom": "sdr-output", "hdr-intensity": "sdr-output"},
    ("courtyard", 2): {"no-postprocess": "no-postprocess"},
}
# Interactive Room previews run live, so they compare only what stands still.
MOVING = {
    "night-street": {"regions": {"pink-tube", "waking-tube", "waking-halo"},
                     "checks": {"mask-channel-r", "strength-zero-is-unlit", "strength-and-tint-wake",
                                "sway-moves-art", "sdr-wall-exact", "red-glow-tints-white"}},
    "courtyard": {"regions": {"fox"}, "checks": {"fox-animates", "mtoon-model"}},
}
# Mesa and SwiftShader filter this minified Model texture differently, equally so with HDR off.
# The fraction is reported as belowTolerance instead of failing the run.
RASTERIZER_LIMITED = {"fox"}
# The Room description and exit button of the live preview.
HUD = ((278, 546, 1006, 698), (1186, 546, 1258, 618))
# Overlay Nodes the HUD would cover, moved to the open wall: (x, y) and the offset of their regions.
UNCOVERED = (("590", "560", 330, 180, "stencil"), ("850", "530", 30, 180, "hdr-monitor"))
# A Stage preview shows one Stage of the stack, at pinned times.
OTHER_STAGE = {
    "night-street": {"sdr-wall-exact", "neutral-glow-keeps-white", "neutral-glow-on-black",
                     "red-glow-tints-white"},
    "courtyard": {"sdr-feed-exact", "hdr-feed-glows", "hdr-feed-transparent", "live-mask",
                  "portrait-exact"},
}


def without(items, hidden):
    return {name: value for name, value in items.items() if name not in hidden}


def regions(kind, shot, time_ms):
    result = dict(REGIONS[shot])
    if kind == "room":
        return {name: box for name, box in without(result, MOVING[shot]["regions"]).items()
                if all(box[2] <= hud[0] or box[0] >= hud[2] or box[3] <= hud[1] or box[1] >= hud[3]
                       for hud in HUD)}
    if shot.startswith("gallery"):
        result |= {"gameplay-tick": tick_region(time_ms, 80), "unscaled-tick": tick_region(time_ms, 120)}
    return result


def native(cli, project, kind, record, png, time_ms):
    call_cli(cli, project, "render", kind, record, "--output", png, "--time-ms", time_ms,
             "--width", WIDTH, "--height", HEIGHT, "--locale", "en", "--backend", "software")
    width, height, pixels = decode_png(png)
    return Capture(pixels, width, height)


def web(args, project, kind, record, directory, times, *flags, modes=(), output=0):
    directory.mkdir()
    subprocess.run([args.preparation, "--emit-interactive-witness", project, kind, record, "en",
                    directory, "essl-300"], check=True, timeout=300)
    # Coming back to the first time also proves that a seek is deterministic.
    (directory / "hdr-plan.json").write_text(
        json.dumps({"times": [*times, times[0]], "modes": modes, "output": output}))
    env = {k: v for k, v in os.environ.items() if k != "ELECTRON_RUN_AS_NODE"}
    result = directory / "wasm-hdr.json"
    with (directory / "electron.log").open("w") as log:
        process = subprocess.Popen(
            # Electron stalls when several full-size windows cover each other on one display.
            ["xvfb-run", "-n", str(next(DISPLAYS)), "-s", "-screen 0 1280x1024x24 -noreset",
             ROOT / "editor/node_modules/.bin/electron", "--no-sandbox",
             ROOT / "editor/scripts/certify-stage-transform-delta.cjs", args.web, directory,
             "--native-prepared-only", "--hdr-reference-parity", *flags],
            stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
            env=env | {"ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
        try:
            deadline = time.monotonic() + 240
            while process.poll() is None and time.monotonic() < deadline:
                # The result is written last. Software WebGL can hang Electron while it closes.
                if result.exists() and time.time() - result.stat().st_mtime > 3:
                    break
                time.sleep(.2)
        finally:
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGTERM)
                time.sleep(1)
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                process.wait()
    if not result.exists():
        raise RuntimeError(f"No result from {directory.name}; see its electron.log")
    if "CONTEXT_LOST_WEBGL" in (directory / "electron.log").read_text():
        raise RuntimeError(f"{directory.name} lost its WebGL context, so its pictures are blank")
    captures = {at: bgra_capture((directory / f"wasm-{at}.bgra").read_bytes()) for at in times}
    return captures, json.loads(result.read_text())


def inspected(directory, mode):
    return bgra_capture((directory / f"wasm-inspect-{mode}.bgra").read_bytes())


def inspection_checks(stage, output, directory, replies):
    blocked = BLOCKED[stage, output]
    checks = {}
    for mode in MODES:
        report = replies[mode]["output"]
        checks[f"{mode}-report"] = report["resolved"] and not report["failure"] \
            and report["unavailable"][mode] == blocked.get(mode)
    first = replies["final"]["output"]
    pipeline = "sdr" if blocked.get("bloom") == "sdr-output" else "hdr"
    checks["pipeline"] = first["requestedPipeline"] == first["effectivePipeline"] == pipeline \
        and first["format"] == ("rgba16f" if pipeline == "hdr" else "rgba8") and not first["fallbackReason"]
    if stage in WALLS:
        shown = {mode: inspected(directory, mode) for mode in MODES}
        area = REGIONS[stage]
        swatch, neon, halo = (lambda m: shown[m].mean(area["swatch"]),
                              lambda m: shown[m].mean(area["neon"]),
                              lambda m: shown[m].mean(area["halo"]))
        gray = swatch("hdr-intensity")
        band = neon("hdr-intensity")
        checks |= {
            "final-is-processed": near(swatch("final"), gallery_color(stage, SWATCH)),
            "no-postprocess-is-authored": near(swatch("no-postprocess"), SWATCH),
            "threshold-keeps-only-highlights": max(swatch("bloom-threshold")[:3]) < 3
                and max(neon("bloom-threshold")[:3]) > 200,
            "bloom-is-the-halo-alone": max(swatch("bloom")[:3]) < 20 and max(halo("bloom")[:3]) > 40,
            "intensity-gray-below-one": max(gray[:3]) - min(gray[:3]) < 3,
            # Strength 6 plus the artwork itself lies between 4 and 8.
            "intensity-yellow-band": min(band[:2]) > 100 and band[2] < min(band[:2]) - 50,
        }
    return checks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    for name in ("cli", "preparation", "web"):
        setattr(args, name, getattr(args, name).resolve(strict=True))
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    project = output / "work/project"
    models = output / "work/models"
    subprocess.run(["python3", ROOT / "scripts/fetch-test-models.py", *MODELS, "--materialize", models],
                   check=True, stdout=subprocess.DEVNULL)
    copy_project(project, models)
    overlay = project / "records/stages/courtyard-overlay.yaml"
    for x, y, new_x, new_y, prefix in UNCOVERED:
        source = overlay.read_text()
        old = f'{{x: {x}, "y": {y}, '
        assert old in source
        overlay.write_text(source.replace(old, f'{{x: {new_x}, "y": {new_y}, '))
        dx, dy = new_x - int(x), new_y - int(y)
        for name, (x0, y0, x1, y1) in REGIONS["courtyard"].items():
            if name.startswith(prefix):
                REGIONS["courtyard"][name] = x0 + dx, y0 + dy, x1 + dx, y1 + dy
    # The preparation tool copies its Project, so it must not see the CLI writing a cache there.
    pristine = output / "work/pristine"
    shutil.copytree(project, pristine)
    report = {
        "revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
        "sha256": {"cli": digest(args.cli), "preparation": digest(args.preparation),
                   **file_inventory(args.web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data"))},
        "tolerance": {"maxChannelError": TOLERANCE, "minimumMatchingFraction": MATCH_FRACTION},
        "checks": {}, "parity": {}, "inspection": {}, "captures": {},
    }

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    def compare_shot(kind, record, times, **options):
        directory = output / f"{kind}-{record}"
        shown, evidence = web(args, pristine, kind, record, directory, times, **options)
        report["webRenderer"] = {key: evidence[key] for key in ("electron", "chrome", "gpu")}
        for time_ms in times:
            reference = native(cli=args.cli, project=project, kind=kind, record=record,
                               png=directory / f"native-{time_ms}.png", time_ms=time_ms)
            name = f"{kind}-{record}@{time_ms}"
            report["captures"][name] = {"native": hashlib.sha256(reference.pixels).hexdigest(),
                                        "web": hashlib.sha256(shown[time_ms].pixels).hexdigest()}
            report["parity"][name] = {region: compare(reference, shown[time_ms], bounds)
                                      for region, bounds in regions(kind, record, time_ms).items()}
        return directory, shown, evidence

    def room_shot(room):
        _, shown, _ = compare_shot("room", room, (0,))
        report["checks"][f"room-{room}"] = without(
            semantic_checks(room, dict.fromkeys(TIMES[room], shown[0])), MOVING[room]["checks"])

    def stage_shot(target):
        stage, index = target
        if index:
            directory = output / f"stage-{stage}-output-{index}"
            _, evidence = web(args, pristine, "stage", stage, directory, (0,), modes=MODES, output=index)
        else:
            directory, shown, evidence = compare_shot("stage", stage, TIMES[stage], modes=MODES)
            report["checks"][f"stage-{stage}"] = without(
                semantic_checks(stage, shown), OTHER_STAGE.get(stage, ()))
        report["inspection"][f"{stage}/{index}"] = evidence["inspections"]
        report["checks"][f"inspect-{stage}-{index}"] = inspection_checks(
            stage, index, directory, evidence["inspections"])

    # Every shot is its own process and directory.
    pool = ThreadPoolExecutor(WORKERS)
    shots = [pool.submit(room_shot, room) for room in MOVING]
    shots += [pool.submit(stage_shot, target) for target in BLOCKED]
    hide = "--hide-float-targets"
    forced = [pool.submit(web, args, project, kind, record, output / name, (0,), hide, modes=modes)
              for kind, record, name, modes in (("room", "night-street", "sdr-street", ()),
                                                ("room", "courtyard", "sdr-courtyard", ()),
                                                ("stage", "gallery-amber", "sdr-amber", MODES))]
    pool.shutdown()
    for shot in shots:
        shot.result()
    save()

    # Without float targets WebGL2 must draw what the author would get by asking for SDR.
    (street, _), (court, _), (amber, evidence) = (run.result() for run in forced)
    path = "records/stages/night-street.yaml"
    edit(project, path, "      bloom: {intensity: 0.6}\n", "")
    edit(project, path, "      colorPipeline: hdr\n", "")
    edit(project, path, "  toneMapping: aces\n", "")
    authored = native(args.cli, project, "room", "night-street", output / "sdr-street/native.png", 0)
    report["parity"]["forced-sdr-street@0"] = {
        name: compare(authored, street[0], bounds)
        for name, bounds in regions("room", "night-street", 0).items()}
    ember = court[0].mean(REGIONS["courtyard"]["ember"])
    fallback = evidence["inspections"]["final"]["output"]
    blocked = evidence["inspections"]["bloom"]["output"]["unavailable"]
    report["inspection"]["forced-sdr"] = evidence["inspections"]
    report["checks"]["forced-sdr"] = {
        "engine-3d-emission-survives": ember[0] > ember[2] + 30,
        "filters-survive": near(amber[0].mean(REGIONS["gallery-amber"]["swatch"]),
                                gallery_color("gallery-amber", SWATCH)),
        "no-halo": near(amber[0].mean(REGIONS["gallery-amber"]["halo"]),
                        gallery_color("gallery-amber", WALLS["gallery-amber"])),
        "reported": fallback["requestedPipeline"] == "hdr" and fallback["effectivePipeline"] == "sdr"
            and fallback["format"] == "rgba8" and bool(fallback["fallbackReason"]),
        "modes-blocked": all(blocked[mode] == "hdr-fallback"
                             for mode in ("bloom-threshold", "bloom", "hdr-intensity"))
            and blocked["no-postprocess"] is None,
        "warned-once": (output / "sdr-amber/electron.log").read_text().count("[stage.hdr_fallback]") == 1,
    }
    failed = [f"{group}/{name}" for group, checks in report["checks"].items()
              for name, passed in checks.items() if not passed]
    below = [(shot, name) for shot, rects in report["parity"].items()
             for name, rect in rects.items() if not rect["passed"]]
    failed += [f"{shot}/{name}" for shot, name in below if name not in RASTERIZER_LIMITED]
    report["belowTolerance"] = [f"{shot}/{name}" for shot, name in below]
    report["failed"] = failed
    report["passed"] = not failed
    save()
    shutil.rmtree(output / "work")
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))
    print(f"Passed {sum(map(len, report['checks'].values()))} checks and "
          f"{sum(map(len, report['parity'].values()))} region comparisons. Below tolerance: "
          f"{', '.join(report['belowTolerance']) or 'none'}.")


if __name__ == "__main__":
    main()
