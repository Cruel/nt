#!/usr/bin/env python3
"""CLI captures and live-player witnesses for the HDR and Postprocess Reference."""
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
SOURCE = ROOT / "tests/projects/hdr-postprocess-reference"
MODELS = ("fox", "seed-san")
WORKERS = 4
TIMES = {
    "night-street": (0, 500, 1000),
    "courtyard": (0, 1000),
    "gallery-amber": (0, 1000),
    "gallery-cobalt": (0, 1000),
}
REGIONS = {
    "night-street": {
        "night": (10, 680, 200, 710),
        "brick": (724, 620, 750, 636),
        "pink-tube": (90, 90, 230, 102),
        "pink-tube-unlit": (470, 90, 610, 102),
        "cyan-lamp": (664, 92, 728, 124),
        "cyan-lamp-unlit": (284, 92, 348, 124),
        "graded-green": (824, 70, 890, 210),
        "graded-black": (950, 70, 976, 210),
        "waking-tube": (1050, 84, 1210, 116),
        "waking-halo": (1060, 66, 1200, 74),
        "dark-tube": (1050, 184, 1210, 216),
        "misty-bar": (120, 372, 340, 382),
        "tube-left": (510, 314, 610, 330),
        "lamp-post": (655, 300, 685, 345),
        "tube-right": (730, 314, 830, 330),
        "white-halo-on-white": (510, 464, 610, 474),
        "white-halo-on-black": (1070, 466, 1170, 474),
        "red-halo-on-white": (510, 564, 610, 574),
        "red-halo-on-black": (1070, 564, 1170, 574),
        "red-on-black": (1070, 583, 1170, 593),
    },
    "courtyard": {
        "fox": (110, 560, 180, 590),
        "singer": (395, 570, 420, 640),
        "bright-panel": (600, 90, 656, 150),
        "dim-panel": (690, 90, 745, 150),
        "world-tube": (830, 210, 960, 222),
        "world-tube-halo": (830, 192, 960, 200),
        "ember": (650, 245, 695, 285),
        "notice-paper": (635, 400, 725, 510),
        "notice-seal": (745, 425, 780, 488),
        "sdr-monitor-tube": (925, 473, 1015, 481),
        "sdr-monitor-panel": (853, 396, 879, 438),
        "hdr-monitor-tube": (925, 623, 1015, 632),
        "hdr-monitor-halo": (925, 612, 1015, 618),
        "hdr-monitor-empty": (1050, 540, 1085, 600),
        "stencil-tube": (665, 650, 755, 664),
        "stencil-empty": (780, 580, 825, 650),
        "portrait-face": (1185, 500, 1215, 512),
    },
    "gallery-amber": {"wall": (400, 450, 600, 560), "swatch": (120, 220, 280, 380),
                      "neon": (740, 275, 1020, 305), "halo": (740, 250, 1020, 256)},
}
REGIONS["gallery-cobalt"] = REGIONS["gallery-amber"]

PAPER, SEAL = (0xc0,) * 3, (0xa0, 0x20, 0x20)
FACE, PINK = (232, 184, 152), (0xff, 0x60, 0xa0)
SWATCH = (0xa0, 0x80, 0x40)
WALLS = {"gallery-amber": (0x30, 0x20, 0x10), "gallery-cobalt": (0x10, 0x20, 0x40)}
LAB_TINT = (1, .5, .25)
COURT_TINT = (1, .92, .85)


def decode(value):
    return value / 12.92 if value <= .04045 else ((value + .055) / 1.055) ** 2.4


def encode(value):
    return 12.92 * value if value <= .0031308 else 1.055 * value ** (1 / 2.4) - .055


def aces(linear):
    """Narkowicz ACES fit of one linear channel, as an 8-bit display value."""
    mapped = linear * (2.51 * linear + .03) / (linear * (2.43 * linear + .59) + .14)
    return 255 * encode(min(1, max(0, mapped)))


def tinted(color, tint):
    return tuple(c * t for c, t in zip(color, tint))


def rolled(color):
    return color[2], color[0], color[1]


def gallery_color(room, color, roll=True):
    """The first two passes in the order of each gallery."""
    roll = rolled if roll else tuple
    return (tinted(roll(color), LAB_TINT) if room == "gallery-amber"
            else roll(tinted(color, LAB_TINT)))


def tick_region(time_ms, row, inset=2):
    left = round(time_ms / 8000 % 1 * WIDTH)
    return left + inset, row + inset, left + 40 - inset, row + 20 - inset


def near(pixel, expected, tolerance=3):
    return distance(pixel[:3], expected) <= tolerance


def semantic_checks(shot, captures):
    checks = {}
    first = captures[0]
    region = REGIONS[shot]
    means = {name: first.mean(bounds) for name, bounds in region.items()}
    if shot == "night-street":
        later = {name: captures[1000].mean(bounds) for name, bounds in region.items()}
        dark = (aces(decode(0xc0 / 255)),) * 3
        black_halo, red_white = means["white-halo-on-black"], means["red-halo-on-white"]
        checks |= {
            "sdr-wall-exact": near(means["night"], (11, 16, 32), 1) and near(means["brick"], (128, 64, 48), 1),
            "unlit-art-one-curve": near(means["dark-tube"], dark),
            "strength-zero-is-unlit": near(means["waking-tube"], dark),
            "strength-and-tint-wake": later["waking-halo"][1] > 100
                and later["waking-halo"][1] > later["waking-halo"][0] + 60 and max(means["waking-halo"][:3]) < 60,
            "mask-channel-r": means["pink-tube"][1] > means["pink-tube-unlit"][1] + 80,
            "mask-channel-g": means["cyan-lamp"][0] > means["cyan-lamp-unlit"][0] + 80,
            "emission-after-matrix": means["graded-green"][1] > 240 and max(means["graded-green"][0::2]) < 20,
            "black-stays-black": max(means["graded-black"][:3]) < 20,
            "sway-moves-art": first.mad(captures[500], (60, 60, 380, 220)) > 1,
            "blurred-group-glows": means["misty-bar"][1] > 180,
            "occluder-hides-tube": max(means["lamp-post"][:3]) < 40
                and min(means["tube-left"][2], means["tube-right"][2]) > 230,
            "neutral-glow-keeps-white": min(means["white-halo-on-white"][:3]) > 253,
            "neutral-glow-on-black": min(black_halo[:3]) > 60 and max(black_halo[:3]) - min(black_halo[:3]) < 3,
            "red-glow-tints-white": red_white[0] > 250 and red_white[1] < 200,
        }
    elif shot == "courtyard":
        panel = decode(encode(.2))
        checks |= {
            "pbr-model": means["fox"][0] > means["fox"][2] + 60,
            "fox-animates": first.mad(captures[1000], (20, 520, 270, 655)) > 1,
            "mtoon-model": min(means["singer"][:3]) > 120,
            "unlit-model-one-curve": near(means["dim-panel"], tinted((aces(panel),) * 3, COURT_TINT)),
            "bright-panel-brighter": means["bright-panel"][0] > means["dim-panel"][0] + 50,
            "mesh-emission": min(means["world-tube"][:3]) > 200 and means["world-tube-halo"][0] > 150,
            "engine-3d-emission": means["ember"][0] > means["ember"][2] + 30,
            "layout-shares-curve": near(means["notice-paper"],
                                        tinted((aces(decode(c / 255)) for c in PAPER), COURT_TINT), 4),
            "layout-seal": near(means["notice-seal"],
                                tinted((aces(decode(c / 255)) for c in SEAL), COURT_TINT), 5),
            "sdr-feed-exact": near(means["sdr-monitor-tube"], PINK)
                and near(means["sdr-monitor-panel"], (255 * encode(.2),) * 3),
            "hdr-feed-glows": means["hdr-monitor-tube"][1] > means["sdr-monitor-tube"][1] + 80
                and means["hdr-monitor-halo"][0] > 120,
            "hdr-feed-transparent": near(means["hdr-monitor-empty"], (0x20, 0x30, 0x40)),
            "live-mask": near(means["stencil-tube"], (0xff, 0xe0, 0x40), 2)
                and means["stencil-empty"][2] > means["stencil-empty"][1],
            "portrait-exact": near(means["portrait-face"], FACE, 1),
        }
    else:
        for time_ms, capture in captures.items():
            checks |= {
                f"gameplay-tick@{time_ms}": near(capture.mean(tick_region(time_ms, 80)), (255,) * 3, 1),
                f"unscaled-tick@{time_ms}": near(capture.mean(tick_region(time_ms, 120)), (0, 255, 0), 1),
            }
        checks |= {
            "pass-order-swatch": near(means["swatch"], gallery_color(shot, SWATCH)),
            "pass-order-wall": near(means["wall"], gallery_color(shot, WALLS[shot])),
            "neon-glows": distance(means["halo"][:3], means["wall"][:3]) > 15,
        }
    return checks


def copy_project(destination, models):
    shutil.copytree(SOURCE, destination, dirs_exist_ok=True,
                    ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
    for model in models.iterdir():
        shutil.copy(model, destination / "assets/models")


def render(cli, project, room, png, time_ms=0):
    call_cli(cli, project, "render", "room", room, "--output", png, "--time-ms", time_ms,
             "--width", WIDTH, "--height", HEIGHT, "--locale", "en", "--backend", "software")
    width, height, pixels = decode_png(png)
    return Capture(pixels, width, height)


def edit(project, path, old, new):
    target = project / path
    text = target.read_text()
    assert text.count(old) == 1, (path, old, text.count(old))
    target.write_text(text.replace(old, new))


def counterfactuals(cli, project, output):
    """The same street with one declaration removed, so each effect has an independent cause."""
    stage = "records/stages/night-street.yaml"
    region = REGIONS["night-street"]
    original = (project / stage).read_text()
    edit(project, stage, "      bloom: {intensity: 0.6}\n", "")
    no_bloom = render(cli, project, "night-street", output / "street-no-bloom.png")
    # The authored equivalent of the SDR fallback: no emission, no bloom, no Stage curve.
    edit(project, stage, "      colorPipeline: hdr\n", "")
    edit(project, stage, "  toneMapping: aces\n", "")
    sdr = render(cli, project, "night-street", output / "street-sdr.png")
    (project / stage).write_text(original)

    edit(project, "records/variables/roll-amount.yaml", "value: 1", "value: 0")
    still = {room: render(cli, project, room, output / f"{room}-no-roll.png") for room in WALLS}
    edit(project, "records/variables/roll-amount.yaml", "value: 0", "value: 1")
    return {
        "bloom-makes-the-halo": max(no_bloom.mean(region["white-halo-on-black"])[:3]) < 1,
        "emission-without-bloom": no_bloom.mean(region["red-on-black"])[1] > 100,
        "sdr-drops-emission": near(sdr.mean(region["red-on-black"]), (0xff, 0x20, 0x10), 1),
        "sdr-drops-halo": max(sdr.mean(region["white-halo-on-black"])[:3]) < 1,
        **{f"property-stops-roll-{room}": near(capture.mean(REGIONS[room]["swatch"]),
                                               gallery_color(room, SWATCH, roll=False))
           for room, capture in still.items()},
    }


SDR_ONLY_SHADER = """$input v_texcoord0, v_color0
#include <bgfx_shader.sh>
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);

void main()
{
    gl_FragColor = noveltea_premultiply_alpha(texture2D(s_texColor, v_texcoord0) * v_color0);
}
"""
SDR_ONLY_MATERIAL = """id: sdr-only
label: SDR only
data:
  base: {kind: preset, preset: engine-2d}
  shader:
    fragment: {kind: project, path: shaders/sdr-only.fs.sc}
"""


def rejected_cases(cli, work, models):
    """Invalid content lives only in these disposable copies."""
    amber = "records/stages/gallery-amber.yaml"
    huge = "".join(f"""    - camera: {{compositionInstances: [], terminal: [camera]}}
      target: {{kind: surface, surface: huge-{index}, width: 4096, height: 4096}}
      colorPipeline: hdr
      bloom: {{}}
      postprocess:
        - {{material: tint, parameters: {{}}, textures: {{}}}}
""" for index in range(4))

    def fifth_pass(project):
        with (project / amber).open("a") as stage:
            stage.write("        - {material: tint, parameters: {}, textures: {}}\n")

    def bloom_on_sdr(project):
        edit(project, amber, "      colorPipeline: hdr\n", "")

    def sdr_only_material(project):
        (project / "shaders/sdr-only.fs.sc").write_text(SDR_ONLY_SHADER)
        (project / "records/materials/sdr-only.yaml").write_text(SDR_ONLY_MATERIAL)
        edit(project, amber, '      visualColor: "#a08040"\n',
             '      visualColor: "#a08040"\n'
             "      materialApplication: {material: sdr-only, parameters: {}, textures: {}}\n")

    def four_huge_outputs(project):
        with (project / amber).open("a") as stage:
            stage.write(huge)

    validate = ("validate",)
    draw = ("render", "room", "gallery-amber", "--output", work / "rejected.png", "--backend", "software")
    cases = {
        "fifth-pass": (fifth_pass, validate, ("Maximum number of items is 4",)),
        "bloom-on-sdr": (bloom_on_sdr, validate, ("Bloom requires an HDR output",)),
        "sdr-only-material": (sdr_only_material, validate, ("spatial.hdr_incompatible_material",)),
        "capacity": (four_huge_outputs, draw,
                     ("stage.effect_memory_capacity", "exceeding limit", "contributors:")),
    }
    checks, messages = {}, {}
    for name, (change, command, expected) in cases.items():
        project = work / name
        copy_project(project, models)
        change(project)
        result = subprocess.run([cli, "--no-daemon", "--project", project, *command, "--json"],
                                text=True, capture_output=True, timeout=300)
        checks[name] = result.returncode != 0 and all(text in result.stdout for text in expected)
        errors = [item for item in json.loads(result.stdout)["diagnostics"] if item["severity"] == "error"]
        messages[name] = f"{errors[0]['code']}: {errors[0]['message']}" if errors else result.stdout
    return checks, messages


def replay_runs(cli, player, project, output, pool):
    """A copy that starts in Amber, where a key commits the neon's emission strength."""
    from spatial_compositing_deformation_reference_player import run_player

    copy = output / "work/replay"
    shutil.copytree(project, copy, ignore=shutil.ignore_patterns(".noveltea"))
    edit(copy, "project.yaml", "entrypoint: {kind: room, id: night-street}",
         "entrypoint: {kind: room, id: gallery-amber}")
    edit(copy, "records/stages/gallery-amber.yaml", "    - id: neon\n",
         "    - id: neon\n      controller: {script: dimmer}\n")
    (copy / "records/scripts/dimmer.yaml").write_text(
        "id: dimmer\nlabel: Dim the neon\ndata:\n  source: {kind: project-file, path: scripts/dimmer.lua}\n")
    (copy / "scripts/dimmer.lua").write_text("""return {
    on_key_down = function(ctx, key)
        if key ~= "c" then return false end
        assert(ctx:root():commit_parameters({["compositing.emission.strength"] = 0}))
        return true
    end,
}
""")
    package = output / "replay.ntpkg"
    call_cli(cli, copy, "package", "export", "--output", package, "--allow-localization-warnings")
    config, _ = prepare_package(player, package, output / "replay-player",
                                project_name="HDR and Postprocess Reference",
                                application_id="org.noveltea.hdr-postprocess-reference")
    record = [(1, "rate-60"), (6, "continue"), (10, "record-begin"), (12, "save"), (20, "key:c"),
              (24, "record-capture")]
    restore = [*record, (32, "load"), (32, "rate-30"), (36, "continue")]
    return {name: pool.submit(run_player, player, config, config.parent, name, actions, end)
            for name, actions, end in (
                ("lit", record[:2], 30), ("committed", record, 30), ("reloaded", restore, 44),
                ("replayed", [*restore, (38, "replay-begin"), (39, "replay-batches")], 44))}


def live_checks(cli, player, project, output):
    from spatial_compositing_deformation_reference_player import observe_rooms, run_player

    pool = ThreadPoolExecutor(WORKERS)

    def start_in(room):
        """Package the Project, or a copy that starts in another Room to skip the walk there."""
        source = project
        if room != "night-street":
            source = output / f"work/{room}"
            shutil.copytree(project, source, ignore=shutil.ignore_patterns(".noveltea"))
            edit(source, "project.yaml", "entrypoint: {kind: room, id: night-street}",
                 f"entrypoint: {{kind: room, id: {room}}}")
        package = output / f"{room}.ntpkg"
        call_cli(cli, source, "package", "export", "--output", package, "--allow-localization-warnings")
        return prepare_package(player, package, output / f"player-{room}",
                               project_name="HDR and Postprocess Reference",
                               application_id="org.noveltea.hdr-postprocess-reference")

    packages = {room: pool.submit(start_in, room) for room in ("night-street", "courtyard", "gallery-amber")}
    replays = replay_runs(cli, player, project, output, pool)
    packages = {room: package.result() for room, package in packages.items()}

    def play(room, name, actions, end):
        # Every run is a cold start of a packaged Project. One continue ends the reveal.
        config = packages[room][0]
        return pool.submit(run_player, player, config, config.parent, name,
                           [(1, "rate-60"), *actions], end)

    # The Models may need this long to load on a busy machine.
    def court_run(name, actions=(), end=90):
        return play("courtyard", name, [(50, "continue"), *actions], end)

    def amber_run(name, actions=(), end=40):
        return play("gallery-amber", name, [(4, "continue"), *actions], end)

    def grade(frame, feature):
        return frame, f"inspect-feature:courtyard:{feature}"

    street = play("night-street", "street", [(4, "continue")], 30)
    # The only walk from Room to Room. A Room is entered some frames after the request.
    tour = play("night-street", "tour", [(4, "continue"), (10, "navigate:next"), (60, "continue"), (70, "navigate:next"),
                                         (100, "observe")], 101)
    court = court_run("courtyard")
    world = court_run("world-grade", [grade(54, "world-grade")])
    graded = [grade(54, "world-grade"), grade(58, "screen-grade")]
    both = court_run("both-grades", graded)
    cleared = court_run("cleared", [*graded, grade(64, "clear-grades")])
    amber = amber_run("amber")
    unrolled = amber_run("amber-no-roll", [(16, "inspect-feature:gallery-amber:roll-off")])
    to_cobalt = [(20, "navigate:cobalt"), (160, "continue")]
    fading = amber_run("amber-to-cobalt", to_cobalt[:1], 55)
    cobalt = amber_run("cobalt", to_cobalt, 180)
    dissolving = amber_run("cobalt-to-amber", [*to_cobalt, (170, "navigate:amber")], 230)
    paused = [amber_run(f"paused-{end}", [(20, "pause")], end) for end in (40, 100)]

    # Playback: every run differs from its partner only in the action under test.
    saved = court_run("saved", [*graded, (70, "save")])
    loaded = court_run("loaded", [*graded, (70, "save"), grade(74, "clear-grades"), (84, "load"),
                                  (134, "continue")], 150)
    rolled_back = amber_run("rolled-back", [*to_cobalt, (166, "observe"), (170, "rollback"),
                                            (210, "continue")], 230)
    skipped = amber_run("skipped", [to_cobalt[0], (60, "press-world")], 66)

    street, _ = street.result()
    _, tour_log = tour.result()
    court, _ = court.result()
    world, _ = world.result()
    both, _ = both.result()
    cleared, _ = cleared.result()
    amber, _ = amber.result()
    unrolled, _ = unrolled.result()
    fading, _ = fading.result()
    cobalt, _ = cobalt.result()
    dissolving, _ = dissolving.result()
    saved, _ = saved.result()
    loaded, _ = loaded.result()
    rolled_back, back_log = rolled_back.result()
    skipped, skip_log = skipped.result()
    lit, committed, reloaded, (replayed, replay_log) = (
        run.result() if name == "replayed" else run.result()[0] for name, run in replays.items())
    paused = [run.result()[0] for run in paused]
    pool.shutdown()

    face = REGIONS["courtyard"]["portrait-face"]
    swatch, glow = (REGIONS["gallery-amber"][name] for name in ("swatch", "halo"))
    green, red = (.5, 1, .5), (1, .5, .5)

    def menu_text(capture):
        # The label is opaque white; the button behind it lets the graded world through.
        return max((tuple(p[:3]) for p in capture.region((1196, 36, 1240, 58))), key=sum)

    ends = amber.mean(swatch), cobalt.mean(swatch)
    mix = dissolving.mean(swatch)

    def tick_left(capture, row, channel_is_tick):
        y = row + 10
        pixels = capture.pixels[4 * WIDTH * y:4 * WIDTH * (y + 1)]
        return next(x for x in range(WIDTH) if channel_is_tick(pixels[4 * x:4 * x + 4]))

    white = [tick_left(c, 80, lambda p: min(p[:3]) > 250) for c in paused]
    lime = [tick_left(c, 120, lambda p: p[1] > 250 and p[0] < 5) for c in paused]
    checks = {
        "cold-start-street": near(street.mean(REGIONS["night-street"]["brick"]), (128, 64, 48), 1),
        "rooms-reached": [observe_rooms(tour_log)[frame] for frame in (10, 60, 100)]
            == ["night-street", "courtyard", "gallery-amber"],
        "live-portrait": near(court.mean(face), FACE, 1),
        "world-scope-skips-ui": near(world.mean(face), tinted(FACE, green), 2)
            and near(menu_text(world), menu_text(court), 1),
        "screen-scope-covers-ui": near(both.mean(face), tinted(tinted(FACE, green), red), 2)
            and near(menu_text(both), tinted(menu_text(court), red), 2),
        "scopes-clear": near(cleared.mean(face), FACE, 1),
        "live-pass-order": near(ends[0], gallery_color("gallery-amber", SWATCH))
            and near(ends[1], gallery_color("gallery-cobalt", SWATCH)),
        "live-property": near(unrolled.mean(swatch), gallery_color("gallery-amber", SWATCH, roll=False)),
        # Fade darkens the outgoing endpoint first; dissolve leaves both on screen.
        "fade-darkens-processed-endpoint": 5 < fading.mean(swatch)[1] < ends[0][1] - 5,
        "dissolve-mixes-processed-endpoints": distance(mix, ends[0]) > 10 and distance(mix, ends[1]) > 10,
        # The Models left of x=400 start animating on whichever frame their files arrive.
        "save-is-passive": list(saved.region((400, 0, WIDTH, HEIGHT)))
            == list(both.region((400, 0, WIDTH, HEIGHT))),
        "load-restores-both-scopes": near(loaded.mean(face), both.mean(face), 1),
        "rollback-restores-processed-room": observe_rooms(back_log)[166] == "gallery-cobalt"
            and observe_rooms(back_log)[230] == "gallery-amber"
            and near(rolled_back.mean(swatch), ends[0], 1),
        "skip-lands-on-processed-room": observe_rooms(skip_log)[66] == "gallery-cobalt"
            and near(skipped.mean(swatch), ends[1], 1),
        "commit-dims-emission": distance(lit.mean(glow), committed.mean(glow)) > 15,
        "load-restores-emission": near(reloaded.mean(glow), lit.mean(glow), 1),
        "replay-repeats-emission": "NOVELTEA_SMOKE_RECORDING batches=1 " in replay_log
            and all(near(replayed.mean(region), committed.mean(region), 1)
                    for region in (glow, REGIONS["gallery-amber"]["neon"])),
        "pause-freezes-gameplay-clock": white[0] == white[1],
        # Sixty frames at 60 Hz move an eight-second crossing by 160 pixels.
        "pause-keeps-unscaled-clock": abs(lime[1] - lime[0] - WIDTH / 8) <= 6,
    }
    return checks, {"packages": {room: evidence for room, (_, evidence) in packages.items()},
                    "ticks": {"gameplay": white, "unscaled": lime}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--player", type=Path, help="Debug player; adds the live witnesses")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    models = output / "work/models"
    subprocess.run(["python3", ROOT / "scripts/fetch-test-models.py", *MODELS, "--materialize", models],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["python3", SOURCE / "generate-assets.py", "--check"], check=True)
    project = output / "work/project"
    copy_project(project, models)
    call_cli(cli, project, "validate")

    report = {"checks": {}, "captures": {}}
    with ThreadPoolExecutor(WORKERS) as pool:
        pending = {(shot, time_ms): pool.submit(render, cli, project, shot,
                                                output / f"{shot}-{time_ms}.png", time_ms)
                   for shot, times in TIMES.items() for time_ms in times}
    for shot, times in TIMES.items():
        captures = {time_ms: pending[shot, time_ms].result() for time_ms in times}
        for time_ms, capture in captures.items():
            report["captures"][f"{shot}-{time_ms}.png"] = hashlib.sha256(capture.pixels).hexdigest()
        report["checks"][shot] = semantic_checks(shot, captures)
    report["checks"]["counterfactuals"] = counterfactuals(cli, project, output)
    report["checks"]["rejected"], report["rejections"] = rejected_cases(cli, output / "work", models)
    if args.player:
        report["checks"]["live"], report["live"] = live_checks(
            cli, args.player.resolve(strict=True), project, output)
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
