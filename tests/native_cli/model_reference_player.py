"""Actual Debug-player Model Reference witnesses (no synthetic pose source)."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess

from focused_render import decode_png
from model_reference import color_bounds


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


def exact_save(frame):
    """Observe and save the state at frame.

    A manual save writes the retained checkpoint, which coalesces clip time to one-second
    steps. Pausing captures gameplay state at frame. Ambient clips run through a pause, so the
    capture matches them as observed on the following frame.
    """
    return [(frame, "pause"), (frame, "observe-models"), (frame + 1, "observe-models"),
            (frame + 1, "save"), (frame + 1, "resume")]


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


def compare_scrub_to_live(output, time_ms, directory):
    """Compare the actual focused native readback to the live draw matrices."""
    captures = sorted(directory.glob(f"rigid-{time_ms}-*.png"))
    assert captures, (time_ms, "missing retained native static-scrub readback", directory)
    width, height, pixels = decode_png(captures[0])
    assert (width, height) == (1280, 720)
    for repeated in captures[1:]:
        assert decode_png(repeated) == (width, height, pixels)

    def transform(matrix, value):
        return [sum(matrix[col * 4 + row] * value[col] for col in range(4))
                for row in range(4)]

    def project(world, x, y):
        point = transform(output["projection"],
                          transform(output["view"], transform(world, [x, y, 0, 1])))
        assert point[3] > 0
        return ((point[0] / point[3] + 1) * width / 2,
                (1 - point[1] / point[3]) * height / 2)

    draws = {draw["node"]: draw["world"] for draw in prop(output)["draws"]}
    for name, color, band in (
        ("Door", (255, 0, 0), (270, 450)),
        ("Marker", (0, 255, 0), (120, 270)),
        ("Lever", (0, 255, 0), (500, 650)),
        ("Dial", (0, 0, 255), (120, 440)),
    ):
        points = [project(draws[name], x, y) for x in (-1, 1) for y in (-1, 1)]
        xs, ys = zip(*points)
        expected = ((max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2,
                    max(xs) - min(xs), max(ys) - min(ys))
        observed = color_bounds(pixels, width, height, color, *band)
        equal(list(observed[:2]), list(expected[:2]), 1.5)
        equal(list(observed[2:4]), list(expected[2:4]), 6)
    return [str(path) for path in captures]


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


def prepare_package(player, package, output, *, project_name="Model Reference",
                    application_id="org.noveltea.model-reference"):
    output.mkdir(parents=True, exist_ok=False)
    copied_package = output / "fixture.ntpkg"
    shutil.copyfile(package, copied_package)
    config = output / "player.json"
    config.write_text(json.dumps({
        "format": "noveltea.player-config", "formatVersion": 1,
        "displayName": project_name, "applicationId": application_id,
        "saveNamespace": application_id, "versionName": "0.1.0",
        "capabilities": [],
        "package": {"path": copied_package.name,
                    "sha256": hashlib.sha256(copied_package.read_bytes()).hexdigest()},
        "display": {"referenceResolution": {"width": 1280, "height": 720},
                    "worldRasterPolicy": "capped", "barColor": "#000000"},
        "accessibility": {"uiScale": {"enabled": True, "minimum": 1, "maximum": 2},
                          "textScale": {"enabled": True, "minimum": 1, "maximum": 2}},
    }))
    evidence = {
        "playerSha256": hashlib.sha256(player.read_bytes()).hexdigest(),
        "packageSha256": hashlib.sha256(copied_package.read_bytes()).hexdigest(),
        "player": str(player),
        "package": str(package),
        "passed": False,
    }
    (output / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")
    return config, evidence


def verify_template_rejection(player, package, output, missing_feature):
    config, evidence = prepare_package(player, package, output)
    env = {key: value for key, value in os.environ.items()
           if not key.startswith("NOVELTEA_PLAYER_SMOKE_")}
    env.update({"NOVELTEA_PLAYER_HEADLESS_ERRORS": "1",
                "XDG_DATA_HOME": str(output / "profile")})
    result = subprocess.run([str(player), "--player-config", str(config),
                             "--smoke-run-runtime"], env=env, capture_output=True,
                            text=True, timeout=30)
    log = result.stdout + result.stderr
    (output / "admission.log").write_text(log)
    evidence.update({"missingFeature": missing_feature, "exitCode": result.returncode})
    assert result.returncode == 2, log
    assert ("/package/required_features: player template does not support compiled feature: "
            + missing_feature) in log, log
    evidence["passed"] = True
    (output / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print(f"Player template missing {missing_feature} rejected actual package before boot.")


def run(player, package, output, scrub_dir):
    config, evidence = prepare_package(player, package, output)
    evidence["witnesses"] = {}

    def mark(name, **details):
        evidence["witnesses"][name] = {"passed": True, **details}
        (output / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")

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
    mark("static-resource-and-hit", log="live-ref.log")
    imported = capture("stage-import-live", [(10, "navigate:imported")] +
                       observe(range(12, 100)), 101)
    verify_imported(imported)
    mark("stage-import", log="stage-import-live.log")
    slow = capture("cadence-30", [(5, "rate-30")] + enter + observe(range(12, 80)), 81)
    _, terminal = sample(reference, 2000)
    for time_ms in (500, 1200):
        frame, live = sample(reference, time_ms)
        live_oracle(live, time_ms)
        captures = compare_scrub_to_live(live, time_ms, scrub_dir)
        mark(f"axis-static-scrub-{time_ms}", liveFrame=frame, captures=captures)
        _, other = sample(slow, time_ms)
        same_gameplay(live, other)
        equal(prop(live)["pose"]["Dial"], prop(other)["pose"]["Dial"])
        mark(f"cadence-live-{time_ms}", liveFrame=frame, log="cadence-30.log")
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
        mark(f"axis-pause-clock-{time_ms}", log=f"pause-{time_ms}.log")
        # Save the actual mounted sample, advance away from it, then
        # restore before another tick can change its logical clock.
        restored = capture(f"save-load-{time_ms}", enter + [
            *exact_save(frame),
            (frame + 12, "observe-models"), (frame + 13, "load"),
            (frame + 13, "observe-models")], frame + 15)
        saved = output_at(restored, frame + 1)
        changed = output_at(restored, frame + 12)
        loaded = output_at(restored, frame + 13)
        same_gameplay(live, saved)
        assert prop(changed)["motionUs"] > prop(saved)["motionUs"]
        same_gameplay(saved, loaded)
        equal(prop(saved)["pose"]["Dial"], prop(loaded)["pose"]["Dial"])
        mark(f"save-load-base-{time_ms}", log=f"save-load-{time_ms}.log")

        # Semantic Skip is a runtime command, not a scrub or a controller
        # seek. It finishes both finite clips while the independent bound
        # Motion Track and ambient loop retain their own phases.
        skipped = capture(f"semantic-skip-{time_ms}", enter + [
            (frame, "observe-models"), (frame, "skip"),
            (frame + 1, "observe-models")], frame + 3)
        start = output_at(skipped, frame)
        end = output_at(skipped, frame + 1)
        same_gameplay(live, start)
        same_camera_and_stage(terminal, end)
        equal(prop(end)["pose"]["Door"], prop(terminal)["pose"]["Door"])
        equal(door_region(end), door_region(terminal), .25)
        assert door_region(end)["hit"]
        for clip in prop(end)["clips"]:
            if clip["clock"] == "gameplay":
                equal(clip["sample"], 2, .001)
        assert prop(end)["motionUs"] < prop(terminal)["motionUs"]
        mark(f"axis-semantic-skip-{time_ms}", log=f"semantic-skip-{time_ms}.log")

        # Loading a checkpoint seeds the ordinary rollback history at the
        # requested non-zero phase. Traverse away using a real Room exit,
        # then back through history (not by issuing another Load command).
        # This specifically exercises rollback restoration of an existing
        # authored checkpoint, not automatic capture at arbitrary ticks.
        rewound = capture(f"rollback-{time_ms}", enter + [
            *exact_save(frame),
            (frame + 8, "load"), (frame + 9, "resume"), (frame + 12, "navigate:static"),
            (frame + 20, "observe-models"), (frame + 21, "rollback"),
            (frame + 21, "observe-models")], frame + 24)
        saved = output_at(rewound, frame + 1)
        output_at(rewound, frame + 20, "static-multimaterial")
        back = output_at(rewound, frame + 21)
        same_gameplay(live, saved)
        same_gameplay(saved, back)
        equal(prop(saved)["pose"]["Dial"], prop(back)["pose"]["Dial"])
        mark(f"axis-rollback-{time_ms}", log=f"rollback-{time_ms}.log",
             capture="load-seeded ordinary rollback history")

        # Key callbacks exercise the actual Stage Controller pose-query API.
        # The disposable transform may change the visual matrix, but must not
        # shift the authored input region, including after save reconstruction.
        disposable = capture(f"disposable-{time_ms}", enter + [
            # The host admits Controller samples on the next presentation frame.
            (frame - 2, "key:d"), *exact_save(frame),
            (frame + 12, "load"), (frame + 12, "observe-models")], frame + 14)
        transient_sample = output_at(disposable, frame)
        restored_sample = output_at(disposable, frame + 12)
        same_gameplay(live, transient_sample)
        equal(door_draw(transient_sample)[13], 1)
        same_gameplay(transient_sample, restored_sample)
        equal(door_draw(restored_sample), prop(restored_sample)["pose"]["Door"])

        # A durable Controller batch requires one mandatory-publication tick
        # before the gameplay clock advances again. Observe the target phase
        # after that tick, not the same host-frame number as the live leg.
        commit_frame = frame + 1
        durable = capture(f"durable-{time_ms}", enter + [
            (frame - 2, "key:c"), *exact_save(commit_frame),
            (commit_frame + 12, "load"), (commit_frame + 12, "observe-models")],
            commit_frame + 14)
        _, committed = sample(durable, time_ms)
        reconstructed = output_at(durable, commit_frame + 12)
        same_camera_and_stage(live, committed)
        equal(prop(committed)["motionUs"], prop(live)["motionUs"], 1000)
        equal(prop(committed)["pose"]["Door"][13], 1)
        equal(door_region(committed)["world"], prop(committed)["pose"]["Door"])
        same_gameplay(committed, reconstructed)
        equal(door_draw(reconstructed), prop(reconstructed)["pose"]["Door"])
        mark(f"axis-save-load-{time_ms}", logs=[f"save-load-{time_ms}.log",
             f"disposable-{time_ms}.log", f"durable-{time_ms}.log"])

        # Record a real semantic Controller batch at 60 Hz, restore its
        # predecessor and dispatch the recorded batch at 30 Hz. Do not send
        # a second physical key event: its Lua pose query must not rerun.
        # Compare at the same logical Motion Track phase, not frame index.
        # Pausing before the predecessor save captures it exactly (see exact_save) and holds
        # gameplay for one tick, so the recorded commit lands one frame later.
        record_frame = commit_frame + 1
        replay_start = record_frame + 12
        replay = capture(f"semantic-replay-{time_ms}", enter + [
            (frame - 6, "record-begin"), (frame - 4, "pause"),
            (frame - 3, "save"), (frame - 3, "resume"),
            (frame - 1, "key:c"), (record_frame, "observe-models"),
            (record_frame, "record-capture"),
            (replay_start, "load"), (replay_start, "rate-30"),
            (replay_start, "replay-begin"),
            (replay_start + 1, "replay-batches"),
        ] + observe(range(replay_start + 2, replay_start + 6)), replay_start + 7)
        recorded = output_at(replay, record_frame)
        equal(prop(recorded)["motionUs"], time_ms * 1000, 1000)
        equal(prop(recorded)["pose"]["Door"][13], 1)
        _, reproduced = sample(
            {tick: value for tick, value in replay.items() if tick >= replay_start}, time_ms)
        same_gameplay(recorded, reproduced)
        equal(door_draw(recorded), door_draw(reproduced))
        equal(prop(recorded)["pose"]["Dial"], prop(reproduced)["pose"]["Dial"])
        mark(f"axis-replay-cadence-{time_ms}", log=f"semantic-replay-{time_ms}.log")

    spawns = capture("spawn-budget", enter + [(n, "key:s") for n in (20, 23, 26, 29)] +
                     [(32, "observe-models"), (33, "key:s"), (36, "observe-models")], 38)
    before = output_at(spawns, 32)
    after = output_at(spawns, 36)
    # mtoonTime is the material animation clock, which advances between the two samples.
    retained = lambda output: {model["occurrence"]: {k: v for k, v in model.items()
                                                    if k != "mtoonTime"}
                              for model in output["models"] if model["transient"]}
    admitted, rejected = retained(before), retained(after)
    assert len(admitted) == 4, admitted
    assert admitted == rejected, (admitted, rejected)
    assert prop(before)["geometry"] == prop(after)["geometry"]
    assert not any(d["code"] == "spatial.node_limit" for d in spawns[32]["diagnostics"])
    assert any(d["code"] == "spatial.node_limit" for d in spawns[36]["diagnostics"])
    mark("spawn-budget", log="spawn-budget.log")

    print("Model Reference actual-player static resource/picking, live pose, "
          "import draw-count, 30/60 cadence, pause, Save/Load, Skip, Rollback, Controller "
          "disposable/durable and spawn-budget witnesses passed.")
    evidence["passed"] = True
    (output / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", type=Path, required=True)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--missing-feature", choices=("model-3d", "model-3d-ozz"),
                        help="Require actual disabled player to reject package at bootstrap")
    parser.add_argument("--scrub-dir", type=Path,
                        help="Retained native scrub captures (defaults to package directory)")
    args = parser.parse_args()
    paths = (args.player.resolve(strict=True), args.package.resolve(strict=True),
             args.output.resolve())
    if args.missing_feature:
        verify_template_rejection(*paths, args.missing_feature)
    else:
        run(*paths, (args.scrub_dir or paths[1].parent).resolve(strict=True))
