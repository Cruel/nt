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
from zipfile import ZipFile

from animated_model_reference import ROOT, SOURCE, call, render, verify_six_axis, weight_at
from focused_render import decode_png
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


def capture(player, config, name, actions, end, *, render_perf=False):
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
    args = [str(player), "--player-config", str(config), "--smoke-run-runtime"]
    if render_perf:
        args.append("--render-perf")
    result = subprocess.run(args,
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


def export_fixture(cli, directory, entry_kind, entry, *, facial_only=False):
    directory.mkdir(parents=True, exist_ok=False)
    project = directory / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(".noveltea", "__pycache__"))
    manifest = project / "project.yaml"
    source = manifest.read_text()
    assert source.count("entrypoint: {kind: room, id: deformation}") == 1
    manifest.write_text(source.replace("entrypoint: {kind: room, id: deformation}",
                                       f"entrypoint: {{kind: {entry_kind}, id: {entry}}}"))
    if facial_only:
        # Retain the whole Asset library, including unused skinned/TRS
        # sources. Only the morph-only Character is reachable in this leg.
        keep = {
            "characters": {"facial-hero"}, "compositions": set(),
            "dialogues": {entry}, "rooms": {"character-cues"},
            "scenes": {entry}, "scripts": {"bootstrap"},
            "stages": {"character-cues"},
        }
        for collection, ids in keep.items():
            for record in (project / "records" / collection).glob("*.yaml"):
                if record.stem not in ids:
                    record.unlink()
    call(cli, project, "validate")
    package = directory / "fixture.ntpkg"
    call(cli, project, "package", "export", "--output", package, "--allow-localization-warnings")
    return project, package


def verify_facial_cues(cli, player, directory):
    project, package = export_fixture(cli, directory, "scene", "facial-cues",
                                      facial_only=True)
    assert (project / "assets/models/animated.glb").is_file()
    with ZipFile(package) as archive:
        features = set(json.loads(archive.read("manifest.json"))["required_features"])
        assert features == {"spatial-3d", "model-3d"}, features
        assert {name for name in archive.namelist() if name.endswith(".ntpm")} == {
            "assets/.prepared-models/facial/model.ntpm"}
    config, evidence = prepare_package(player, package, directory / "player",
                                       project_name="Morph-only Character",
                                       application_id="org.noveltea.animated-model-reference")
    records = capture(player, config, "facial-cues", observe(range(10, 240, 3)), 241)
    mouth = {}
    for frame, record in records.items():
        models = stage(record, "character-cues")["models"]
        assert len(models) == 1
        actor = models[0]
        assert not actor["clips"], "Speech clip leaked into durable Model playback"
        draws = {draw["node"]: draw for draw in actor["draws"]}
        assert set(draws) == {"Mouth", "Brow"}
        assert all(draw["skinJointCount"] == 0 for draw in draws.values())
        equal(draws["Brow"]["morphs"]["0"], .35)
        mouth[frame] = draws["Mouth"]["morphs"].get("0", 0)
        assert not record["diagnostics"], record["diagnostics"]
    # The .4 s triangular mouth clip starts by frame 10 and loops.
    # The .3 s blink begins during that interval (200 ms after admission).
    # Speech must replace the blink's constant 1 without replacing brow.
    # Initial asset/text admission can differ by one tick on a loaded
    # host. Require one consistent origin for the entire first cycle.
    def expected_mouth(frame, origin):
        phase = ((frame - origin) / 60) % .4
        return min(phase, .4 - phase) / .2
    assert any(all(abs(mouth[frame] - expected_mouth(frame, origin)) < .005
                   for frame in range(10, 35, 3)) for origin in (9, 10))
    assert mouth[16] < .6 and mouth[28] < .6
    # Speech stops during the locked pause and [wait]; blink can continue.
    assert mouth[52] > .99 and mouth[70] < .001
    assert mouth[82] > .99
    # The [wait] segment still permits the independent .2 s wait /
    # .3 s blink schedule. Check both the on and off intervals rather
    # than demanding a permanently neutral mouth during this interval.
    for frame in range(166, 240, 3):
        expected = 1 if (frame - 16) % 30 < 18 else 0
        equal(mouth[frame], expected, .001)
    log = (config.parent / "facial-cues.log").read_text()
    text = {}
    for line in log.splitlines():
        if line.startswith("NOVELTEA_SMOKE_TEXT "):
            fields = dict(item.split("=", 1) for item in line.split()[1:])
            text[int(fields["frame"])] = float(fields["reveal"])
    equal(text[43], text[91], 0)
    assert text[121] > text[91]
    equal(text[166], text[238], 0)
    evidence.update({"passed": True, "requiredFeatures": sorted(features),
                     "witnesses": {"looping-speech-clip-and-blink-precedence": True,
                                   "independent-expression-morph": True,
                                   "morph-only-package-feature-closure": True}})
    (config.parent / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")
    return {"report": "facial-cues/player/report.json", "samples": len(records)}


def verify_voice_cues(cli, player, directory):
    evidence = {}
    for name, frames, end in (("voice-cues", range(12, 132, 6), 133),
                              ("unvoiced-cues", range(12, 222, 6), 223)):
        _, package = export_fixture(cli, directory / name, "scene", name,
                                    facial_only=True)
        config, report = prepare_package(player, package, directory / name / "player",
                                         project_name="Character Voice RMS",
                                         application_id="org.noveltea.animated-model-reference")
        records = capture(player, config, name, observe(frames), end)
        mouth = {}
        for frame, record in records.items():
            models = stage(record, "character-cues")["models"]
            assert len(models) == 2 and not record["diagnostics"]
            mouth[frame] = {}
            for actor in models:
                profile = actor["node"].rsplit("-", 1)[-1]
                assert profile in ("voice", "auto") and not actor["clips"]
                draws = {draw["node"]: draw for draw in actor["draws"]}
                assert set(draws) == {"Mouth", "Brow"}
                equal(draws["Brow"]["morphs"]["0"], .35)
                mouth[frame][profile] = draws["Mouth"]["morphs"].get("0", 0)
        log = (config.parent / f"{name}.log").read_text()
        voice_starts = [line for line in log.splitlines()
                        if "[audio:miniaudio] started voice" in line
                        and "path='project:/assets/audio/voice.wav'" in line]
        text_samples = {}
        for line in log.splitlines():
            if line.startswith("NOVELTEA_SMOKE_TEXT "):
                fields = dict(item.split("=", 1) for item in line.split()[1:])
                text_samples[int(fields["frame"])] = float(fields["reveal"])
        if name == "voice-cues":
            assert len(voice_starts) == 1
            assert "volume=0.500" in voice_starts[0]
            # Dry PCM amplitude is 13107/32768 ~= .4; interpolation in
            # the device mixer slightly attenuates the square wave.
            # A gain-scaled meter would incorrectly settle near .2.
            equal(text_samples[24], text_samples[120], 0)
            for frame in range(60, 132, 6):
                equal(mouth[frame]["voice"], .4, .025)
                equal(mouth[frame]["auto"], mouth[frame]["voice"], .005)
        else:
            assert not voice_starts
            assert all(sample["voice"] == 0 for sample in mouth.values())
            assert max(mouth[f]["auto"] for f in range(18, 48, 6)) > .5
            assert mouth[102]["auto"] < .01
            assert max(mouth[f]["auto"] for f in range(120, 180, 6)) > .5
            assert mouth[216]["auto"] < .04
            equal(text_samples[60], text_samples[102], 0)
        report.update({"passed": True, "samples": len(records)})
        (config.parent / "report.json").write_text(json.dumps(report, indent=2) + "\n")
        evidence[name] = f"{name}/player/report.json"
    return evidence


def verify_crossfade(player, config):
    records = capture(player, config, "crossfade",
                      [(10, "navigate:six-axis"), (40, "key:f"), (70, "key:g")] +
                      observe(range(38, 135)), 136)
    # The old clip phase is analytically known at each admission. The
    # outgoing sample advances during the first fade. The interruption
    # instead freezes the instantaneous blend as a single outgoing source.
    start = phase(records[40])
    halfway = phase(records[70])
    x_interrupt = (start + halfway) * (1 - halfway) + halfway * halfway
    w_interrupt = (start + halfway) * (1 - halfway)
    for frame, record in records.items():
        t = phase(record)
        if frame <= 40:
            x, weight = t, t
        elif frame <= 70:
            a = min(t, 1)
            x = (start + t) * (1 - a) + t * a
            weight = (start + t) * (1 - a) + weight_at(round(t * 1000), "Step") * a
        else:
            a = min(t, 1)
            x = x_interrupt * (1 - a) + t * a
            weight = w_interrupt * (1 - a) + weight_at(round(t * 1000), "Cubic") * a
        item = model(record)
        equal(item["pose"]["Joint255"][12:15], [t, 2, 0])
        region = stage(record)["regions"][0]
        equal(region["world"][12:15], [t, 2, 0])
        assert region["hit"], frame
        equal(weights(item), [weight] * 2, .004)
        for draw in item["draws"]:
            center = -2 if draw["node"] == "Left" else 2
            equal(draw["bounds"]["min"], [center + x - .5, -.5, 0], .004)
            equal(draw["bounds"]["max"], [center + x + .5, .5 + weight, 0], .004)
    # In particular both admission cuts must preserve the preceding
    # visual result even though authoritative translation resets to zero.
    for frame in (41, 71):
        equal(phase(records[frame]), 0, .001)
        equal(weights(model(records[frame])), weights(model(records[frame - 1])))
        equal([d["bounds"] for d in model(records[frame])["draws"]],
              [d["bounds"] for d in model(records[frame - 1])["draws"]])

    restored = capture(player, config, "crossfade-restore", [
        (10, "navigate:six-axis"), (40, "key:f"), (70, "key:g"),
        # Pausing captures a checkpoint of exactly this state; a manual save alone would
        # write the retained one, whose clip time can be up to a second older.
        (84, "pause"), (85, "observe-models"), (85, "save"), (95, "load"),
        (95, "observe-models")], 97)
    t = phase(restored[85])
    # Only the settled incoming cubic/Slide writers survive Save/Load.
    equal(phase(restored[95]), t, .001)
    oracle(restored[95], t, weight_at(round(t * 1000), "Cubic"))
    assert abs(weights(model(restored[85]))[0] - weights(model(restored[95]))[0]) > .1
    skipped = capture(player, config, "crossfade-skip", [
        (10, "navigate:six-axis"), (40, "key:f"), (70, "key:g"),
        (85, "observe-models"), (85, "skip"), (86, "observe-models")], 88)
    oracle(skipped[86], 2, 0)
    return {"logs": ["crossfade.log", "crossfade-restore.log", "crossfade-skip.log"],
            "samples": len(records)}


def verify_character_cues(cli, player, directory):
    _, package = export_fixture(cli, directory, "scene", "character-cues")
    config, evidence = prepare_package(player, package, directory / "player",
                                       project_name="Animated Character Cues",
                                       application_id="org.noveltea.animated-model-reference")
    records = capture(player, config, "character-cues", [
        (40, "continue"), (250, "continue")] +
        observe([8, 20, 32] + list(range(45, 400, 5))), 401)

    def actor(frame):
        models = stage(records[frame], "character-cues")["models"]
        assert len(models) == 1, frame
        value = models[0]
        # Upright unmirrored World3D actor (identity orientation).
        equal(value["stageWorld"][:12], [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0])
        assert not value["clips"], "Character clip phases leaked into durable playback"
        return value

    # Resource preparation decides which early frame mounts the Scene Actor.
    mounted = 8 - round(actor(8)["pose"]["Joint255"][12] * 60)
    assert 0 <= mounted < 8, mounted
    for frame in (8, 20, 32):
        value = actor(frame)
        assert value["node"].startswith("scene-actor-")
        equal(value["pose"]["Joint255"][12], (frame - mounted) / 60)
        equal(weights(value), [0, 0])
    for frame in range(45, 250, 5):
        value = actor(frame)
        assert value["node"].startswith("scoped-actor-")
        equal(value["pose"]["Joint255"][12:15], [0, 0, 0])
        a, b = weights(value)
        equal(a, b)
    def mouth(frame):
        return weights(actor(frame))[0]
    assert mouth(70) > .5 and mouth(130) < .003
    assert mouth(140) > .3 and mouth(165) > .5 and mouth(240) < .003
    # The actual player text observer proves a locked pause and then [wait]
    # rather than inferring text admission from morph weights.
    log = (config.parent / "character-cues.log").read_text()
    text_samples = {}
    for line in log.splitlines():
        if line.startswith("NOVELTEA_SMOKE_TEXT "):
            fields = dict(item.split("=", 1) for item in line.split()[1:])
            text_samples[int(fields["frame"])] = fields
    equal(float(text_samples[85]["reveal"]), float(text_samples[125]["reveal"]), 0)
    assert float(text_samples[165]["reveal"]) > float(text_samples[125]["reveal"])
    equal(float(text_samples[205]["reveal"]), float(text_samples[240]["reveal"]), 0)
    # The finite Gesture writes layer four while the appearance hides only
    # the right mesh. After completion the lower Rest pose is recovered.
    for frame in (260, 280, 300, 320, 340):
        value = actor(frame)
        assert [d["node"] for d in value["draws"]] == ["Left"]
        # A cue at the Line start runs before the first grapheme shows.
        equal(value["pose"]["Joint255"][12], (frame - 251) / 60)
    for frame in (380, 390, 395):
        value = actor(frame)
        assert [d["node"] for d in value["draws"]] == ["Left"]
        equal(value["pose"]["Joint255"][12], 0)
    assert not any(record["diagnostics"] for record in records.values())
    # Crossed once at the authored 500 ms Gesture timestamp, through the
    # actual typed audio operation and native backend, not a fake cue queue.
    starts = [line for line in log.splitlines()
              if "[audio:miniaudio] started voice" in line
              and "path='project:/assets/audio/gesture.wav'" in line]
    assert len(starts) == 1 and "volume=0.500" in starts[0], starts
    assert log.index(starts[0]) > log.index("NOVELTEA_SMOKE_ACTION frame=280 action=observe-models")
    assert log.index(starts[0]) < log.index("NOVELTEA_SMOKE_ACTION frame=290 action=observe-models")
    evidence.update({"passed": True, "witnesses": {
        "scene-actor-pose": True, "dialogue-speech-and-text-pauses": True,
        "dialogue-gesture-and-appearance": True,
        "gesture-sfx-crossing": True}})
    (config.parent / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")
    return {"report": "character-cues/player/report.json"}


def verify_blink(player, config):
    frames = range(12, 231, 2)
    enter = [(10, "navigate:blink")]
    baseline = capture(player, config, "blink-baseline", enter + observe(frames), 232)
    restored = capture(player, config, "blink-save-load", enter +
                       [(68, "save"), (110, "load")] + observe(frames), 232)

    def values(record):
        models = sorted(stage(record, "blink")["models"], key=lambda m: -m["stageWorld"][13])
        assert len(models) == 3
        output = []
        for item, y in zip(models, (2.8, 0, -2.8)):
            equal(item["pose"]["Joint255"][12:15], [0, y, 0])
            assert not item["clips"]
            a, b = weights(item)
            equal(a, b)
            assert 0 <= a <= .80001
            output.append(a)
        return output

    def interval_oracle(samples, origin):
        for frame, value in samples.items():
            elapsed = max(0, frame - origin) * 16.666
            blink = elapsed % 900 - 600
            expected = .8 * max(0, min(1, blink / 100, (300 - blink) / 100))
            equal(value[0], expected, .004)

    def pulse_starts(samples, index):
        starts, active = [], False
        for frame, value in samples.items():
            now = value[index] > .01
            if now and not active:
                starts.append(frame)
            active = now
        return starts

    def random_oracle(samples, origin, complete_pairs):
        a, b = (pulse_starts(samples, i) for i in (1, 2))
        assert a != b, "Distinct occurrences shared a random blink schedule"
        for starts in (a, b):
            assert len(starts) >= 2 * complete_pairs, starts
            assert 500 <= (starts[0] - origin) * 16.666 <= 935, starts
            for i in range(0, 2 * complete_pairs, 2):
                # The 300 ms primary blink is followed by a 140 ms
                # secondary gap. Sampling every 33 ms bounds the error.
                equal((starts[i + 1] - starts[i]) * 16.666, 440, 35)
                if i:
                    wait = (starts[i] - starts[i - 1]) * 16.666 - 300
                    assert 465 <= wait <= 935, starts

    live = {frame: values(record) for frame, record in baseline.items()}
    load = {frame: values(record) for frame, record in restored.items()}
    interval_oracle(live, 11)
    random_oracle(live, 11, 2)
    # A Save alone must not reset the live scheduler; Load must discard
    # the in-flight automatic animation and start a new waiting interval.
    for frame in range(12, 110, 2):
        equal(live[frame], load[frame])
    equal(load[110], [0, 0, 0])
    reset_samples = {frame: value for frame, value in load.items() if frame >= 110}
    interval_oracle(reset_samples, 111)
    random_oracle(reset_samples, 111, 1)
    # Seed a checkpoint by Load, leave the Room during an active blink,
    # then Rollback. The automatic state must be reconstructed, not saved
    # with the durable Model phase or inherited from the abandoned Room.
    rolled_back = capture(player, config, "blink-rollback", enter +
                          [(68, "save"), (110, "load"), (160, "navigate:rest"),
                           (180, "rollback")] +
                          observe([68, 110, 159] + list(range(180, 310, 2))), 311)
    rollback = {frame: values(record) for frame, record in rolled_back.items()}
    assert rollback[159][0] > .7
    equal(rollback[180], [0, 0, 0])
    reset_samples = {frame: value for frame, value in rollback.items() if frame >= 180}
    interval_oracle(reset_samples, 181)
    random_oracle(reset_samples, 181, 1)
    return {"logs": ["blink-baseline.log", "blink-save-load.log", "blink-rollback.log"],
            "samples": len(live) + len(load) + len(rollback)}


def verify_material_transition(player, config):
    actions = [(10, "navigate:six-axis"), (40, "navigate:morph-transition")]
    frames = (36, 39, 40, 41, 42, 50, 60, 70, 90, 100, 102, 103, 110, 120)
    records = capture(player, config, "morph-transition", actions + observe(frames) +
                      [(frame, "observe-resources") for frame in frames], 121)
    oracle(records[40], .5)
    for frame in frames[3:]:
        items = stage(records[frame], "morph-transition")["models"]
        assert len(items) == 1
        equal(weights(items[0]), [.25, .25])
        assert items[0]["geometry"] == model(records[40])["geometry"]
    # Steady animation must reuse its buffers across publication revisions.
    assert records[36]["dynamicMorphAllocations"] == records[39]["dynamicMorphAllocations"]
    assert records[39]["dynamicMorphAllocations"] == records[40]["dynamicMorphAllocations"]
    # Concurrent transition samples need at most two additional buffers.
    before = records[40]["dynamicMorphAllocations"]
    during = records[41]["dynamicMorphAllocations"]
    assert before <= during <= before + 2
    for frame in (42, 50, 60, 70, 90, 100):
        assert records[frame]["dynamicMorphAllocations"] == during
    # Completing a transition must not allocate on a publication change.
    assert records[102]["dynamicMorphAllocations"] == during
    assert records[120]["dynamicMorphAllocations"] == during
    transitions, resources = {}, {}
    for line in (config.parent / "morph-transition.log").read_text().splitlines():
        if line.startswith(("NOVELTEA_SMOKE_TRANSITION ", "NOVELTEA_SMOKE_RESOURCE_FRAME ")):
            tag, *fields = line.split()
            fields = dict(field.split("=", 1) for field in fields)
            frame = int(fields["frame"])
            if tag == "NOVELTEA_SMOKE_TRANSITION":
                transitions[frame] = fields
            else:
                resources.setdefault(frame, {})[fields["revision"]] = fields
    source, target = (transitions[41][key] for key in ("source", "target"))
    assert source != target and resources[40][source]["current"] == "1"
    for frame in (41, 42, 50, 60, 70, 90, 100):
        transition = transitions[frame]
        assert transition["kind"] == "2"  # WorldTransitionVisualKind::Material
        assert (transition["source"], transition["target"]) == (source, target)
        for revision in (source, target):
            assert resources[frame][revision]["active"] == "1"
            assert resources[frame][revision]["retained"] == "1"
    for frame in (102, 103, 110, 120):
        assert frame not in transitions
        for revision in (source, target):
            assert resources[frame][revision]["active"] == "0"
            assert resources[frame][revision]["retained"] == "0"
    # Capture the actual Material-composited midpoint. Sample interior
    # pixels in each revision's morph-only expanded silhouette, beyond
    # the unmorphed upper edge. Both source and target must contribute.
    capture(player, config, "morph-transition-mid", actions + observe([70]), 71)
    width, height, pixels = decode_png(config.parent / "morph-transition-mid.png")
    assert (width, height) == (1280, 720)
    def pixel(x, y):
        return pixels[(y * width + x) * 4:(y * width + x) * 4 + 4]
    for x, y, channel in ((520, 130, 0), (840, 130, 1),
                          (480, 305, 0), (800, 305, 1)):
        sample = pixel(x, y)
        assert 120 <= sample[channel] <= 170 and sample[3] == 255, (x, y, sample)
        assert all(sample[i] <= 45 for i in range(3) if i != channel), (x, y, sample)
    return {"logs": ["morph-transition.log", "morph-transition-mid.log"],
            "midpoint": "morph-transition-mid.png", "sourceRevision": source,
            "targetRevision": target}


def run(cli, player, directory):
    project, package = export_fixture(cli, directory, "room", "rest")
    with ZipFile(package) as archive:
        features = set(json.loads(archive.read("manifest.json"))["required_features"])
        assert features == {"spatial-3d", "model-3d", "model-3d-ozz"}, features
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

    def capture_run(name, actions, end):
        return capture(player, config, name, actions, end)

    def sample(records, t):
        record = min(records.values(), key=lambda record: abs(phase(record) - t))
        equal(phase(record), t, .001)
        return record

    save()
    enter = [(10, "navigate:six-axis")]
    rest = capture_run("rest", observe(range(5, 16)), 17)
    for record in rest.values():
        models = stage(record, "rest")["models"]
        assert len(models) == 2
        assert all(weights(item) == [0, 0] for item in models)
        assert record["dynamicMorphAllocations"] == 0, record["frame"]
    mark("zero-rest-morph-allocations", frames=list(rest), log="rest.log")

    reference = capture_run("live", enter + observe(range(12, 140)), 141)
    slow = capture_run("cadence-30", [(5, "rate-30")] + enter + observe(range(12, 80)), 81)
    for ms in (500, 1200):
        t = ms / 1000
        live = sample(reference, t)
        frame = live["frame"]
        oracle(live, t)
        oracle(sample(slow, t), t)
        _, pixels = render(cli, project, "six-axis", ms, directory / f"scrub-{ms}.png")
        verify_six_axis(pixels, ms)
        mark(f"live-static-cadence-{ms}", frame=frame, log="live.log")

        paused = capture_run(f"pause-{ms}", enter + [(frame, "pause")] +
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

        durable = capture_run(f"save-load-rollback-{ms}", enter + [
            # A manual save writes the retained checkpoint, which coalesces clip time to
            # one-second steps. Pausing captures exactly the observed state; save a frame later.
            (frame, "pause"), (frame, "observe-models"), (frame + 1, "save"),
            (frame + 1, "resume"), (frame + 8, "observe-models"),
            (frame + 10, "load"), (frame + 10, "observe-models"),
            (frame + 12, "navigate:rest"), (frame + 18, "observe-models"),
            (frame + 20, "rollback"), (frame + 20, "observe-models")], frame + 22)
        oracle(durable[frame], t)
        assert phase(durable[frame + 8]) > t
        oracle(durable[frame + 10], t)
        stage(durable[frame + 18], "rest")
        oracle(durable[frame + 20], t)
        mark(f"save-load-rollback-{ms}", log=f"save-load-rollback-{ms}.log")

        skipped = capture_run(f"skip-{ms}", enter + [
            (frame, "observe-models"), (frame, "skip"),
            (frame + 1, "observe-models")], frame + 3)
        oracle(skipped[frame], t)
        oracle(skipped[frame + 1], 2)
        mark(f"semantic-skip-{ms}", log=f"skip-{ms}.log")

    # A recorded Controller commit is replayed without repeating the
    # physical input. A different cadence must preserve the explicit morph
    # override as well as the independently sampled joint phase.
    replay = capture_run("semantic-replay", enter + [
        (20, "record-begin"), (22, "save"), (30, "key:c"),
        (35, "observe-models"), (35, "record-capture"),
        (45, "load"), (45, "rate-30"), (45, "replay-begin"), (46, "replay-batches"),
    ] + observe(range(47, 65)), 66)
    oracle(replay[35], phase(replay[35]), morph=.25)
    reproduced = [record for frame, record in replay.items() if frame >= 47]
    for record in reproduced:
        oracle(record, phase(record), morph=.25)
    mark("semantic-replay-morph", log="semantic-replay.log")
    mark("crossfade-interruption-and-history", **verify_crossfade(player, config))
    mark("character-cues", **verify_character_cues(cli, player, directory / "character-cues"))
    mark("character-blink-clocks", **verify_blink(player, config))
    mark("facial-cues-and-morph-only-features",
         **verify_facial_cues(cli, player, directory / "facial-cues"))
    mark("material-transition-morph-revisions", **verify_material_transition(player, config))
    mark("voice-and-auto-speech-morphs", **verify_voice_cues(cli, player, directory / "speech"))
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
