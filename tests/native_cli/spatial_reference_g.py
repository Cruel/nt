"""Fixture G: canonical authored VN player-loop and independent icon pixels.

Run against the installed CLI with its sibling worker/system assets. All
formatting, playback and render operations run in a disposable project copy.
"""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from focused_render import authored_files, decode_png, GREEN, RED


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    cli, source = args.cli.resolve(), args.source.resolve()
    fixture = source / "tests/projects/spatial-reference-g"
    with tempfile.TemporaryDirectory(prefix="nt-reference-g-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(fixture, root, ignore=shutil.ignore_patterns(".noveltea"))
        before = authored_files(root)
        env = {**os.environ, "NOVELTEA_NO_DAEMON": "1", "LIBGL_ALWAYS_SOFTWARE": "1"}

        def invoke(*command, **kwargs):
            process = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root),
                 *map(str, command)], env=env, capture_output=True, text=True,
                timeout=120, **kwargs)
            assert process.returncode == 0 and not process.stderr, (
                command, process.returncode, process.stdout[-10000:], process.stderr)
            response = json.loads(process.stdout)
            assert response["success"] and response["exitCode"] == 0, response
            return response

        assert not invoke("validate")["diagnostics"]
        assert invoke("fmt", "--check", "--strip-defaults")["changed"] == 0
        assert invoke("fmt", "--strip-defaults")["changed"] == 0
        assert authored_files(root) == before, "Canonical fixture changed under fmt"

        first = invoke("test", "run", "player-loop")["native"]["report"]
        assert first["passed"], first
        second = invoke("test", "run", "player-loop")["native"]["report"]
        assert first == second, "Identical authored player-loop replay diverged"
        assert all(step["handled"] and not step["diagnostics"] for step in first["steps"])
        assert sum(step.get("stepsApplied", 0) for step in first["steps"]) == 2
        ui = invoke("test", "run", "dialogue-window-ui")["native"]["report"]
        assert ui["passed"], ui
        print("Fixture G: canonical fmt, deterministic semantic replay, Profile progress, "
              "Quicksave, Rollback/Rollforward and owner-scoped audio passed.", flush=True)

        output = Path(temp) / "frame.png"

        def frame(kind, id_, time, *extra):
            invoke("render", kind, id_, "--output", output, "--backend", "software",
                   "--width", "640", "--time-ms", time, *extra)
            width, height, rgba = decode_png(output)
            assert width == 640 and height > 0
            return rgba

        for stage, color in (("canvas", RED), ("world", GREEN)):
            hidden, partial, full, repeated = (
                frame("stage", stage, time) for time in (0, 500, 1000, 500))
            assert partial == repeated, (stage, "scrub replay diverged")
            positions = [i for i in range(0, len(full), 4)
                         if full[i:i + 3] == bytes(color) and full[i + 3] == 255]
            assert len(positions) >= 100, (stage, "full icon not drawn", len(positions))
            assert all(hidden[i:i + 3] != full[i:i + 3] for i in positions), (
                stage, "unrevealed icon visible")
            fractional = sum(hidden[i:i + 3] != partial[i:i + 3] != full[i:i + 3]
                             for i in positions)
            assert fractional >= len(positions) // 2, (
                stage, "missing fractional reveal", fractional, len(positions))

        sample = frame("text-style", "icon", 1000, "--sample", "[icon=red]")
        assert sum(sample[i:i + 3] == bytes(RED) for i in range(0, len(sample), 4)) >= 100
        assert authored_files(root) == before, "Test/render mutated authored source"
        print("Fixture G: Canvas, World and Text Style icon pixels and random-access scrub passed.",
              flush=True)


if __name__ == "__main__":
    main()
