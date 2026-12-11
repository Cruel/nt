"""Verify physical Runtime Package export of dual-purpose localized audio."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile


cli, source = (Path(value).resolve() for value in sys.argv[1:3])
if len(sys.argv) > 3 and not sys.argv[3]:
    print("SKIP: native compiler identity is not sealed for this build.")
    sys.exit(77)


def main():
    with TemporaryDirectory(prefix="nt-phase5a-voice-package-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def write(collection, id_, data):
            folder = root / "records" / collection
            folder.mkdir(exist_ok=True)
            (folder / f"{id_}.yaml").write_text(json.dumps({
                "id": id_, "label": id_, "data": data,
            }), encoding="utf-8")

        def invoke(*args):
            process = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root), *map(str, args)],
                text=True, capture_output=True, timeout=120)
            assert process.returncode == 0, (args, process.stdout, process.stderr)
            return json.loads(process.stdout)

        audio_source = source / "tests/projects/feature-lab/assets/audio"
        audio = root / "assets/audio"
        audio.mkdir(parents=True, exist_ok=True)
        for id_, file in (("shared", "you_did_it.mp3"), ("shared-fr", "notification.mp3"),
                          ("other", "notification.mp3"), ("other-ko", "you_did_it.mp3")):
            path = audio / f"{id_}.mp3"
            shutil.copyfile(audio_source / file, path)
            write("assets", id_, {
                "kind": "audio",
                "source": {"type": "project-file", "path": f"assets/audio/{id_}.mp3"},
                "aliases": [], "mimeType": "audio/mpeg", "extension": ".mp3",
                "byteSize": path.stat().st_size, "imageMetadata": None,
            })
        policy = root / "i18n/project.yaml"
        policy.write_text(policy.read_text(encoding="utf-8") + """
  fr:
    supported: true
    parentLocale: null
    fontStack: null
audioLocales: [ko]
""", encoding="utf-8")
        mappings = root / "i18n/assets"
        mappings.mkdir(exist_ok=True)

        def variant(id_):
            return {"asset": {"$ref": {"collection": "assets", "id": id_}},
                    "origin": "human", "review": "reviewed",
                    "sourceFingerprint": "fnv1a:" + "0" * 32}

        (mappings / "fr.yaml").write_text(json.dumps({"shared": variant("shared-fr")}),
                                          encoding="utf-8")
        content = {"markup": "plain", "source": {"kind": "inline", "text": "Voice and SFX"}}
        common = {"pausePolicy": "owner", "gain": 1, "pan": 0, "skipBehavior": "play"}
        cues = [
            {**common, "id": "voice", "kind": "voice", "asset": "shared",
             "position": {"offset": 0, "order": 0}, "skipBehavior": "stop"},
            {**common, "id": "sfx", "kind": "sound-effect", "asset": "shared",
             "position": {"offset": 1, "order": 0}, "causality": "causal",
             "synchronized": False},
            {**common, "id": "other-voice", "kind": "voice", "asset": "other",
             "position": {"offset": 2, "order": 0}, "skipBehavior": "stop"},
        ]
        write("dialogues", "voice-witness", {
            "displayName": "Voice witness", "entryBlockId": "start",
            "blocks": [{"id": "start", "type": "sequence", "label": "Start",
                        "segments": [{"id": "line", "type": "line", "text": content,
                                      "cues": cues}]}],
        })
        write("scenes", "voice-witness", {
            "displayName": "Voice witness",
            "stage": {"kind": "staged-room", "room": {"$ref": {"collection": "rooms", "id": "hall"}}},
            "events": [{"id": "dialogue", "label": "Dialogue", "type": "call-dialogue",
                        "timeline": {"trackId": "main", "startMs": 0, "durationMs": 0},
                        "dialogue": "voice-witness", "startBlockId": None}],
            "terminal": {"kind": "complete-game"},
        })
        manifest = root / "project.yaml"
        text = manifest.read_text(encoding="utf-8")
        assert "entrypoint:\n  kind: room\n  id: hall" in text
        assert "locales:\n        - en\n      defaultLocale: en" in text
        manifest.write_text(text.replace("entrypoint:\n  kind: room\n  id: hall",
                                         "entrypoint:\n  kind: scene\n  id: voice-witness")
                            .replace("locales:\n        - en\n      defaultLocale: en",
                                     "locales:\n        - fr\n      defaultLocale: fr"),
                            encoding="utf-8")
        for explicit_source in (False, True):
            ko = {"other": variant("other-ko")}
            if explicit_source:
                ko["shared"] = {"useSource": True}
            (mappings / "ko.yaml").write_text(json.dumps(ko), encoding="utf-8")
            invoke("validate")
            package = Path(temp) / f"voice-source-{explicit_source}.ntpkg"
            invoke("package", "export", "--output", package, "--allow-localization-warnings")
            with ZipFile(package) as archive:
                game = json.loads(archive.read("game"))
                assert game["localization"]["audioLocales"] == ["ko"]
                assert [locale["locale"] for locale in game["localization"]["locales"]] == ["fr"]
                assets = {entry["id"]: entry for entry in game["resources"]["assets"]}
                actual = {entry["locale"]: entry for entry in assets["shared"]["localized"]}
                assert set(actual) == ({"fr", "ko"} if explicit_source else {"fr"}), actual
                assert actual["fr"]["asset"]["id"] == "shared-fr", actual
                if explicit_source:
                    assert actual["ko"]["state"] == "source", actual
                other = {entry["locale"]: entry for entry in assets["other"]["localized"]}
                assert other["ko"]["asset"]["id"] == "other-ko"
                for id_ in ("shared-fr", "other-ko", *(("shared",) if explicit_source else ())):
                    path = assets[id_]["path"]
                    assert archive.read(path) == (root / path).read_bytes(), (id_, path)
                dialogue = next(d for d in game["definitions"]["dialogues"] if d["id"] == "voice-witness")
                exported = dialogue["program"]["blocks"][0]["segments"][0]["cues"]
                assert {(entry["kind"], entry["asset"]["id"]) for entry in exported} >= {
                    ("voice", "shared"), ("sound-effect", "shared")}
            print(f"Physical Voice package passed: explicit Source={explicit_source}")


if __name__ == "__main__":
    main()
