"""Actual Debug-player Model Reference witnesses (no synthetic pose source)."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess


def equal(a, b, tolerance=0.003):
    if isinstance(a, dict):
        assert a.keys() == b.keys(), (a, b)
        for key in a:
            equal(a[key], b[key], tolerance)
    elif isinstance(a, list):
        assert len(a) == len(b), (a, b)
        for x, y in zip(a, b):
            equal(x, y, tolerance)
    elif isinstance(a, (int, float)) and not isinstance(a, bool):
        assert abs(a - b) <= tolerance, (a, b, tolerance)
    else:
        assert a == b, (a, b)


def output_at(observations, frame, stage="articulated-rigid"):
    return next(item for item in observations[frame]["outputs"] if item["stage"] == stage)


def prop(output):
    return next(model for model in output["models"] if model["node"] == "prop")


def door_region(output):
    return next(region for region in output["regions"]
                if region["node"] == "prop" and region["id"] == "door")


def door_draw(output):
    return next(draw["world"] for draw in prop(output)["draws"] if draw["node"] == "Door")


def sample(observations, time_ms):
    # Frame indices are not proof of runtime phase: use the committed bound
    # gameplay Motion Track's elapsed microseconds, including mount latency.
    target = time_ms * 1000
    candidates = []
    for frame in observations:
        for output in observations[frame]["outputs"]:
            if output["stage"] == "articulated-rigid":
                candidates.append((abs(prop(output)["motionUs"] - target), frame, output))
    assert candidates, "No mounted articulated Model samples"
    distance, frame, output = min(candidates, key=lambda item: item[0])
    assert distance <= 1000, (time_ms, distance)
    return frame, output


def same_camera_and_stage(a, b):
    for field in ("cameraWorld", "view", "projection"):
        equal(a[field], b[field], 1e-6)
    equal(prop(a)["stageWorld"], prop(b)["stageWorld"], 1e-6)


def same_gameplay(a, b):
    same_camera_and_stage(a, b)
    for node in ("Door", "Marker", "Lever", "Rig"):
        equal(prop(a)["pose"][node], prop(b)["pose"][node])
    equal(door_region(a), door_region(b), .25)
    assert door_region(a)["hit"] and door_region(b)["hit"]
    equal(prop(a)["motionUs"], prop(b)["motionUs"], 1000)


def live_oracle(output, time_ms):
    model = prop(output)
    t = time_ms / 1000
    angle = math.pi * t / 2
    door = model["pose"]["Door"]
    equal(door[12:15], [-3 + 2 * t, 0, 0])
    equal(door[:2], [.5 * math.cos(angle), .5 * math.sin(angle)])
    equal(model["pose"]["Marker"][12:15], [t / 2, 2, 0])
    equal(model["pose"]["Lever"][12:15], [0, -2.5, 0])
    equal(door_draw(output), door)
    region = door_region(output)
    equal(region["world"], door)
    assert region["hit"], region


def verify_static(output):
    models = {model["node"]: model for model in output["models"]}
    main, shared = models["models"], models["shared-subtree"]
    assert main["geometry"] == shared["geometry"], models
    opaque = next(draw for draw in main["draws"] if draw["node"] == "Opaque")
    subtree = shared["draws"]
    assert len(subtree) == 1 and subtree[0]["node"] == "Shared", subtree
    for field in ("vertices", "indices"):
        assert opaque[field] == subtree[0][field], (opaque, subtree)
    paint = [item for item in main["textures"] if item["path"].endswith("/paint.png")]
    assert len(paint) == 2, main["textures"]
    assert paint[0]["wrapU"] != paint[1]["wrapU"]
    assert paint[0]["handle"] != paint[1]["handle"]
    assert paint[0]["colorSpace"] == paint[1]["colorSpace"]
    hidden = next(region for region in output["regions"] if region["node"] == "hidden-region")
    assert hidden["hit"], hidden


def verify_imported(observations):
    samples = []
    for frame in observations:
        for output in observations[frame]["outputs"]:
            if output["stage"] != "generated-stage":
                continue
            models = {model["node"]: model for model in output["models"]}
            coupled = models["model-1"]
            samples.append((coupled["clips"][0]["sample"], output, models))
    for target in (.5, 1.2):
        elapsed, output, models = min(samples, key=lambda item: abs(item[0] - target))
        equal(elapsed, target, .001)
        equal(output["cameraWorld"][12:15], [0, 0, 7])
        expected = {
            "A": [target / 2, 0, 0],
            "B": [-2 + target / 2, 0, 0],
            "C": [2, 0, 0],
            "D": [0, 2 + target / 2, 0],
            "Child": [target / 2, -2, 0],
        }
        draws = [draw for model in models.values() for draw in model["draws"]]
        assert len(draws) == len(expected), draws
        assert {draw["node"] for draw in draws} == expected.keys()
        for draw in draws:
            equal(draw["world"][12:15], expected[draw["node"]])
        assert len({model["geometry"] for model in models.values()}) == 1


def run(player, package, output):
    output.mkdir(parents=True, exist_ok=False)
    copied_package = output / "fixture.ntpkg"
    shutil.copyfile(package, copied_package)
    config = output / "player.json"
    config.write_text(json.dumps({
        "format": "noveltea.player-config", "formatVersion": 1,
        "displayName": "Model Reference", "applicationId": "org.noveltea.model-reference",
        "saveNamespace": "org.noveltea.model-reference", "versionName": "0.1.0",
        "capabilities": [],
        "package": {"path": copied_package.name,
                    "sha256": hashlib.sha256(copied_package.read_bytes()).hexdigest()},
        "display": {"referenceResolution": {"width": 1280, "height": 720},
                    "worldRasterPolicy": "capped", "barColor": "#000000"},
        "accessibility": {"uiScale": {"enabled": True, "minimum": 1, "maximum": 2},
                          "textScale": {"enabled": True, "minimum": 1, "maximum": 2}},
    }))

    def capture(name, actions, end):
        schedule = output / f"{name}.txt"
        schedule.write_text("".join(f"{frame} {json.dumps(action)}\n"
                                    for frame, action in sorted(actions, key=lambda x: x[0])))
        env = {key: value for key, value in os.environ.items()
               if not key.startswith("NOVELTEA_PLAYER_SMOKE_")}
        env.update({"XDG_DATA_HOME": str(output / f"{name}-profile"),
                    "SDL_AUDIODRIVER": "dummy", "LIBGL_ALWAYS_SOFTWARE": "1",
                    "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1",
                    "NOVELTEA_PLAYER_SMOKE_FRAMES": str(end),
                    "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(output / f"{name}.png"),
                    "NOVELTEA_PLAYER_SMOKE_ACTIONS": str(schedule),
                    "NOVELTEA_PLAYER_SMOKE_VIEWPORT": "1280x720"})
        process = subprocess.run([str(player), "--player-config", str(config),
                                  "--smoke-run-runtime"], env=env,
                                 text=True, capture_output=True, timeout=180)
        log = process.stdout + process.stderr
        (output / f"{name}.log").write_text(log)
        assert process.returncode == 0, (name, log[-12000:])
        assert f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(actions)}\n" in log
        prefix = "NOVELTEA_SMOKE_MODELS "
        records = [json.loads(line[len(prefix):]) for line in log.splitlines()
                   if line.startswith(prefix)]
        assert records, (name, "missing actual Model observer evidence")
        return {record["frame"]: record for record in records}

    enter = [(8, "observe-models"), (10, "navigate:rigid")]
    observe = lambda frames: [(frame, "observe-models") for frame in frames]
    reference = capture("live-ref", enter + observe(range(12, 140)), 141)
    verify_static(output_at(reference, 8, "static-multimaterial"))
    imported = capture("stage-import-live", [(10, "navigate:imported")] +
                       observe(range(12, 100)), 101)
    verify_imported(imported)
    slow = capture("cadence-30", [(5, "rate-30")] + enter + observe(range(12, 80)), 81)
    for time_ms in (500, 1200):
        frame, live = sample(reference, time_ms)
        live_oracle(live, time_ms)
        _, other = sample(slow, time_ms)
        same_gameplay(live, other)
        equal(prop(live)["pose"]["Dial"], prop(other)["pose"]["Dial"])
        # Pause after obtaining the target phase. The first tick settles
        # the gateway request, so compare the settled samples.
        paused = capture(f"pause-{time_ms}", enter + [
            (frame, "pause"), (frame + 2, "observe-models"),
            (frame + 26, "observe-models")], frame + 27)
        before = output_at(paused, frame + 2)
        after = output_at(paused, frame + 26)
        same_gameplay(before, after)
        same_gameplay(live, before)
        assert abs(prop(before)["pose"]["Dial"][13] -
                   prop(after)["pose"]["Dial"][13]) > .1
        # Save the actual mounted sample, advance away from it, then
        # restore before another tick can change its logical clock.
        restored = capture(f"save-load-{time_ms}", enter + [
            (frame, "observe-models"), (frame, "save"),
            (frame + 12, "observe-models"), (frame + 13, "load"),
            (frame + 13, "observe-models")], frame + 15)
        saved = output_at(restored, frame)
        changed = output_at(restored, frame + 12)
        loaded = output_at(restored, frame + 13)
        same_gameplay(live, saved)
        assert prop(changed)["motionUs"] > prop(saved)["motionUs"]
        same_gameplay(saved, loaded)
        equal(prop(saved)["pose"]["Dial"], prop(loaded)["pose"]["Dial"])

        # Key callbacks exercise the actual Stage Controller pose-query API.
        # The disposable transform may change the visual matrix, but must not
        # shift the authored input region, including after save reconstruction.
        disposable = capture(f"disposable-{time_ms}", enter + [
            (frame - 1, "key:d"), (frame, "observe-models"), (frame, "save"),
            (frame + 12, "load"), (frame + 12, "observe-models")], frame + 14)
        transient_sample = output_at(disposable, frame)
        restored_sample = output_at(disposable, frame + 12)
        same_gameplay(live, transient_sample)
        equal(door_draw(transient_sample)[13], 1)
        same_gameplay(transient_sample, restored_sample)
        equal(door_draw(restored_sample), prop(restored_sample)["pose"]["Door"])

        durable = capture(f"durable-{time_ms}", enter + [
            (frame - 2, "key:c"), (frame, "observe-models"), (frame, "save"),
            (frame + 12, "load"), (frame + 12, "observe-models")], frame + 14)
        committed = output_at(durable, frame)
        reconstructed = output_at(durable, frame + 12)
        same_camera_and_stage(live, committed)
        equal(prop(committed)["pose"]["Door"][13], 1)
        equal(door_region(committed)["world"], prop(committed)["pose"]["Door"])
        same_gameplay(committed, reconstructed)
        equal(door_draw(reconstructed), prop(reconstructed)["pose"]["Door"])

    spawns = capture("spawn-budget", enter + [(n, "key:s") for n in (20, 23, 26, 29)] +
                     [(32, "observe-models"), (33, "key:s"), (36, "observe-models")], 38)
    before = output_at(spawns, 32)
    after = output_at(spawns, 36)
    retained = lambda output: {model["occurrence"]: model
                              for model in output["models"] if model["transient"]}
    admitted, rejected = retained(before), retained(after)
    assert len(admitted) == 4, admitted
    assert admitted == rejected, (admitted, rejected)
    assert prop(before)["geometry"] == prop(after)["geometry"]

    print("Model Reference actual-player static resource/picking, live pose, "
          "import draw-count, 30/60 cadence, pause, Save/Load, Controller "
          "disposable/durable and spawn-budget witnesses passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", type=Path, required=True)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    run(args.player.resolve(strict=True), args.package.resolve(strict=True), args.output.resolve())
