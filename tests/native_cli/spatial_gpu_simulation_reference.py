#!/usr/bin/env python3
"""CLI captures, rejected copies and live-player witnesses for the GPU Simulation Reference."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

from focused_render import decode_png
from model_reference_player import prepare_package
from spatial_compositing_deformation_reference import HEIGHT, WIDTH, Capture, call_cli, distance

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "tests/projects/gpu-simulation-reference"
NAME, APPLICATION = "GPU Simulation Reference", "org.noveltea.gpu-simulation-reference"
WORKERS = 4
ROOMS = ("tide-pools", "rain-yard", "lantern-hall", "forge")
REGIONS = {
    "tide-pools": {
        "pool-left": (20, 40, 260, 280),
        "pool-right": (280, 40, 520, 280),
        "export-nearest": (540, 40, 780, 280),
        "export-linear": (800, 40, 1040, 280),
        "export-right": (1060, 40, 1260, 240),
        "left-water": (100, 120, 180, 200),
        "left-shore": (24, 44, 40, 60),
        "wake": (20, 300, 260, 540),
        "steps-gameplay": (560, 300, 1200, 324),
        "steps-unscaled": (560, 340, 1200, 364),
        "steps-frozen": (560, 380, 1200, 404),
        "tub": (560, 430, 740, 530),
        "trail": (760, 430, 940, 530),
    },
    "rain-yard": {
        "mist-half": (45, 55, 155, 165),
        "mist-half-closed": (170, 50, 280, 170),
        "mist-empty": (295, 45, 545, 175),
        "mist-sparse": (560, 50, 620, 80),
        "mist-sparse-closed": (630, 45, 805, 175),
        "bounce-fall": (40, 226, 280, 300),
        "bounce-low": (40, 340, 280, 380),
        "bounce-under": (30, 386, 290, 640),
        "kill-low": (300, 340, 540, 380),
        "kill-under": (292, 386, 550, 640),
    },
    "lantern-hall": {
        "splash": (265, 385, 335, 455),
        "ember": (430, 390, 490, 450),
        "ember-outside": (404, 364, 416, 476),
    },
    "forge": {
        "sparks": (120, 240, 520, 560),
        "dot": (708, 188, 732, 212),
        "dot-halo": (706, 218, 734, 222),
        "night": (900, 500, 1200, 680),
    },
}
YARD, HALL, GRAY = (0x10, 0x18, 0x20), (0x20, 0x18, 0x28), (128, 128, 128)
TOWER = (320, 20, 960, 44)
TALLY = [(648 + 36 * i, 288, 672 + 36 * i, 312) for i in range(16)]


def encode(value):
    return 255 * (12.92 * value if value <= .0031308 else 1.055 * value ** (1 / 2.4) - .055)


def near(pixel, expected, tolerance=2):
    return distance(pixel[:3], expected) <= tolerance


def inset(box, by=2):
    return box[0] + by, box[1] + by, box[2] - by, box[3] - by


def coverage(capture, box, background):
    """Fraction of a region that something was drawn on."""
    pixels = list(capture.region(box))
    return sum(distance(pixel[:3], background) > 8 for pixel in pixels) / len(pixels)


def same(first, second, box, other=None):
    return list(first.region(box)) == list(second.region(other or box))


def steps(capture, name="steps-gameplay", box=None):
    """Each lit pixel of a counter bar is one step since its field was reset."""
    x0, y0, x1, y1 = box or REGIONS["tide-pools"][name]
    row = [pixel[0] for pixel in capture.region((x0, y0 + 10, x1, y0 + 11))]
    lit = sum(value > 128 for value in row)
    assert row == [255] * lit + [0] * (len(row) - lit), f"{name} is not one solid bar"
    return lit


def dots(capture):
    return sum(capture.mean(inset(box, 6))[1] > 200 for box in TALLY)


def seconds_color(age, lifetime=15):
    """What tally-draw writes: seconds, whatever unit the pool stores."""
    return encode(age / 8), encode(lifetime / 16), encode(age / 8)


def disturbed(capture, name):
    return max(distance(pixel[:3], GRAY) for pixel in capture.region(REGIONS["tide-pools"][name]))


def semantic_checks(shot, capture):
    region = REGIONS.get(shot, {})
    means = {name: capture.mean(box) for name, box in region.items()}
    if shot == "tide-pools":
        return {
            "same-declaration-same-water": same(capture, capture, region["pool-left"], region["pool-right"]),
            "water-moves": distance(means["left-water"][:3], GRAY) > 15,
            "shore-stays-dry": capture.max_distance(region["left-shore"], (*GRAY, 255)) <= 1,
            "nearest-export-is-the-field": same(capture, capture, region["pool-left"], region["export-nearest"]),
            "linear-export-is-smoothed": near(means["export-linear"], means["export-nearest"][:3], 2)
                and capture.mad(capture_shift(capture, 260), region["export-nearest"]) > .5,
            "wake-reads-the-pool": distance(capture.mean((100, 380, 180, 460))[:3], GRAY) > 15,
            "prewarm-is-exact": [steps(capture, f"steps-{name}") for name in ("gameplay", "unscaled", "frozen")]
                == [60, 60, 60],
            "untouched-fields-are-still": disturbed(capture, "tub") <= 1 and disturbed(capture, "trail") <= 1,
        }
    if shot == "rain-yard":
        lit = {name: coverage(capture, box, YARD) for name, box in region.items()}
        return {
            "mask-emission": lit["mist-half"] > .3 and lit["mist-half-closed"] == 0,
            "empty-mask-emits-nothing": lit["mist-empty"] == 0,
            "sparse-mask-stays-inside": lit["mist-sparse"] > .3 and lit["mist-sparse-closed"] == 0,
            "bounce-piles-up": lit["bounce-low"] > 3 * lit["kill-low"] > 0,
            "nothing-below-the-floor": lit["bounce-under"] == lit["kill-under"] == 0,
            "one-shot-count": dots(capture) == 4,
            # The spawning step does not age a particle, so 30 steps leave 29.
            "seconds-in-custom-shaders": near(capture.mean(inset(TALLY[0], 4)), seconds_color(29 / 60)),
        }
    if shot == "forge":
        return {
            "sparks-glow": coverage(capture, region["sparks"], means["night"][:3]) > .1,
            "sparks-are-hot": max(pixel[0] for pixel in capture.region(region["sparks"])) > 250,
            "dots-glow": means["dot-halo"][1] > means["night"][1] + 10,
        }
    # Both particles have lived 79 of their 120 steps.
    return {
        "lanterns-at-rest": lanterns(capture) == dict.fromkeys(LANTERNS, 0),
        "flipbook-frame": near(means["splash"], (0, 0, 255), 1),
        "gradient-hard-stop": near(means["ember"], (0, 255, 255), 1),
        "curve-scale": coverage(capture, region["ember-outside"], HALL) == 0,
    }


LANTERNS = {"by-controller": 200, "by-scene": 500, "by-brush": 800, "twin": 1080}


def lantern_width(capture, center=800):
    return sum(pixel[0] > 200 for pixel in capture.region((center - 100, 200, center + 100, 201)))


def lanterns(capture):
    """Horizontal displacement of each lantern in pixels."""
    row = [pixel[0] > 200 for pixel in capture.region((0, 200, WIDTH, 201))]
    result = {}
    for name, center in LANTERNS.items():
        lit = [x for x in range(max(0, center - 140), min(WIDTH, center + 140)) if row[x]]
        result[name] = round(sum(lit) / len(lit) + .5 - center)
    return result


def capture_shift(capture, dx):
    row = 4 * capture.width
    return Capture(b"".join(capture.pixels[y * row + 4 * dx:(y + 1) * row] + bytes(4 * dx)
                            for y in range(capture.height)), capture.width, capture.height)


def copy_project(destination):
    shutil.copytree(SOURCE, destination, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))


def render(cli, project, room, png, time_ms=0):
    call_cli(cli, project, "render", "room", room, "--output", png, "--time-ms", time_ms,
             "--width", WIDTH, "--height", HEIGHT, "--locale", "en", "--backend", "software")
    width, height, pixels = decode_png(png)
    return Capture(pixels, width, height)


def edit(project, path, old, new, count=1):
    target = project / path
    text = target.read_text()
    assert text.count(old) == count, (path, old, text.count(old))
    target.write_text(text.replace(old, new))


def counterfactuals(cli, project, output, captures):
    """The same pictures with one declaration changed, so each effect has an independent cause."""
    forge, sparks = "records/stages/forge.yaml", REGIONS["forge"]["sparks"]
    night = captures["forge"].mean(REGIONS["forge"]["night"])[:3]
    edit(project, forge, "      bloom: {intensity: 0.8}\n", "")
    no_bloom = render(cli, project, "forge", output / "forge-no-bloom.png")
    edit(project, "records/materials/spark-draw.yaml", "u_stretch: {value: 0.08}", "u_stretch: {value: 0}")
    round_sparks = render(cli, project, "forge", output / "forge-no-stretch.png")
    edit(project, "records/stages/tide-pools.yaml", "        prewarmSteps: 60\n        timeScale: 0\n",
         "        prewarmSteps: 240\n        timeScale: 0\n")
    edit(project, "records/compositions/puddle.yaml", "seed: 7", "seed: 8")
    reseeded = render(cli, project, "tide-pools", output / "tide-reseeded.png")
    return {
        "bloom-makes-the-halo": coverage(captures["forge"], sparks, night)
            > 2 * coverage(no_bloom, sparks, night),
        "velocity-stretches-sparks": coverage(no_bloom, sparks, night)
            > 1.5 * coverage(round_sparks, sparks, night),
        # 240 steps of every field need several silent frames of at most 64 views.
        "long-prewarm-in-chunks": steps(reseeded, "steps-frozen") == 240,
        "seed-changes-the-rain": not same(reseeded, captures["tide-pools"], REGIONS["tide-pools"]["pool-left"]),
    }


def material_prewarm(cli, project, output):
    checks = {}
    for name in ("puddle-water", "step-counter", "mist", "tally-draw", "spark-draw"):
        shots = []
        for index, count in enumerate((0, 32, 32)):
            png = output / f"material-{name}-{index}.png"
            call_cli(cli, project, "render", "material", name, "--output", png, "--width", 128, "--height", 128,
                     "--backend", "software", "--prewarm", count)
            shots.append(decode_png(png)[2])
        checks[name] = shots[0] != shots[1] == shots[2]
    return checks


def rejected_cases(cli, work):
    """Invalid content lives only in these disposable copies."""
    stage = "records/stages/tide-pools.yaml"

    def fields(count, extra, size=16):
        nodes = "".join(f"""    - id: extra-{index}
      simulationSurface:
        material: {{material: step-counter, parameters: {{}}, textures: {{}}}}
        resolution: {{width: {size}, height: {size}}}
{extra}""" for index in range(count))
        return lambda project: edit(project, stage, "    - id: tub\n",
                                    nodes + "    - id: tub\n")

    def cycle(project):
        edit(project, stage, "{s_source: {simulationSurface: {node: pool-left, export: water}, filter: nearest}}",
             "{s_source: {simulationSurface: {node: wake}}}")

    validate = ("validate",)
    draw = ("render", "room", "tide-pools", "--output", work / "rejected.png", "--backend", "software")
    cases = {
        # Eight fields are authored: two pools, wake, three counters, tub and trail.
        "seventeenth-slot": (fields(9, "        maxSubsteps: 1\n"), draw, ("stage.simulation_pool_capacity",)),
        "sixty-fifth-view": (fields(5, "        maxSubsteps: 8\n"), draw, ("stage.simulation_view_capacity",)),
        "working-set": (fields(6, "        maxSubsteps: 1\n        attachmentCount: 4\n", 1024), draw,
                        ("stage.effect_memory_capacity", "exceeding limit", "contributors:")),
        "cycle": (cycle, validate, ("spatial.simulation_cycle",)),
    }
    checks, messages = {}, {}
    for name, (change, command, expected) in cases.items():
        project = work / name
        copy_project(project)
        change(project)
        result = subprocess.run([cli, "--no-daemon", "--project", project, *command, "--json"],
                                text=True, capture_output=True, timeout=300)
        checks[name] = result.returncode != 0 and all(text in result.stdout for text in expected)
        errors = [item for item in json.loads(result.stdout)["diagnostics"] if item["severity"] == "error"]
        messages[name] = f"{errors[0]['code']}: {errors[0]['message']}" if errors else result.stdout
    return checks, messages


def live_checks(cli, player, project, output):
    from spatial_compositing_deformation_reference_player import run_player

    def package(room):
        """Package a copy that starts in another Room, to skip the walk there."""
        source = output / f"work/{room}"
        shutil.copytree(project, source, ignore=shutil.ignore_patterns(".noveltea"))
        if room != "tide-pools":
            edit(source, "project.yaml", "entrypoint: {kind: room, id: tide-pools}",
                 f"entrypoint: {{kind: room, id: {room}}}")
        bundle = output / f"{room}.ntpkg"
        call_cli(cli, source, "package", "export", "--output", bundle, "--allow-localization-warnings")
        return prepare_package(player, bundle, output / f"player-{room}",
                               project_name=NAME, application_id=APPLICATION)

    packages = {room: package(room) for room in ROOMS[:3]}
    pool = ThreadPoolExecutor(WORKERS)
    runs = {}

    def play(room, name, actions=(), end=60, pointers=None, rate="rate-60"):
        # Every run is a cold start. One continue ends the reveal.
        config = packages[room][0]
        runs[name] = pool.submit(run_player, player, config, config.parent, name,
                                 [(1, rate), (4, "continue"), *actions], end, pointers)

    def feature(frame, room, name):
        return frame, f"inspect-feature:{room}:{name}"

    def tide(name, *args, **options):
        play("tide-pools", name, *args, **options)

    def yard(name, *args, **options):
        play("rain-yard", name, *args, **options)

    def hall(name, *args, **options):
        play("lantern-hall", name, *args, **options)

    freeze, thaw = feature(16, "tide-pools", "freeze"), feature(30, "tide-pools", "thaw")
    over_pool = [(20, "move", 100, 160), (21, "move", 120, 160), (22, "move", 1240, 700)]
    over_tub = [(20, "move", 640, 480), (21, "move", 650, 480), (22, "move", 1240, 700)]
    over_trail = [(20, "move", 840, 480), (21, "move", 850, 480), (22, "move", 1240, 700)]
    tide("tide")
    tide("tide-again")
    tide("tide-brush-pool", pointers=over_pool)
    tide("tide-brush-tub", pointers=over_tub)
    tide("tide-brush-trail", pointers=over_trail)
    tide("tide-key", [(20, "key:i")])
    tide("tide-scene", [feature(20, "tide-pools", "splash")])
    # At 144 Hz most frames take no step, so the impulse has to wait for one.
    tide("tide-key-144", [(40, "key:i")], 90, rate="rate-144")
    for frame in range(41, 44):
        tide(f"tide-key-144-{frame}", [(frame, "key:i")], 90, rate="rate-144")
    tide("tide-frozen", [freeze, (20, "key:i"), thaw], 60)
    tide("tide-paused-brush", [(12, "pause"), (30, "resume")], pointers=over_tub)
    tide("tide-paused-40", [(20, "pause")], 40)
    tide("tide-paused-100", [(20, "pause")], 100)
    tide("tide-saved", [(20, "key:i"), (30, "save")])
    tide("tide-loaded", [(20, "key:i"), (30, "save"), (60, "load"), (80, "continue")], 100)
    leave = (60, "navigate:next")
    for frame in (90, 150):
        tide(f"tide-leaving-{frame}", [leave], frame)
    tide("tide-skipped", [leave, (90, "press-world")], 96)
    tide("tide-returned", [leave, (100, "press-world"), (110, "continue"), (130, "navigate:back"),
                           (160, "press-world")], 170)
    tide("tide-rolled-back", [leave, (100, "press-world"), (110, "continue"), (130, "observe"),
                              (140, "rollback")], 180)

    yard("yard")
    yard("yard-key", [(20, "key:b")])
    yard("yard-scene", [feature(20, "rain-yard", "burst")])
    off, on = feature(16, "rain-yard", "emit-off"), feature(30, "rain-yard", "emit-on")
    yard("yard-off-burst", [off, (30, "key:b")])
    yard("yard-rearmed", [off, on])
    yard("yard-off-loaded", [off, (30, "save"), (40, "load"), (70, "continue")], 90)
    yard("yard-loaded", [(20, "key:b"), (30, "save"), (40, "load"), (70, "continue")], 90)
    show = feature(16, "rain-yard", "show")
    yard("yard-show", [show, (40, "continue")], 80)
    yard("yard-show-skipped", [show, (40, "skip")], 80)
    yard("yard-opening", [feature(16, "rain-yard", "opening")])
    yard("yard-walk-before")
    yard("yard-walk-after", [(59, "navigate:next"), (70, "continue")], 100)

    hall("hall")
    hall("hall-key", [(30, "key:k")], 36)
    hall("hall-one", [(30, "key:o")], 36)
    hall("hall-both", [(30, "key:a")], 36)
    hall("hall-scene", [feature(30, "lantern-hall", "nudge")], 40)
    hall("hall-brush", end=36, pointers=[(20, "move", 765, 165), (21, "move", 835, 235), (22, "move", 1240, 700)])
    hall("hall-settled", [(30, "key:k")], 240)
    hall("hall-loaded", [(20, "save"), (30, "key:k"), (34, "load"), (60, "continue")], 70)

    shots = {name: run.result()[0] for name, run in runs.items()}
    pool.shutdown()

    pools, yards = REGIONS["tide-pools"], REGIONS["rain-yard"]
    tide_steps = {name: [steps(shots[name], f"steps-{clock}") for clock in ("gameplay", "unscaled", "frozen")]
                  for name in ("tide", "tide-paused-40", "tide-paused-100", "tide-loaded", "tide-returned",
                               "tide-rolled-back")}
    tower = {name: steps(shots[name], name, TOWER) for name in ("yard-walk-before", "yard-walk-after")}
    dot_counts = {name: dots(shot) for name, shot in shots.items() if name.startswith("yard")}
    swing = {name: lanterns(shot) for name, shot in shots.items() if name.startswith("hall")}
    control, touched = shots["tide"], shots["tide-brush-pool"]

    def only(name):
        return [lantern for lantern, offset in swing[name].items() if offset]

    def outgoing(name, clock):
        """The end of an outgoing step bar while both Rooms are on screen."""
        x0, y0, x1, _ = pools[f"steps-{clock}"]
        row = [pixel[0] for pixel in shots[name].region((x0, y0 + 2, x1, y0 + 3))]
        return max(range(1, 400), key=lambda x: row[x - 1] - row[x])

    low = (300, 230, 540, 380)
    checks = {
        "live-runs-repeat": control.pixels == shots["tide-again"].pixels,
        "brush-touches-one-instance": not same(touched, control, pools["pool-left"])
            and same(touched, control, pools["pool-right"]),
        "parent-samples-the-touched-field": same(touched, touched, pools["pool-left"], pools["export-nearest"])
            and same(touched, control, pools["export-right"]),
        "downstream-sees-the-touch": not same(touched, control, pools["wake"]),
        **{f"impulse-from-{name}": disturbed(shots[f"tide-{name}"], "tub") > 20
           for name in ("brush-tub", "key", "scene")},
        "trail-remembers-the-brush": disturbed(shots["tide-brush-trail"], "trail") > 20,
        # Four consecutive frames cover both frames that step and frames that do not.
        "impulse-waits-for-a-step": all(disturbed(shots[name], "tub") > 20
                                        for name in shots if name.startswith("tide-key-144")),
        "frozen-field-drops-impulses": disturbed(shots["tide-frozen"], "tub") <= 1,
        "paused-field-drops-impulses": disturbed(shots["tide-paused-brush"], "tub") <= 1,
        "pause-policies": tide_steps["tide-paused-40"][0] == tide_steps["tide-paused-100"][0]
            and tide_steps["tide-paused-100"][1] - tide_steps["tide-paused-40"][1] == 60,
        "time-scale-zero-holds": all(value[2] == 60 for value in tide_steps.values()),
        "save-is-passive": shots["tide-saved"].pixels == shots["tide-key"].pixels,
        "load-resets-fields": 60 <= tide_steps["tide-loaded"][0] < 110
            and disturbed(shots["tide-loaded"], "tub") <= 1,
        "remount-resets-fields": 60 <= tide_steps["tide-returned"][0] < 110,
        "rollback-resets-fields": 60 <= tide_steps["tide-rolled-back"][0] < 110,
        "outgoing-room-is-frozen": outgoing("tide-leaving-90", "unscaled")
            == outgoing("tide-leaving-150", "unscaled") >= tide_steps["tide"][1] - 1,
        "incoming-room-is-clean": dots(shots["tide-skipped"]) == 4
            and coverage(shots["tide-skipped"], yards["mist-empty"], YARD) == 0,
        "continuous-stage-coasts": tower["yard-walk-after"] - tower["yard-walk-before"] == 40,
        "one-shot-fires-once": dot_counts["yard"] == 4,
        "explicit-burst-is-exact": (dot_counts["yard-key"], dot_counts["yard-scene"]) == (7, 6),
        "burst-ignores-emitting": dot_counts["yard-off-burst"] == 7,
        "emitting-rearms-one-shot": dot_counts["yard-rearmed"] == 8,
        "load-resets-particles": dot_counts["yard-loaded"] == 4,
        "load-restores-emitting": dot_counts["yard-off-loaded"] == 0,
        "scene-burst": dot_counts["yard-show"] == dot_counts["yard-opening"] == 9,
        "semantic-skip-drops-the-burst": dot_counts["yard-show-skipped"] == 4,
        "semantic-skip-keeps-emitting": coverage(shots["yard-show-skipped"], low, YARD)
            < coverage(shots["yard"], low, YARD) / 2,
        "lua-kick": only("hall-key") == ["by-controller"],
        "scene-kick": only("hall-scene") == ["by-scene"],
        "indexed-kick-moves-one-spring": only("hall-one") == ["twin"]
            and abs(swing["hall-both"]["twin"] - 2 * swing["hall-one"]["twin"]) <= 2,
        "brush-kicks-spring": lantern_width(shots["hall-brush"]) > lantern_width(shots["hall"]) + 2,
        "spring-settles": not only("hall-settled"),
        "load-resets-springs": not only("hall-loaded"),
    }
    return checks, {"packages": {room: evidence for room, (_, evidence) in packages.items()},
                    "steps": tide_steps, "tower": tower, "dots": dot_counts, "lanterns": swing}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--player", type=Path, help="Debug player; adds the live witnesses")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    subprocess.run(["python3", SOURCE / "generate-assets.py", "--check"], check=True)
    project = output / "work/project"
    copy_project(project)
    call_cli(cli, project, "validate")

    report = {"checks": {}, "captures": {}}
    captures = {}
    for room in ROOMS:
        captures[room] = render(cli, project, room, output / f"{room}.png")
        report["captures"][room] = hashlib.sha256(captures[room].pixels).hexdigest()
        checks = semantic_checks(room, captures[room])
        # A static sample takes no live step, so any time shows the exact prewarmed state.
        later = render(cli, project, room, output / f"{room}-1000.png", 1000)
        report["checks"][room] = checks | {"scrub-is-deterministic": later.pixels == captures[room].pixels}
    report["checks"]["materials"] = material_prewarm(cli, project, output)
    if args.player:
        report["checks"]["live"], report["live"] = live_checks(
            cli, args.player.resolve(strict=True), project, output)
    report["checks"]["rejected"], report["rejections"] = rejected_cases(cli, output / "work")
    report["checks"]["counterfactuals"] = counterfactuals(cli, project, output, captures)
    failed = [f"{group}/{name}" for group, checks in report["checks"].items()
              for name, passed in checks.items() if not passed]
    report["passed"] = not failed
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    shutil.rmtree(output / "work")
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))
    print(f"Passed {sum(map(len, report['checks'].values()))} checks.")


if __name__ == "__main__":
    main()
