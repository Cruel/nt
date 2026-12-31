"""Draft quality of `speech generate-visemes` on recorded speech in six languages.

The synthetic tests check exact shapes. Here each draft is compared with the sounds of its own sentence
and of the other five. A useful draft fits its own sentence best.
"""

from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

cli, source = (Path(value).resolve() for value in sys.argv[1:3])
ffmpeg = Path(os.environ.get("NOVELTEA_FFMPEG") or sys.argv[3]).resolve()
if not ffmpeg.is_file() or "ffmpeg version 9.0.1" not in subprocess.run(
    [ffmpeg, "-version"], capture_output=True, text=True, timeout=10,
).stdout:
    print("SKIP: pinned FFmpeg 9.0.1 media tool unavailable")
    sys.exit(77)

# The sentences are listed in tests/fixtures/speech/README.md.
SOUNDS = {
    "en": "ou aa nn SS aa PP aa nn aa DD aa ih PP TH E RR ou aa SS aa E nn SS aa PP PP RR aa kk SS PP aa "
          "nn ih CH E nn",
    "de": "E SS FF aa aa ih nn PP aa aa ih nn aa PP aa PP aa ou aa nn aa PP E nn SS kk RR E PP SS",
    "fr": "ih ih aa FF E oh DD RR ou FF aa E nn kk RR aa nn DD ou kk kk ih E PP E DD aa nn E SS aa PP ih "
          "nn oh FF",
    "es": "E nn E nn PP aa SS DD oh SS aa nn oh nn DD E nn PP RR aa DD oh aa ou nn nn oh aa PP ih aa kk E "
          "nn DD E",
    "it": "CH E RR aa ou nn aa FF oh nn DD aa ou nn aa FF E DD oh FF aa kk E aa FF E FF aa DD ou E FF ih "
          "nn oh nn E",
    "ja": "ou aa DD aa nn aa PP E SS aa nn CH ih kk aa nn ou aa kk aa PP ou kk ih SS aa nn oh nn aa E DD E "
          "DD E nn CH aa oh oh RR ih DD aa",
}
VOWELS = {"aa", "E", "ih", "oh", "ou"}
ALIKE = [{"DD", "kk", "TH", "nn", "RR"}, {"CH", "SS"}, {"aa", "E"}, {"E", "ih"}, {"oh", "ou"}, {"aa", "oh"}]
GAP = -0.35


def similarity(left, right):
    if left == right:
        return 1
    if any(left in group and right in group for group in ALIKE):
        return 0.5
    if {left, right} <= {"PP", "DD", "kk"}:
        return 0.3
    return -1 if (left in VOWELS) != (right in VOWELS) else -0.4


def fit(found, expected):
    """Best alignment of two sequences, from about 0 for unrelated sounds to 1 for equal ones."""
    row = [index * GAP for index in range(len(expected) + 1)]
    for count, left in enumerate(found, 1):
        following = [count * GAP]
        for index, right in enumerate(expected, 1):
            following.append(max(row[index - 1] + similarity(left, right), row[index] + GAP,
                                 following[-1] + GAP))
        row = following
    return row[-1] / max(len(found), len(expected))


def main():
    with TemporaryDirectory(prefix="nt-visemes-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))
        (root / "assets/audio").mkdir(parents=True, exist_ok=True)
        for language in SOUNDS:
            audio = root / f"assets/audio/{language}.mp3"
            shutil.copyfile(source / f"tests/fixtures/speech/{language}.mp3", audio)
            (root / f"records/assets/voice-{language}.yaml").write_text(json.dumps({
                "id": f"voice-{language}", "label": language, "data": {
                    "kind": "audio", "source": {"type": "project-file",
                                                "path": f"assets/audio/{language}.mp3"},
                    "mimeType": "audio/mpeg", "extension": ".mp3",
                    "byteSize": audio.stat().st_size, "imageMetadata": None}}), encoding="utf-8")

        def draft(language):
            process = subprocess.run(
                [cli, "--no-daemon", "--json", "--project", root, "speech", "generate-visemes",
                 f"voice-{language}", "--dry-run"],
                capture_output=True, text=True, encoding="utf-8", timeout=120,
                env={**os.environ, "NOVELTEA_FFMPEG": str(ffmpeg)})
            assert process.returncode == 0, (language, process.stdout, process.stderr)
            return json.loads(process.stdout)["sidecar"]

        with ThreadPoolExecutor(3) as pool:
            drafts = dict(zip(SOUNDS, pool.map(draft, SOUNDS)))
            assert drafts == dict(zip(SOUNDS, pool.map(draft, SOUNDS))), "drafts must repeat exactly"

    own, others, best = [], [], []
    for language, sidecar in drafts.items():
        found = []
        for keyframe in sidecar["visemeTrack"]["keyframes"]:
            shape = max(keyframe["weights"], key=keyframe["weights"].get)
            if not found or found[-1] != shape:
                found.append(shape)
        spoken = [shape for shape in found if shape != "sil"]
        rate = len(spoken) / (sidecar["recording"]["durationMs"] / 1000)
        scores = {other: fit(spoken, sounds.split()) for other, sounds in SOUNDS.items()}
        print(language, f"{rate:.1f} shapes/s", {key: round(value, 2) for key, value in scores.items()})
        # Fewer shapes look frozen, and more look like a tremble.
        assert 4 <= rate <= 13, (language, rate)
        assert len(VOWELS & set(spoken)) >= 3, (language, spoken)
        own.append(scores.pop(language))
        others += scores.values()
        best.append(own[-1] > max(scores.values()))
    assert sum(best) >= 5, best
    assert sum(own) / len(own) > sum(others) / len(others) + 0.06, (own, others)
    print("Recorded speech gives usable viseme drafts")


if __name__ == "__main__":
    main()
