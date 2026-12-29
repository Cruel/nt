#!/usr/bin/env python3
"""Compare the Illustrated Alley Reference between the native CLI and the Editor's WebGL2 preview, and check that
masks stay dry, deformed artwork is not culled and mounts stay independent in both."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import runpy
import shutil
import subprocess

from focused_render import decode_png
from illustrated_alley_reference import NAME, PROJECTS, PUDDLE_A, PUDDLE_B, SIGN_A, SIGN_B
from spatial_compositing_deformation_reference import HEIGHT, MATCH_FRACTION, TOLERANCE, WIDTH, Capture, call_cli, compare
from spatial_compositing_deformation_reference_wasm import digest, file_inventory
from spatial_gpu_simulation_reference import ROOT, WORKERS, edit
from spatial_hdr_postprocess_reference_wasm import web

ALLEY, ENVIRONMENT = "records/stages/alley.yaml", "records/compositions/environment.yaml"
FRAME = (0, 0, WIDTH, HEIGHT)
REGIONS = {
    "alley": {"frame": FRAME, "awning": (0, 176, 268, 560), "left-lantern": (250, 80, 390, 290),
              "right-lantern": (830, 110, 950, 280), "sign": (970, 0, 1250, 150), "passerby": (590, 290, 790, 640),
              "puddle": (420, 585, 804, 713), "steam": (1060, 290, 1270, 540)},
    "tea-room": {"frame": FRAME, "steam": (260, 320, 350, 416)},
    "composition-board": {"frame": FRAME, "sign-a": SIGN_A, "sign-b": SIGN_B, "puddle-a": PUDDLE_A, "puddle-b": PUDDLE_B},
}
TIMES = {"alley": (0, 1500), "tea-room": (0,), "composition-board": (0, 60)}
# The two rasterizers cover the edges of thin, tilted streaks differently. The storm is therefore only reported, its copy
# without rain must match like everything else, and the rain must wet the same area.
RAINING, EXACT = ("storm",), ("clear", "calm-storm", "tea-room", "board")
# The space that the shelter mask keeps free of rain while the Camera drifts by up to 36 pixels, and the rows and
# columns around the painted puddle. Bloom is off for both, because rain and water in front of a light change its halo.
DRY = (0, 184, 228, HEIGHT)
SHORE = [(400, 575, 824, 585), (400, 713, 824, 719), (400, 575, 430, 719), (794, 575, 824, 719)]
# The sway of the cloth points right at this time. The Camera stands where the undeformed picture ends at the left
# edge of the frame, so only deformed pixels can be seen: (right edge, first row, last row).
SWAY_MS = 700
CULLED = {"cloth": (206, 300, 440), "passerby": (780, 500, 600)}


def same(first, second, box):
    return list(first.region(box)) == list(second.region(box))


def painted(capture, box):
    return sum(r > 60 and b > 60 and g < min(r, b) / 2 for r, g, b, *_ in capture.region(box))


def variants(root):
    """Every picture needs its own copy, because the preparation tool must not see a changing Project."""
    png = runpy.run_path(str(PROJECTS / "model-reference/generate-assets.py"))["png"]

    def copy(name, storminess=None):
        project = root / name
        shutil.copytree(PROJECTS / NAME, project, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
        # Devices round half floats differently, so parity reads the water without filtering.
        edit(project, "records/compositions/puddle.yaml", "filter: linear", "filter: nearest", 1)
        if storminess is not None:
            edit(project, "records/variables/storminess.yaml", "value: 0.4", f"value: {storminess}", 1)
        return project

    def rainless(project):
        edit(project, ENVIRONMENT, "        inputs.intensity: rain-intensity\n", "", 1)
        edit(project, ENVIRONMENT, "      composition: rain\n", "      composition: rain\n      inputs: {intensity: 0}\n", 1)

    def without_bloom(project):
        edit(project, ALLEY, "bloom: {intensity: 0.6}", "bloom: {intensity: 0}", 1)

    shots = {"clear": ("alley", copy("clear", 0)), "storm": ("alley", copy("storm", 1)),
             "calm-storm": ("alley", copy("calm-storm", 1)), "tea-room": ("tea-room", copy("tea-room")),
             "board": ("composition-board", copy("board"))}
    rainless(shots["calm-storm"][1])
    edit(shots["board"][1], "records/stages/composition-board.yaml", "{intensity: 0.8, wind: 0.6}", "{intensity: 0, wind: 0.6}")
    for name in ("rainy-street", "still-street", "dry-street"):
        project = copy(name, 1)
        without_bloom(project)
        if name != "rainy-street":
            rainless(project)
        if name == "dry-street":
            edit(project, "records/compositions/puddle.yaml", "      bounds: {x: 0, \"y\": 0, width: 384, height: 128}",
                 "      visible: false\n      bounds: {x: 0, \"y\": 0, width: 384, height: 128}", 1)
        shots[name] = ("alley", project)
    for name, (right, *_) in CULLED.items():
        for suffix, x in (("seen", 0), ("culled", right)):
            project = copy(f"{name}-{suffix}", 1)
            rainless(project)
            without_bloom(project)
            for image, width, height in (("hanging-cloth", 384, 512), ("passerby", 512, 1024)):
                (project / f"assets/images/{image}.png").write_bytes(png([[(255, 0, 255, 255)] * width] * height, True))
            edit(project, ALLEY, "      motion:\n        - id: camera-drift\n          track: {kind: inline, id: camera-drift}\n",
                 f"      transform: {{position: [{x}, 0, 0]}}\n", 1)
            shots[project.name] = ("alley", project)
    return shots


def times(name, stage):
    return (SWAY_MS,) if name.endswith(("-seen", "-culled")) else TIMES[stage]


def wet(shots, at):
    """How many pixels the rain changes visibly."""
    return sum(max(abs(a - b) for a, b in zip(first, second)) > 12 for first, second in
               zip(shots["rainy-street"][at].region(FRAME), shots["still-street"][at].region(FRAME)))


def semantic_checks(shots):
    rainy, still, dry = (shots[name] for name in ("rainy-street", "still-street", "dry-street"))
    board = shots["board"]
    checks = {
        "awning-stays-dry": all(same(rainy[at], still[at], DRY) for at in TIMES["alley"]),
        "rain-falls-elsewhere": all(not same(rainy[at], still[at], (300, 0, WIDTH, HEIGHT)) for at in TIMES["alley"]),
        "puddle-stops-at-its-shore": all(same(still[0], dry[0], box) for box in SHORE),
        "puddle-is-visible": not same(still[0], dry[0], (520, 600, 700, 690)),
        "one-sign-flickers-alone": same(board[0], board[60], SIGN_A) and not same(board[0], board[60], SIGN_B),
        "weather-changes-the-picture": not same(shots["clear"][0], shots["storm"][0], REGIONS["alley"]["sign"]),
    }
    for name, (right, top, bottom) in CULLED.items():
        seen, culled = shots[f"{name}-seen"][SWAY_MS], shots[f"{name}-culled"][SWAY_MS]
        expected = painted(seen, (right, top, right + 24, bottom))
        checks[f"deformed-{name}-is-not-culled"] = expected > 50 and abs(
            painted(culled, (0, top, 24, bottom)) - expected) <= .02 * expected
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
    prepared, rendered = variants(output / "work/web"), variants(output / "work/native")
    evidence = {}

    def native(name):
        stage, project = rendered[name]
        shots = {}
        for at in times(name, stage):
            png = output / f"native-{name}-{at}.png"
            call_cli(args.cli, project, "render", "stage", stage, "--output", png, "--time-ms", at, "--width", WIDTH,
                     "--height", HEIGHT, "--locale", "en", "--backend", "software")
            width, height, pixels = decode_png(png)
            shots[at] = Capture(pixels, width, height)
        return shots

    def browser(name):
        stage, project = prepared[name]
        shots, evidence[name] = web(args, project, "stage", stage, output / f"web-{name}", times(name, stage))
        return shots

    with ThreadPoolExecutor(WORKERS) as pool:
        runs = {side: {name: pool.submit(draw, name) for name in prepared}
                for side, draw in (("native", native), ("web", browser))}
        pictures = {side: {name: run.result() for name, run in named.items()} for side, named in runs.items()}

    report = {
        "revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
        "sha256": {"cli": digest(args.cli), "preparation": digest(args.preparation),
                   **file_inventory(args.web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data"))},
        "tolerance": {"maxChannelError": TOLERANCE, "minimumMatchingFraction": MATCH_FRACTION},
        "webRenderer": {key: evidence["storm"][key] for key in ("electron", "chrome", "gpu")},
        "checks": {side: semantic_checks(shots) for side, shots in pictures.items()},
        "wetPixels": {side: {at: wet(shots, at) for at in TIMES["alley"]} for side, shots in pictures.items()},
        "parity": {name: {f"{region}@{at}": compare(pictures["native"][name][at], shots[at], box)
                          for at in shots for region, box in REGIONS[prepared[name][0]].items()}
                   for name, shots in pictures["web"].items() if name in EXACT + RAINING},
    }
    failed = [f"{side}/{name}" for side, checks in report["checks"].items() for name, passed in checks.items() if not passed]
    below = [(name, region) for name, areas in report["parity"].items() for region, area in areas.items() if not area["passed"]]
    failed += [f"{name}/{region}" for name, region in below if name in EXACT]
    report["belowTolerance"] = [f"{name}/{region}" for name, region in below]
    failed += [f"rain-covers-the-same-area@{at}" for at, count in report["wetPixels"]["native"].items()
               if abs(report["wetPixels"]["web"][at] - count) > .02 * count]
    report |= {"failed": failed, "passed": not failed}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    shutil.rmtree(output / "work")
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))
    print(f"Passed {sum(map(len, report['checks'].values()))} checks and "
          f"{sum(map(len, report['parity'].values()))} region comparisons. Below tolerance: "
          f"{', '.join(report['belowTolerance']) or 'none'}.")


if __name__ == "__main__":
    main()
