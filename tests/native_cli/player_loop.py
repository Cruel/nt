"""Exercise Phase 5A and Phase 5B authored Test lowering through the public headless CLI."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import wave


cli, source = (Path(value).resolve() for value in sys.argv[1:3])
if len(sys.argv) > 3 and not sys.argv[3]:
    print("SKIP: native compiler identity is not sealed for this build.")
    sys.exit(77)


def main():
    with TemporaryDirectory(prefix="nt-player-loop-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))
        manifest = root / "project.yaml"
        manifest.write_text(manifest.read_text(encoding="utf-8") + """
unlocks:
  ending:
    kind: ending
profileProperties:
  count:
    type: integer
    defaultValue: 0
""", encoding="utf-8")

        def invoke(*args, expected=0):
            result = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root), *args],
                text=True, capture_output=True, timeout=120)
            assert result.returncode == expected, (args, result.stdout, result.stderr)
            return json.loads(result.stdout)

        def expectation(id_, type_, key, **fields):
            return {"id": id_, "type": type_, "operator": "eq", key: fields}

        def step(id_, input_, expectations=(), **payload):
            return {"id": id_, "label": id_, "input": input_,
                    "expectations": list(expectations), **payload}

        def room(id_):
            return expectation("room", "current-room", "currentRoom", roomId=id_)

        def history(back, forward):
            return expectation("history", "expect-rollback-available", "rollbackAvailable",
                               canRollback=bool(back), canRollforward=bool(forward),
                               rollbackDepth=back, rollforwardDepth=forward)

        def count(value):
            return expectation("count", "expect-profile-property", "profileProperty",
                               id="count", value=value)

        def event(id_, type_, **fields):
            return {"id": id_, "label": id_, "type": type_,
                    "timeline": {"trackId": "main", "startMs": 0, "durationMs": 0},
                    **fields}

        def content(text):
            return {"markup": "plain", "source": {"kind": "inline", "text": text}}

        def choice(id_, target):
            return event(id_, "choice", prompt=None, options=[
                {"id": "yes", "label": content("Yes"), "effects": [], "targetStepId": target}])

        scene = {"id": "seen-scene", "label": "Seen Scene", "data": {
            "displayName": "Seen Scene",
            "stage": {"kind": "staged-room", "room": {
                "$ref": {"collection": "rooms", "id": "hall"}}},
            "events": [choice("first", "second"), choice("second", "finish"),
                       event("finish", "show-text", text=content("Finish"),
                             speaker=None, wait="input")],
            "terminal": {"kind": "complete-game"}}}
        scene_path = root / "records/scenes/seen-scene.yaml"
        scene_path.parent.mkdir(exist_ok=True)
        scene_path.write_text(json.dumps(scene), encoding="utf-8")
        first_target = {"kind": "scene-choice", "recordId": "seen-scene",
                        "stepId": "first", "optionId": "yes"}
        second_target = {**first_target, "stepId": "second"}

        steps = [
            step("seed", "set-profile-state", [count(2),
                 expectation("ending", "expect-profile-unlocked", "profileUnlocked",
                             id="ending", unlocked=True),
                 expectation("seen-first", "expect-seen", "seenContent", target=first_target),
                 expectation("unseen-second", "expect-seen", "seenContent",
                             target=second_target, seen=False)],
                 setProfileState={"unlocks": ["ending"], "properties": {"count": 2},
                                  "seen": [first_target]}),
            step("voice", "set-voice-locale", setVoiceLocale={"locale": "en"}),
            step("save", "quick-save", [room("hall")]),
            step("navigate", "navigate", [room("hall-pan"), history(1, 0)],
                 navigate={"exitId": "pan"}),
            step("back", "rollback", [room("hall"), history(0, 1)],
                 rollback={"steps": 2, "clamp": True}),
            step("forward", "rollforward", [room("hall-pan"), history(1, 0)]),
            step("mid-seed", "set-profile-state", [count(3)],
                 setProfileState={"properties": {"count": 3}}),
            step("load", "quick-load", [room("hall"), count(3), history(0, 0)]),
            step("follow-text", "set-voice-locale", [
                expectation("no-filter", "expect-audio-filter", "audioFilter",
                            target={"kind": "bus", "purpose": "music"},
                            filterKind="any", absent=True),
                expectation("no-radio", "expect-desired-audio", "desiredAudio",
                            instanceOwner={"kind": "session"}, instanceId="radio", absent=True),
            ], setVoiceLocale={"locale": None}),
        ]
        folder = root / "records/tests"
        folder.mkdir(exist_ok=True)
        (folder / "player-loop.yaml").write_text(json.dumps({
            "id": "player-loop", "label": "Player loop",
            "data": {"displayName": "Player loop", "steps": steps},
        }), encoding="utf-8")
        invoke("validate")
        first = invoke("test", "run", "player-loop")["native"]["report"]
        assert first["passed"], first
        assert first["steps"][4]["stepsApplied"] == 1, first
        assert first["steps"][5]["stepsApplied"] == 1, first
        assert invoke("test", "run", "player-loop")["native"]["report"] == first
        # Both source admission and native playback must reject malformed audio
        # observations, not normalize them into passing absence assertions.
        test_path = folder / "player-loop.yaml"
        original_test = json.loads(test_path.read_text(encoding="utf-8"))
        for malformed in [
            expectation("invalid", "expect-audio-filter", "audioFilter",
                        target={"kind": "bus", "purpose": "ui-sound"},
                        filterKind="any", absent=True),
            expectation("invalid", "expect-audio-filter", "audioFilter",
                        target={"kind": "bus", "purpose": "music"},
                        filterKind="low-pass", absent=True, cutoffHz=800),
            expectation("invalid", "expect-desired-audio", "desiredAudio",
                        instanceId="radio", absent=True),
            expectation("invalid", "expect-desired-audio", "desiredAudio",
                        instanceId="background-music", absent=False,
                        asset="missing", purpose="music",
                        loopRange={"startMs": 100, "endMs": 100}),
        ]:
            invalid_test = json.loads(json.dumps(original_test))
            invalid_test["data"]["steps"][-1]["expectations"] = [malformed]
            test_path.write_text(json.dumps(invalid_test), encoding="utf-8")
            invalid = invoke("validate", expected=4)
            assert any("/expectations/" in d.get("path", "")
                       for d in invalid["diagnostics"]), invalid
        test_path.write_text(json.dumps(original_test), encoding="utf-8")
        # The same option ID in another step cannot satisfy a missing/disabled
        # composite target. Revalidate after modifying the referenced record.
        scene["data"]["events"][0]["options"][0]["seenTracking"] = "never"
        scene_path.write_text(json.dumps(scene), encoding="utf-8")
        invalid = invoke("validate", expected=4)
        assert any(d["path"].endswith("/setProfileState/seen/0")
                   for d in invalid["diagnostics"]), invalid
        assert any(d["path"].endswith("/expectations/2/seenContent/target")
                   for d in invalid["diagnostics"]), invalid
        scene["data"]["events"][0]["options"][0].pop("seenTracking")
        scene_path.write_text(json.dumps(scene), encoding="utf-8")
        invoke("validate")
        print("Authored Phase 5A player-loop Test passed twice.")

        # Exercise positive audio expectations through the public authored
        # path, not just the compiled playback protocol. No audio device is
        # needed to inspect the loop and the effective filter.
        audio_path = root / "assets/audio/radio.wav"
        audio_path.parent.mkdir(parents=True, exist_ok=True)
        with wave.open(str(audio_path), "wb") as wav:
            wav.setparams((1, 2, 8000, 0, "NONE", "not compressed"))
            wav.writeframes(bytes(16000))
        (root / "records/assets/radio.yaml").write_text(json.dumps({
            "id": "radio", "label": "Radio", "data": {
                "kind": "audio", "source": {"type": "project-file", "path": "assets/audio/radio.wav"},
                "mimeType": "audio/wav", "extension": ".wav", "imageMetadata": None,
                "audioLoop": {"startMs": 125, "endMs": 500},
            },
        }), encoding="utf-8")
        hall = root / "records/rooms/hall.yaml"
        hall.write_text(hall.read_text(encoding="utf-8") + """
  lifecycle:
    afterEnter:
      - id: seed-audio
        kind: run-lua
        source: |
          assert(audio.set_music('radio', {owner='session'}))
          assert(audio.set_filter({kind='bus', purpose='music'},
              {kind='low-pass', cutoff_hz=800}, {owner='session'}))
""", encoding="utf-8")
        filter_expected = expectation("filter", "expect-audio-filter", "audioFilter",
                                      target={"kind": "bus", "purpose": "music"},
                                      filterKind="low-pass", absent=False,
                                      cutoffHz=800, order=2, wet=1,
                                      declaringOwner={"kind": "session"})
        loop_expected = expectation("loop", "expect-desired-audio", "desiredAudio",
                                    instanceId="background-music", absent=False,
                                    asset="radio", purpose="music",
                                    loopRange={"startMs": 125, "endMs": 500})
        audio_test_path = folder / "audio-state.yaml"
        audio_test = {"id": "audio-state", "label": "Audio state", "data": {
            "displayName": "Audio state", "preview": {"selectedStepId": "observe"},
            "steps": [step("observe", "set-text-locale", [filter_expected, loop_expected],
                           setTextLocale={"locale": "en"})],
        }}
        audio_test_path.write_text(json.dumps(audio_test), encoding="utf-8")
        invoke("validate")
        report = invoke("test", "run", "audio-state")["native"]["report"]
        assert report["passed"], report
        filter_expected["audioFilter"]["cutoffHz"] = 400
        loop_expected["desiredAudio"]["loopRange"] = "full"
        audio_test_path.write_text(json.dumps(audio_test), encoding="utf-8")
        failure = invoke("test", "run", "audio-state", expected=6)["native"]["report"]
        assert not failure["passed"], failure
        filter_result, loop_result = failure["steps"][0]["expectations"]
        assert filter_result["details"]["parameterDiff"]["cutoffHz"] == {
            "expected": 400, "actual": 800}, filter_result
        assert filter_result["details"]["actual"]["declaringOwner"] == {
            "kind": "session"}, filter_result
        assert loop_result["details"]["actual"]["physicalAsset"] == "radio", loop_result
        assert loop_result["details"]["actual"]["loopRange"] == {
            "startMs": 125, "endMs": 500}, loop_result
        print("Authored Phase 5B audio Test passed, including structured mismatch reports.")


if __name__ == "__main__":
    main()
