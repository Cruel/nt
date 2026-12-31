"""Speech Sidecar interchange, validation and packaging through the native CLI."""

import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import wave
from zipfile import ZipFile

cli, source = (Path(value).resolve() for value in sys.argv[1:3])
ffmpeg = Path(os.environ.get("NOVELTEA_FFMPEG") or sys.argv[3]).resolve()
if not ffmpeg.is_file() or "ffmpeg version 9.0.1" not in subprocess.run(
    [ffmpeg, "-version"], capture_output=True, text=True, timeout=10,
).stdout:
    print("SKIP: pinned FFmpeg 9.0.1 media tool unavailable")
    sys.exit(77)
if not sys.argv[4]:
    print("SKIP: native compiler identity is not sealed for this build")
    sys.exit(77)

TEXT = "Hello there, my friend."


def write_voice(path, pitch=180):
    """Two tones separated by silence, like two spoken phrases."""
    rate = 16000
    samples = bytearray()
    for index in range(rate * 5 // 2):
        ms = index * 1000 // rate
        loud = 200 <= ms < 900 or 1400 <= ms < 2000
        value = int(12000 * math.sin(index * 2 * math.pi * pitch / rate)) if loud else 0
        samples += struct.pack("<h", value)
    with wave.open(str(path), "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(bytes(samples))


def main():
    with TemporaryDirectory(prefix="nt-speech-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def run(*args, code=0, stdin=None, as_json=True):
            process = subprocess.run(
                [cli, "--no-daemon", *(["--json"] if as_json else []), "--project", root,
                 *map(str, args)],
                input=stdin, text=True, encoding="utf-8", capture_output=True, timeout=120,
                env={**os.environ, "NOVELTEA_FFMPEG": str(ffmpeg)})
            assert process.returncode == code, (args, process.stdout, process.stderr)
            return json.loads(process.stdout) if as_json else process.stdout

        def codes(result):
            return [item["code"] for item in result["diagnostics"]
                    if item["code"].startswith("speech.")]

        def write(collection, id_, data):
            folder = root / "records" / collection
            folder.mkdir(exist_ok=True)
            (folder / f"{id_}.yaml").write_text(
                json.dumps({"id": id_, "label": id_, "data": data}, indent=2), encoding="utf-8")

        def write_dialogue(text=TEXT, policy=None):
            cue = {"id": "voice", "kind": "voice", "asset": "hello",
                   "position": {"start": 0, "order": 0}, "pausePolicy": "owner", "gain": 1,
                   "pan": 0, "skipBehavior": "stop"}
            if policy:
                cue["revealSync"] = {"policy": policy}
            write("dialogues", "talk", {
                "displayName": "Talk", "entryBlockId": "start",
                "blocks": [{"id": "start", "type": "sequence", "label": "Start",
                            "segments": [{"id": "line", "type": "line",
                                          "text": {"text": text, "markup": "active-text"},
                                          "cues": [cue]}]}]})

        audio = root / "assets/audio/hello.wav"
        audio.parent.mkdir(parents=True, exist_ok=True)
        write_voice(audio)
        asset_file = root / "records/assets/hello.yaml"
        asset_file.write_text(f"""id: hello
label: Hello
data:
  kind: audio
  source: {{type: project-file, path: assets/audio/hello.wav}}
  mimeType: audio/wav
  extension: .wav
  byteSize: {audio.stat().st_size}
  imageMetadata: null
""", encoding="utf-8")
        write_dialogue()
        manifest = root / "project.yaml"
        text = manifest.read_text(encoding="utf-8")
        assert "entrypoint:\n  kind: room\n  id: hall" in text
        manifest.write_text(text.replace("entrypoint:\n  kind: room\n  id: hall",
                                         "entrypoint:\n  kind: scene\n  id: talk"),
                            encoding="utf-8")
        write("scenes", "talk", {
            "displayName": "Talk", "stage": {"kind": "staged-room", "room": "hall"},
            "events": [{"id": "dialogue", "label": "Dialogue", "type": "call-dialogue",
                        "timeline": {"trackId": "main", "startMs": 0, "durationMs": 0},
                        "dialogue": "talk", "startBlockId": None}],
            "terminal": {"kind": "complete-game"}})
        sidecar = root / "speech/hello.json"

        def package(name):
            path = Path(temp) / f"{name}.ntpkg"
            result = run("package", "export", "--output", path, "--allow-localization-warnings")
            with ZipFile(path) as archive:
                game = json.loads(archive.read("game"))
                asset = next(item for item in game["resources"]["assets"] if item["id"] == "hello")
                names = archive.namelist()
                assert not any(item.startswith("speech/") or item.endswith("hello.json")
                               or ".noveltea" in item for item in names), names
                assert "revealSync" not in archive.read("game").decode()
                timing = [item for item in names if item.endswith(".ntsp")]
                assert bool(timing) == asset.get("speechTiming", False), (timing, asset)
                if timing:
                    assert timing == ["assets/.prepared-audio/hello/speech.ntsp"], timing
                    assert asset["path"].startswith("assets/.prepared-audio/hello."), asset
                    assert archive.read(timing[0])[:4] == b"NTSP"
                return bool(timing), codes(result)

        # Without timing, automatic sync neither fails nor changes the package.
        run("validate")
        assert package("untimed") == (False, [])
        missing = run("speech", "export", "hello")
        assert missing["sidecar"]["revealTimingTracks"] == []
        assert [track["status"] for track in missing["tracks"]] == ["missing"], missing

        # A required cue is invalid until timing exists, and generation repairs it.
        write_dialogue(policy="required")
        assert "speech.required.missing" in codes(run("validate", code=4))
        planned = run("speech", "generate", "hello", "--dry-run")
        assert planned["changed"] and not sidecar.exists()
        run("speech", "generate", "hello")
        assert "speechSidecar" in asset_file.read_text(encoding="utf-8")
        first = sidecar.read_bytes()
        assert json.loads(first) == planned["sidecar"]
        assert first.decode() == json.dumps(planned["sidecar"], indent=2) + "\n"
        run("validate")
        run("speech", "validate")
        assert not run("speech", "generate", "hello")["changed"]
        assert sidecar.read_bytes() == first
        assert package("timed") == (True, [])

        # Export and import use the same document.
        assert run("speech", "export", "hello", as_json=False).encode() == first
        exported = run("speech", "export", "hello")["sidecar"]
        assert exported == json.loads(first)
        assert not run("speech", "import", "hello", "-", stdin=json.dumps(exported))["changed"]
        markers = exported["revealTimingTracks"][0]["markers"]
        chosen = markers[len(markers) // 2]
        chosen["timeMs"] += 1
        chosen["locked"] = True
        edited = Path(temp) / "edited.json"
        edited.write_text(json.dumps(exported), encoding="utf-8")
        assert run("speech", "import", "hello", edited)["changed"]
        run("speech", "generate", "hello")
        regenerated = json.loads(sidecar.read_text(encoding="utf-8"))
        assert chosen in regenerated["revealTimingTracks"][0]["markers"]

        # Files that would lose work or cannot belong to this Project are refused unchanged.
        kept = sidecar.read_bytes()

        def refused(change, code, exit_code=4):
            document = json.loads(kept)
            change(document)
            edited.write_text(json.dumps(document), encoding="utf-8")
            result = run("speech", "import", "hello", edited, code=exit_code)
            assert code in codes(result), (code, result)
            assert sidecar.read_bytes() == kept

        track = lambda document: document["revealTimingTracks"][0]
        refused(lambda d: d["revealTimingTracks"].clear(), "speech.loss", 5)
        refused(lambda d: d["recording"].update(fingerprint="xxh3-128:" + "0" * 32),
                "speech.recording.changed")
        refused(lambda d: d["recording"].update(durationMs=9000), "speech.recording.duration")
        refused(lambda d: track(d).update(line="gone"), "speech.track.reference")
        edited.write_text("recording: {}\n", encoding="utf-8")
        assert "speech.sidecar.invalid" in codes(run("speech", "import", "hello", edited, code=4))
        run("speech", "import", "hello", code=2)

        # Visemes share the file. They follow the recording alone, and never touch text timing.
        timing = lambda: json.loads(sidecar.read_text(encoding="utf-8"))["revealTimingTracks"]
        visemes = lambda: json.loads(sidecar.read_text(encoding="utf-8"))["visemeTrack"]
        before = timing()
        assert run("speech", "export", "hello")["visemes"] == {"status": "missing"}
        planned = run("speech", "generate-visemes", "hello", "--dry-run")
        assert planned["changed"] and sidecar.read_bytes() == kept
        made = run("speech", "generate-visemes", "hello")
        assert made["visemes"]["status"] == "current", made
        assert made["sidecar"] == planned["sidecar"] and timing() == before
        # JSON.stringify writes whole numbers without a fraction, so `1.0` must not appear.
        text = sidecar.read_text(encoding="utf-8")
        assert text == json.dumps(made["sidecar"], indent=2) + "\n"
        assert '": 1.0' not in text and '"sil": 1' in text
        assert not run("speech", "generate-visemes", "hello")["changed"]
        run("speech", "validate", "hello")
        document = run("speech", "export", "hello")["sidecar"]
        assert not run("speech", "import", "hello", "-", stdin=json.dumps(document))["changed"]

        chosen = document["visemeTrack"]["keyframes"][2]
        chosen.update(weights={"PP": 1, "aa": 0.00001, "ou": 0.0000005}, locked=True)
        # The Editor generator uses working keyframes, without consulting or writing disk sidecars.
        working = {**document, "revealTimingTracks": []}
        saved_before = sidecar.read_bytes()
        process = subprocess.run(
            [cli, "__editor-native", "generate-editor-visemes"],
            input=json.dumps({"recordingPath": str(audio), "format": "wav", "workingSidecar": working}),
            text=True, encoding="utf-8", capture_output=True, timeout=120,
            env={**os.environ, "NOVELTEA_FFMPEG": str(ffmpeg)})
        assert process.returncode == 0, (process.stdout, process.stderr)
        draft = json.loads(process.stdout)
        assert draft["recording"] == document["recording"]
        assert chosen in draft["visemeTrack"]["keyframes"]
        assert draft["revealTimingTracks"] == [] and sidecar.read_bytes() == saved_before
        # A track from another tool needs no timing, and does not remove any.
        edited.write_text(json.dumps({**document, "revealTimingTracks": []}), encoding="utf-8")
        assert "speech.loss" in codes(run("speech", "import", "hello", edited, code=5))
        assert run("speech", "import", "hello", edited, "--visemes")["changed"]
        assert timing() == before and chosen in visemes()["keyframes"]
        assert '"aa": 0.00001,' in sidecar.read_text(encoding="utf-8")
        assert '"ou": 5e-7' in sidecar.read_text(encoding="utf-8")
        run("speech", "generate-visemes", "hello")
        assert chosen in visemes()["keyframes"] and timing() == before
        run("speech", "generate", "hello")
        assert chosen in visemes()["keyframes"]
        kept = sidecar.read_bytes()
        refused(lambda d: d.pop("visemeTrack"), "speech.loss", 5)
        refused(lambda d: next(k for k in d["visemeTrack"]["keyframes"] if k == chosen)
                .pop("locked"), "speech.loss", 5)
        refused(lambda d: d["visemeTrack"]["keyframes"][-1].update(timeMs=2501),
                "speech.sidecar.invalid")
        assert package("both") == (True, [])

        # `off` keeps the authored timing but packages none of it.
        write_dialogue(policy="off")
        run("validate")
        assert package("off") == (True, [])
        document = json.loads(kept)
        del document["visemeTrack"]
        sidecar.write_text(json.dumps(document), encoding="utf-8")
        assert package("off-alone") == (False, [])

        # Formatting keeps timing current. Edited words make it stale, and it stays editable.
        write_dialogue(text="[b]Hello[/b] there, my friend.")
        assert "speech.track.stale" not in codes(run("validate"))
        write_dialogue(text="Hello there, my friends.")
        assert "speech.track.stale" in codes(run("validate"))
        packaged, found = package("stale")
        assert not packaged and "speech.track.stale" in found, found
        assert "speech.track.stale" in codes(run("speech", "validate", "hello"))
        write_dialogue(text="Hello there, my friends.", policy="required")
        assert "speech.required.stale" in codes(run("validate", code=4))
        assert "speech.loss" in codes(run("speech", "generate", "hello", code=5))
        run("speech", "generate", "hello", "--replace")
        run("validate")

        # A renamed file keeps the timing. Other sound does not.
        renamed = audio.with_name("greeting.wav")
        audio.rename(renamed)
        asset_file.write_text(asset_file.read_text(encoding="utf-8").replace("hello.wav",
                                                                             "greeting.wav"),
                              encoding="utf-8")
        run("validate")
        write_voice(renamed, pitch=240)
        assert "speech.required.stale" in codes(run("validate", code=4))

        # Visemes for the new recording keep the timing of the former one, which stays stale.
        write_dialogue(text="Hello there, my friends.")
        former = json.loads(sidecar.read_text(encoding="utf-8"))
        made = run("speech", "generate-visemes", "hello")["sidecar"]
        assert made["recording"] != former["recording"]
        assert made["revealTimingTracks"] == [
            {**item, "recording": former["recording"]} for item in former["revealTimingTracks"]]
        assert "speech.track.stale" in codes(run("speech", "validate", "hello"))
        assert package("visemes-only") == (True, ["speech.track.stale"])
        assert not run("speech", "import", "hello", "-", stdin=json.dumps(made))["changed"]
        # New timing repairs its own track and leaves the visemes alone.
        repaired = run("speech", "generate", "hello")["sidecar"]
        assert repaired["visemeTrack"] == made["visemeTrack"]
        assert "recording" not in repaired["revealTimingTracks"][0]
        run("speech", "validate", "hello")
        write_voice(renamed, pitch=200)
        assert {"speech.visemes.stale", "speech.track.stale"} == set(codes(run("validate")))
        assert run("speech", "export", "hello")["visemes"]["status"] == "recording-changed"
        packaged, found = package("all-stale")
        assert not packaged and "speech.visemes.stale" in found, found

        # Renames move the timing with its recording and Dialogue, and keep it current.
        write_dialogue(policy="required")
        run("speech", "generate", "hello", "--replace")
        run("speech", "generate-visemes", "hello")
        run("validate")
        timing = json.loads(sidecar.read_text(encoding="utf-8"))
        run("entity", "rename", "assets", "hello", "greeting")
        moved = root / "speech/greeting.json"
        assert not sidecar.exists() and json.loads(moved.read_text(encoding="utf-8")) == timing
        run("entity", "rename", "dialogues", "talk", "chat")
        expected = json.loads(json.dumps(timing).replace('"dialogue": "talk"',
                                                         '"dialogue": "chat"'))
        assert expected != timing
        assert json.loads(moved.read_text(encoding="utf-8")) == expected
        assert not codes(run("validate"))
        run("entity", "rename", "dialogues", "chat", "talk")
        run("entity", "rename", "assets", "greeting", "hello")
        assert json.loads(sidecar.read_text(encoding="utf-8")) == timing and not moved.exists()
        assert not codes(run("validate"))

        # A reference broken by hand is reported and never repaired by a guess.
        broken = json.loads(json.dumps(timing).replace('"line": "line"', '"line": "gone"'))
        sidecar.write_text(json.dumps(broken), encoding="utf-8")
        assert "speech.track.reference" in codes(run("validate", code=4))
        assert json.loads(sidecar.read_text(encoding="utf-8")) == broken

        # Broken declared data fails validation and packaging.
        write_dialogue()
        sidecar.write_text("{", encoding="utf-8")
        assert "speech.sidecar.invalid" in codes(run("validate", code=4))
        assert "speech.sidecar.invalid" in codes(run("speech", "validate", code=4))
        sidecar.unlink()
        assert "speech.sidecar.missing" in codes(run("validate", code=4))
        print("Speech timing interchange, validation and packaging passed")


if __name__ == "__main__":
    main()
