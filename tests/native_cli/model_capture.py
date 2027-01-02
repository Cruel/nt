#!/usr/bin/env python3
"""Continuous Capture of saved Model Assets and local files through the public CLI."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

from focused_render import decode_png
from procedural_vrm_fixtures import generate, glb, negative_avatar

SOURCE = Path(__file__).resolve().parents[1] / "projects/humanoid-character-reference"
SIZE = ("--width", 160, "--backend", "software")


# Stands in for the engine worker, to act between preparation and publishing.
WORKER = """#!{python}
import json, os, subprocess, sys, time
from pathlib import Path
Path({pid!r}).write_text(str(os.getpid()))
mode, request = os.environ["CAPTURE_TEST_MODE"], Path(sys.argv[2])
if mode == "bytes":
    value = json.loads(request.read_text())
    value["maxBytes"] = int(os.environ["CAPTURE_TEST_BYTES"])
    request.write_text(json.dumps(value))
status = subprocess.run([{worker!r}, *sys.argv[1:]]).returncode
if mode == "bytes":
    Path({pid!r}).write_text(str(len(list((request.parent / "frames").iterdir()))))
if mode == "drift":
    with open({source!r}, "a") as source:
        source.write("\\n# changed\\n")
if mode == "hang":
    Path({pid!r} + ".ready").touch()
    time.sleep(600)
sys.exit(status)
"""


ENCODER = """#!{python}
import os, sys, time
from pathlib import Path

target = Path(sys.argv[-1].removeprefix("file:"))
mode = os.environ["CAPTURE_ENCODER_MODE"]
with target.open("wb") as video:
    if mode == "oversize":
        video.truncate(4 * 1024**3)
        sys.exit(0)
    video.write(b"partial")
if mode == "fail":
    sys.exit(1)
if mode == "short":
    report = Path(sys.argv[sys.argv.index("-progress") + 1].removeprefix("file:"))
    report.write_text("frame=1\\nprogress=end\\n")
    sys.exit(0)
Path(os.environ["CAPTURE_ENCODER_PID"]).write_text(str(os.getpid()))
time.sleep(600)
"""


def command(cli, project, output, *args, asset="avatar"):
    return [str(cli), "--json", "--project", str(project), "capture", "model", asset,
            "--output-dir", str(output), *map(str, args)]


def capture(cli, project, output, *args, code=0, asset="avatar", env=None):
    result = subprocess.run(
        command(cli, project, output, *args, asset=asset),
        env={**os.environ, "NOVELTEA_NO_DAEMON": "1", **(env or {})}, capture_output=True,
        text=True, timeout=300)
    assert result.returncode == code and not result.stderr, (args, result.stdout, result.stderr)
    response = json.loads(result.stdout)
    assert response["success"] == (code == 0) and response["exitCode"] == code, response
    if code:
        assert response["diagnostics"][-1]["message"], response
        return response
    manifest = json.loads((output / "capture.json").read_text())
    assert manifest["schema"] == "noveltea.capture-manifest" and manifest["version"] == 1
    expected_files = {"capture.json", *(f["file"] for f in manifest["frames"])}
    if manifest["pose"] is not None:
        assert manifest["pose"] == "poses.jsonl", manifest
        assert response["capture"]["pose"] == str((output / "poses.jsonl").resolve()), response
        expected_files.add("poses.jsonl")
    else:
        assert "pose" not in response["capture"], response
    if "--video" in args:
        assert response["capture"]["video"] == str((output / "capture.webm").resolve()), response
        assert manifest["video"] == "capture.webm", manifest
        expected_keep = "--keep-frames" in args
        assert manifest["keepFrames"] is expected_keep, manifest
        assert response["capture"]["keepFrames"] is expected_keep, response
        expected_files.add("capture.webm")
        if expected_keep:
            assert len(manifest["frames"]) == manifest["frameCount"]
        else:
            assert manifest["frames"] == [], manifest
    else:
        assert "video" not in response["capture"], response
        assert "keepFrames" not in response["capture"], response
        assert len(manifest["frames"]) == manifest["frameCount"]
    assert {p.name for p in output.iterdir()} == expected_files
    for frame in manifest["frames"]:
        content = (output / frame["file"]).read_bytes()
        assert frame["sha256"] == "sha256:" + hashlib.sha256(content).hexdigest(), frame
    assert response["capture"]["frameCount"] == manifest["frameCount"]
    return manifest


def load_poses(output):
    lines = (output / "poses.jsonl").read_text().splitlines()
    records = [json.loads(line) for line in lines]
    for index, record in enumerate(records):
        assert record["schema"] == "noveltea.capture-pose" and record["version"] == 1
        assert record["frame"] == index
        assert record["units"] == "meters" and record["axes"] == "gltf"
        assert record["nodes"] and [n["index"] for n in record["nodes"]] == sorted(
            n["index"] for n in record["nodes"])
        for node in record["nodes"]:
            for space in ("local", "model"):
                transform = node[space]
                assert len(transform["matrix"]) == 16
                if transform["position"] is not None:
                    assert len(transform["position"]) == 3
                    assert len(transform["rotation"]) == 4
                    assert len(transform["scale"]) == 3
                else:
                    assert transform["rotation"] is None and transform["scale"] is None
    return records


def hashes(manifest):
    return [frame["sha256"] for frame in manifest["frames"]]


def contents(folder):
    return {p: p.read_bytes() for p in folder.rglob("*") if p.is_file()}


def replacement(cli, project, root, output, motion):
    """A rerun replaces the earlier capture, and every failure keeps it."""
    before = contents(output)
    private = root / "private"
    private.mkdir()
    pid, source = root / "worker.pid", project / "project.yaml"
    worker = root / "worker"
    worker.write_text(WORKER.format(
        python=sys.executable, pid=str(pid), source=str(source),
        worker=str(cli.parent / "noveltea-engine-worker")))
    worker.chmod(0o755)

    def env(mode):
        return {"NOVELTEA_ENGINE_WORKER": str(worker), "CAPTURE_TEST_MODE": mode,
                "TMPDIR": str(private), "NOVELTEA_NO_DAEMON": "1"}

    def kept(what):
        assert contents(output) == before, what
        assert not list(root.glob(".noveltea-render-*")), what
        assert not list(private.glob("noveltea-render-*")), what

    short = ("--duration-ms", 300, "--fps", 10, *SIZE)
    capture(cli, project, output, "--vrma", "motion:Missing", *SIZE, code=4, env=env("none"))
    kept("invalid input")
    # Room for one and a half frames of the same resting model.
    frame = (root / "empty/frame-000000.png").stat().st_size
    refused = capture(cli, project, output, *short, code=4,
                      env={**env("bytes"), "CAPTURE_TEST_BYTES": str(frame * 3 // 2)})
    assert refused["diagnostics"][-1]["code"] == "capture.size_limit", refused
    assert int(pid.read_text()) == 1, "A frame past the size limit was written"
    kept("output size")
    authored = source.read_bytes()
    drifted = capture(cli, project, output, *short, code=5, env=env("drift"))
    assert drifted["diagnostics"][-1]["code"] == "render.source_drift", drifted
    source.write_bytes(authored)
    kept("changed sources")

    ready = Path(str(pid) + ".ready")
    for code, extra in ((130, ()), (6, ("--timeout-ms", 20000))):
        ready.unlink(missing_ok=True)
        process = subprocess.Popen(command(cli, project, output, *short, *extra),
                                   env={**os.environ, **env("hang")}, stdout=subprocess.PIPE)
        end = time.monotonic() + 60
        while not ready.exists():
            assert time.monotonic() < end and process.poll() is None, "Capture did not start"
            time.sleep(0.02)
        if code == 130:
            process.send_signal(signal.SIGINT)
        process.communicate(timeout=60)
        assert process.returncode == code, (code, process.returncode)
        try:
            os.kill(int(pid.read_text()), 0)
            raise AssertionError("The worker outlived the capture")
        except ProcessLookupError:
            pass
        kept(f"exit {code}")

    # Folders that only look like ours, are links, or hold the Project are refused.
    manifest = (output / "capture.json").read_bytes()
    foreign, link = root / "foreign", root / "link"
    foreign.mkdir()
    (foreign / "notes.txt").write_text("mine")
    link.symlink_to(output)
    (root / "capture.json").write_bytes(manifest)
    for folder in (foreign, link, root):
        capture(cli, project, folder, *short, code=5)
    (root / "capture.json").unlink()
    (project / "capture.json").write_bytes(manifest)
    capture(cli, project, project, *short, code=5)
    (project / "capture.json").unlink()
    assert (foreign / "notes.txt").read_text() == "mine" and link.is_symlink()
    kept("refused folders")

    again = capture(cli, project, output, *short)
    assert len(again["frames"]) == 3
    assert not list(root.glob(".noveltea-render-*"))


def capture_controls(cli, project, root, motion):
    short = ("--duration-ms", 1, *SIZE)
    neutral = ("--springs", "neutral", "--dump-pose")
    exact = ("--camera-position", "0.7,1.4,3.5", "--camera-target", "0,0.9,0",
             "--camera-fov", 42)
    views = {"front": (0, 1), "back": (0, -1), "left": (1, 0), "right": (-1, 0),
             "three-quarter": (math.sqrt(.5), math.sqrt(.5))}
    cases = [
        *((view, "avatar", (*short, "--view", view)) for view in views),
        ("full-explicit", "avatar", (*short, "--framing", "full")),
        *((f"head-{view}", "avatar", (*short, "--framing", "head", "--view", view)) for view in views),
        ("head-margin", "avatar", (*short, "--framing", "head", "--margin", .25)),
        ("head-motion", "avatar", (*motion, "--duration-ms", 1001, "--fps", 10, *SIZE,
                                   "--framing", "head", "--view", "three-quarter")),
        ("head-plain", "plain", (*short, "--framing", "head")),
        ("margin", "avatar", (*short, "--margin", .25)),
        ("exact", "avatar", (*motion, "--duration-ms", 1001, "--fps", 10, *SIZE, *exact)),
        ("wind", "avatar", (*short, "--dump-pose", "--wind", "6,0,0")),
        ("calm", "avatar", (*short, "--dump-pose")),
        ("neutral-wind", "avatar", (*short, *neutral, "--wind", "6,0,0")),
        ("neutral-calm", "avatar", (*short, *neutral)),
        ("expression", "avatar", (*short, *neutral, "--expression", "happy=1",
                                  "--expression", "aa=0.25")),
        ("gaze", "bone-gaze", (*short, *neutral, "--gaze-target", "world:1,1.5,2")),
        ("gaze-none", "bone-gaze", (*short, *neutral, "--gaze-target", "none")),
        ("gaze-visible", "avatar", (*short, *neutral, "--gaze-target", "world:1,-0,2")),
    ]
    with ThreadPoolExecutor(3) as pool:
        jobs = {name: pool.submit(capture, cli, project, root / name, *args, asset=asset)
                for name, asset, args in cases}
        results = {name: job.result() for name, job in jobs.items()}

    def offset(camera):
        return [p - t for p, t in zip(camera["position"], camera["target"])]

    front = results["front"]["camera"]
    distance = math.dist(front["position"], front["target"])
    assert front["framing"] == "full"
    assert results["full-explicit"]["camera"] == front
    assert hashes(results["full-explicit"]) == hashes(results["front"])
    for view, (x, z) in views.items():
        camera = results[view]["camera"]
        assert camera["mode"] == "automatic" and camera["framing"] == "full" and camera["view"] == view
        assert camera["target"] == front["target"]
        assert all(math.isclose(got, want, abs_tol=1e-6)
                   for got, want in zip(offset(camera), (x * distance, 0, z * distance))), camera
    assert len({hashes(results[view])[0] for view in views}) == len(views)
    margin = results["margin"]["camera"]
    assert margin["margin"] == .25 and math.isclose(offset(margin)[2], 1.25 * distance)

    head_front = results["head-front"]["camera"]
    head_distance = math.dist(head_front["position"], head_front["target"])
    assert head_front["mode"] == "automatic" and head_front["framing"] == "head"
    assert head_front["verticalFovDeg"] == 35
    assert head_front["target"] != front["target"]
    assert abs(head_front["target"][0]) < abs(front["target"][0]), (head_front, front)
    assert 0 < head_distance < distance, (head_distance, distance)
    assert 0 < head_front["near"] < head_front["far"]
    assert hashes(results["head-front"]) != hashes(results["front"])
    for view, (x, z) in views.items():
        camera = results[f"head-{view}"]["camera"]
        assert camera["mode"] == "automatic" and camera["framing"] == "head" and camera["view"] == view
        assert camera["target"] == head_front["target"]
        assert camera["verticalFovDeg"] == 35
        assert all(math.isclose(got, want, abs_tol=1e-6)
                   for got, want in zip(offset(camera), (x * head_distance, 0, z * head_distance))), camera
    assert len({hashes(results[f"head-{view}"])[0] for view in views}) == len(views)
    head_margin = results["head-margin"]["camera"]
    assert head_margin["framing"] == "head" and head_margin["margin"] == .25
    assert math.isclose(offset(head_margin)[2], 1.25 * head_distance)
    assert 0 < head_margin["near"] < head_margin["far"]
    head_motion = results["head-motion"]
    assert head_motion["camera"]["framing"] == "head" and head_motion["camera"]["view"] == "three-quarter"
    assert len(set(hashes(head_motion))) > 1
    head_plain = results["head-plain"]["camera"]
    assert head_plain["mode"] == "automatic" and head_plain["framing"] == "head"
    assert head_plain["verticalFovDeg"] == 35
    assert 0 < head_plain["near"] < head_plain["far"]
    assert math.dist(head_plain["position"], head_plain["target"]) > 0

    shot = results["exact"]
    camera = shot["camera"]
    assert camera["mode"] == "exact" and camera["verticalFovDeg"] == 42
    assert math.dist(camera["target"], (0, .9, 0)) < 1e-6
    assert math.dist(camera["position"], (.7, 1.4, 3.5)) < 1e-6
    assert camera["rotationDeg"][2] == 0 and 0 < camera["near"] < camera["far"]

    def screen_x(frame):
        width, height, rgba = decode_png(root / "exact" / frame["file"])
        background = rgba[:4]
        columns = [i % width for i in range(width * height)
                   if rgba[4 * i:4 * i + 4] != background]
        assert columns, f"No visible avatar in {frame['file']}"
        return (min(columns) + max(columns)) / 2

    # The fixture translates toward +X while the camera holds its original shot.
    assert screen_x(shot["frames"][-1]) > screen_x(shot["frames"][0]) + 1

    def nodes(name):
        return {node["name"]: node for node in load_poses(root / name)[0]["nodes"]}

    assert results["wind"]["simulation"]["wind"] == [6, 0, 0]
    assert nodes("wind")["hair"]["local"] != nodes("calm")["hair"]["local"]
    assert nodes("neutral-wind") == nodes("neutral-calm")
    assert hashes(results["neutral-wind"]) == hashes(results["neutral-calm"])
    assert results["expression"]["expressions"] == {"happy": 1, "aa": .25}
    assert hashes(results["expression"]) != hashes(results["neutral-calm"])
    assert results["gaze"]["gazeTarget"] == "world:1,1.5,2"
    assert nodes("gaze")["leftEye"]["local"] != nodes("gaze-none")["leftEye"]["local"]
    assert hashes(results["gaze-visible"]) != hashes(results["neutral-calm"])

    for args, code in (
        ((*exact, "--framing", "head"), 2),
        ((*exact, "--framing", "full"), 2),
        (("--framing", "shoulders"), 2),
        ((*exact, "--view", "front"), 2),
        ((*exact, "--margin", 0), 2),
        (exact[:-2], 2),
        (("--camera-position", "0,0,0", "--camera-target", "0,0,0", "--camera-fov", 50), 2),
        (("--wind", "1,nan,3"), 2),
        (("--expression", "happy=1.5"), 2),
        (("--expression", "unknown=0.5"), 4),
    ):
        output = root / "refused-controls"
        capture(cli, project, output, *short, *args, code=code)
        assert not output.exists(), args
def video_capture(cli, project, root, output):
    private = root / "video % scratch"
    private.mkdir()
    env = {"TMPDIR": str(private), "NOVELTEA_NO_DAEMON": "1"}
    short = ("--duration-ms", 250, "--fps", 24, "--width", 161, "--backend", "software", "--video")
    install = cli.parent.parent if cli.parent.name == "bin" else cli.parent
    bundled = install / "tools/ffmpeg/bin/ffmpeg"
    ffmpeg = os.environ.get("NOVELTEA_FFMPEG")
    if not ffmpeg and not bundled.is_file():
        ffmpeg = shutil.which("ffmpeg")
    ffprobe = shutil.which("ffprobe")
    capture(cli, project, root / "keep-without-video", "--duration-ms", 100, "--keep-frames",
            *SIZE, code=2)
    if (ffmpeg or bundled.is_file()) and ffprobe:
        video_output = root / "video"
        video_env = {**env, "NOVELTEA_FFMPEG": str(Path(ffmpeg).resolve())} if ffmpeg else env
        manifest = capture(cli, project, video_output, *short, "--dump-pose", env=video_env)
        assert manifest["frames"] == [] and manifest["frameCount"] == 6
        video = video_output / "capture.webm"
        metadata = json.loads(subprocess.check_output([
            ffprobe, "-v", "error", "-count_frames", "-show_entries",
            "stream=codec_name,width,height,r_frame_rate,nb_read_frames:format=format_name,duration",
            "-of", "json", str(video)], text=True, timeout=30))
        stream, = metadata["streams"]
        assert stream["codec_name"] == "vp9" and "webm" in metadata["format"]["format_name"]
        assert (stream["width"], stream["height"]) == (manifest["width"], manifest["height"])
        frames = manifest["frameCount"]
        assert int(stream["nb_read_frames"]) == frames
        assert Fraction(stream["r_frame_rate"]) == manifest["fps"]
        assert abs(float(metadata["format"]["duration"]) - frames / manifest["fps"]) <= 0.001

        kept_output = root / "video-kept"
        kept_manifest = capture(cli, project, kept_output, *short, "--keep-frames", env=video_env)
        assert len(kept_manifest["frames"]) == kept_manifest["frameCount"] == 6
    else:
        print("Skipping WebM metadata check because FFmpeg or ffprobe is unavailable.")

    before = contents(output)

    def kept():
        assert contents(output) == before
        assert not list(root.glob(".noveltea-render-*"))
        assert not list(private.iterdir())

    encoder, pid = root / "encoder", root / "encoder.pid"
    encoder.write_text(ENCODER.format(python=sys.executable))
    encoder.chmod(0o755)
    for path, mode, code, diagnostic in (
        (root / "missing-ffmpeg", "fail", 6, "capture.ffmpeg"),
        ("ffmpeg", "fail", 6, "capture.ffmpeg"),
        (encoder, "fail", 6, "capture.ffmpeg"),
        (encoder, "oversize", 4, "capture.size_limit"),
        (encoder, "short", 4, "capture.size_limit"),
    ):
        failure = capture(cli, project, output, *short, code=code,
                          env={**env, "NOVELTEA_FFMPEG": str(path), "CAPTURE_ENCODER_MODE": mode})
        assert failure["diagnostics"][-1]["code"] == diagnostic, failure
        kept()

    for code, extra, diagnostic in (
        (130, (), "render.interrupted"),
        (6, ("--timeout-ms", 15000), "render.timeout"),
    ):
        pid.unlink(missing_ok=True)
        with subprocess.Popen(
            command(cli, project, output, *short, *extra),
            env={**os.environ, **env, "NOVELTEA_FFMPEG": str(encoder),
                 "CAPTURE_ENCODER_MODE": "hang", "CAPTURE_ENCODER_PID": str(pid)},
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        ) as process:
            try:
                end = time.monotonic() + 60
                while not pid.exists() or not pid.read_text():
                    assert time.monotonic() < end and process.poll() is None, "Encoder did not start"
                    time.sleep(0.02)
                if code == 130:
                    process.send_signal(signal.SIGINT)
                stdout, stderr = process.communicate(timeout=30)
                assert process.returncode == code and not stderr, (stdout, stderr)
                assert json.loads(stdout)["diagnostics"][-1]["code"] == diagnostic, stdout
                try:
                    os.kill(int(pid.read_text()), 0)
                    raise AssertionError("The encoder outlived the capture")
                except ProcessLookupError:
                    pass
            finally:
                if process.poll() is None:
                    process.terminate()
        kept()


def local_files(cli, project, root, expected):
    """Local .vrm and .vrma files, with and without a Project around them."""
    models = project / "assets/models"
    empty = root / "local"
    empty.mkdir()
    avatar, motion = empty / "my avatar.vrm", empty / "turn:left.vrma"
    shutil.copy(models / "reference.vrm", avatar)
    shutil.copy(models / "reference.vrma", motion)
    (empty / "legacy.vrm").write_bytes(glb(*negative_avatar("legacy")))
    (empty / "broken.vrm").write_bytes(b"not a model")
    shutil.copy(models / "plain.glb", empty / "plain.vrm")
    shutil.copy(models / "reference.vrm", empty / "avatar.vrma")
    # A folder that looks like an Asset ID is still an Asset ID without a separator.
    (empty / "avatar").mkdir()
    before = contents(empty)

    def run(avatar, output, *args, cwd=empty, code=0, env=None):
        # Its own empty TMPDIR shows anything the capture leaves behind.
        private = Path(tempfile.mkdtemp(prefix="local-private-", dir=root))
        result = subprocess.run(
            [str(cli), "--json", "capture", "model", str(avatar), "--output-dir", str(output),
             *map(str, (*args, *SIZE))], cwd=cwd, capture_output=True, text=True, timeout=300,
            env={**os.environ, "NOVELTEA_NO_DAEMON": "1", "TMPDIR": str(private), **(env or {})})
        assert result.returncode == code and not result.stderr, (args, result.stdout, result.stderr)
        assert not list(private.iterdir()), (args, list(private.iterdir()))
        response = json.loads(result.stdout)
        if code:
            assert not response["success"] and response["exitCode"] == code, response
            return response["diagnostics"][-1]["message"]
        return json.loads((Path(cwd) / output / "capture.json").read_text())

    clip = ("--fps", 10, "--springs", "neutral")
    own = root / "own"
    short = ("--duration-ms", 200, *clip)
    with ThreadPoolExecutor(3) as pool:
        jobs = (
            pool.submit(run, "./my avatar.vrm", own, "--vrma", "./turn:left.vrma:Retarget", *clip),
            pool.submit(run, "avatar", root / "mixed", "--vrma", f"{motion}:Retarget", *short,
                        cwd=project),
            pool.submit(run, avatar, root / "borrowed", "--vrma", "motion:Retarget", *short,
                        cwd=project))
        alone, mixed, borrowed = (job.result() for job in jobs)
    # The same files give the same pictures as the imported Assets.
    assert hashes(alone) == expected
    assert alone["model"]["file"] == "my avatar.vrm" and "assetId" not in alone["model"], alone
    assert alone["clip"]["file"] == "turn:left.vrma" and alone["clip"]["name"] == "Retarget", alone
    assert alone["model"]["sourceRevision"] == (
        "sha256:" + hashlib.sha256(avatar.read_bytes()).hexdigest()), alone
    assert alone["sources"] == {}, alone

    # Either side may come from the Project. Without a separator, .vrm alone makes it a path.
    assert mixed["model"]["assetId"] == "avatar" and mixed["clip"]["file"] == motion.name, mixed
    assert "records/assets/avatar.yaml" in mixed["sources"], mixed
    assert hashes(mixed) == expected[:2]
    assert borrowed["model"]["file"] == avatar.name, borrowed
    assert borrowed["clip"]["assetId"] == "motion" and hashes(borrowed) == expected[:2], borrowed
    # Settings around a local avatar are not read, so a broken Project does not matter.
    settings = project / "project.yaml"
    authored = settings.read_bytes()
    settings.write_text("broken: [")
    rested = run(avatar, root / "rested", "--duration-ms", 100, *clip, cwd=project)
    settings.write_bytes(authored)
    assert rested["clip"] is None and len(rested["frames"]) == 1, rested

    refused = root / "refused-local"
    rest = ("--duration-ms", 200)

    def refuse(case):
        code, source, args, named = case
        message = run(source, refused, *args, code=code)
        assert named in message and not refused.exists(), (case, message)

    cases = (
        (3, "avatar", rest, "'avatar' needs a Project"),
        (3, avatar.name, (*rest, "--vrma", "motion"), "'motion' needs a Project"),
        (2, "./plain.glb", rest, "./plain.glb"),
        (2, "turn.vrma", rest, "turn.vrma"),
        (2, avatar.name, ("--vrma", "./plain.glb"), "./plain.glb"),
        (4, "missing.vrm", rest, "missing.vrm"),
        (4, "broken.vrm", rest, "broken.vrm"),
        (4, "plain.vrm", rest, "plain.vrm"),
        (4, "legacy.vrm", rest, "legacy.vrm"),
        (4, avatar.name, ("--vrma", "avatar.vrma"), "avatar.vrma"),
        (4, avatar.name, ("--vrma", "./turn:left.vrma:Missing"), "Missing"),
    )
    with ThreadPoolExecutor(3) as pool:
        list(pool.map(refuse, cases))
    # Replacing a folder must not delete the input inside it.
    (empty / "capture.json").write_bytes((own / "capture.json").read_bytes())
    run(avatar, empty, *rest, cwd=root, code=5)
    (empty / "capture.json").unlink()

    # A file that changes meanwhile is detected, and the earlier capture stays.
    kept = contents(own)
    for changed in (avatar, motion):
        worker, original = root / "local-worker", changed.read_bytes()
        worker.write_text(WORKER.format(
            python=sys.executable, pid=str(root / "local.pid"), source=str(changed),
            worker=str(cli.parent / "noveltea-engine-worker")))
        worker.chmod(0o755)
        message = run(avatar, own, "--vrma", motion, *short, code=5,
                      env={"NOVELTEA_ENGINE_WORKER": str(worker), "CAPTURE_TEST_MODE": "drift"})
        assert changed.name in message and contents(own) == kept, message
        changed.write_bytes(original)
    assert contents(empty) == before, "A local capture changed or added files"


def review_regressions(cli, project, root):
    """Regressions for local clip-free capture, gaze/scene/shear poses, and sub-ms durations."""
    import struct
    from procedural_vrm_fixtures import reference_animation, reference_bone_avatar

    local_dir = root / "reg-local"
    local_dir.mkdir()
    local_vrm = local_dir / "avatar.vrm"
    shutil.copyfile(project / "assets/models/reference.vrm", local_vrm)

    # Local capture without a clip must not dereference an empty VRMA selector.
    empty_out = root / "reg-local-noclip"
    no_clip = subprocess.run(
        [str(cli), "--json", "capture", "model", str(local_vrm), "--duration-ms", "100",
         "--width", "128", "--backend", "software", "--output-dir", str(empty_out)],
        cwd=local_dir, env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=120)
    assert no_clip.returncode == 0 and not no_clip.stderr, (no_clip.stdout, no_clip.stderr)
    assert json.loads(no_clip.stdout)["success"] is True

    # Standalone MToon previews receive the default neutral lighting rig;
    # authored stages with no lights remain dark/unlit.
    def foreground_mean_rgb(png_path):
        _, _, rgba = decode_png(png_path)
        background = rgba[:4]
        pixels = [rgba[4 * i:4 * i + 4] for i in range(len(rgba) // 4)
                  if rgba[4 * i:4 * i + 4] != background]
        assert pixels, f"Expected non-empty foreground in {png_path}"
        return tuple(sum(p[c] for p in pixels) / len(pixels) for c in range(3))

    empty_manifest = json.loads((empty_out / "capture.json").read_text())
    capture_rgb = foreground_mean_rgb(empty_out / empty_manifest["frames"][0]["file"])
    # reference.vrm has a pure-red 1x1 base texture with baseColorFactor (0.8, 0.4, 0.2).
    assert capture_rgb[0] > 150 and capture_rgb[0] > capture_rgb[1] >= capture_rgb[2], capture_rgb

    rendered_model = root / "reg-render-model.png"
    render_proc = subprocess.run(
        [str(cli), "--json", "--project", str(project), "render", "model", "avatar",
         "--output", str(rendered_model), "--width", "128", "--backend", "software"],
        cwd=local_dir, env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=120)
    assert render_proc.returncode == 0 and not render_proc.stderr, (
        render_proc.stdout, render_proc.stderr)
    render_rgb = foreground_mean_rgb(rendered_model)
    assert render_rgb[0] > 150 and render_rgb[0] > render_rgb[1] >= render_rgb[2], render_rgb
    assert abs(render_rgb[0] - capture_rgb[0]) < 10, (render_rgb, capture_rgb)

    unlit_project = root / "reg-unlit-stage"
    shutil.copytree(project, unlit_project, ignore=shutil.ignore_patterns(".noveltea"))
    (unlit_project / "records/stages/no-lights.yaml").write_text(
        """id: no-lights
label: Unlit stage without lights
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {position: [0.5, 1.5, 3.0]}
      camera: {projection: perspective-3d, fovDeg: 50, near: 0.05, far: 100}
    - id: avatar
      model: {asset: avatar}
  outputs:
    - camera: {compositionInstances: [], terminal: [camera]}
      target: {kind: viewport}
""",
        encoding="utf-8",
    )
    unlit_stage = root / "reg-unlit-stage.png"
    stage_proc = subprocess.run(
        [str(cli), "--json", "--project", str(unlit_project), "render", "stage", "no-lights",
         "--output", str(unlit_stage), "--width", "128", "--backend", "software"],
        cwd=local_dir, env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=120)
    assert stage_proc.returncode == 0 and not stage_proc.stderr, (
        stage_proc.stdout, stage_proc.stderr)
    unlit_rgb = foreground_mean_rgb(unlit_stage)
    # reference.vrm has matcap/rim with rimLightingMixFactor=0.5, so zero lights leaves only ~61 red.
    assert max(unlit_rgb) < 80 and render_rgb[0] - unlit_rgb[0] > 120, (unlit_rgb, render_rgb)

    # Helper to load/save a procedural GLB fixture with targeted mutations.
    def read_glb(path):
        raw = path.read_bytes()
        jlen = struct.unpack_from("<I", raw, 12)[0]
        doc = json.loads(raw[20:20 + jlen].decode("utf-8"))
        bstart = 20 + jlen
        blen = struct.unpack_from("<I", raw, bstart)[0]
        return doc, bytearray(raw[bstart + 8:bstart + 8 + blen])

    # Bone-gaze: camera target matches world target at the exact camera position in both PNG and pose.
    gaze_dir = root / "reg-gaze"
    gaze_dir.mkdir()
    gaze_vrm = gaze_dir / "bone-gaze.vrm"
    gaze_doc, gaze_buf = reference_bone_avatar()
    gaze_vrm.write_bytes(glb(gaze_doc, bytearray(gaze_buf)))
    cam_args = ("--camera-position", "1,1.5,2", "--camera-target", "0,1.2,0", "--camera-fov", "40",
                "--duration-ms", "100", "--fps", "10", "--width", "128", "--backend", "software",
                "--dump-pose")
    gaze_results = {}
    for label, target in (("camera", "camera"), ("world", "world:1,1.5,2"), ("none", "none")):
        out = root / f"reg-gaze-{label}"
        proc = subprocess.run(
            [str(cli), "--json", "capture", "model", str(gaze_vrm), *cam_args,
             "--gaze-target", target, "--output-dir", str(out)],
            cwd=gaze_dir, env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
            capture_output=True, text=True, timeout=120)
        assert proc.returncode == 0 and not proc.stderr, (label, proc.stdout, proc.stderr)
        manifest = json.loads((out / "capture.json").read_text())
        head = next(n for n in load_poses(out)[0]["nodes"] if n["name"] == "head")
        gaze_results[label] = (manifest["frames"][0]["sha256"], head["local"]["matrix"])
    assert gaze_results["camera"][0] == gaze_results["world"][0]
    for a, b in zip(gaze_results["camera"][1], gaze_results["world"][1]):
        assert abs(a - b) < 1e-5, (gaze_results["camera"][1], gaze_results["world"][1])
    assert any(abs(a - b) > 1e-4 for a, b in zip(gaze_results["camera"][1], gaze_results["none"][1]))

    # Unvisited node outside the selected scene is still exported, and shear exports matrix with null TRS.
    extra_doc, extra_buf = read_glb(local_vrm)
    extra_doc["nodes"].append({"name": "orphanNode", "translation": [0.25, 0.5, 0.0]})
    parent_idx = len(extra_doc["nodes"])
    child_idx = parent_idx + 1
    s = math.sin(math.pi / 8.0)
    c = math.cos(math.pi / 8.0)
    extra_doc["nodes"].append({"name": "shearParent", "scale": [2.0, 1.0, 1.0], "children": [child_idx]})
    extra_doc["nodes"].append({"name": "shearChild", "rotation": [0.0, 0.0, s, c]})
    extra_doc["scenes"][0]["nodes"].append(parent_idx)
    extra_vrm = local_dir / "extra-shear.vrm"
    extra_vrm.write_bytes(glb(extra_doc, extra_buf))
    extra_out = root / "reg-extra-shear"
    proc = subprocess.run(
        [str(cli), "--json", "capture", "model", str(extra_vrm), "--duration-ms", "100",
         "--fps", "10", "--width", "128", "--backend", "software", "--dump-pose",
         "--output-dir", str(extra_out)],
        cwd=local_dir, env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=120)
    assert proc.returncode == 0 and not proc.stderr, (proc.stdout, proc.stderr)
    exported = load_poses(extra_out)[0]["nodes"]
    assert len(exported) == len(extra_doc["nodes"]), (len(exported), len(extra_doc["nodes"]))
    by_name = {n["name"]: n for n in exported}
    assert "orphanNode" in by_name
    assert by_name["shearChild"]["model"]["position"] is None
    assert by_name["shearChild"]["model"]["rotation"] is None
    assert by_name["shearChild"]["model"]["scale"] is None
    assert len(by_name["shearChild"]["model"]["matrix"]) == 16

    # Sub-millisecond clip duration (1.00025 s) + 1.0 s settle at 10 fps => 21 frames ending at 2.0 s.
    vrma_doc, vrma_buf = reference_animation()
    vrma_buf = bytearray(vrma_buf)
    acc_idx = vrma_doc["animations"][0]["samplers"][0]["input"]
    acc = vrma_doc["accessors"][acc_idx]
    bv = vrma_doc["bufferViews"][acc["bufferView"]]
    off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    last_off = off + (acc["count"] - 1) * 4
    struct.pack_into("<f", vrma_buf, last_off, 1.00025)
    acc["max"] = [1.00025]
    subms_vrma = local_dir / "subms.vrma"
    subms_vrma.write_bytes(glb(vrma_doc, vrma_buf))
    subms_out = root / "reg-subms"
    proc = subprocess.run(
        [str(cli), "--json", "capture", "model", str(local_vrm), "--vrma", str(subms_vrma),
         "--fps", "10", "--width", "128", "--backend", "software", "--output-dir", str(subms_out)],
        cwd=local_dir, env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=120)
    assert proc.returncode == 0 and not proc.stderr, (proc.stdout, proc.stderr)
    subms_manifest = json.loads((subms_out / "capture.json").read_text())
    assert len(subms_manifest["frames"]) == 21, len(subms_manifest["frames"])
    assert abs(subms_manifest["frames"][-1]["timeMs"] - 2000.0) < 1e-9
    assert subms_manifest["durationMs"] > subms_manifest["frames"][-1]["timeMs"], subms_manifest["durationMs"]
    assert "durationSeconds" not in subms_manifest["clip"]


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
                        "long": (*motion, "--duration-ms", 5000, "--dump-pose", *SIZE),
                        "slow": (*tenth, "--dump-pose"),
                        "fast": (*motion, "--fps", 60, "--duration-ms", 1000, "--dump-pose", *SIZE),
                        "neutral": (*tenth, "--springs", "neutral", "--dump-pose"),
                        "cold": (*tenth, "--springs", "neutral", "--warmup-ms", 0),
                        "looped": (*tenth, "--springs", "neutral", "--loop"),
                        "looped_live": (*tenth, "--loop", "--dump-pose"),
                        "empty": ("--duration-ms", 100, *SIZE),
                    }.items()}
            done = {name: job.result() for name, job in jobs.items()}

        # Evenly spaced times start at zero and exclude the endpoint.
        long = done["long"]
        assert len(long["frames"]) == 150
        assert [f["tick"] for f in long["frames"]] == [4 * i for i in range(150)]
        assert all(abs(f["timeMs"] - i * 1000 / 30) < 1e-9 for i, f in enumerate(long["frames"]))
        assert long["simulation"] == {
            "ticksPerSecond": 120, "warmupTicks": 120, "springs": "live", "wind": [0, 0, 0]}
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

        # Pose dump invariants: schema, matching times across 10/60 fps, springs and looping.
        long_poses = load_poses(root / "long")
        slow_poses = load_poses(root / "slow")
        fast_poses = load_poses(root / "fast")
        neutral_poses = load_poses(root / "neutral")
        looped_live_poses = load_poses(root / "looped_live")
        assert len(long_poses) == 150
        assert len(slow_poses) == 20 and len(fast_poses) == 60
        for i in range(10):
            assert slow_poses[i]["tick"] == fast_poses[i * 6]["tick"]
            assert slow_poses[i]["nodes"] == fast_poses[i * 6]["nodes"], (
                f"Pose mismatch between 10 fps and 60 fps at frame {i}")
        # Node identifiers are stable across captures of the same avatar.
        node_ids = [(n["index"], n["name"], n["parent"]) for n in long_poses[0]["nodes"]]
        assert node_ids == [(n["index"], n["name"], n["parent"]) for n in slow_poses[0]["nodes"]]
        hair_index = next(n["index"] for n in long_poses[0]["nodes"] if n["name"] == "hair")
        hair_rot = lambda poses, i: next(
            n for n in poses[i]["nodes"] if n["index"] == hair_index)["local"]["rotation"]
        # After the 1 s clip stops, live springs keep moving and then settle.
        max_delta = lambda a, b: max(abs(x - y) for x, y in zip(a, b))
        post_stop_delta = max_delta(hair_rot(long_poses, 30), hair_rot(long_poses, 33))
        settled_delta = max_delta(hair_rot(long_poses, -1), hair_rot(long_poses, -15))
        assert post_stop_delta > 1e-6, f"Live springs stopped immediately ({post_stop_delta})"
        assert settled_delta < 1e-6 and settled_delta < post_stop_delta, (
            f"Live springs did not settle ({settled_delta} vs {post_stop_delta})")
        # Neutral springs hold steady after the clip stops and differ from live springs.
        assert hair_rot(neutral_poses, 11) != hair_rot(slow_poses, 11)
        assert len({tuple(hair_rot(neutral_poses, i)) for i in range(10, 20)}) == 1
        # Looping with live springs does not reset spring state at the loop boundary.
        assert looped_live_poses[10]["nodes"] != looped_live_poses[0]["nodes"]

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
        capture_controls(cli, project, root, motion)
        local_files(cli, project, root, still)
        replacement(cli, project, root, root / "long", motion)
        video_capture(cli, project, root, root / "long")
        review_regressions(cli, project, root)
        capture(cli, project, project / "assets/frames", *motion, *SIZE, code=5)
        assert not list(root.glob(".noveltea-render-*"))

        after = {p: p.read_bytes() for p in project.rglob("*")
                 if p.is_file() and ".noveltea" not in p.relative_to(project).parts}
        assert after == authored, "Capture changed the Project"
    print("Continuous Capture passed.")


if __name__ == "__main__":
    main()
