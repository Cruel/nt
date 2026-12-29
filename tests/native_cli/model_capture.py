#!/usr/bin/env python3
"""Continuous Capture of a saved Model Asset through the public CLI."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from procedural_vrm_fixtures import generate

SOURCE = Path(__file__).resolve().parents[1] / "projects/humanoid-character-reference"
SIZE = ("--width", 160, "--backend", "software")


def capture(cli, project, output, *args, code=0, asset="avatar"):
    result = subprocess.run(
        [str(cli), "--json", "--project", str(project), "capture", "model", asset,
         "--output-dir", str(output), *map(str, args)],
        env={**os.environ, "NOVELTEA_NO_DAEMON": "1"}, capture_output=True, text=True, timeout=300)
    assert result.returncode == code and not result.stderr, (args, result.stdout, result.stderr)
    response = json.loads(result.stdout)
    assert response["success"] == (code == 0) and response["exitCode"] == code, response
    if code:
        assert response["diagnostics"][-1]["message"], response
        return response
    manifest = json.loads((output / "capture.json").read_text())
    assert manifest["schema"] == "noveltea.capture-manifest" and manifest["version"] == 1
    assert {p.name for p in output.iterdir()} == {
        "capture.json", *(f["file"] for f in manifest["frames"])}
    for frame in manifest["frames"]:
        content = (output / frame["file"]).read_bytes()
        assert frame["sha256"] == "sha256:" + hashlib.sha256(content).hexdigest(), frame
    assert response["capture"]["frameCount"] == len(manifest["frames"])
    return manifest


def hashes(manifest):
    return [frame["sha256"] for frame in manifest["frames"]]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", type=Path, required=True)
    cli = parser.parse_args().cli.resolve()
    with tempfile.TemporaryDirectory(prefix="noveltea-capture-test-") as temporary:
        root = Path(temporary).resolve()
        project = root / "project"
        shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
            ".noveltea", "*.vrm", "*.vrma", "*.glb"))
        generate(project / "assets/models", reference=True)
        authored = {p: p.read_bytes() for p in project.rglob("*") if p.is_file()}
        motion = ("--vrma", "motion:Retarget")

        (root / "empty").mkdir()
        tenth = (*motion, "--fps", 10, *SIZE)
        # Each capture has its own worker and output, so they can overlap.
        with ThreadPoolExecutor(3) as pool:
            jobs = {name: pool.submit(capture, cli, project, root / name, *args)
                    for name, args in {
                        "long": (*motion, "--duration-ms", 5000, *SIZE),
                        "slow": tenth,
                        "neutral": (*tenth, "--springs", "neutral"),
                        "cold": (*tenth, "--springs", "neutral", "--warmup-ms", 0),
                        "looped": (*tenth, "--springs", "neutral", "--loop"),
                        "empty": ("--duration-ms", 100, *SIZE),
                    }.items()}
            done = {name: job.result() for name, job in jobs.items()}

        # Evenly spaced times start at zero and exclude the endpoint.
        long = done["long"]
        assert len(long["frames"]) == 150
        assert [f["tick"] for f in long["frames"]] == [4 * i for i in range(150)]
        assert all(abs(f["timeMs"] - i * 1000 / 30) < 1e-9 for i, f in enumerate(long["frames"]))
        assert long["simulation"] == {"ticksPerSecond": 120, "warmupTicks": 120, "springs": "live"}
        assert long["clip"]["name"] == "Retarget" and long["clip"]["durationMs"] == 1000
        # The one-second clip moves, then holds its last pose while the springs settle.
        live = hashes(long)
        assert len(set(live[:30])) == 30 and live[30] != live[29]
        assert len(set(live[-15:])) == 1, "Springs did not settle"

        # The default duration is the clip plus one second. A moment does not depend on fps.
        assert done["slow"]["durationMs"] == 2000 and len(done["slow"]["frames"]) == 20
        slow, still = hashes(done["slow"]), hashes(done["neutral"])
        assert slow == live[:60:3]
        assert still[11] != slow[11], "Live springs match neutral springs"
        assert len(set(still[10:])) == 1, "Neutral springs moved after the clip ended"
        # Frame zero is the clip at time zero, whatever the warmup was.
        assert hashes(done["cold"]) == still
        assert hashes(done["looped"])[11:20] == still[1:10]
        # Without a clip the model rests. An empty folder is accepted.
        assert done["empty"]["clip"] is None and len(done["empty"]["frames"]) == 3

        refused = root / "refused"
        for code, asset, args in (
            (2, "avatar", ()),
            (2, "avatar", ("--duration-ms", 1000, "--fps", 25)),
            (2, "avatar", ("--duration-ms", 60001)),
            (2, "avatar", ("--duration-ms", 1000, "--width", 1921)),
            (2, "avatar", ("--duration-ms", 1000, "--loop")),
            (4, "avatar", ("--duration-ms", 60000, "--fps", 120)),
            (4, "avatar", ("--vrma", "motion:Missing")),
            (4, "missing", ("--duration-ms", 1000)),
            (6, "avatar", ("--duration-ms", 60000, "--timeout-ms", 1500, *SIZE)),
        ):
            capture(cli, project, refused, *args, code=code, asset=asset)
            assert not refused.exists(), args
        before = {p: p.read_bytes() for p in (root / "long").iterdir()}
        capture(cli, project, root / "long", *motion, *SIZE, code=5)
        capture(cli, project, project / "assets/frames", *motion, *SIZE, code=5)
        assert before == {p: p.read_bytes() for p in (root / "long").iterdir()}
        assert not list(root.glob(".noveltea-render-*"))

        after = {p: p.read_bytes() for p in project.rglob("*")
                 if p.is_file() and ".noveltea" not in p.relative_to(project).parts}
        assert after == authored, "Capture changed the Project"
    print("Continuous Capture passed.")


if __name__ == "__main__":
    main()
