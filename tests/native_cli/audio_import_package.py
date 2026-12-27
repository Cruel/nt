"""Audio import preserves originals and packages player-ready, seekable files."""

import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import wave
from zipfile import ZIP_STORED, ZipFile


cli = Path(sys.argv[1]).resolve()
if not sys.argv[3]:
    print("SKIP: native compiler identity is not sealed for this build")
    sys.exit(77)
ffmpeg = Path(os.environ.get("NOVELTEA_FFMPEG") or sys.argv[2]).resolve()
if not ffmpeg.is_file() or "ffmpeg version 9.0.1" not in subprocess.run(
    [ffmpeg, "-version"], capture_output=True, text=True, timeout=10,
).stdout:
    print("SKIP: pinned FFmpeg 9.0.1 media tool unavailable")
    sys.exit(77)


def run(*args, project=None):
    command = [cli, "--json", "--no-daemon"]
    if project:
        command.extend(["--project", project])
    result = subprocess.run(
        [*command, *args], env={**os.environ, "NOVELTEA_FFMPEG": str(ffmpeg)},
        capture_output=True, text=True, timeout=60,
    )
    assert result.returncode == 0, (args, result.stdout, result.stderr)
    response = json.loads(result.stdout)
    assert response["success"], response
    return response


def encode(source, output, codec):
    channels = ["-ac", "2"] if codec == "vorbis" else []
    subprocess.run(
        [ffmpeg, "-nostdin", "-loglevel", "error", "-y", "-i", source, *channels,
         "-c:a", codec, "-strict", "experimental", output],
        check=True, timeout=30,
    )


def read_package(project, package, imported):
    run("package", "export", "--output", package, project=project)
    with ZipFile(package) as archive:
        compiled = json.loads(archive.read("game"))
        assets = {entry["id"]: entry for entry in compiled["resources"]["assets"]}
        assert any(mapping["locale"] == "ko" and mapping["asset"]["id"] == "opus"
                   for mapping in assets["vorbis"]["localized"]
                   if mapping["state"] == "variant")
        payloads = {}
        for asset_id, (path, original) in imported.items():
            runtime_path = assets[asset_id]["path"]
            payloads[asset_id] = archive.read(runtime_path)
            assert archive.getinfo(runtime_path).compress_type == ZIP_STORED, runtime_path
            assert (project / path).read_bytes() == original, path
            if Path(path).suffix.lower() in {".ogg", ".m4a"}:
                assert path not in archive.namelist(), path
                assert runtime_path.endswith(".flac"), runtime_path
                assert payloads[asset_id].startswith(b"fLaC"), runtime_path
            else:
                assert path == runtime_path and payloads[asset_id] == original, path
        return payloads


with TemporaryDirectory(prefix="nt-audio-import-package-") as folder:
    root = Path(folder)
    wav = root / "control.wav"
    samples = b"\x00\x20" * 35 + b"\x00\xe0" * 35
    with wave.open(str(wav), "wb") as output:
        output.setparams((1, 2, 44100, 0, "NONE", "not compressed"))
        output.writeframes(samples * 200)
    formats = {"vorbis.ogg": "vorbis", "opus.OGG": "opus", "aac.m4a": "aac"}
    for filename, codec in formats.items():
        encode(wav, root / filename, codec)

    project = root / "project"
    run("project", "create", project, "--name", "Audio format import")
    run("entity", "create", "rooms", "entry", project=project)
    with (project / "project.yaml").open("a", encoding="utf-8") as manifest:
        manifest.write("\nentrypoint: { kind: room, id: entry }\n")
    imported = {}
    paths = [wav, *(root / filename for filename in formats)]
    for source in paths:
        row, = run("asset", "import", source, project=project)["assets"]
        assert row["kind"] == "audio", row
        imported[row["assetId"]] = (row["projectRelativePath"], source.read_bytes())

    with (project / "i18n/project.yaml").open("a", encoding="utf-8") as policy:
        policy.write("\naudioLocales: [ko]\n")
    mapping = project / "i18n/assets/ko.yaml"
    mapping.parent.mkdir(parents=True, exist_ok=True)
    mapping.write_text(
        "vorbis:\n"
        "  asset: opus\n"
        "  origin: human\n"
        "  review: reviewed\n"
        "  sourceFingerprint: fnv1a:00000000000000000000000000000000\n",
        encoding="utf-8",
    )
    room = project / "records/rooms/entry.yaml"
    with room.open("a", encoding="utf-8") as record:
        record.write("\n  lifecycle:\n    afterEnter:\n      - id: play\n        kind: run-lua\n        source: |\n")
        for asset_id in imported:
            if asset_id != "opus":
                record.write(f"          assert(audio.play('{asset_id}', 'sound-effect'))\n")

    original = read_package(project, root / "cold.ntpkg", imported)
    assert original == read_package(project, root / "warm.ntpkg", imported)

    # Changing an original after a warm export must replace its runtime FLAC.
    path, _ = imported["vorbis"]
    changed = project / path
    encode(wav, changed, "opus")
    imported["vorbis"] = (path, changed.read_bytes())
    updated = read_package(project, root / "changed.ntpkg", imported)
    assert updated["vorbis"] != original["vorbis"]
    assert updated["opus"] == original["opus"]

print("Audio import preserved source bytes and packaged seekable, current FLAC.")
