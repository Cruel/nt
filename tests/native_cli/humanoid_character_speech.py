#!/usr/bin/env python3
"""Actual player witnesses for VRM Character blink, speech and override arbitration."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from animated_model_reference_player import capture, observe
from humanoid_character_reference import SOURCE, command
from model_reference_player import equal, prepare_package
from procedural_vrm_fixtures import generate


PROFILES = {
    "voice": ("voice", False, {}),
    "auto": ("auto", False, {}),
    "text": ("text", False, {}),
    "always": ("always", False, {}),
    "blink": (None, True, {}),
    "binary": (None, True, {"sad": .6, "neutral": .2}),
    "mixed": ("voice", True, {"angry": .2, "sad": .2, "neutral": .2}),
}


def record(project, collection, name, data):
    directory = project / "records" / collection
    directory.mkdir(parents=True, exist_ok=True)
    (directory / f"{name}.yaml").write_text(json.dumps({
        "id": name, "label": name, "data": data}, indent=2) + "\n")


def fixture(cli, directory, voiced):
    project = directory / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
        ".noveltea", "*.vrm", "*.vrma", "*.glb"))
    generate(project / "assets/models", reference=True)
    for collection in ("characters", "stages", "rooms"):
        for path in (project / "records" / collection).glob("*.yaml"):
            path.unlink()
    profiles, expressions, slots = [], [], []
    for i, (name, (mode, blink, weights)) in enumerate(PROFILES.items()):
        automatic = {}
        if mode:
            automatic["speaking"] = {"vrm": True, "syncMode": mode}
        if blink:
            automatic["blink"] = {"vrm": True, "intervalMs": 400,
                                  "closeMs": 100, "holdMs": 150, "openMs": 100}
        profiles.append({"id": name, "label": name, "kind": "model-3d", "asset": "avatar",
                         "defaultPoseId": "rest", "poses": [{"id": "rest", "label": "Rest"}],
                         "automaticAnimations": automatic})
        expressions.append({"id": name, "label": name, "profiles": [
            {"profileId": name, "expressionWeights": weights}] if weights else []})
        slots.append({"id": name, "initial": {
            "character": "speaker", "profileId": name, "poseId": "rest",
            "expressionId": name, "position": "center",
            "offset": {"x": (i - 3) * 130, "y": 0}, "scale": .65}})
    record(project, "characters", "speaker", {"displayName": "Speaker", "profiles": profiles,
           "defaults": {"profileId": "voice", "expressionId": "voice"},
           "expressions": expressions, "inventories": []})
    record(project, "stages", "speech", {"space": "world-3d", "nodes": [
        {"id": "camera", "transform": {"position": [0, 0, 10]},
         "camera": {"projection": "orthographic-3d", "verticalSize": 9, "near": .1, "far": 100}}],
        "outputs": [{"camera": {"compositionInstances": [], "terminal": ["camera"]},
                     "target": {"kind": "viewport"}}]})
    record(project, "rooms", "speech", {"displayName": "Speech", "stages": [
        {"slotId": "actors", "stage": "speech"}]})
    line = {"id": "line", "type": "line", "speaker": "speaker", "text": {
        "text": ("Voice[pause 4s lock] continues while text is held." if voiced else
                 "Text only, no voice. The automatic profile continues speaking without a voice. "
                 "[pause 1s lock] More words after the locked pause. [wait]Last words."),
        "markup": "active-text"}}
    if voiced:
        # Reuse the established deterministic dry-RMS test tone (.4 amplitude).
        audio = project / "assets/audio/voice.wav"
        audio.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(SOURCE.parent / "animated-model-reference/assets/audio/voice.wav", audio)
        record(project, "assets", "voice", {"kind": "audio", "source": {
            "type": "project-file", "path": "assets/audio/voice.wav"},
            "mimeType": "audio/wav", "extension": ".wav", "byteSize": audio.stat().st_size,
            "imageMetadata": None})
        line["cues"] = [{"id": "voice", "kind": "voice", "asset": "voice",
                         "pausePolicy": "owner", "gain": .5}]
    record(project, "dialogues", "speech", {"displayName": "Speech", "defaultSpeaker": "speaker",
           "stageSlots": slots, "entryBlockId": "main", "blocks": [
               {"id": "main", "type": "sequence", "segments": [line]}]})
    record(project, "scenes", "speech", {"displayName": "Speech",
           "stage": {"kind": "staged-room", "room": "speech"}, "events": [
               {"id": "dialogue", "type": "call-dialogue", "dialogue": "speech", "startBlockId": None}],
           "terminal": {"kind": "complete-game"}})
    manifest = project / "project.yaml"
    manifest.write_text(manifest.read_text().replace("entrypoint: {kind: room, id: humanoid}",
                                                     "entrypoint: {kind: scene, id: speech}"))
    command(cli, project, "validate")
    package = directory / "fixture.ntpkg"
    command(cli, project, "package", "export", "--output", package)
    return package


def face_weights(record):
    assert not record["diagnostics"], record["diagnostics"]
    output = next(item for item in record["outputs"] if item["stage"] == "speech")
    weights = {}
    for model in output["models"]:
        name = model["node"].rsplit("-", 1)[-1]
        assert name in PROFILES and not model["clips"], model["node"]
        draw = next(draw for draw in model["visualDraws"] if draw["node"] == "face")
        weights[name] = draw["morphs"].get("0", 0)
    assert set(weights) == set(PROFILES), weights
    return weights


def run(cli, player, directory, voiced):
    package = fixture(cli, directory, voiced)
    config, report = prepare_package(player, package, directory / "player",
                                     project_name="Humanoid Speech Reference",
                                     application_id="org.noveltea.humanoid-speech-reference")
    name = "voiced" if voiced else "unvoiced"
    frames = [30, 40, 50, 60, 70, 76, 82, 90, 100, 110, 116, 122, 132, 142, 152]
    records = capture(player, config, name, observe(frames) + [(77, "pause"), (111, "resume")], 154)
    samples = {frame: face_weights(record) for frame, record in records.items()}
    (config.parent / "speech-samples.json").write_text(json.dumps(samples, indent=2) + "\n")
    log = (config.parent / f"{name}.log").read_text().splitlines()
    voice_starts = [line for line in log if "[audio:miniaudio] started voice" in line
                    and "path='project:/assets/audio/voice.wav'" in line]
    text_progress = {}
    for line in log:
        if line.startswith("NOVELTEA_SMOKE_TEXT "):
            fields = dict(item.split("=", 1) for item in line.split()[1:])
            text_progress[int(fields["frame"])] = float(fields["reveal"])
    # The fixture maps aa and binary blink onto a 0.1 face morph; neutral
    # contributes 0.02. Speech replaces an Expression's mouth and ignores its VRM overrideMouth,
    # and the angry expression blocks blink altogether.
    for frame, weights in samples.items():
        equal(weights["mixed"], weights["voice"] if voiced else .02, 2e-6)
        equal(weights["binary"], .02, 2e-6)
        assert min(abs(weights["blink"]), abs(weights["blink"] - .1)) < 2e-6
    assert max(v["blink"] for v in samples.values()) > .09
    assert min(v["blink"] for v in samples.values()) < .001
    for frame in (90, 100, 110):
        assert records[frame]["paused"]
        equal(records[frame]["gameplayUs"], records[82]["gameplayUs"], 0)
        equal(samples[frame], samples[82], 2e-6)
        equal(text_progress[frame], text_progress[82], 0)
    assert not records[116]["paused"]
    if voiced:
        assert len(voice_starts) == 1 and "volume=0.500" in voice_starts[0]
        equal(text_progress[60], text_progress[152], 0)
        for frame in (60, 70, 76, 82, 90, 100, 110, 132, 142, 152):
            equal(samples[frame]["voice"], .04, .004)
            equal(samples[frame]["auto"], samples[frame]["voice"], .002)
            equal(samples[frame]["text"], 0, 2e-6)
            equal(samples[frame]["always"], .1, 2e-6)
    else:
        assert not voice_starts
        assert text_progress[152] > text_progress[110]
        assert all(v["voice"] == 0 for v in samples.values())
        for weights in samples.values():
            equal(weights["auto"], weights["text"], 2e-6)
        assert max(v["text"] for v in samples.values()) > .05
        assert max(v["always"] for v in samples.values()) > .099
    report.update({"passed": True, "samples": samples, "textProgress": text_progress,
                   "checkoutRevision": subprocess.check_output(
                       ["git", "rev-parse", "HEAD"], cwd=SOURCE, text=True).strip(),
                   "dirty": bool(subprocess.check_output(
                       ["git", "status", "--porcelain"], cwd=SOURCE, text=True)),
                   "cliSha256": hashlib.sha256(cli.read_bytes()).hexdigest()})
    (config.parent / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"VRM Character {name} speech and blink passed: {len(samples)} samples", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "player", "output-root"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    root = args.output_root.resolve()
    root.mkdir(parents=True, exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix="speech-", dir=root))
    print(f"Evidence: {directory}", flush=True)
    for voiced in (True, False):
        run(args.cli.resolve(strict=True), args.player.resolve(strict=True),
            directory / ("voiced" if voiced else "unvoiced"), voiced)
