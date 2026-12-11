"""#772: ordinary public validation uses authored loop metadata, never PCM decoding."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


cli = Path(sys.argv[1]).resolve()


def invoke(*args):
    result = subprocess.run(
        [str(cli), "--json", "--no-daemon", *map(str, args)],
        env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        text=True, capture_output=True, timeout=60,
    )
    assert not result.stderr, (args, result.stderr)
    payload = json.loads(result.stdout)
    assert payload["exitCode"] == result.returncode, (args, payload)
    return payload


with tempfile.TemporaryDirectory(prefix="nt-audio-loop-validate-") as temporary:
    project = Path(temporary) / "project"
    assert invoke("project", "create", project, "--name", "Audio loop validation")["success"]
    assert invoke("--project", project, "entity", "create", "rooms", "entry")["success"]
    with (project / "project.yaml").open("a", encoding="utf-8") as manifest:
        manifest.write("\nentrypoint: { kind: room, id: entry }\n")

    # Not a valid MPEG audio stream. Ordinary validation must not try to decode it.
    physical = project / "assets/audio/loop.mp3"
    physical.parent.mkdir(parents=True, exist_ok=True)
    physical.write_bytes(b"This is deliberately not decodable audio.")
    asset = project / "records/assets/loop.yaml"
    asset.parent.mkdir(parents=True, exist_ok=True)
    base = ("id: loop\nlabel: Loop witness\ndata:\n"
            "  kind: audio\n  source:\n    type: project-file\n"
            "    path: assets/audio/loop.mp3\n  aliases: []\n"
            "  mimeType: audio/mpeg\n  extension: .mp3\n"
            f"  byteSize: {physical.stat().st_size}\n  imageMetadata: null\n")

    def validate(record):
        asset.write_text(record, encoding="utf-8")
        return invoke("--project", project, "validate")

    cached = base + "  preview:\n    durationSeconds: 1.5\n"
    assert validate(base)["success"]
    assert validate(cached + "  audioLoop: { startMs: 125, endMs: 1500 }\n")["success"]
    # No cached duration is also valid; runtime performs the physical bounds check.
    assert validate(base + "  audioLoop: { startMs: 125, endMs: 1500 }\n")["success"]
    for invalid in (
        cached + "  audioLoop: { startMs: 125, endMs: 1501 }\n",
        cached + "  audioLoop: { startMs: 125, endMs: 125 }\n",
        cached + "  audioLoop: { startMs: -1, endMs: 100 }\n",
        cached + "  audioLoop: { startMs: 0.5, endMs: 100 }\n",
        cached.replace("kind: audio", "kind: video")
        + "  audioLoop: { startMs: 125, endMs: 1500 }\n",
    ):
        result = validate(invalid)
        assert not result["success"], result
        assert any("audioLoop" in d.get("path", "") for d in result["diagnostics"]), result

print("Public CLI audio loop metadata validation passed without decoding audio.")
