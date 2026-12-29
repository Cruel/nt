#!/usr/bin/env python3
"""Listen to the Illustrated Alley Reference in the native and the Web Debug player.

Each player goes from a clear night to a storm, into the tea room and back out. The sound that it sends to the speakers
is captured, and the level of each source is read from frequencies that belong to it. Needs ALSA and Node's Playwright."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys

from illustrated_alley_reference_player import APPLICATION, SOURCE
from model_reference_player import prepare_package
from spatial_compositing_deformation_reference import call_cli

ROOT = SOURCE.parents[2]
RATE = 48000
WINDOW, WINDOWS = 32768, 5
# The noise loops sound a little different in every window.
SPREAD = 5
# Lines of the neon buzz, the rumble of the rain, and the body of the kettle above the low-pass of the wall.
BANDS = {"neon": (1080, 1320, 1560, 1800), "rain": tuple(range(90, 330, 17)), "kettle": tuple(range(610, 940, 23))}
# Reads what the ALSA null device would play, at the speed of a real one.
SINK = """import sys, time
out, start, count = open(sys.argv[1], "wb"), time.monotonic(), 0
while block := sys.stdin.buffer.read(19200):
    out.write(block); out.flush(); count += len(block)
    time.sleep(max(0, start + count / 192000 - time.monotonic()))
"""


def level(samples, rate, frequencies):
    """Mean power at these frequencies in dB, through a Hann window."""
    count = len(samples)
    shaped = [value * (.5 - .5 * math.cos(2 * math.pi * i / count)) for i, value in enumerate(samples)]
    total = 0
    for frequency in frequencies:
        turn = 2 * math.cos(2 * math.pi * frequency / rate)
        before = last = 0.0
        for value in shaped:
            before, last = last, value + turn * last - before
        total += (before * before + last * last - turn * before * last) / count ** 2
    return 10 * math.log10(total / len(frequencies) + 1e-14)


def levels(windows, rate):
    """The median of the windows, because a slow page can interrupt the sound for a moment."""
    return {name: statistics.median(level(window, rate, band) for window in windows) for name, band in BANDS.items()}


def package(cli, root, storminess, lantern="weather-storm"):
    """The left lantern starts one preset at once, because the menu would need a choice."""
    project = root / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(".noveltea"))
    for path, old, new in (("interactions/alley", "scene: weather-menu", f"scene: {lantern}"),
                           ("variables/storminess", "value: 0.4", f"value: {storminess}")):
        target = project / f"records/{path}.yaml"
        text = target.read_text("utf-8")
        assert old in text, (path, old)
        target.write_text(text.replace(old, new), "utf-8")
    result = root / "alley.ntpkg"
    call_cli(cli, project, "package", "export", "--output", result, "--allow-localization-warnings")
    return result


def native(cli, player, output, name, storminess, actions, frames):
    root = output / f"native-{name}"
    root.mkdir()
    config, _ = prepare_package(player, package(cli, root, storminess), root / "player",
                                project_name="Illustrated Alley Reference", application_id=APPLICATION)
    (root / "sink.py").write_text(SINK)
    sound = root / "sound.raw"
    (root / "asound.conf").write_text(
        'pcm.!default {{ type plug slave {{ pcm {{ type file slave.pcm {{ type null }} file "|{} {} {}" format "raw" }} '
        'format S16_LE rate {} channels 2 }} }}\n'.format(sys.executable, root / "sink.py", sound, RATE))
    schedule = root / "actions"
    schedule.write_text("".join(f"{frame} {json.dumps(action)}\n" for frame, action in ((1, "rate-60"), (60, "continue"), *actions)))
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(("NOVELTEA_PLAYER_SMOKE_", "PULSE_"))}
    env |= {"ALSA_CONFIG_PATH": str(root / "asound.conf"), "XDG_DATA_HOME": str(root / "data"), "XDG_RUNTIME_DIR": str(root),
            "LIBGL_ALWAYS_SOFTWARE": "1", "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1", "NOVELTEA_PLAYER_SMOKE_FRAMES": str(frames),
            "NOVELTEA_PLAYER_SMOKE_ACTIONS": str(schedule), "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(root / "end.png"),
            "NOVELTEA_PLAYER_SMOKE_VIEWPORT": "640x360"}
    run = subprocess.run(["xvfb-run", "-a", str(player), "--player-config", str(config), "--smoke-run-runtime"],
                         env=env, text=True, capture_output=True, timeout=240)
    (root / "log").write_text(run.stdout + run.stderr)
    assert run.returncode == 0, (name, (run.stdout + run.stderr)[-3000:])
    data = sound.read_bytes()
    assert len(data) >= 4 * WINDOWS * WINDOW, f"{name}: only {len(data)} bytes of sound"
    data = memoryview(data[:len(data) // 4 * 4]).cast("h")[-2 * WINDOWS * WINDOW:]
    return levels([[value / 32768 for value in data[index * 2 * WINDOW:(index + 1) * 2 * WINDOW:2]]
                   for index in range(WINDOWS)], RATE)


def browser(cli, web, output):
    site = output / "site"
    site.mkdir()
    for name in ("player.html", "player.js", "player.wasm", "player.data"):
        shutil.copy(web / name, site / name)
    config, _ = prepare_package(web / "player.wasm", package(cli, output, 0), site / "game",
                                project_name="Illustrated Alley Reference", application_id=APPLICATION)
    settings = json.loads(config.read_text())
    settings["package"]["path"] = "game/" + settings["package"]["path"]
    (site / "player.json").write_text(json.dumps(settings))
    # Window pixels: the text box, the left lantern, and the exits of the two Rooms. The kettle is the fourth voice.
    phases = [{"name": "clear", "voices": 3, "settleMs": 10000},
              {"name": "storm", "clicks": [[320, 310], [165, 90]], "voices": 3, "settleMs": 12000},
              {"name": "indoors", "clicks": [[571, 251]], "voices": 4, "settleMs": 6000},
              {"name": "outdoors", "clicks": [[571, 331]], "voices": 4, "settleMs": 6000}]
    subprocess.run(["node", str(Path(__file__).with_suffix(".mjs")), str(site), str(output), json.dumps(phases)],
                   cwd=ROOT, check=True, timeout=400)
    result = {}
    for phase in phases:
        captured = json.loads((output / f"web-{phase['name']}.json").read_text())
        result[phase["name"]] = levels(captured["windows"], captured["rate"])
    return result


def checks(phases):
    clear, storm, indoors, outdoors = (phases[name] for name in ("clear", "storm", "indoors", "outdoors"))
    return {
        "rain-follows-the-input": storm["rain"] - clear["rain"] > 15,
        "neon-follows-the-input": 7 < storm["neon"] - clear["neon"] < 14,
        "wall-muffles-the-neon": storm["neon"] - indoors["neon"] > 15,
        "rain-is-still-heard-inside": storm["rain"] - indoors["rain"] < 12,
        "storm-returns-outside": all(abs(outdoors[name] - storm[name]) < SPREAD for name in ("rain", "neon")),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", required=True, type=Path)
    parser.add_argument("--player", required=True, type=Path, help="A native Debug player.")
    parser.add_argument("--web", required=True, type=Path, help="The folder of a Web Debug player.")
    parser.add_argument("--output", required=True, type=Path, help="A new folder for the sounds, logs and report.")
    args = parser.parse_args()
    cli, player, web = (path.resolve(strict=True) for path in (args.cli, args.player, args.web))
    output = args.output.resolve()
    output.mkdir(parents=True)
    runs = {"clear": (0, [], 360), "storm": (1, [], 360), "indoors": (1, [(70, "navigate:tea-room"), (140, "continue")], 560),
            "outdoors": (1, [(70, "navigate:tea-room"), (140, "continue"), (150, "navigate:alley"), (220, "continue")], 640)}
    with ThreadPoolExecutor() as pool:
        played = {name: pool.submit(native, cli, player, output, name, *run) for name, run in runs.items()}
        online = pool.submit(browser, cli, web, output)
        heard = {"native": {name: run.result() for name, run in played.items()}, "web": online.result()}
    report = {"levels": heard, "checks": {side: checks(phases) for side, phases in heard.items()}}
    # Both mixes must change by the same amount between the phases.
    report["checks"]["parity"] = {
        f"{phase}-{name}": abs((heard["native"][phase][name] - heard["native"]["storm"][name])
                               - (heard["web"][phase][name] - heard["web"]["storm"][name])) < SPREAD
        for phase, name in (("clear", "neon"), ("indoors", "neon"), ("indoors", "rain"), ("outdoors", "neon"))}
    failed = [f"{side}/{name}" for side, group in report["checks"].items() for name, passed in group.items() if not passed]
    report |= {"failed": failed, "passed": not failed}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({side: {phase: {band: round(value, 1) for band, value in bands.items()} for phase, bands in phases.items()}
                      for side, phases in heard.items()}))
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))
    print("Illustrated Alley Reference audio passed.")


if __name__ == "__main__":
    main()
