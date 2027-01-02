#!/usr/bin/env python3
"""Continuous capture stage, ADR 0029 audio/viseme lip-sync, and Motion Track CLI tests."""
import argparse
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

from focused_render import decode_png
from procedural_vrm_fixtures import generate, glb

SOURCE = Path(__file__).resolve().parents[1] / "projects/humanoid-character-reference"
SIZE = ("--width", 160, "--backend", "software")


DRIFT_WORKER = """#!{python}
import os, subprocess, sys
from pathlib import Path
status = subprocess.run([{worker!r}, *sys.argv[1:]]).returncode
drift_target = Path(os.environ["CAPTURE_DRIFT_FILE"])
with drift_target.open("ab") as f:
    f.write(b" ")
sys.exit(status)
"""

FFMPEG_SHIM = """#!{python}
import os, subprocess, sys
if len(sys.argv) == 2 and sys.argv[1] == "-version":
    print("ffmpeg version 9.0.1 test-shim")
    sys.exit(0)
sys.exit(subprocess.run([{real_ffmpeg!r}, *sys.argv[1:]]).returncode)
"""


def write_wav(path, duration_s=0.8, pitch=220.0, rate=16000):
    total = int(round(duration_s * rate))
    buf = bytearray()
    for i in range(total):
        t = i / rate
        # Modulate amplitude across two bursts so acoustic viseme generator + RMS see clear speech.
        active = (0.05 <= t < 0.35) or (0.45 <= t < duration_s - 0.05)
        freq = pitch if t < 0.35 else pitch * 1.5
        val = int(14000 * math.sin(2.0 * math.pi * freq * t)) if active else 0
        buf += struct.pack("<h", val)
    with wave.open(str(path), "wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(rate)
        out.writeframes(bytes(buf))


def resolve_ffmpeg_env(cli, scratch):
    install = cli.parent.parent if cli.parent.name == "bin" else cli.parent
    bundled = install / "tools/ffmpeg/bin/ffmpeg"
    candidate = os.environ.get("NOVELTEA_FFMPEG") or (str(bundled) if bundled.is_file() else None)
    if candidate and Path(candidate).is_file():
        ver = subprocess.run([candidate, "-version"], capture_output=True, text=True, timeout=10)
        if ver.stdout.startswith("ffmpeg version 9.0.1"):
            return str(Path(candidate).resolve()), True
    system_ffmpeg = shutil.which("ffmpeg")
    if not system_ffmpeg:
        return None, False
    shim = scratch / "ffmpeg-9.0.1-shim"
    shim.write_text(FFMPEG_SHIM.format(python=sys.executable, real_ffmpeg=system_ffmpeg))
    shim.chmod(0o755)
    return str(shim), False


def run_capture(cli, subject, target, output, *args, project=None, code=0, env=None, spec=False):
    cmd = [str(cli), "--json"]
    if project is not None:
        cmd.extend(["--project", str(project)])
    cmd.extend(["capture", subject])
    if spec:
        cmd.append("--spec")
    cmd.extend([str(target), "--output-dir", str(output), *map(str, args)])
    merged_env = {**os.environ, "NOVELTEA_NO_DAEMON": "1", **(env or {})}
    result = subprocess.run(cmd, env=merged_env, capture_output=True, text=True, timeout=300)
    assert result.returncode == code and not result.stderr, (cmd, result.returncode, result.stdout,
                                                             result.stderr)
    response = json.loads(result.stdout)
    assert response["success"] == (code == 0) and response["exitCode"] == code, response
    if code != 0:
        assert response["diagnostics"], response
        return response, None
    manifest = json.loads((output / "capture.json").read_text())
    assert manifest["schema"] == "noveltea.capture-manifest" and manifest["version"] == 1
    expected_files = {"capture.json", *(f["file"] for f in manifest["frames"])}
    if manifest.get("pose") is not None:
        expected_files.add("poses.jsonl")
    if manifest.get("speechLog") is not None:
        assert manifest["speechLog"] == "speech.jsonl"
        assert response["capture"]["speech"] == str((output / "speech.jsonl").resolve())
        expected_files.add("speech.jsonl")
    if "--video" in args:
        assert response["capture"]["video"] == str((output / "capture.webm").resolve())
        assert manifest["video"] == "capture.webm"
        expected_keep = "--keep-frames" in args
        assert manifest["keepFrames"] is expected_keep
        assert response["capture"]["keepFrames"] is expected_keep
        expected_files.add("capture.webm")
        if expected_keep:
            assert len(manifest["frames"]) == manifest["frameCount"]
        else:
            assert manifest["frames"] == []
    else:
        assert len(manifest["frames"]) == manifest["frameCount"]
    assert {p.name for p in output.iterdir()} == expected_files, (
        {p.name for p in output.iterdir()}, expected_files)
    for frame in manifest["frames"]:
        frame_path = output / frame["file"]
        raw = frame_path.read_bytes()
        assert frame["sha256"] == "sha256:" + hashlib.sha256(raw).hexdigest()
        w, h, _ = decode_png(frame_path)
        assert (w, h) == (manifest["width"], manifest["height"])
    assert response["capture"]["frameCount"] == manifest["frameCount"]
    return response, manifest


def load_speech_jsonl(output):
    lines = (output / "speech.jsonl").read_text().splitlines()
    records = [json.loads(line) for line in lines]
    for idx, rec in enumerate(records):
        assert rec["schema"] == "noveltea.capture-speech" and rec["version"] == 1
        assert rec["frame"] == idx
        assert len(rec["visemes"]) == 15
    return records


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve()
    worker = cli.parent / "noveltea-engine-worker"
    ffprobe = shutil.which("ffprobe")

    with tempfile.TemporaryDirectory(prefix="nt-stage-capture-") as temp:
        root = Path(temp)
        project = root / "project"
        shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
            ".noveltea", "*.vrm", "*.vrma", "*.glb"))
        generate(project / "assets/models", reference=True)
        ffmpeg_bin, _ = resolve_ffmpeg_env(cli, root)
        ff_env = {"NOVELTEA_FFMPEG": ffmpeg_bin} if ffmpeg_bin else {}

        # 1. Basic capture stage + folder replacement + usage validation
        stage_out = root / "stage-basic"
        _, manifest = run_capture(
            cli, "stage", "humanoid", stage_out,
            "--camera", "camera", "--duration-ms", 300, "--fps", 10, "--warmup-ms", 200,
            "--springs", "live", *SIZE, project=project)
        assert manifest["subject"] == "stage"
        assert "model" not in manifest
        assert manifest["stage"]["id"] == "humanoid"
        assert manifest["stage"]["camera"] == "camera"
        assert manifest["simulation"] == {
            "ticksPerSecond": 120, "warmupTicks": 24, "springs": "live"}
        assert len(manifest["frames"]) == 3
        assert [f["tick"] for f in manifest["frames"]] == [0, 12, 24]

        # Clean replacement of an earlier capture directory
        (stage_out / "extra-leftover.txt").write_text("remove me")
        _, manifest2 = run_capture(
            cli, "stage", "humanoid", stage_out,
            "--camera", "camera", "--duration-ms", 200, "--fps", 10, "--warmup-ms", 0,
            *SIZE, project=project)
        assert len(manifest2["frames"]) == 2
        assert not (stage_out / "extra-leftover.txt").exists()

        # Usage errors: --dump-pose refused on capture stage; missing --duration-ms refused
        run_capture(cli, "stage", "humanoid", root / "bad-pose",
                    "--duration-ms", 200, "--dump-pose", *SIZE, project=project, code=2)
        run_capture(cli, "stage", "humanoid", root / "bad-dur",
                    *SIZE, project=project, code=2)

        # 2. Hold-at-t=0 warmup + --motion-track (local scratch YAML envelope & bare forms)
        # Bare track animating the box mesh node from x=-2 to x=+2 over 400 ms.
        bare_track = root / "slide.yaml"
        bare_track.write_text("""durationMs: 400
loop: once
clock: gameplay
root:
  type: keyframes
  durationMs: 400
  target: [material]
  property: position
  frames:
    - {timeMs: 0, value: [-2, -0.5, 0]}
    - {timeMs: 400, value: [2, -0.5, 0]}
""")
        out_w0 = root / "stage-warmup-0"
        out_w500 = root / "stage-warmup-500"
        _, m_w0 = run_capture(
            cli, "stage", "humanoid", out_w0,
            "--motion-track", bare_track, "--fps", 10, "--warmup-ms", 0,
            "--springs", "neutral", *SIZE, project=project)
        _, m_w500 = run_capture(
            cli, "stage", "humanoid", out_w500,
            "--motion-track", bare_track, "--fps", 10, "--warmup-ms", 500,
            "--springs", "neutral", *SIZE, project=project)
        # Default duration for --motion-track is track.durationMs + 0 ms = 400 ms -> 4 frames @ 10 fps.
        assert m_w0["durationMs"] == 400 and len(m_w0["frames"]) == 4
        assert m_w0["motionTrack"]["file"] == "slide.yaml"
        assert m_w0["motionTrack"]["durationMs"] == 400
        # With neutral springs, warmup must hold ambient Motion Tracks and clips at t = 0
        # so frame-000000 is pixel-identical regardless of --warmup-ms.
        assert (out_w0 / "frame-000000.png").read_bytes() == (
            out_w500 / "frame-000000.png").read_bytes()
        # Later frame must differ as the box moves across the Stage.
        assert (out_w0 / "frame-000000.png").read_bytes() != (
            out_w0 / "frame-000003.png").read_bytes()

        # Full record envelope with kind: motion-track and target: self on --target-node material
        env_track = root / "self-spin.yaml"
        env_track.write_text("""id: scratch-spin
label: Scratch Spin
data:
  kind: motion-track
  durationMs: 300
  loop: once
  clock: gameplay
  root:
    type: keyframes
    durationMs: 300
    target: self
    property: rotationDeg
    frames:
      - {timeMs: 0, value: [0, 0, 0]}
      - {timeMs: 300, value: [0, 90, 0]}
""")
        out_env = root / "stage-env-track"
        _, m_env = run_capture(
            cli, "stage", "humanoid", out_env,
            "--motion-track", env_track, "--target-node", "material",
            "--fps", 10, "--warmup-ms", 0, *SIZE, project=project)
        assert m_env["durationMs"] == 300 and len(m_env["frames"]) == 3

        # Project motion-tracks record ID
        mt_dir = project / "records/motion-tracks"
        mt_dir.mkdir(parents=True, exist_ok=True)
        (mt_dir / "pan-cam.yaml").write_text("""id: pan-cam
label: Pan Camera
data:
  durationMs: 500
  loop: once
  clock: gameplay
  root:
    type: keyframes
    durationMs: 500
    target: [camera]
    property: position
    frames:
      - {timeMs: 0, value: [0, 1.5, 8]}
      - {timeMs: 500, value: [1.5, 1.5, 8]}
""")
        out_proj_mt = root / "stage-proj-mt"
        _, m_proj_mt = run_capture(
            cli, "stage", "humanoid", out_proj_mt,
            "--motion-track", "pan-cam", "--fps", 10, "--warmup-ms", 0,
            *SIZE, project=project)
        assert m_proj_mt["durationMs"] == 500 and m_proj_mt["motionTrack"]["id"] == "pan-cam"
        assert (out_proj_mt / "frame-000000.png").read_bytes() != (
            out_proj_mt / "frame-000004.png").read_bytes()

        # 3. Silent --viseme-track (bare & sidecar forms) on zero-Project capture model + capture stage
        local_vrm = root / "local-avatar.vrm"
        shutil.copy2(project / "assets/models/reference.vrm", local_vrm)
        bare_visemes = root / "sweep-bare.json"
        bare_visemes.write_text(json.dumps({
            "keyframes": [
                {"timeMs": 0, "weights": {"sil": 1.0}},
                {"timeMs": 150, "weights": {"aa": 1.0}},
                {"timeMs": 300, "weights": {"PP": 1.0, "aa": 0.9}},
                {"timeMs": 450, "weights": {"oh": 0.8}},
                {"timeMs": 500, "weights": {"sil": 1.0}},
            ]
        }))
        local_clip = root / "turn.vrma"
        shutil.copy2(project / "assets/models/reference.vrma", local_clip)
        reel = {
            "durationMs": 500,
            "root": {"type": "parallel", "durationMs": 500, "children": [
                {"type": "modelClip", "durationMs": 300, "target": "self", "clipAsset": "idle",
                 "fadeOutMs": 100},
                {"type": "sequence", "durationMs": 500, "children": [
                    {"type": "wait", "durationMs": 200},
                    {"type": "modelClip", "durationMs": 300, "target": "self", "clipAsset": "turn",
                     "playbackRate": 2, "fadeInMs": 100},
                ]},
                {"type": "keyframes", "durationMs": 500, "target": "self",
                 "property": "characterExpression", "expression": "happy",
                 "frames": [{"timeMs": 0, "value": 0}, {"timeMs": 500, "value": 1}]},
                {"type": "keyframes", "durationMs": 500, "target": "self",
                 "property": "gazeEyeOffset",
                 "frames": [{"timeMs": 0, "value": [0, 0]}, {"timeMs": 500, "value": [30, 5]}]},
            ]},
        }
        spec_path = root / "avatar-reel.yaml"
        spec_document = {
            "avatar": local_vrm.name,
            "clips": {"idle": local_clip.name, "turn": f"{local_clip.name}:Retarget"},
            "springs": "neutral", "warmupMs": 0, "track": reel,
        }
        spec_path.write_text(json.dumps(spec_document))
        _, bare_reel = run_capture(
            cli, "model", spec_path, root / "bare-reel", "--fps", 10, *SIZE, spec=True)
        assert bare_reel["motionTrack"]["durationMs"] == 500
        assert len({frame["sha256"] for frame in bare_reel["frames"]}) > 1

        spec_document["visemeTrack"] = bare_visemes.name
        spec_document["camera"] = {"framing": "head", "view": "three-quarter", "margin": 0.1}
        spec_path.write_text(json.dumps(spec_document))
        reel_out = root / "model-reel"
        _, reel_manifest = run_capture(
            cli, "model", spec_path, reel_out, "--duration-ms", 500, "--fps", 20,
            "--dump-pose", *SIZE, spec=True)
        assert reel_manifest["motionTrack"]["durationMs"] == 500
        assert reel_manifest["camera"]["mode"] == "automatic"
        assert reel_manifest["camera"]["framing"] == "head"
        assert reel_manifest["camera"]["view"] == "three-quarter"
        assert math.isclose(reel_manifest["camera"]["margin"], 0.1, abs_tol=1e-6)
        assert reel_manifest["camera"]["verticalFovDeg"] == 35
        assert load_speech_jsonl(reel_out)[3]["visemes"]["aa"] > .5
        poses = [json.loads(row)["nodes"] for row in (reel_out / "poses.jsonl").read_text().splitlines()]
        assert poses[0] != poses[5] != poses[-1]

        bad_spec = root / "bad-framing.yaml"
        for bad_cam in (
            {"framing": "shoulders"},
            {"framing": "head", "position": [0, 1, 2], "target": [0, 1, 0], "verticalFov": 40},
        ):
            bad_spec.write_text(json.dumps({**spec_document, "camera": bad_cam}))
            run_capture(cli, "model", bad_spec, root / "bad-framing-out", "--fps", 10,
                        *SIZE, spec=True, code=2)
            assert not (root / "bad-framing-out").exists()

        # A Project track uses canonical Asset references and resolves self at the cast anchor.
        reel_path = root / "stage-reel.yaml"
        for leaf in (reel["root"]["children"][0],
                     reel["root"]["children"][1]["children"][1]):
            leaf["clipAsset"] = "motion"
        reel_path.write_text(json.dumps(reel))
        _, stage_reel = run_capture(
            cli, "stage", "humanoid", root / "stage-reel", "--motion-track", reel_path,
            "--target-node", "semantic", "--duration-ms", 500, "--fps", 20, "--warmup-ms", 0,
            *SIZE, project=project)
        assert stage_reel["motionTrack"]["durationMs"] == 500
        assert len({frame["sha256"] for frame in stage_reel["frames"]}) > 1
        # Zero-Project capture model with --viseme-track + --expression (tests ephemeral Character,
        # mouth_mask, mouthPolicy: override, PP closure, settle tail default 500 + 500 = 1000 ms).
        out_vis_model = root / "model-visemes"
        _, m_vis_model = run_capture(
            cli, "model", local_vrm, out_vis_model,
            "--viseme-track", bare_visemes, "--expression", "happy=0.75",
            "--fps", 20, "--warmup-ms", 100, *SIZE)
        assert m_vis_model["durationMs"] == 1000 and len(m_vis_model["frames"]) == 20
        speech_info = m_vis_model["speech"]
        assert speech_info["projectionTier"] in (
            "explicit", "auto-15-viseme", "arkit-recipe", "vrm5-fallback", "rms")
        assert speech_info["mouthMask"]["autoMouthMask"] is True
        assert speech_info["mouthMask"]["mouthPolicy"] == "override"
        assert speech_info["source"]["visemeSource"] == "override"
        speech_rows = load_speech_jsonl(out_vis_model)
        assert len(speech_rows) == 20
        # Frame 3 is at 150 ms (aa apex), frame 6 is at 300 ms (PP forced closure), frame 19 is 950 ms (settled)
        assert speech_rows[3]["visemes"]["aa"] > 0.5, speech_rows[3]
        assert speech_rows[3]["speakingPresence"] > 0.5, speech_rows[3]
        assert speech_rows[3]["mouthOverride"] > 0.5, speech_rows[3]
        assert speech_rows[6]["closure"] > 0.9, speech_rows[6]
        assert speech_rows[6]["visemes"]["PP"] > 0.9, speech_rows[6]
        assert speech_rows[6]["visemes"]["aa"] < 0.05, speech_rows[6]
        assert speech_rows[-1]["visemes"]["aa"] < 0.05, speech_rows[-1]
        assert speech_rows[-1]["speakingPresence"] < 0.15, speech_rows[-1]

        # Full ADR 0029 Speech Sidecar shape (without recording fingerprint) on capture stage
        sidecar_visemes = root / "sweep-sidecar.json"
        sidecar_visemes.write_text(json.dumps({
            "visemeTrack": {
                "generator": "manual",
                "keyframes": [
                    {"timeMs": 0, "weights": {"sil": 1.0}},
                    {"timeMs": 200, "weights": {"aa": 0.9}},
                    {"timeMs": 300, "weights": {"sil": 1.0}},
                ]
            }
        }))
        # Ambiguous target on humanoid stage without --target-node must fail with exit 4
        run_capture(cli, "stage", "humanoid", root / "stage-ambiguous",
                    "--viseme-track", sidecar_visemes, "--fps", 10, *SIZE,
                    project=project, code=4)
        # Target Stage.cast Character (`semantic`)
        out_stage_char = root / "stage-speech-char"
        _, m_sc = run_capture(
            cli, "stage", "humanoid", out_stage_char,
            "--target-node", "semantic", "--viseme-track", sidecar_visemes,
            "--fps", 10, "--warmup-ms", 100, *SIZE, project=project)
        assert m_sc["durationMs"] == 800 and m_sc["stage"]["targetNode"] == "semantic"
        sc_rows = load_speech_jsonl(out_stage_char)
        assert sc_rows[2]["visemes"]["aa"] > 0.5, sc_rows[2]

        # Target bare Stage Model node (`retargeted`) -> auto-wrapped as ephemeral Character
        out_stage_bare = root / "stage-speech-bare"
        _, m_sb = run_capture(
            cli, "stage", "humanoid", out_stage_bare,
            "--target-node", "retargeted", "--viseme-track", sidecar_visemes,
            "--fps", 10, "--warmup-ms", 0, *SIZE, project=project)
        sb_rows = load_speech_jsonl(out_stage_bare)
        assert sb_rows[2]["visemes"]["aa"] > 0.5, sb_rows[2]

        # Malformed viseme track must fail closed (exit 4)
        bad_visemes = root / "bad-visemes.json"
        bad_visemes.write_text(json.dumps({"keyframes": [{"timeMs": 0, "weights": {"bogus": 1.0}}]}))
        run_capture(cli, "model", local_vrm, root / "bad-vis-out",
                    "--viseme-track", bad_visemes, "--fps", 10, *SIZE, code=4)

        # Path-targeted --motion-track on zero-Project capture model addressing [camera] & [object]
        model_cam_track = root / "model-cam.yaml"
        model_cam_track.write_text("""durationMs: 300
loop: once
clock: gameplay
root:
  type: keyframes
  durationMs: 300
  target: [camera]
  property: position
  frames:
    - {timeMs: 0, value: [0, 1.0, 2.5]}
    - {timeMs: 300, value: [1.5, 1.0, 2.5]}
""")
        out_model_mt = root / "model-mt"
        _, m_mmt = run_capture(
            cli, "model", local_vrm, out_model_mt,
            "--motion-track", model_cam_track, "--fps", 10, "--warmup-ms", 0, *SIZE)
        assert m_mmt["durationMs"] == 300 and len(m_mmt["frames"]) == 3
        assert (out_model_mt / "frame-000000.png").read_bytes() != (
            out_model_mt / "frame-000002.png").read_bytes()

        # 4. --audio (zero-Project local WAV, Project Audio Asset sidecar states, Opus WebM muxing)
        if ffmpeg_bin:
            wav_path = root / "voice.wav"
            write_wav(wav_path, duration_s=0.8)

            # 4a. Zero-Project capture model + local WAV + --video (Opus mux + trailing settle tail)
            out_audio_vid = root / "model-audio-video"
            _, m_av = run_capture(
                cli, "model", local_vrm, out_audio_vid,
                "--audio", wav_path, "--video", "--fps", 15, "--warmup-ms", 100, *SIZE,
                env=ff_env)
            # 800 ms audio + 500 ms settle tail = 1300 ms
            assert m_av["durationMs"] == 1300
            assert m_av["speech"]["source"]["visemeSource"] == "acoustic-generated"
            av_rows = load_speech_jsonl(out_audio_vid)
            assert any(r["rms"] is not None and r["rms"] > 0.05 for r in av_rows), av_rows
            if ffprobe:
                probe = json.loads(subprocess.check_output([
                    ffprobe, "-v", "error", "-show_entries",
                    "stream=codec_type,codec_name,sample_rate,channels,duration:format=format_name,duration",
                    "-of", "json", str(out_audio_vid / "capture.webm")], text=True, timeout=30))
                by_type = {s["codec_type"]: s for s in probe["streams"]}
                assert by_type["video"]["codec_name"] == "vp9"
                assert by_type["audio"]["codec_name"] == "opus"
                assert int(by_type["audio"]["sample_rate"]) == 48000
                assert int(by_type["audio"]["channels"]) == 2
                # Total container duration covers full 1.3 s video (with trailing silence after 0.8 s audio)
                assert float(probe["format"]["duration"]) >= 1.25

            # 4b. Audio trim when --duration-ms is shorter than audio
            out_trim = root / "model-audio-trim"
            _, m_trim = run_capture(
                cli, "model", local_vrm, out_trim,
                "--audio", wav_path, "--duration-ms", 300, "--video", "--fps", 10,
                "--warmup-ms", 0, *SIZE, env=ff_env)
            assert m_trim["durationMs"] == 300 and m_trim["frameCount"] == 3 and m_trim["frames"] == []
            if ffprobe:
                probe_trim = json.loads(subprocess.check_output([
                    ffprobe, "-v", "error", "-show_entries", "format=duration",
                    "-of", "json", str(out_trim / "capture.webm")], text=True, timeout=30))
                assert float(probe_trim["format"]["duration"]) <= 0.45

            # 4c. >60 s audio rejected unless --duration-ms trims it <= 60000
            long_wav = root / "long-61s.wav"
            write_wav(long_wav, duration_s=61.0)
            resp_long, _ = run_capture(
                cli, "model", local_vrm, root / "long-rejected",
                "--audio", long_wav, "--fps", 10, *SIZE, env=ff_env, code=4)
            assert any(d["code"] == "capture.size_limit" for d in resp_long["diagnostics"])
            _, m_long_trim = run_capture(
                cli, "model", local_vrm, root / "long-trimmed",
                "--audio", long_wav, "--duration-ms", 200, "--fps", 10,
                "--warmup-ms", 0, *SIZE, env=ff_env)
            assert m_long_trim["durationMs"] == 200

            # 4d. Project Audio Asset ID on capture stage: absent sidecar -> warning + acoustic fallback;
            #     current sidecar -> sidecar used; stale sidecar -> warning + fallback; malformed -> fail closed.
            (project / "assets/audio").mkdir(parents=True, exist_ok=True)
            proj_wav = project / "assets/audio/line.wav"
            shutil.copy2(wav_path, proj_wav)
            wav_sha = "sha256:" + hashlib.sha256(proj_wav.read_bytes()).hexdigest()
            wav_size = proj_wav.stat().st_size
            (project / "records/assets/voice-line.yaml").write_text(f"""id: voice-line
label: Voice Line
data:
  kind: audio
  source:
    type: project-file
    path: assets/audio/line.wav
  mimeType: audio/wav
  extension: .wav
  byteSize: {wav_size}
  imageMetadata: null
""")
            # Absent sidecar -> warning + acoustic fallback
            resp_abs, m_abs = run_capture(
                cli, "stage", "humanoid", root / "stage-audio-absent",
                "--target-node", "semantic", "--audio", "voice-line",
                "--motion-track", reel_path,
                "--fps", 10, "--warmup-ms", 0, *SIZE, project=project, env=ff_env)
            assert any(d["code"] == "capture.speech_viseme_fallback" and d["severity"] == "warning"
                       for d in resp_abs["diagnostics"]), resp_abs["diagnostics"]
            assert m_abs["speech"]["source"]["visemeSource"] == "acoustic-generated"
            assert m_abs["motionTrack"]["durationMs"] == 500

            # Generate a canonical Speech Sidecar using `noveltea speech generate-visemes`, then
            # customize its visemeTrack keyframes while preserving its exact xxh3-128 fingerprint.
            gen_res = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(project),
                 "speech", "generate-visemes", "voice-line"],
                env={**os.environ, "NOVELTEA_NO_DAEMON": "1", **ff_env},
                capture_output=True, text=True, timeout=60)
            assert gen_res.returncode == 0, (gen_res.stdout, gen_res.stderr)
            sidecar_file = project / "speech/voice-line.json"
            sidecar_doc = json.loads(sidecar_file.read_text())
            sidecar_doc["visemeTrack"] = {
                "generator": "manual",
                "keyframes": [
                    {"timeMs": 0, "weights": {"sil": 1.0}},
                    {"timeMs": 200, "weights": {"ou": 1.0}},
                    {"timeMs": 400, "weights": {"sil": 1.0}},
                ],
            }
            sidecar_file.write_text(json.dumps(sidecar_doc, indent=2) + "\n")
            resp_cur, m_cur = run_capture(
                cli, "stage", "humanoid", root / "stage-audio-current",
                "--target-node", "semantic", "--audio", "voice-line",
                "--fps", 10, "--warmup-ms", 0, *SIZE, project=project, env=ff_env)
            assert not any(d["code"] == "capture.speech_viseme_fallback"
                           for d in resp_cur["diagnostics"]), resp_cur["diagnostics"]
            assert m_cur["speech"]["source"]["visemeSource"] == "sidecar"
            cur_rows = load_speech_jsonl(root / "stage-audio-current")
            assert cur_rows[2]["visemes"]["ou"] > 0.5, cur_rows[2]

            # Stale sidecar (mismatched xxh3-128 recording fingerprint) -> warning + acoustic fallback
            stale_doc = dict(sidecar_doc)
            stale_doc["recording"] = {"fingerprint": "xxh3-128:" + "0" * 32, "durationMs": 800}
            sidecar_file.write_text(json.dumps(stale_doc, indent=2) + "\n")
            resp_stale, m_stale = run_capture(
                cli, "stage", "humanoid", root / "stage-audio-stale",
                "--target-node", "semantic", "--audio", "voice-line",
                "--fps", 10, "--warmup-ms", 0, *SIZE, project=project, env=ff_env)
            assert any(d["code"] == "capture.speech_viseme_fallback" and d["severity"] == "warning"
                       for d in resp_stale["diagnostics"]), resp_stale["diagnostics"]
            assert m_stale["speech"]["source"]["visemeSource"] == "acoustic-generated"

            # Malformed sidecar JSON -> fail closed (exit 4)
            sidecar_file.write_text("{not valid json")
            resp_mal, _ = run_capture(
                cli, "stage", "humanoid", root / "stage-audio-malformed",
                "--target-node", "semantic", "--audio", "voice-line",
                "--fps", 10, "--warmup-ms", 0, *SIZE, project=project, env=ff_env, code=4)
            assert resp_mal["diagnostics"]

            # Paired --audio + --viseme-track override
            out_override = root / "model-audio-viseme-override"
            _, m_ovr = run_capture(
                cli, "model", local_vrm, out_override,
                "--audio", wav_path, "--viseme-track", bare_visemes,
                "--fps", 10, "--warmup-ms", 0, *SIZE, env=ff_env)
            assert m_ovr["speech"]["source"]["visemeSource"] == "override"
            ovr_rows = load_speech_jsonl(out_override)
            assert any(r["rms"] is not None and r["rms"] > 0.05 for r in ovr_rows)
            assert ovr_rows[3]["closure"] > 0.9, ovr_rows[3]

        # 5. Source-drift fencing (reprove) for local --viseme-track, --motion-track, and --audio
        drift_worker = root / "drift-worker"
        drift_worker.write_text(DRIFT_WORKER.format(python=sys.executable, worker=str(worker)))
        drift_worker.chmod(0o755)
        for label, flag, src_file in [
            ("viseme", "--viseme-track", bare_visemes),
            ("motion", "--motion-track", model_cam_track),
            *( [("audio", "--audio", wav_path)] if ffmpeg_bin else [] ),
        ]:
            copy_src = root / f"drift-{label}{src_file.suffix}"
            shutil.copy2(src_file, copy_src)
            drift_out = root / f"drift-out-{label}"
            resp_drift, _ = run_capture(
                cli, "model", local_vrm, drift_out,
                flag, copy_src, "--duration-ms", 200, "--fps", 10, "--warmup-ms", 0, *SIZE,
                code=5,
                env={**ff_env, "NOVELTEA_ENGINE_WORKER": str(drift_worker),
                     "CAPTURE_DRIFT_FILE": str(copy_src)})
            assert any(d["code"] == "render.source_drift" for d in resp_drift["diagnostics"])
            assert not drift_out.exists()

        previous_reel = (reel_out / "capture.json").read_bytes()
        resp_drift, _ = run_capture(
            cli, "model", spec_path, reel_out, "--duration-ms", 200, "--fps", 10,
            *SIZE, spec=True, code=5,
            env={"NOVELTEA_ENGINE_WORKER": str(drift_worker), "CAPTURE_DRIFT_FILE": str(local_clip)})
        assert any(d["code"] == "render.source_drift" for d in resp_drift["diagnostics"])
        assert (reel_out / "capture.json").read_bytes() == previous_reel

    print("stage_capture OK")


if __name__ == "__main__":
    main()
