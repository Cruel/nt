#!/usr/bin/env python3
"""Exercise durable animated Model state through the actual Debug player."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from animated_model_reference import ROOT, SOURCE, call, render, verify_six_axis, weight_at
from model_reference_player import equal, prepare_package


def observe(frames):
    return [(frame, "observe-models") for frame in frames]


def stage(record, name="six-axis"):
    return next(item for item in record["outputs"] if item["stage"] == name)


def model(record):
    return next(item for item in stage(record)["models"] if item["node"] == "model")


def phase(record):
    return next(item["sample"] for item in model(record)["clips"] if item["layer"] == 0)


def weights(item):
    assert len(item["draws"]) == 2, item["draws"]
    assert {draw["node"] for draw in item["draws"]} == {"Left", "Right"}
    assert all(draw["skinJointCount"] == 256 for draw in item["draws"])
    return [draw["morphs"].get("0", 0) for draw in item["draws"]]


def oracle(record, t, morph=None):
    animated = model(record)
    equal(phase(record), t, .001)
    # The observer emits the joint in world space; the authored Stage
    # occurrence is translated two metres upward.
    equal(animated["pose"]["Joint255"][12:15], [t, 2, 0])
    weight = weight_at(round(t * 1000), "Linear") if morph is None else morph
    equal(weights(animated), [weight] * 2)
    bound = next(item for item in stage(record)["models"] if item["node"] == "pair")
    equal(weights(bound), [.75, .75])
    region = next(item for item in stage(record)["regions"] if item["id"] == "tracked-joint")
    equal(region["world"][12:15], [t, 2, 0])
    assert region["hit"], region
    # The picker is evaluated from the authoritative joint, independently
    # of the visual morph. Bounds are in Model occurrence space (before
    # the Stage translation). Independently predict the expanded envelope.
    for draw in animated["draws"]:
        x = -2 if draw["node"] == "Left" else 2
        equal(draw["bounds"]["min"], [x + t - .5, -.5, 0])
        equal(draw["bounds"]["max"], [x + t + .5, .5 + weight, 0])
    for draw in bound["draws"]:
        x = -2 if draw["node"] == "Left" else 2
        equal(draw["bounds"]["min"], [x - .5, -.5, 0])
        equal(draw["bounds"]["max"], [x + .5, 1.25, 0])


def run(cli, player, directory):
    directory.mkdir(parents=True, exist_ok=False)
    project = directory / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
    manifest = project / "project.yaml"
    source = manifest.read_text()
    assert source.count("entrypoint: {kind: room, id: deformation}") == 1
    manifest.write_text(source.replace("entrypoint: {kind: room, id: deformation}",
                                       "entrypoint: {kind: room, id: rest}"))
    call(cli, project, "validate")
    package = directory / "fixture.ntpkg"
    call(cli, project, "package", "export", "--output", package, "--allow-localization-warnings")
    config, report = prepare_package(player, package, directory / "player",
                                     project_name="Animated Model Reference",
                                     application_id="org.noveltea.animated-model-reference")
    report.update({"checkoutRevision": subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
        "cliSha256": hashlib.sha256(cli.read_bytes()).hexdigest(), "witnesses": {}})
    evidence = config.parent / "report.json"

    def save():
        evidence.write_text(json.dumps(report, indent=2) + "\n")

    def mark(name, **details):
        report["witnesses"][name] = {"passed": True, **details}
        save()

    def capture(name, actions, end):
        schedule = config.parent / f"{name}.txt"
        schedule.write_text("".join(f"{frame} {json.dumps(action)}\n"
                                    for frame, action in sorted(actions, key=lambda x: x[0])))
        env = {key: value for key, value in os.environ.items()
               if not key.startswith("NOVELTEA_PLAYER_SMOKE_")}
        env.update({"XDG_DATA_HOME": str(config.parent / f"{name}-profile"),
                    "SDL_AUDIODRIVER": "dummy", "LIBGL_ALWAYS_SOFTWARE": "1",
                    "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1",
                    "NOVELTEA_PLAYER_SMOKE_FRAMES": str(end),
                    "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(config.parent / f"{name}.png"),
                    "NOVELTEA_PLAYER_SMOKE_ACTIONS": str(schedule),
                    "NOVELTEA_PLAYER_SMOKE_VIEWPORT": "1280x720"})
        result = subprocess.run([str(player), "--player-config", str(config), "--smoke-run-runtime"],
                                env=env, capture_output=True, text=True, timeout=180)
        log = result.stdout + result.stderr
        (config.parent / f"{name}.log").write_text(log)
        assert result.returncode == 0, (name, log[-12000:])
        assert f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(actions)}\n" in log
        prefix = "NOVELTEA_SMOKE_MODELS "
        records = [json.loads(line[len(prefix):]) for line in log.splitlines()
                   if line.startswith(prefix)]
        assert records, name
        return {record["frame"]: record for record in records}

    def sample(records, t):
        record = min(records.values(), key=lambda record: abs(phase(record) - t))
        equal(phase(record), t, .001)
        return record

    save()
    enter = [(10, "navigate:six-axis")]
    rest = capture("rest", observe(range(5, 16)), 17)
    for record in rest.values():
        models = stage(record, "rest")["models"]
        assert len(models) == 2
        assert all(weights(item) == [0, 0] for item in models)
        assert record["dynamicMorphAllocations"] == 0, record["frame"]
    mark("zero-rest-morph-allocations", frames=list(rest), log="rest.log")

    reference = capture("live", enter + observe(range(12, 140)), 141)
    slow = capture("cadence-30", [(5, "rate-30")] + enter + observe(range(12, 80)), 81)
    for ms in (500, 1200):
        t = ms / 1000
        live = sample(reference, t)
        frame = live["frame"]
        oracle(live, t)
        oracle(sample(slow, t), t)
        _, pixels = render(cli, project, "six-axis", ms, directory / f"scrub-{ms}.png")
        verify_six_axis(pixels, ms)
        mark(f"live-static-cadence-{ms}", frame=frame, log="live.log")

        paused = capture(f"pause-{ms}", enter + [(frame, "pause")] +
                         observe([frame + 2, frame + 20]) +
                         [(frame + 21, "resume")] + observe([frame + 27]), frame + 28)
        before, after = paused[frame + 2], paused[frame + 20]
        assert before["paused"] and after["paused"]
        equal(before["gameplayUs"], after["gameplayUs"], 0)
        assert after["unscaledUs"] > before["unscaledUs"]
        oracle(before, t)
        oracle(after, t)
        assert phase(paused[frame + 27]) > t
        mark(f"pause-{ms}", log=f"pause-{ms}.log")

        durable = capture(f"save-load-rollback-{ms}", enter + [
            (frame, "observe-models"), (frame, "save"), (frame + 8, "observe-models"),
            (frame + 10, "load"), (frame + 10, "observe-models"),
            (frame + 12, "navigate:rest"), (frame + 18, "observe-models"),
            (frame + 20, "rollback"), (frame + 20, "observe-models")], frame + 22)
        oracle(durable[frame], t)
        assert phase(durable[frame + 8]) > t
        oracle(durable[frame + 10], t)
        stage(durable[frame + 18], "rest")
        oracle(durable[frame + 20], t)
        mark(f"save-load-rollback-{ms}", log=f"save-load-rollback-{ms}.log")

        skipped = capture(f"skip-{ms}", enter + [
            (frame, "observe-models"), (frame, "skip"),
            (frame + 1, "observe-models")], frame + 3)
        oracle(skipped[frame], t)
        oracle(skipped[frame + 1], 2)
        mark(f"semantic-skip-{ms}", log=f"skip-{ms}.log")

    # A recorded Controller commit is replayed without repeating the
    # physical input. A different cadence must preserve the explicit morph
    # override as well as the independently sampled joint phase.
    replay = capture("semantic-replay", enter + [
        (20, "record-begin"), (22, "save"), (30, "key:c"),
        (35, "observe-models"), (35, "record-capture"),
        (45, "load"), (45, "rate-30"), (45, "replay-begin"), (46, "replay-batches"),
    ] + observe(range(47, 65)), 66)
    oracle(replay[35], phase(replay[35]), morph=.25)
    reproduced = [record for frame, record in replay.items() if frame >= 47]
    for record in reproduced:
        oracle(record, phase(record), morph=.25)
    mark("semantic-replay-morph", log="semantic-replay.log")
    report["passed"] = True
    save()
    print("Animated Model actual-player six-axis, Composition, tracked input and rest allocation passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "player"):
        parser.add_argument("--" + name, required=True, type=Path)
    destinations = parser.add_mutually_exclusive_group(required=True)
    destinations.add_argument("--output", type=Path)
    destinations.add_argument("--output-root", type=Path)
    args = parser.parse_args()
    if args.output_root:
        root = args.output_root.resolve()
        root.mkdir(parents=True, exist_ok=True)
        output = Path(tempfile.mkdtemp(prefix="player-", dir=root)) / "witness"
    else:
        output = args.output.resolve()
    print(f"Evidence: {output}", flush=True)
    run(args.cli.resolve(strict=True), args.player.resolve(strict=True), output)
