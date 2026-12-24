#!/usr/bin/env python3
"""Analytical humanoid witnesses through the actual Debug player.

The committed input pose and draw channels are sampled by the existing smoke
observer. Visual spring and material-clock evidence requires separate
displayed-output observations; this driver does not infer them from picking.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import tempfile

from animated_model_reference import ROOT
from animated_model_reference_player import capture, observe
from humanoid_character_reference import SOURCE, command, export
from model_reference_player import equal, prepare_package
from procedural_vrm_fixtures import generate

POSITION_TOLERANCE = .001
ROTATION_TOLERANCE_DEG = .1
EXPRESSION_TOLERANCE = 2e-6
SPRING_CADENCE_TOLERANCE = .015


def output(record, stage="runtime"):
    return next(item for item in record["outputs"] if item["stage"] == stage)


def models(record):
    return {item["node"]: item for item in output(record)["models"]}


def phase(model, layer=0):
    return next(clip["sample"] for clip in model["clips"] if clip["layer"] == layer)


def morph(model, node):
    return next(draw["morphs"].get("0", 0) for draw in model["draws"] if draw["node"] == node)


def spring_tip(model):
    # The known fixture tip is a 20 cm child of the skinned hair joint. Use
    # the renderer's recovered joint matrix, never the picking-pose matrix.
    hair = model["visualPose"]["hair"]
    tip = [hair[12 + i] - .2 * hair[4 + i] for i in range(3)]
    equal(math.dist(tip, hair[12:15]), .2, 1e-5)
    equal(model["visualPose"]["head"], model["pose"]["head"], 1e-5)
    return tip


def spring_deflection(model):
    return math.dist(spring_tip(model), model["pose"]["hairTip"][12:15])


def compare_spring_cadence(runs):
    errors = {}
    for fps, records in runs.items():
        for target in (.5, .75):
            for node in ("retarget", "linear"):
                def nearest(samples):
                    distance, selected = min(
                        ((abs(phase(models(record)[node]) - target), models(record)[node])
                         for record in samples.values()), key=lambda entry: entry[0])
                    assert distance <= .018, (fps, node, target, distance)
                    assert spring_deflection(selected) > .05, (fps, node, target)
                    return selected
                reference = nearest(runs[60])
                sample = nearest(records)
                error = math.dist(spring_tip(reference), spring_tip(sample))
                assert error <= SPRING_CADENCE_TOLERANCE, (fps, node, target, error)
                errors[f"{fps}/{node}/{target}"] = error
    return errors


def angular_error(matrix, yaw_degrees):
    """Geodesic distance to a known Y rotation, not a single Euler component."""
    radians = math.radians(yaw_degrees)
    c, s = math.cos(radians), math.sin(radians)
    # Trace(R_expected^T R_observed), column-major.
    trace = c * (matrix[0] + matrix[10]) + s * (matrix[8] - matrix[2]) + matrix[5]
    return math.degrees(math.acos(max(-1, min(1, (trace - 1) / 2))))


def weights(model, expected):
    equal(morph(model, "face"), expected, EXPRESSION_TOLERANCE)
    equal(morph(model, "skinnedHull"), expected * .5, EXPRESSION_TOLERANCE)
    hull = next(draw for draw in model["draws"] if draw["node"] == "skinnedHull")
    assert hull["skinJointCount"] == 2, hull
    # The prepared base factor is (.8, .4, .2, 1), the happy target
    # (.2, .8, .4, 1). The texture bind scales to .5 and offsets by .25.
    # Verify the actual visual draw channels, not the authored metadata.
    visual_draws = [draw for draw in model["visualDraws"]
                    if draw["node"] in ("face", "skinnedHull")]
    assert {draw["node"] for draw in visual_draws} == {"face", "skinnedHull"}
    for draw in visual_draws:
        if expected == 0:
            assert not draw.get("materialColors") and "materialUv" not in draw, draw
        else:
            equal(draw["materialColors"]["0"],
                  [.8 - .6 * expected, .4 + .4 * expected, .2 + .2 * expected, 1],
                  EXPRESSION_TOLERANCE)
            equal(draw["materialUv"], [.25 * expected] * 2 + [1 - .5 * expected] * 2,
                  EXPRESSION_TOLERANCE)


def oracle(record, *, retarget_expression=None):
    assert not record["diagnostics"], record["diagnostics"]
    by_node = models(record)
    assert set(by_node) == {"retarget", "cubic", "linear", "gaze", "ik", "bone-aim"}
    retarget = by_node["retarget"]
    t = phase(retarget)
    equal(phase(retarget, 1), t, 1e-8)
    # Source hips moves .28 m at rest height 1.4 m. Target rest height 1
    # makes the displacement .2 m. The source head rest axes differ by
    # 90 degrees; its normalized-world delta is a 30 degree Y rotation.
    expected_hips = [-3 + .2 * t, 1, 0]
    displacement = math.dist(retarget["pose"]["hips"][12:15], expected_hips)
    assert displacement <= POSITION_TOLERANCE, (displacement, retarget["pose"]["hips"])
    head = angular_error(retarget["pose"]["head"], 30 * t)
    assert head <= ROTATION_TOLERANCE_DEG, (head, t, retarget["pose"]["head"])
    # Constraint is parented by head and copies half of its local rotation:
    # in world space the two rotations compose to 45 degrees at t=1.
    constraint = angular_error(retarget["pose"]["constraint"], 45 * t)
    assert constraint <= ROTATION_TOLERANCE_DEG, (constraint, t)
    weights(retarget, (float(t >= 1) if retarget_expression is None else retarget_expression))

    cubic = phase(by_node["cubic"])
    # Unit-duration Hermite with values 0,1 and both tangents .5.
    weights(by_node["cubic"], -cubic**3 + 1.5*cubic**2 + .5*cubic)
    weights(by_node["linear"], phase(by_node["linear"]))
    # A 30-degree Y gaze with a 90-degree range and morph bind weight .1.
    gaze = phase(by_node["gaze"])
    equal(morph(by_node["gaze"], "face"), gaze / 30, EXPRESSION_TOLERANCE)
    equal(morph(by_node["gaze"], "skinnedHull"), 0, EXPRESSION_TOLERANCE)

    ik = by_node["ik"]["pose"]
    endpoint_error = math.dist(ik["leftHand"][12:15], [-2.6, -1, .3])
    assert endpoint_error <= POSITION_TOLERANCE, endpoint_error
    for start, end in (("leftUpperArm", "leftLowerArm"), ("leftLowerArm", "leftHand")):
        equal(math.dist(ik[start][12:15], ik[end][12:15]), .3, POSITION_TOLERANCE)
    aim = by_node["bone-aim"]["pose"]
    # All three aim links contribute, and the final head forward axis
    # meets the authored world target. Eyes use the residual VRM range.
    assert 0 < aim["chest"][8] < aim["neck"][8] < aim["head"][8]
    direction = [a - b for a, b in zip([-.3, -.8, 3], aim["head"][12:15])]
    norm = math.sqrt(sum(v*v for v in direction))
    equal(aim["head"][8:11], [v / norm for v in direction], .001)
    for eye in ("leftEye", "rightEye"):
        assert aim[eye][8] > .15, aim[eye]

    region = next(region for region in output(record)["regions"] if region["id"] == "head")
    assert region["node"] == "retarget" and region["hit"], region
    equal(region["world"], retarget["pose"]["head"], 1e-6)
    return {"sampleSeconds": t, "hipsErrorMetres": displacement,
            "headErrorDegrees": head, "constraintErrorDegrees": constraint,
            "ikEndpointErrorMetres": endpoint_error}


def same_gameplay(before, after):
    for name in ("retarget", "cubic", "gaze", "ik", "bone-aim"):
        a, b = models(before)[name], models(after)[name]
        equal(a["clips"], b["clips"], 1e-8)
        equal(a["pose"], b["pose"], 1e-6)
        equal(morph(a, "face"), morph(b, "face"), EXPRESSION_TOLERANCE)
    equal(output(before)["regions"], output(after)["regions"], 1e-6)


def same_restored(before, after):
    same_gameplay(before, after)
    a, b = models(before)["linear"], models(after)["linear"]
    equal(a["clips"], b["clips"], 1e-8)
    equal(morph(a, "face"), morph(b, "face"), EXPRESSION_TOLERANCE)


def run(cli, player, directory, *, replay_only=False):
    directory.mkdir(parents=True)
    project = directory / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
        ".noveltea", "*.vrm", "*.vrma", "*.glb"))
    generate(project / "assets/models", reference=True)
    command(cli, project, "validate")
    package = directory / "fixture.ntpkg"
    export(cli, project, package)
    config, report = prepare_package(player, package, directory / "player",
                                     project_name="Humanoid Character Reference",
                                     application_id="org.noveltea.humanoid-character-reference")
    report.update({
        "checkoutRevision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT,
                                                    text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
        "cliSha256": hashlib.sha256(cli.read_bytes()).hexdigest(),
        "scope": ("controller-expression-replay" if replay_only else
                  "authoritative-pose-visual-springs-materials-and-clip-history"),
        "witnesses": {},
    })
    evidence = config.parent / "report.json"

    def save():
        evidence.write_text(json.dumps(report, indent=2) + "\n")

    def mark(name, **details):
        report["witnesses"][name] = {"passed": True, **details}
        save()
        print(f"Humanoid player: {name} passed.", flush=True)

    def sample(name, actions, end):
        return capture(player, config, name, actions, end)

    save()
    enter = [(20, "navigate:runtime")]
    if replay_only:
        # Keep replay separate from the already independently verified history
        # witnesses so a recording/admission failure retains its own log.
        replay = sample("replay", enter + [
            (35, "record-begin"), (36, "save"), (40, "key:c"),
            (45, "observe-models"), (45, "record-capture"),
            (49, "load"), (49, "rate-30"), (49, "replay-begin"),
            (50, "replay-batches")] + observe([51, 55, 60]), 62)
        oracle(replay[45], retarget_expression=.35)
        assert replay[45]["controllerAttachments"] == 2
        assert replay[45]["controllerCallbacks"] > 0
        recording = (config.parent / "replay.log").read_text()
        assert "NOVELTEA_SMOKE_RECORDING batches=1 activities=0\n" in recording
        for frame in (51, 55, 60):
            oracle(replay[frame], retarget_expression=.35)
        assert phase(models(replay[60])["retarget"]) > phase(models(replay[51])["retarget"])
        mark("recorded-expression-replay", frames=[45, 51, 55, 60],
             recordedBatches=1, log="replay.log")
        report["passed"] = True
        save()
        return
    # Only inspect after asynchronous first Room admission; the actual
    # phase, not the frame index, is the independent sampling coordinate.
    live = sample("live", enter + observe([42, 50, 65, 90]), 92)
    metrics = [oracle(record) for record in live.values()]
    assert metrics[0]["sampleSeconds"] < .5
    assert .5 < metrics[-2]["sampleSeconds"] < 1
    equal(metrics[-1]["sampleSeconds"], 1, 0)
    mark("analytical-retarget-expression-gaze-ik-picking", samples=metrics, log="live.log")

    slow = sample("cadence-30", [(5, "rate-30")] + enter + observe([32, 35, 40, 42, 43, 54]), 56)
    metrics = [oracle(record) for record in slow.values()]
    assert metrics[0]["sampleSeconds"] < .5 and metrics[-1]["sampleSeconds"] == 1
    mark("authoritative-30hz-cadence", samples=metrics, log="cadence-30.log")

    fast = sample("cadence-144", [(5, "rate-144")] + enter +
                  observe(range(88, 140, 2)), 141)
    for record in fast.values():
        oracle(record)
    cadence_errors = compare_spring_cadence({30: slow, 60: live, 144: fast})
    mark("visual-spring-cadence", tipPositionErrorsMetres=cadence_errors,
         logs=["cadence-30.log", "live.log", "cadence-144.log"])

    paused = sample("pause", enter + [(48, "observe-models"), (49, "pause"),
                                      (55, "save")] +
                    observe([51, 56, 69]) + [(70, "resume")] + observe([76]), 78)
    before, after = paused[51], paused[69]
    for record in paused.values():
        oracle(record)
    assert before["paused"] and after["paused"]
    equal(before["gameplayUs"], after["gameplayUs"], 0)
    assert after["unscaledUs"] > before["unscaledUs"]
    same_gameplay(before, after)
    assert phase(models(after)["linear"]) > phase(models(before)["linear"])
    assert phase(models(paused[76])["retarget"]) > phase(models(after)["retarget"])
    for node in ("retarget", "cubic", "gaze", "ik", "bone-aim"):
        equal(models(before)[node]["mtoonTime"], models(after)[node]["mtoonTime"], 0)
    assert models(after)["linear"]["mtoonTime"] > models(before)["linear"]["mtoonTime"]
    assert models(paused[76])["retarget"]["mtoonTime"] > models(after)["retarget"]["mtoonTime"]
    for node in ("retarget", "cubic", "gaze", "ik", "bone-aim"):
        equal(spring_tip(models(before)[node]), spring_tip(models(after)[node]), 1e-6)
        equal(spring_tip(models(before)[node]), spring_tip(models(paused[56])[node]), 1e-6)
    assert spring_deflection(models(before)["retarget"]) > .05
    assert math.dist(spring_tip(models(before)["linear"]),
                     spring_tip(models(after)["linear"])) > .002
    assert math.dist(spring_tip(models(after)["retarget"]),
                     spring_tip(models(paused[76])["retarget"])) > .002
    mark("gameplay-and-ambient-clip-pause", log="pause.log",
         mtoonTimes={frame: {node: item["mtoonTime"] for node, item in models(record).items()}
                     for frame, record in paused.items()})

    # A manual save writes the retained checkpoint, which coalesces clip time to one-second
    # steps. Pausing captures a checkpoint of exactly the observed state.
    history = sample("history", enter + [
        (47, "pause"), (48, "observe-models"), (48, "save"), (48, "resume"),
        (56, "observe-models"),
        (59, "load"), (59, "observe-models"), (60, "resume"), (62, "navigate:humanoid"),
        (68, "observe-models"), (70, "rollback"), (70, "observe-models")], 72)
    for frame in (48, 56, 59, 70):
        oracle(history[frame])
    assert phase(models(history[56])["retarget"]) > phase(models(history[48])["retarget"])
    same_restored(history[48], history[59])
    output(history[68], "humanoid")
    same_restored(history[48], history[70])
    for node in ("retarget", "linear"):
        assert spring_deflection(models(history[48])[node]) > .05
        for frame in (59, 70):
            assert spring_deflection(models(history[frame])[node]) <= 1e-5
    mark("save-load-rollback-authoritative-pose", log="history.log")

    skipped = sample("skip", enter + [(48, "observe-models"), (49, "skip"),
                                     (50, "observe-models")], 52)
    oracle(skipped[48])
    oracle(skipped[50])
    for name in ("retarget", "cubic", "linear", "gaze"):
        equal(phase(models(skipped[50])[name]), 1, 0)
    for node in ("retarget", "linear"):
        assert spring_deflection(models(skipped[48])[node]) > .05
        # Observation follows one 60 Hz render tick after the reset.
        assert spring_deflection(models(skipped[50])[node]) <= .005
    mark("semantic-skip-authoritative-pose", log="skip.log")

    windy = sample("wind-teleport-remount", enter + observe([48]) +
                   [(49, "key:w")] + observe([65]) + [(66, "key:t")] +
                   observe([67, 75]) + [(80, "navigate:humanoid")] + observe([85]) +
                   [(86, "navigate:runtime")] + observe([89, 95]), 97)
    for record in windy.values():
        assert not record["diagnostics"], record["diagnostics"]
    before = models(windy[48])["retarget"]
    deflected = models(windy[65])["retarget"]
    assert spring_deflection(before) > .05
    assert any(sample.get("wind") == [2, 0, 0] for sample in windy[65]["controllers"])
    equal(phase(deflected), phase(models(live[65])["retarget"]), 1e-8)
    assert math.dist(spring_tip(deflected), spring_tip(models(live[65])["retarget"])) > .01
    teleported = models(windy[67])["retarget"]
    # The published input and visual poses both move in the teleport frame, so neither
    # picking nor the spring reset is left at the old origin.
    equal(teleported["pose"]["head"][13] - deflected["pose"]["head"][13], 3, 1e-5)
    offset = [v - a for v, a in zip(teleported["visualPose"]["head"][12:15],
                                    teleported["pose"]["head"][12:15])]
    equal(offset, [0, 0, 0], 1e-5)
    hair = teleported["visualPose"]["hair"]
    tip = [hair[12 + i] - .2 * hair[4 + i] for i in range(3)]
    assert math.dist(tip, teleported["pose"]["hairTip"][12:15]) <= .005
    equal(models(windy[75])["retarget"]["stageWorld"][12:15], [-3, 3, 0], 1e-6)
    assert spring_deflection(models(windy[75])["retarget"]) > .005
    output(windy[85], "humanoid")
    remounted = models(windy[89])["retarget"]
    equal(remounted["stageWorld"][12:15], [-3, 0, 0], 1e-6)
    assert phase(remounted) < .1
    assert not any("wind" in item for item in windy[89]["controllers"])
    assert spring_deflection(remounted) < .03
    assert spring_deflection(models(windy[95])["retarget"]) > spring_deflection(remounted)
    mark("visual-spring-wind-teleport-remount", log="wind-teleport-remount.log")
    report["passed"] = True
    save()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "player", "output-root"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--replay-only", action="store_true",
                        help="Run the separate Controller-expression replay witness")
    args = parser.parse_args()
    root = args.output_root.resolve()
    root.mkdir(parents=True, exist_ok=True)
    destination = Path(tempfile.mkdtemp(prefix="player-", dir=root)) / "witness"
    print(f"Evidence: {destination}", flush=True)
    run(args.cli.resolve(strict=True), args.player.resolve(strict=True), destination,
        replay_only=args.replay_only)
