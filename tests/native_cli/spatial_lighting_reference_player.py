#!/usr/bin/env python3
"""Live Lighting Reference smoke witnesses using the actual Debug player."""
import argparse
import json
import os
from pathlib import Path
import subprocess

from model_reference_player import equal, prepare_package
from spatial_lighting_reference import call, copy_project


def export_fixture(cli, output, kind, entry):
    directory = output / entry
    directory.mkdir()
    project = directory / "project"
    copy_project(project)
    manifest = project / "project.yaml"
    source = manifest.read_text()
    original = "entrypoint: {kind: room, id: pbr}"
    assert source.count(original) == 1
    manifest.write_text(source.replace(original, f"entrypoint: {{kind: {kind}, id: {entry}}}"))
    call(cli, project, "validate")
    package = directory / "fixture.ntpkg"
    call(cli, project, "package", "export", "--output", package, "--allow-localization-warnings")
    return package


def stage(record, name="runtime-lighting"):
    return next(item for item in record["outputs"] if item["stage"] == name)


def light(output, node):
    return next(item for item in output["lights"] if item["node"] == node)


def observations(player, config, directory, name, actions, end):
    schedule = directory / f"{name}.txt"
    schedule.write_text("".join(f"{frame} {json.dumps(action)}\n"
                                for frame, action in sorted(actions, key=lambda x: x[0])))
    env = {key: value for key, value in os.environ.items()
           if not key.startswith("NOVELTEA_PLAYER_SMOKE_")}
    env.update({
        "XDG_DATA_HOME": str(directory / f"{name}-profile"),
        "SDL_AUDIODRIVER": "dummy", "LIBGL_ALWAYS_SOFTWARE": "1",
        "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1",
        "NOVELTEA_PLAYER_SMOKE_FRAMES": str(end),
        "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(directory / f"{name}.png"),
        "NOVELTEA_PLAYER_SMOKE_ACTIONS": str(schedule),
        "NOVELTEA_PLAYER_SMOKE_VIEWPORT": "1280x720",
    })
    process = subprocess.run([str(player), "--player-config", str(config), "--smoke-run-runtime"],
                             env=env, text=True, capture_output=True, timeout=180)
    log = process.stdout + process.stderr
    (directory / f"{name}.log").write_text(log)
    assert process.returncode == 0, (name, log[-12000:])
    assert f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(actions)}\n" in log, (name, log[-12000:])
    prefix = "NOVELTEA_SMOKE_LIGHTS "
    records = [json.loads(line[len(prefix):]) for line in log.splitlines()
               if line.startswith(prefix)]
    assert records, (name, "missing actual Light observer evidence")
    return {record["frame"]: record for record in records}


def observe(frames):
    return [(frame, "observe-lights") for frame in frames]


def direct_intensity(output, node):
    return light(output, node)["intensity"]


def check_lantern(output):
    bulb = light(output, "bulb")
    equal(bulb["intensity"], 4)
    equal(bulb["color"], [1, 102 / 255, 51 / 255, 1])
    equal(bulb["position"], [-4, 0, 2])


def find_cue_sample(records, time_ms):
    # Select by elapsed gameplay time, never by finding a matching intensity.
    # Frame 12 is the observed admission of the authored finite cue.
    start = records[12]["gameplayUs"]
    target = {0: 0, 500: .3, 1500: 1}[time_ms]
    frame, record = min(((f, r) for f, r in records.items() if f >= 12),
                        key=lambda pair: abs(pair[1]["gameplayUs"] - start - time_ms * 1000))
    assert abs(record["gameplayUs"] - start - time_ms * 1000) <= 1000, (time_ms, record)
    equal(direct_intensity(stage(record), "finite"), target, .0007)
    return frame, record


def run(cli, player, output):
    output.mkdir(parents=True, exist_ok=False)
    report = {"passed": False, "witnesses": {}}

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    def mark(name, **details):
        report["witnesses"][name] = {"passed": True, **details}
        save()

    save()
    room_package = export_fixture(cli, output, "room", "day")
    scene_package = export_fixture(cli, output, "scene", "light-motion")
    report["artifacts"] = {}
    for name, package in (("room", room_package), ("scene", scene_package)):
        config, evidence = prepare_package(player, package, output / f"{name}-player",
                                           project_name="Lighting Reference",
                                           application_id="org.noveltea.lighting-reference")
        report["artifacts"][name] = evidence
        save()
        if name == "room":
            room_config = config
        else:
            scene_config = config

    def capture(config, name, actions, end):
        return observations(player, config, config.parent, name, actions, end)

    room = capture(room_config, "room-resolve", observe(range(8, 24)) +
                   [(24, "navigate:next")] + observe(range(32, 50)), 51)
    day, night = stage(room[8]), stage(room[49])
    equal(day["sky"], [1, 1, 1])
    equal(night["sky"], [.05, .05, .05])
    check_lantern(day)
    check_lantern(night)
    assert any(abs(direct_intensity(stage(room[f]), "flicker") -
                   direct_intensity(day, "flicker")) > .05 for f in range(9, 24))
    assert "flicker" not in day["desired"] and "flicker" not in night["desired"]
    mark("room-stage-resolve-composition-flicker", log="room-player/room-resolve.log")

    paused = capture(room_config, "pause", observe([30]) + [(30, "pause")] +
                     observe([32, 62]) + [(63, "resume")] + observe([75]), 76)
    before, after = paused[32], paused[62]
    assert before["paused"] and after["paused"]
    equal(before["gameplayUs"], after["gameplayUs"], 0)
    assert after["unscaledUs"] > before["unscaledUs"]
    equal(direct_intensity(stage(before), "flicker"),
          direct_intensity(stage(after), "flicker"))
    assert abs(direct_intensity(stage(paused[75]), "flicker") -
               direct_intensity(stage(after), "flicker")) > .02
    mark("pause-clock", log="room-player/pause.log")

    durable = capture(room_config, "commit-load", [(20, "key:c")] +
                      observe([24]) + [(24, "save"), (44, "load")] +
                      observe([44, 48]), 49)
    committed, loaded = stage(durable[24]), stage(durable[44])
    equal(committed["desired"]["flicker"]["intensity"], 3)
    equal(committed["desired"]["flicker"]["color"], [102 / 255, 170 / 255, 1, 1])
    equal(loaded["desired"]["flicker"], committed["desired"]["flicker"])
    # The controller's sampled intensity is independent of the durable value.
    assert .5 <= direct_intensity(committed, "flicker") <= 1.5
    mark("controller-save-load", log="room-player/commit-load.log")

    rollback = capture(room_config, "rollback", [(20, "key:c")] +
                       observe([24]) + [(24, "save"), (36, "load"), (40, "navigate:next")] +
                       observe([52]) + [(53, "rollback")] + observe([53]), 55)
    equal(stage(rollback[53])["desired"]["flicker"], stage(rollback[24])["desired"]["flicker"])
    equal(stage(rollback[52])["sky"], [.05, .05, .05])
    equal(stage(rollback[53])["sky"], [1, 1, 1])
    mark("controller-rollback", log="room-player/rollback.log")

    replay = capture(room_config, "replay", [(10, "record-begin"), (12, "save"),
                     (20, "key:c")] + observe([24]) +
                     [(24, "record-capture"), (36, "load"), (36, "rate-30"),
                      (36, "replay-begin"), (37, "replay-batches")] + observe([40]), 42)
    equal(stage(replay[24])["desired"]["flicker"], stage(replay[40])["desired"]["flicker"])
    mark("controller-semantic-replay", log="room-player/replay.log")

    # An explicit input wait is checkpoint-safe. One real advance starts
    # the awaited finite cue; another would be rejected.
    enter = [(12, "continue")]
    reference = capture(scene_config, "finite-live", observe([10]) + enter +
                        observe(range(12, 130)), 131)
    samples = {}
    for time in (0, 500, 1500):
        frame, record = find_cue_sample(reference, time)
        samples[time] = {"frame": frame, "gameplayUs": record["gameplayUs"],
                         "light": light(stage(record), "finite")}
    equal(samples[1500]["light"]["intensity"], 1)
    # The causal transaction commits the endpoint before realization.
    # The disposable finite presentation must still begin at zero and
    # progress smoothly instead of flashing that endpoint at admission.
    equal(stage(reference[samples[500]["frame"]])["desired"]["finite"]["intensity"], 1)
    assert 0 <= direct_intensity(stage(reference[13]), "finite") <= .011
    levels = [direct_intensity(stage(reference[f]), "finite") for f in range(12, 130)]
    assert all(a <= b + .0007 for a, b in zip(levels, levels[1:])), levels
    terminal = stage(reference[129])
    equal(terminal["desired"]["finite"]["intensity"], 1)
    mark("finite-live-pinned-times", samples=samples, log="scene-player/finite-live.log")

    # Save during a causal finite operation must retain the preceding
    # eligible checkpoint, not serialize arbitrary presentation progress.
    # After Load, crossing the same input boundary must reproduce the
    # pinned samples, and the settled endpoint must itself be saveable.
    restored = capture(scene_config, "finite-checkpoints",
                       observe([8]) + [(8, "save")] + enter +
                       observe([12, 42]) + [(42, "save"), (44, "load")] +
                       observe([44, 46]) + [(48, "continue")] +
                       observe([48, 78, 138, 150]) + [(150, "save"), (152, "load")] +
                       observe([152]), 154)
    equal(stage(restored[44])["desired"], stage(restored[8])["desired"])
    equal(direct_intensity(stage(restored[44]), "finite"), 0)
    for second, time in ((48, 0), (78, 500), (138, 1500)):
        equal(restored[second]["gameplayUs"] - restored[48]["gameplayUs"], time * 1000, 1000)
        equal(light(stage(restored[second]), "finite"), samples[time]["light"], .0007)
    equal(stage(restored[152])["desired"]["finite"], stage(restored[150])["desired"]["finite"])
    equal(direct_intensity(stage(restored[152]), "finite"), 1)
    log = (scene_config.parent / "finite-checkpoints.log").read_text()
    assert "NOVELTEA_SMOKE_CHECKPOINT frame=42 ready=0" in log
    assert "NOVELTEA_SMOKE_CHECKPOINT frame=150 ready=1" in log
    mark("finite-save-load-and-recross", log="scene-player/finite-checkpoints.log")

    rewound = capture(scene_config, "finite-rollback",
                      observe([8]) + [(8, "save"), (10, "load")] + enter +
                      observe([12, 42, 102, 115]) + [(116, "rollback")] +
                      observe([116, 120]) + [(124, "continue")] +
                      observe([124, 154, 214, 220]), 222)
    equal(stage(rewound[116])["desired"], stage(rewound[8])["desired"])
    equal(direct_intensity(stage(rewound[116]), "finite"), 0)
    for frame, time in ((124, 0), (154, 500), (214, 1500)):
        equal(rewound[frame]["gameplayUs"] - rewound[124]["gameplayUs"], time * 1000, 1000)
        equal(light(stage(rewound[frame]), "finite"), samples[time]["light"], .0007)
    mark("finite-rollback-and-recross", log="scene-player/finite-rollback.log")

    for time, frame in ((0, 13), (500, 42), (1500, 104)):
        paused = capture(scene_config, f"finite-pause-{time}", enter +
                         observe([frame]) + [(frame, "pause")] +
                         observe([frame + 2, frame + 26]) + [(frame + 27, "resume")] +
                         observe([frame + 35]), frame + 37)
        before, after = paused[frame + 2], paused[frame + 26]
        assert before["paused"] and after["paused"]
        equal(before["gameplayUs"], after["gameplayUs"], 0)
        assert after["unscaledUs"] > before["unscaledUs"]
        equal(light(stage(before), "finite"), light(stage(after), "finite"))
        equal(direct_intensity(stage(before), "finite"), samples[time]["light"]["intensity"], .011)
        assert paused[frame + 35]["gameplayUs"] > after["gameplayUs"]
        mark(f"finite-pause-{time}", log=f"scene-player/finite-pause-{time}.log")

    for time in (0, 500):
        frame = samples[time]["frame"]
        prefix = enter
        # At zero, start the cue before issuing Skip so the finite operation
        # exists. At 500ms, skip directly from the sampled intermediate phase.
        if not time:
            frame = samples[0]["frame"] + 1
        skipped = capture(scene_config, f"finite-skip-{time}", prefix +
                          observe([frame]) + [(frame, "press-world")] +
                          observe([frame + 2, frame + 5]), frame + 6)
        equal(direct_intensity(stage(skipped[frame]), "finite"),
              0 if time == 0 else .3, .0007)
        equal(stage(skipped[frame + 5])["desired"]["finite"]["intensity"], 1)
        equal(direct_intensity(stage(skipped[frame + 5]), "finite"), 1)
        mark(f"finite-semantic-skip-{time}", log=f"scene-player/finite-skip-{time}.log")

    report["passed"] = True
    save()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "player", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    run(args.cli.resolve(strict=True), args.player.resolve(strict=True), args.output.resolve())


if __name__ == "__main__":
    main()
