#!/usr/bin/env python3
"""Avatar Review (`noveltea review`) behavioral tests through the public CLI."""
import argparse
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

from focused_render import decode_png
from procedural_vrm_fixtures import (
    accessor,
    avatar,
    generate,
    glb,
    negative_avatar,
    reference_avatar,
    rig,
)

SOURCE = Path(__file__).resolve().parents[1] / "projects/humanoid-character-reference"
STILL_FILES = {
    "front": "still-front.png",
    "back": "still-back.png",
    "left": "still-left.png",
    "right": "still-right.png",
    "three-quarter": "still-three-quarter.png",
}
BUILTIN_MOTION_IDS = ["head-turn-stop", "body-turn-stop", "idle", "walk", "sprint"]
EXPECTED_EXPRESSIONS = [
    ("neutral", "neutral"),
    ("happy", "emotions"),
    ("angry", "emotions"),
    ("sad", "emotions"),
    ("relaxed", "emotions"),
    ("surprised", "emotions"),
    ("aa", "vowels"),
    ("ih", "vowels"),
    ("ou", "vowels"),
    ("ee", "vowels"),
    ("oh", "vowels"),
    ("blink", "blinks"),
    ("blinkLeft", "blinks"),
    ("blinkRight", "blinks"),
]


def ffmpeg_env(cli):
    install = cli.parent.parent if cli.parent.name == "bin" else cli.parent
    bundled = install / "tools/ffmpeg/bin/ffmpeg"
    if bundled.is_file():
        return {}
    selected = os.environ.get("NOVELTEA_FFMPEG") or shutil.which("ffmpeg")
    return {"NOVELTEA_FFMPEG": str(Path(selected).resolve())} if selected else {}


def run_cli(cli, args, *, cwd=None, json_mode=True, env=None, code=0, timeout=600):
    full = [str(cli)]
    if json_mode:
        full.append("--json")
    full.extend(map(str, args))
    merged = {**os.environ, "NOVELTEA_NO_DAEMON": "1", **ffmpeg_env(cli), **(env or {})}
    result = subprocess.run(
        full,
        cwd=str(cwd) if cwd else None,
        env=merged,
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    assert result.returncode == code, (full, result.returncode, result.stdout, result.stderr)
    if json_mode:
        assert not result.stderr, (full, result.stderr)
        payload = json.loads(result.stdout)
        assert payload["success"] == (code == 0) and payload["exitCode"] == code, payload
        if code:
            assert payload["diagnostics"][-1]["message"], payload
        return payload
    return result.stdout


def extract_embedded_json(html):
    match = re.search(
        r'<script id="noveltea-review-data" type="application/json">(.*?)</script>',
        html,
        re.DOTALL,
    )
    assert match, "index.html is missing the embedded review data script tag"
    return json.loads(match.group(1))


def build_travel_vrma(path, *, distance_x=2.0, distance_z=1.5, bob_y=0.12, duration=0.5):
    """Build a valid VRMA 1.0 clip whose hips travel horizontally while bobbing vertically."""
    nodes, humanoid = rig()
    bones = humanoid["humanBones"]
    doc = {
        "asset": {"version": "2.0", "generator": "noveltea-test"},
        "nodes": nodes,
        "extensionsUsed": ["VRMC_vrm_animation"],
        "extensions": {
            "VRMC_vrm_animation": {
                "specVersion": "1.0",
                "humanoid": humanoid,
            }
        },
    }
    data = bytearray()
    times = [0.0, duration * 0.5, duration]
    hips_node = bones["hips"]["node"]
    rest = nodes[hips_node]["translation"]
    positions = [
        rest[0], rest[1], rest[2],
        rest[0] + distance_x * 0.5, rest[1] + bob_y, rest[2] + distance_z * 0.5,
        rest[0] + distance_x, rest[1], rest[2] + distance_z,
    ]
    input_acc = accessor(doc, data, times, "SCALAR", len(times), min=[times[0]], max=[times[-1]])
    output_acc = accessor(doc, data, positions, "VEC3", len(times))
    doc["animations"] = [
        {
            "name": "ForwardTravel",
            "samplers": [{"input": input_acc, "output": output_acc, "interpolation": "LINEAR"}],
            "channels": [{"sampler": 0, "target": {"node": hips_node, "path": "translation"}}],
        }
    ]
    doc["buffers"] = [{"byteLength": len(data)}]
    raw = glb(doc, data)
    path.write_bytes(raw)
    return raw


def check_webm(path, *, width, height, fps, frame_count):
    ffprobe = shutil.which("ffprobe")
    if not ffprobe:
        return
    metadata = json.loads(
        subprocess.check_output(
            [
                ffprobe,
                "-v",
                "error",
                "-count_frames",
                "-show_entries",
                "stream=codec_name,width,height,r_frame_rate,nb_read_frames:format=format_name,duration",
                "-of",
                "json",
                str(path),
            ],
            text=True,
            timeout=30,
        )
    )
    (stream,) = metadata["streams"]
    assert stream["codec_name"] == "vp9" and "webm" in metadata["format"]["format_name"], metadata
    assert (stream["width"], stream["height"]) == (width, height), stream
    assert int(stream["nb_read_frames"]) == frame_count, (path, stream, frame_count)
    assert Fraction(stream["r_frame_rate"]) == fps, stream
    assert abs(float(metadata["format"]["duration"]) - frame_count / fps) <= 0.002, metadata


def verify_review_folder(
    avatar_dir,
    *,
    width,
    height,
    expected_skipped=None,
    expected_springs_skipped=False,
    expected_custom_count=0,
    keep_frames=False,
):
    manifest = json.loads((avatar_dir / "review.json").read_text(encoding="utf-8"))
    assert manifest["schema"] == "noveltea.avatar-review"
    assert manifest["version"] == 1
    assert manifest["preset"] == "humanoid-review"
    assert manifest["width"] == width and manifest["height"] == height
    assert manifest["keepFrames"] is keep_frames
    assert any("forward travel" in note.lower() for note in manifest["notes"]), manifest["notes"]

    turntable = manifest["turntable"]
    assert turntable["file"] == "turntable.webm"
    assert turntable["durationMs"] == 4000
    assert turntable["fps"] == 30
    assert turntable["frameCount"] == 120
    assert len(turntable["orbitTarget"]) == 3
    assert (avatar_dir / "turntable.webm").is_file()

    movements = manifest["movements"]
    assert [m["id"] for m in movements[: len(BUILTIN_MOTION_IDS)]] == BUILTIN_MOTION_IDS
    for m in movements[: len(BUILTIN_MOTION_IDS)]:
        assert m["source"] == "built-in"
        assert m["view"] == "three-quarter"
        assert m["hipsHorizontalLocked"] is True
        assert (avatar_dir / m["file"]).is_file()
    custom = movements[len(BUILTIN_MOTION_IDS) :]
    assert len(custom) == expected_custom_count, custom
    for m in custom:
        assert m["source"] == "custom"
        assert m["view"] == "three-quarter"
        assert m["hipsHorizontalLocked"] is True
        assert (avatar_dir / m["file"]).is_file()

    expected_files = {
        "review.json",
        "index.html",
        "expressions.png",
        "turntable.webm",
        *STILL_FILES.values(),
        *(m["file"] for m in movements),
    }
    if keep_frames:
        expected_files.add("frames")
    actual_files = {p.name for p in avatar_dir.iterdir()}
    assert actual_files == expected_files, (actual_files, expected_files)

    if keep_frames:
        tt_frames = list((avatar_dir / turntable["framesDir"]).glob("frame-*.png"))
        assert len(tt_frames) == turntable["frameCount"], len(tt_frames)
        for m in movements:
            m_frames = list((avatar_dir / m["framesDir"]).glob("frame-*.png"))
            assert len(m_frames) == m["frameCount"], (m["id"], len(m_frames))
    else:
        assert "framesDir" not in turntable
        for m in movements:
            assert "framesDir" not in m
        assert not (avatar_dir / "frames").exists()

    stills = manifest["stills"]
    assert [s["view"] for s in stills] == list(STILL_FILES.keys())
    for still in stills:
        assert still["file"] == STILL_FILES[still["view"]]
        raw = (avatar_dir / still["file"]).read_bytes()
        assert still["sha256"] == "sha256:" + hashlib.sha256(raw).hexdigest()
        w, h, _ = decode_png(avatar_dir / still["file"])
        assert (w, h) == (still["width"], still["height"])
        assert w <= width and h <= height

    sheet = manifest["expressionSheet"]
    assert sheet["file"] == "expressions.png"
    sheet_raw = (avatar_dir / "expressions.png").read_bytes()
    assert sheet["sha256"] == "sha256:" + hashlib.sha256(sheet_raw).hexdigest()
    sw, sh, _ = decode_png(avatar_dir / "expressions.png")
    assert (sw, sh) == (sheet["width"], sheet["height"])

    items = [(i["name"], i["group"]) for i in sheet["items"]]
    assert items == EXPECTED_EXPRESSIONS, items

    skipped_exprs = {s["name"] for s in manifest["skipped"] if s["kind"] == "expression"}
    if expected_skipped is not None:
        assert skipped_exprs == expected_skipped, (skipped_exprs, expected_skipped)
    skipped_springs = [s for s in manifest["skipped"] if s["kind"] == "springs"]
    assert bool(skipped_springs) == expected_springs_skipped, manifest["skipped"]
    for item in manifest["skipped"]:
        assert item["reason"], item

    html = (avatar_dir / "index.html").read_text(encoding="utf-8")
    embedded = extract_embedded_json(html)
    assert embedded == manifest, "Embedded HTML JSON does not match review.json"
    assert "Content-Security-Policy" in html
    assert "default-src 'none'" in html
    return manifest, html


def verify_worker_invariants(cli, vrm_path, travel_vrma, tmp):
    """Check turntable spring invariance and hips horizontal lock directly through the worker."""
    worker = cli.parent / "noveltea-engine-worker"
    if not worker.is_file():
        worker = cli.parent.parent / "noveltea-engine-worker"
    assert worker.is_file(), worker
    prep_out = tmp / "prep-cap"
    run_cli(
        cli,
        [
            "capture",
            "model",
            vrm_path,
            "--vrma",
            travel_vrma,
            "--duration-ms",
            500,
            "--fps",
            30,
            "--warmup-ms",
            200,
            "--width",
            160,
            "--height",
            160,
            "--backend",
            "software",
            "--dump-pose",
            "--output-dir",
            prep_out,
        ],
    )
    cap_manifest = json.loads((prep_out / "capture.json").read_text(encoding="utf-8"))
    cap_poses = [
        json.loads(line)
        for line in (prep_out / "poses.jsonl").read_text(encoding="utf-8").splitlines()
    ]
    cap_hips = [next(n for n in rec["nodes"] if n["name"] == "hips") for rec in cap_poses]
    cap_dx = max(abs(h["model"]["position"][0] - cap_hips[0]["model"]["position"][0]) for h in cap_hips)
    cap_dz = max(abs(h["model"]["position"][2] - cap_hips[0]["model"]["position"][2]) for h in cap_hips)
    assert cap_dx > 1.5 and cap_dz > 1.0, (cap_dx, cap_dz)

    # Reuse the CLI's own preparation output directory for exact worker A/B comparisons.
    project = tmp / "worker-proj"
    shutil.copytree(SOURCE, project)
    generate(project / "assets/models", reference=True)
    shutil.copyfile(vrm_path, project / "assets/models/reference.vrm")
    shutil.copyfile(travel_vrma, project / "assets/models/travel.vrma")
    assets_rec = project / "records/assets"
    (assets_rec / "travel.yaml").write_text(
        "id: travel\n"
        "label: Travel\n"
        "data:\n"
        "  kind: model\n"
        "  source: {type: project-file, path: assets/models/travel.vrma}\n"
        "  mimeType: model/gltf-binary\n"
        "  extension: .vrma\n"
        "  imageMetadata: null\n",
        encoding="utf-8",
    )

    def run_prepared_worker(name, *, vrma=None, orbit_target=None, lock_hips=False):
        staging = Path(tempfile.mkdtemp(prefix="noveltea-render-"))
        try:
            ctrl_dir = Path(tempfile.mkdtemp(prefix="noveltea-render-"))
            try:
                args = [
                    "capture",
                    "model",
                    "avatar",
                    "--output-dir",
                    "unused.png",
                    "--backend",
                    "software",
                    "--timeout-ms",
                    "120000",
                    "--width",
                    "160",
                    "--height",
                    "160",
                    "--duration-ms",
                    "500",
                    "--fps",
                    "30",
                    "--warmup-ms",
                    "200",
                    "--springs",
                    "live",
                    "--view",
                    "front",
                    "--dump-pose",
                ]
                if vrma:
                    args.extend(["--vrma", vrma])
                ctrl = ctrl_dir / "control.json"
                ctrl.write_text(
                    json.dumps(
                        {
                            "root": str(project.resolve()),
                            "staging": str(staging.resolve()),
                            "arguments": args,
                            "inputs": {},
                            "inputsPath": None,
                            "inputsDigest": "",
                            "local": None,
                            "proof": None,
                        }
                    ),
                    encoding="utf-8",
                )
                subprocess.run([str(cli), "__render-preparation", str(ctrl)], check=True, timeout=60)
            finally:
                shutil.rmtree(ctrl_dir, ignore_errors=True)
            plan = json.loads((staging / "preparation.json").read_text(encoding="utf-8"))
            assert plan["exitCode"] == 0, plan
            req = plan["request"]
            req["lockHipsHorizontal"] = lock_hips
            req["orbitTarget"] = orbit_target
            req_path = staging / "request.json"
            resp_path = staging / "response.json"
            req_path.write_text(json.dumps(req), encoding="utf-8")
            proc = subprocess.run(
                [str(worker), "--render", str(req_path), str(resp_path)],
                capture_output=True,
                text=True,
                timeout=120,
            )
            assert proc.returncode == 0, (name, proc.returncode, proc.stdout, proc.stderr)
            resp = json.loads(resp_path.read_text(encoding="utf-8"))
            assert resp["ok"] is True, resp
            poses = [
                json.loads(line)
                for line in (staging / "poses.jsonl").read_text(encoding="utf-8").splitlines()
            ]
            return poses, resp["frames"]
        finally:
            shutil.rmtree(staging, ignore_errors=True)

    # Hips lock check: XZ stays fixed at rest while Y bob matches unlocked capture.
    locked_poses, _ = run_prepared_worker("locked", vrma="travel", lock_hips=True)
    unlocked_poses, _ = run_prepared_worker("unlocked", vrma="travel", lock_hips=False)
    for lp, up in zip(locked_poses, unlocked_poses):
        lh = next(n for n in lp["nodes"] if n["name"] == "hips")["model"]["position"]
        uh = next(n for n in up["nodes"] if n["name"] == "hips")["model"]["position"]
        lh0 = next(n for n in locked_poses[0]["nodes"] if n["name"] == "hips")["model"]["position"]
        assert abs(lh[0] - lh0[0]) < 1e-5 and abs(lh[2] - lh0[2]) < 1e-5, (lh, lh0)
        assert abs(lh[1] - uh[1]) < 1e-5, (lh, uh)

    # Turntable invariance check: orbiting camera leaves every node & spring pose identical to still camera.
    target = cap_manifest["camera"]["target"]
    still_poses, still_hashes = run_prepared_worker("still", orbit_target=None)
    orbit_poses, orbit_hashes = run_prepared_worker("orbit", orbit_target=target)
    assert len(still_poses) == len(orbit_poses)
    for sp, op in zip(still_poses, orbit_poses):
        assert len(sp["nodes"]) == len(op["nodes"])
        for sn, on in zip(sp["nodes"], op["nodes"]):
            assert sn["index"] == on["index"] and sn["name"] == on["name"]
            for space in ("local", "model"):
                for key in ("position", "rotation", "scale"):
                    for a, b in zip(sn[space][key], on[space][key]):
                        assert math.isclose(a, b, rel_tol=0.0, abs_tol=1e-6), (
                            sn["name"],
                            space,
                            key,
                            a,
                            b,
                        )
    # Confirm camera actually orbited (frame 0 matches still, later frames differ).
    assert orbit_hashes[0] == still_hashes[0]
    assert len(set(orbit_hashes)) > 1, orbit_hashes


def verify_batch_review(cli, vrm_path, travel_vrma, tmp, empty, expected_skipped):
    # 1. Collision refusal before any work or output dir creation.
    dir_a = tmp / "dir-a"
    dir_b = tmp / "dir-b"
    dir_a.mkdir()
    dir_b.mkdir()
    same_a = dir_a / "twin.vrm"
    same_b = dir_b / "twin.vrm"
    upper_a = dir_a / "Twin.vrm"
    shutil.copyfile(vrm_path, same_a)
    shutil.copyfile(vrm_path, same_b)
    shutil.copyfile(vrm_path, upper_a)

    no_create = tmp / "should-not-exist"
    dup1 = run_cli(cli, ["review", same_a, same_b, "--output-dir", no_create], cwd=empty, code=2)
    assert "twin" in dup1["diagnostics"][-1]["message"], dup1
    assert not no_create.exists(), "Collision check must run before creating output folder"

    dup2 = run_cli(cli, ["review", same_a, upper_a, "--output-dir", no_create], cwd=empty, code=2)
    assert "twin" in dup2["diagnostics"][-1]["message"].lower(), dup2
    assert not no_create.exists()

    dup3 = run_cli(cli, ["review", same_a, "twin", "--output-dir", no_create], cwd=empty, code=2)
    assert "twin" in dup3["diagnostics"][-1]["message"].lower(), dup3
    assert not no_create.exists()

    run_cli(cli, ["review", "--output-dir", no_create], cwd=empty, code=2)
    assert not no_create.exists()

    # 2. Mixed batch without --output-dir: valid avatar with skipped expressions, valid reference
    #    avatar with HTML-special name, invalid avatar, and shared --motion.
    alpha_vrm = tmp / "alpha.vrm"
    shutil.copyfile(vrm_path, alpha_vrm)

    beta_doc, beta_data = reference_avatar()
    beta_doc["extensions"]["VRMC_vrm"]["meta"]["name"] = "Beta <Reference>"
    beta_vrm = tmp / "beta.vrm"
    beta_vrm.write_bytes(glb(beta_doc, bytearray(beta_data)))

    broken_vrm = tmp / "broken-batch.vrm"
    broken_vrm.write_bytes(b"corrupt vrm data")

    # Unrelated folder with a plain index.html is refused before any avatar runs.
    unrelated_html = tmp / "unrelated-html"
    unrelated_html.mkdir()
    (unrelated_html / "index.html").write_text("<html><body>someone else</body></html>")
    run_cli(
        cli,
        ["review", alpha_vrm, beta_vrm, "--output-dir", unrelated_html],
        cwd=empty,
        code=5,
    )
    assert (unrelated_html / "index.html").read_text() == "<html><body>someone else</body></html>"

    # Reserved batch comparison page name and Unicode case-folded folder collisions exit 2.
    reserved_vrm = tmp / "index.html.vrm"
    reserved_vrm.write_bytes(vrm_path.read_bytes())
    run_cli(cli, ["review", reserved_vrm, alpha_vrm], cwd=empty, code=2)
    upper_dir = tmp / "unicode-upper"
    lower_dir = tmp / "unicode-lower"
    upper_dir.mkdir()
    lower_dir.mkdir()
    upper_vrm = upper_dir / "Ä.vrm"
    lower_vrm = lower_dir / "ä.vrm"
    upper_vrm.write_bytes(vrm_path.read_bytes())
    lower_vrm.write_bytes(vrm_path.read_bytes())
    run_cli(cli, ["review", upper_vrm, lower_vrm], cwd=empty, code=2)
    for left_name, right_name in (("\u212a.vrm", "k.vrm"), ("\u01c4.vrm", "\u01c6.vrm")):
        left_vrm = upper_dir / left_name
        right_vrm = lower_dir / right_name
        left_vrm.write_bytes(vrm_path.read_bytes())
        right_vrm.write_bytes(vrm_path.read_bytes())
        run_cli(cli, ["review", left_vrm, right_vrm], cwd=empty, code=2)

    # Symlink ancestors and Project shaders/support/.git folders and reserved root files are
    # refused with exit 5 without creating them.
    real_parent = tmp / "real-parent"
    real_parent.mkdir()
    sym_parent = tmp / "sym-parent"
    sym_parent.symlink_to(real_parent)
    run_cli(cli, ["review", alpha_vrm, "--output-dir", sym_parent / "out"], cwd=empty, code=5)
    guard_proj = tmp / "guard-proj"
    shutil.copytree(SOURCE, guard_proj)
    (guard_proj / "shaders").mkdir(exist_ok=True)
    run_cli(
        cli,
        ["--project", guard_proj, "review", alpha_vrm, "--output-dir", guard_proj / "shaders" / "out"],
        cwd=empty,
        code=5,
    )
    assert not (guard_proj / "shaders" / "out").exists()
    for reserved_file in ("typography.yaml", "traits.yaml", "editor.yaml"):
        target = guard_proj / reserved_file
        if target.exists():
            target.unlink()
        run_cli(
            cli,
            ["--project", guard_proj, "review", alpha_vrm, "--output-dir", target],
            cwd=empty,
            code=5,
        )
        assert not target.exists(), f"Should not create reserved path {reserved_file}"

    # Completely failed batch with no prior page reports page=null and omits comparison page text.
    empty_failed_out = tmp / "failed-no-page"
    failed_no_page = run_cli(
        cli,
        ["review", tmp / "missing-a.vrm", tmp / "missing-b.vrm", "--output-dir", empty_failed_out],
        cwd=empty,
        code=4,
    )
    assert failed_no_page["review"]["page"] is None, failed_no_page["review"]
    failed_no_page_text = subprocess.run(
        [str(cli), "review", str(tmp / "missing-a.vrm"), str(tmp / "missing-b.vrm"),
         "--output-dir", str(empty_failed_out)],
        cwd=str(empty), env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=60,
    )
    assert failed_no_page_text.returncode == 4
    assert "Comparison page:" not in failed_no_page_text.stderr
    assert "Comparison page:" not in failed_no_page_text.stdout

    # Completely failed batch preserves an existing recognized comparison page byte-for-byte
    # and identifies it as preserved rather than newly generated.
    prev_batch = tmp / "prev-batch"
    prev_batch.mkdir()
    prev_index = prev_batch / "index.html"
    prev_bytes = "<!--noveltea-batch-review--><html><body>previous</body></html>"
    prev_index.write_text(prev_bytes, encoding="utf-8")
    failed_prev = run_cli(
        cli,
        ["review", tmp / "missing-a.vrm", tmp / "missing-b.vrm", "--output-dir", prev_batch],
        cwd=empty,
        code=4,
    )
    assert prev_index.read_text(encoding="utf-8") == prev_bytes
    assert failed_prev["review"]["page"] is None, failed_prev["review"]
    failed_prev_text = subprocess.run(
        [str(cli), "review", str(tmp / "missing-a.vrm"), str(tmp / "missing-b.vrm"),
         "--output-dir", str(prev_batch)],
        cwd=str(empty), env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
        capture_output=True, text=True, timeout=60,
    )
    assert failed_prev_text.returncode == 4
    combined_prev = failed_prev_text.stdout + failed_prev_text.stderr
    assert "Previous comparison page preserved:" in combined_prev, combined_prev

    # Review warnings from worker fallback propagate into review.json and index.html,
    # deleting traits.yaml during a Project review fails with exit 5 source drift,
    # interrupted cleanup never removes a replacement file at a renamed output path,
    # and batch index publication refuses to overwrite an unrelated index.html added mid-run.
    real_worker = cli.parent / "noveltea-engine-worker"
    if real_worker.is_file():
        fb_dir = tmp / "fallback-check"
        fb_dir.mkdir()
        swap_out = tmp / "swap-cleanup-out"
        swap_moved = tmp / "swap-cleanup-moved"
        swap_wrapper = fb_dir / "swap-worker"
        swap_wrapper.write_text(
            f"#!{sys.executable}\n"
            "import os, signal, subprocess, sys, time\n"
            "from pathlib import Path\n"
            f"out = Path({str(swap_out)!r})\n"
            f"moved = Path({str(swap_moved)!r})\n"
            "if out.is_dir() and not moved.exists():\n"
            "    out.rename(moved)\n"
            "    out.write_text('keep-me', encoding='utf-8')\n"
            "    os.kill(os.getppid(), signal.SIGINT)\n"
            "    time.sleep(5)\n"
            "sys.exit(1)\n",
            encoding="utf-8",
        )
        swap_wrapper.chmod(0o755)
        run_cli(
            cli,
            ["review", vrm_path, "--output-dir", swap_out, "--width", 160,
             "--height", 160, "--backend", "software"],
            env={**os.environ, "NOVELTEA_ENGINE_WORKER": str(swap_wrapper)},
            code=130,
        )
        assert swap_out.is_file() and swap_out.read_text(encoding="utf-8") == "keep-me"

        hijack_out = tmp / "hijack-index-out"
        hijack_out.mkdir()
        hijack_flag = fb_dir / "hijack-done"
        hijack_wrapper = fb_dir / "hijack-worker"
        hijack_wrapper.write_text(
            f"#!{sys.executable}\n"
            "import subprocess, sys\n"
            "from pathlib import Path\n"
            f"flag = Path({str(hijack_flag)!r})\n"
            f"index = Path({str(hijack_out / 'index.html')!r})\n"
            f"rc = subprocess.run([{str(real_worker)!r}, *sys.argv[1:]]).returncode\n"
            "if not flag.exists():\n"
            "    flag.touch()\n"
            "    index.write_text('<html><body>unrelated</body></html>', encoding='utf-8')\n"
            "sys.exit(rc)\n",
            encoding="utf-8",
        )
        hijack_wrapper.chmod(0o755)
        run_cli(
            cli,
            ["review", alpha_vrm, beta_vrm, "--output-dir", hijack_out, "--width", 160,
             "--height", 160, "--backend", "software"],
            env={**os.environ, "NOVELTEA_ENGINE_WORKER": str(hijack_wrapper)},
            code=5,
        )
        assert (hijack_out / "index.html").read_text(encoding="utf-8") == "<html><body>unrelated</body></html>"

        fb_flag = fb_dir / "failed-once"
        fb_wrapper = fb_dir / "worker"
        fb_wrapper.write_text(
            f"#!{sys.executable}\n"
            "import json, subprocess, sys\n"
            "from pathlib import Path\n"
            f"flag = Path({str(fb_flag)!r})\n"
            "req = json.loads(Path(sys.argv[2]).read_text())\n"
            "if req.get('backend') == 'auto' and not flag.exists():\n"
            "    flag.touch()\n"
            "    resp = {'schema': 'noveltea.engine-render-response', 'version': 1,\n"
            "            'requestId': req['requestId'], 'ok': False, 'exitCode': 6,\n"
            "            'renderer': None, 'diagnostics': [{'code': 'render.graphics_init_failed',\n"
            "            'path': '/', 'severity': 'error', 'message': 'simulated init failure'}]}\n"
            "    Path(sys.argv[3]).write_text(json.dumps(resp))\n"
            "    sys.exit(1)\n"
            f"sys.exit(subprocess.run([{str(real_worker)!r}, *sys.argv[1:]]).returncode)\n",
            encoding="utf-8",
        )
        fb_wrapper.chmod(0o755)
        fb_out = tmp / "fallback-out"
        fb_res = run_cli(
            cli,
            ["review", vrm_path, "--output-dir", fb_out, "--width", 160,
             "--height", 160, "--backend", "auto"],
            env={**os.environ, "NOVELTEA_ENGINE_WORKER": str(fb_wrapper)},
        )
        assert fb_res["review"]["warningCount"] >= 2, fb_res
        fb_manifest = json.loads((fb_out / "sample" / "review.json").read_text())
        fb_codes = [w["code"] for w in fb_manifest["warnings"]]
        assert "render.software_fallback" in fb_codes, fb_codes
        assert "render.software_fallback" in (fb_out / "sample" / "index.html").read_text()

        drift_proj = tmp / "drift-proj"
        shutil.copytree(SOURCE, drift_proj)
        generate(drift_proj / "assets/models", reference=True)
        drift_flag = fb_dir / "removed-traits"
        drift_wrapper = fb_dir / "drift-worker"
        drift_wrapper.write_text(
            f"#!{sys.executable}\n"
            "import subprocess, sys\n"
            "from pathlib import Path\n"
            f"flag = Path({str(drift_flag)!r})\n"
            f"traits = Path({str(drift_proj / 'traits.yaml')!r})\n"
            "if not flag.exists() and traits.exists():\n"
            "    flag.touch()\n"
            "    traits.unlink()\n"
            f"sys.exit(subprocess.run([{str(real_worker)!r}, *sys.argv[1:]]).returncode)\n",
            encoding="utf-8",
        )
        drift_wrapper.chmod(0o755)
        drift_out = tmp / "drift-out"
        run_cli(
            cli,
            ["--project", drift_proj, "review", "avatar", "--output-dir", drift_out,
             "--width", 160, "--height", 160, "--backend", "software"],
            env={**os.environ, "NOVELTEA_ENGINE_WORKER": str(drift_wrapper)},
            code=5,
        )
        assert not (drift_out / "avatar").exists()

    temp_batch_root = None
    try:
        batch_res = run_cli(
            cli,
            [
                "review",
                alpha_vrm,
                broken_vrm,
                beta_vrm,
                "--motion",
                travel_vrma,
                "--width",
                160,
                "--height",
                160,
                "--backend",
                "software",
            ],
            cwd=empty,
            code=4,
        )
        assert "broken-batch.vrm" in batch_res["diagnostics"][-1]["message"], batch_res
        batch_info = batch_res["review"]
        assert batch_info["mode"] == "batch"
        assert batch_info["temporary"] is True
        assert batch_info["interrupted"] is False
        assert batch_info["avatarCount"] == 3
        assert batch_info["succeededCount"] == 2
        assert batch_info["failedCount"] == 1
        batch_out = Path(batch_info["output"])
        temp_batch_root = batch_out
        assert Path(batch_info["page"]) == batch_out / "index.html"

        by_folder = {entry["folder"]: entry for entry in batch_info["avatars"]}
        assert set(by_folder.keys()) == {"alpha", "broken-batch", "beta"}
        assert by_folder["alpha"]["success"] is True and by_folder["alpha"]["status"] == "ok"
        assert by_folder["alpha"]["exitCode"] == 0
        assert Path(by_folder["alpha"]["avatarDir"]) == batch_out / "alpha"
        assert by_folder["beta"]["success"] is True and by_folder["beta"]["status"] == "ok"
        assert by_folder["beta"]["exitCode"] == 0
        assert Path(by_folder["beta"]["avatarDir"]) == batch_out / "beta"
        assert by_folder["broken-batch"]["success"] is False
        assert by_folder["broken-batch"]["status"] == "failed"
        assert by_folder["broken-batch"]["exitCode"] == 4
        assert Path(by_folder["broken-batch"]["avatarDir"]) == batch_out / "broken-batch"

        verify_review_folder(
            batch_out / "alpha",
            width=160,
            height=160,
            expected_skipped=expected_skipped,
            expected_custom_count=1,
        )
        verify_review_folder(
            batch_out / "beta",
            width=160,
            height=160,
            expected_custom_count=1,
        )
        assert not (batch_out / "broken-batch").exists()

        index_html = (batch_out / "index.html").read_text(encoding="utf-8")
        assert "<!--noveltea-batch-review-->" in index_html
        assert "Beta <Reference>" not in index_html
        embedded = extract_embedded_json(index_html)
        assert embedded["kind"] == "batch"
        assert embedded["interrupted"] is False
        embedded_by_folder = {a["folder"]: a for a in embedded["avatars"]}
        assert embedded_by_folder["alpha"]["status"] == "ok"
        assert len(embedded_by_folder["alpha"]["review"]["skipped"]) == len(expected_skipped)
        assert embedded_by_folder["beta"]["status"] == "ok"
        assert embedded_by_folder["beta"]["displayName"] == "Beta <Reference>"
        assert embedded_by_folder["broken-batch"]["status"] == "failed"
        assert "broken-batch.vrm" in embedded_by_folder["broken-batch"]["error"]["message"]

        # 3. Re-running into an existing batch folder recognizes the top-level index.html.
        rerun = run_cli(
            cli,
            [
                "review",
                alpha_vrm,
                broken_vrm,
                "--output-dir",
                batch_out,
                "--width",
                160,
                "--height",
                160,
                "--backend",
                "software",
            ],
            cwd=empty,
            code=4,
        )
        assert rerun["review"]["temporary"] is False
        assert rerun["review"]["succeededCount"] == 1
        assert rerun["review"]["failedCount"] == 1
    finally:
        if temp_batch_root is not None:
            shutil.rmtree(temp_batch_root, ignore_errors=True)

    # 4. Interrupting a batch keeps earlier completed results and leaves no processes behind.
    if os.name == "posix":
        int_out = tmp / "interrupted-batch"
        env = {**os.environ, "NOVELTEA_NO_DAEMON": "1", **ffmpeg_env(cli)}
        proc = subprocess.Popen(
            [
                str(cli),
                "--json",
                "review",
                str(alpha_vrm),
                str(beta_vrm),
                "--output-dir",
                str(int_out),
                "--width",
                "160",
                "--height",
                "160",
                "--backend",
                "software",
            ],
            cwd=str(empty),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            start_new_session=True,
        )
        alpha_manifest = int_out / "alpha" / "review.json"
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            if alpha_manifest.is_file() and proc.poll() is None:
                # Give beta a moment to launch its worker so we interrupt an active second avatar.
                time.sleep(0.5)
                os.kill(proc.pid, signal.SIGTERM)
                break
            if proc.poll() is not None:
                break
            time.sleep(0.1)
        stdout, stderr = proc.communicate(timeout=60)
        assert proc.returncode == 130, (proc.returncode, stdout, stderr)
        assert not stderr, stderr
        payload = json.loads(stdout)
        assert payload["success"] is False and payload["exitCode"] == 130, payload
        assert payload["review"]["interrupted"] is True, payload
        assert payload["review"]["succeededCount"] == 1, payload
        verify_review_folder(
            int_out / "alpha",
            width=160,
            height=160,
            expected_skipped=expected_skipped,
        )
        int_html = (int_out / "index.html").read_text(encoding="utf-8")
        int_data = extract_embedded_json(int_html)
        assert int_data["interrupted"] is True
        int_by_folder = {a["folder"]: a for a in int_data["avatars"]}
        assert int_by_folder["alpha"]["status"] == "ok"
        assert int_by_folder["beta"]["status"] == "interrupted"
        # Confirm no child processes from the batch's process group survive.
        try:
            os.killpg(proc.pid, 0)
            raise AssertionError("Batch process group still has live processes after SIGTERM")
        except ProcessLookupError:
            pass


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--suite", choices=["all", "single", "batch"], default="all")
    args = parser.parse_args()
    cli = args.cli.resolve()

    with tempfile.TemporaryDirectory(prefix="noveltea-review-test-") as raw_tmp:
        tmp = Path(raw_tmp)
        empty = tmp / "empty-cwd"
        empty.mkdir()

        doc, data = avatar()
        vrm_path = tmp / "sample.vrm"
        vrm_bytes = glb(doc, bytearray(data))
        vrm_path.write_bytes(vrm_bytes)

        travel_vrma = tmp / "travel.vrma"
        build_travel_vrma(travel_vrma)
        second_vrma = tmp / "extra-motion.vrma"
        build_travel_vrma(second_vrma, distance_x=-1.0, distance_z=0.5, bob_y=0.05, duration=0.4)

        created_temps = []
        try:
            expected_skipped = {name for name, _ in EXPECTED_EXPRESSIONS if name != "happy"}
            if args.suite in ("all", "single"):
                # 1. Local VRM with missing expressions, no --output-dir (JSON).
                payload = run_cli(
                    cli,
                    [
                        "review",
                        vrm_path,
                        "--width",
                        160,
                        "--height",
                        160,
                        "--backend",
                        "software",
                        "--timeout-ms",
                        1200000,
                    ],
                    cwd=empty,
                )
                assert list(empty.iterdir()) == [], "Review must not create files in cwd"
                assert vrm_path.read_bytes() == vrm_bytes, "Review must not modify input avatar"
                review_info = payload["review"]
                assert review_info["temporary"] is True
                assert review_info["keepFrames"] is False
                out_root = Path(review_info["output"])
                created_temps.append(out_root)
                avatar_dir = Path(review_info["avatarDir"])
                assert avatar_dir == out_root / "sample"
                manifest, _ = verify_review_folder(
                    avatar_dir, width=160, height=160, expected_skipped=expected_skipped
                )
                assert manifest["avatar"]["file"] == "sample.vrm"
                assert manifest["summary"]["name"] == "Procedural Avatar"
                assert manifest["summary"]["counts"]["springs"] == 1
                check_webm(
                    avatar_dir / "turntable.webm",
                    width=manifest["turntable"]["width"],
                    height=manifest["turntable"]["height"],
                    fps=30,
                    frame_count=120,
                )

                # 2. --output-dir, --keep-frames, repeatable --motion, and atomic replacement.
                out_dir = tmp / "reviews"
                first = run_cli(
                    cli,
                    [
                        "review",
                        vrm_path,
                        "--output-dir",
                        out_dir,
                        "--motion",
                        travel_vrma,
                        "--motion",
                        second_vrma,
                        "--keep-frames",
                        "--width",
                        160,
                        "--height",
                        160,
                        "--backend",
                        "software",
                    ],
                    cwd=empty,
                )
                assert first["review"]["temporary"] is False
                assert first["review"]["keepFrames"] is True
                m_first, _ = verify_review_folder(
                    out_dir / "sample",
                    width=160,
                    height=160,
                    expected_skipped=expected_skipped,
                    expected_custom_count=2,
                    keep_frames=True,
                )
                assert [m["id"] for m in m_first["movements"][5:]] == [
                    "custom-travel",
                    "custom-extra-motion",
                ]
                # Re-running without --keep-frames replaces the folder and drops frames/.
                second = run_cli(
                    cli,
                    [
                        "review",
                        vrm_path,
                        "--output-dir",
                        out_dir,
                        "--width",
                        160,
                        "--height",
                        160,
                        "--backend",
                        "software",
                    ],
                    cwd=empty,
                )
                assert second["success"] is True
                verify_review_folder(
                    out_dir / "sample",
                    width=160,
                    height=160,
                    expected_skipped=expected_skipped,
                    keep_frames=False,
                )

                # Protection rules.
                unrelated_root = tmp / "unrelated"
                unrelated_root.mkdir()
                (unrelated_root / "keep.txt").write_text("do not delete")
                run_cli(cli, ["review", vrm_path, "--output-dir", unrelated_root], code=5)
                assert (unrelated_root / "keep.txt").read_text() == "do not delete"

                unrelated_sub = tmp / "unrelated-sub"
                (unrelated_sub / "sample").mkdir(parents=True)
                (unrelated_sub / "sample" / "keep.txt").write_text("keep")
                run_cli(cli, ["review", vrm_path, "--output-dir", unrelated_sub], code=5)
                assert (unrelated_sub / "sample" / "keep.txt").read_text() == "keep"

                bad_marker = tmp / "bad-marker"
                (bad_marker / "sample").mkdir(parents=True)
                (bad_marker / "sample" / "review.json").write_text(
                    json.dumps({"schema": "other.format", "version": 1})
                )
                run_cli(cli, ["review", vrm_path, "--output-dir", bad_marker], code=5)
                run_cli(cli, ["review", vrm_path, "--output-dir", tmp / "missing" / "out"], code=5)

                # 3. Avatar without springs succeeds and lists missing springs as skipped.
                ns_doc, ns_data = avatar()
                ns_doc["extensions"].pop("VRMC_springBone", None)
                if "extensionsUsed" in ns_doc:
                    ns_doc["extensionsUsed"] = [
                        e for e in ns_doc["extensionsUsed"] if e != "VRMC_springBone"
                    ]
                no_springs_vrm = tmp / "no-springs.vrm"
                no_springs_vrm.write_bytes(glb(ns_doc, bytearray(ns_data)))
                ns_out = tmp / "no-springs-out"
                ns_res = run_cli(
                    cli,
                    [
                        "review",
                        no_springs_vrm,
                        "--output-dir",
                        ns_out,
                        "--width",
                        160,
                        "--height",
                        160,
                        "--backend",
                        "software",
                    ],
                    cwd=empty,
                )
                ns_manifest, _ = verify_review_folder(
                    Path(ns_res["review"]["avatarDir"]),
                    width=160,
                    height=160,
                    expected_skipped=expected_skipped,
                    expected_springs_skipped=True,
                )
                assert ns_manifest["summary"]["counts"]["springs"] == 0

                # 4. Hostile avatar metadata, filename, and --motion filename appear as plain text.
                hdoc, hdata = reference_avatar()
                hostile_name = "</script><script>window.__xss=1</script>"
                hdoc["extensions"]["VRMC_vrm"]["meta"].update(
                    {
                        "name": hostile_name,
                        "authors": ["<b>evil</b>", "a & b"],
                        "copyrightInformation": "<svg onload=alert(1)>",
                        "licenseUrl": "javascript:alert(1)",
                    }
                )
                hostile_vrm = tmp / "<img src=x onerror=alert(1)>.vrm"
                hostile_vrm.write_bytes(glb(hdoc, bytearray(hdata)))
                hostile_motion = tmp / "<img src=x onerror=alert(2)>.vrma"
                shutil.copyfile(travel_vrma, hostile_motion)
                hostile_out = tmp / "hostile-out"
                hostile_res = run_cli(
                    cli,
                    [
                        "review",
                        hostile_vrm,
                        "--motion",
                        hostile_motion,
                        "--output-dir",
                        hostile_out,
                        "--width",
                        160,
                        "--height",
                        160,
                        "--backend",
                        "software",
                    ],
                    cwd=empty,
                )
                h_dir = Path(hostile_res["review"]["avatarDir"])
                h_manifest, h_html = verify_review_folder(
                    h_dir, width=160, height=160, expected_custom_count=1
                )
                assert h_manifest["summary"]["name"] == hostile_name
                assert h_manifest["avatar"]["file"] == hostile_vrm.name
                assert "</script><script>window.__xss=1</script>" not in h_html
                assert "<svg onload=alert(1)>" not in h_html
                assert "<img src=x onerror=alert(1)>" not in h_html
                assert "<img src=x onerror=alert(2)>" not in h_html
                assert "\\u003c/script\\u003e\\u003cscript\\u003e" in h_html

                # 5. Invalid avatar, invalid --motion, missing files, usage errors, Asset ID without Project.
                invalid_vrm = tmp / "broken.vrm"
                invalid_vrm.write_bytes(b"not a vrm")
                bad_res = run_cli(cli, ["review", invalid_vrm, "--backend", "software"], code=4)
                assert "broken.vrm" in bad_res["diagnostics"][-1]["message"], bad_res

                neg_doc, neg_data = negative_avatar("legacy")
                neg_vrm = tmp / "incomplete.vrm"
                neg_vrm.write_bytes(glb(neg_doc, bytearray(neg_data)))
                neg_res = run_cli(cli, ["review", neg_vrm, "--backend", "software"], code=4)
                assert "incomplete.vrm" in neg_res["diagnostics"][-1]["message"], neg_res

                missing_res = run_cli(cli, ["review", tmp / "nope.vrm"], code=4)
                assert "nope.vrm" in missing_res["diagnostics"][-1]["message"], missing_res

                bad_motion = tmp / "corrupt.vrma"
                bad_motion.write_bytes(b"not a vrma")
                bm_res = run_cli(
                    cli, ["review", vrm_path, "--motion", bad_motion, "--backend", "software"], code=4
                )
                assert "corrupt.vrma" in bm_res["diagnostics"][-1]["message"], bm_res

                mm_res = run_cli(
                    cli,
                    ["review", vrm_path, "--motion", tmp / "missing-clip.vrma", "--backend", "software"],
                    code=4,
                )
                assert "missing-clip.vrma" in mm_res["diagnostics"][-1]["message"], mm_res

                run_cli(cli, ["review", vrm_path, "--motion", tmp / "wrong.glb"], code=2)
                run_cli(cli, ["review", tmp / "model.glb"], code=2)
                run_cli(cli, ["review", tmp / "clip.vrma"], code=2)
                run_cli(cli, ["review", vrm_path, vrm_path], code=2)
                run_cli(cli, ["review", vrm_path, "--unknown"], code=2)
                run_cli(cli, ["review", "avatar"], cwd=empty, code=3)

                # 6. Project Asset ID review.
                project = tmp / "project"
                shutil.copytree(SOURCE, project)
                generate(project / "assets/models", reference=True)
                proj_out = tmp / "proj-out"
                proj_res = run_cli(
                    cli,
                    [
                        "--project",
                        project,
                        "review",
                        "avatar",
                        "--output-dir",
                        proj_out,
                        "--width",
                        160,
                        "--height",
                        160,
                        "--backend",
                        "software",
                    ],
                )
                p_manifest, _ = verify_review_folder(
                    Path(proj_res["review"]["avatarDir"]), width=160, height=160
                )
                assert p_manifest["avatar"]["assetId"] == "avatar"
                assert not (project / ".noveltea/saves").exists()

                # 7. Exact simulation invariants: capture keeps travel, review locks hips XZ,
                #    and turntable leaves every spring/node pose identical to a still camera.
                verify_worker_invariants(cli, vrm_path, travel_vrma, tmp)

                # 8. Distribution self-check for the embedded review page template.
                page_check = subprocess.run(
                    [str(cli), "__verify-review-page", "--json"],
                    capture_output=True, text=True, timeout=30)
                assert page_check.returncode == 0 and not page_check.stderr, (
                    page_check.stdout, page_check.stderr)
                assert json.loads(page_check.stdout) == {"success": True, "exitCode": 0}

                # 9. Interrupting a review preserves an unrelated file placed in a new --output-dir.
                keep_out = tmp / "keep-unrelated"
                sentinel = keep_out / "keep-me.txt"
                proc = subprocess.Popen(
                    [str(cli), "--json", "review", str(vrm_path), "--output-dir", str(keep_out),
                     "--width", "160", "--height", "160", "--backend", "software"],
                    env={**os.environ, "NOVELTEA_NO_DAEMON": "1"},
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                )
                deadline = time.monotonic() + 10.0
                while not keep_out.exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                assert keep_out.exists()
                sentinel.write_text("do not delete", encoding="utf-8")
                proc.send_signal(signal.SIGINT)
                proc.communicate(timeout=30)
                assert proc.returncode == 130, proc.returncode
                assert sentinel.read_text(encoding="utf-8") == "do not delete"

            if args.suite in ("all", "batch"):
                # Batch review: collision refusal, partial failure, comparison page, re-run,
                # temp output, and SIGTERM interruption cleanup.
                verify_batch_review(cli, vrm_path, travel_vrma, tmp, empty, expected_skipped)
        finally:
            for folder in created_temps:
                shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    main()
