#!/usr/bin/env python3
"""Generate original synthetic audio and video assets for the Feature Lab spatial listening station.

Outputs:
  tests/projects/feature-lab/assets/audio/spatial-fountain.mp3  (2.0s seamless water noise loop)
  tests/projects/feature-lab/assets/audio/spatial-radio.mp3     (2.0s rhythmic harmonic loop)
  tests/projects/feature-lab/assets/audio/spatial-drip.mp3      (0.25s pitched water-drop plink)
  tests/projects/feature-lab/assets/audio/spatial-chime.mp3     (0.60s resonant bell one-shot)
  tests/projects/feature-lab/assets/audio/spatial-drone.mp3     (2.0s warm continuous pad loop)
  tests/projects/feature-lab/assets/video/spatial-tv.mp4        (4.0s 320x180 30fps stereo timing TV)

All files are 100% original synthetic media requiring no third-party license.
"""

from __future__ import annotations

import hashlib
import math
import os
import random
import struct
import subprocess
import tempfile
import wave
from pathlib import Path

SAMPLE_RATE = 48000
ROOT = Path(__file__).resolve().parents[2]
PROJECT_ROOT = ROOT / "tests" / "projects" / "feature-lab"
AUDIO_DIR = PROJECT_ROOT / "assets" / "audio"
VIDEO_DIR = PROJECT_ROOT / "assets" / "video"


def write_wav(path: Path, samples: list[tuple[float, float]] | list[float], channels: int) -> None:
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(channels)
        wf.setsampwidth(2)
        wf.setframerate(SAMPLE_RATE)
        frames = bytearray()
        if channels == 1:
            for s in samples:
                v = max(-1.0, min(1.0, float(s)))
                frames += struct.pack("<h", int(round(v * 32767.0)))
        else:
            for l_val, r_val in samples:
                lv = max(-1.0, min(1.0, float(l_val)))
                rv = max(-1.0, min(1.0, float(r_val)))
                frames += struct.pack("<hh", int(round(lv * 32767.0)), int(round(rv * 32767.0)))
        wf.writeframes(bytes(frames))


def encode_mp3(wav_path: Path, mp3_path: Path, channels: int) -> None:
    subprocess.run(
        [
            "ffmpeg",
            "-y",
            "-v",
            "error",
            "-i",
            str(wav_path),
            "-ac",
            str(channels),
            "-ar",
            str(SAMPLE_RATE),
            "-c:a",
            "libmp3lame",
            "-b:a",
            "96k",
            str(mp3_path),
        ],
        check=True,
    )


def gen_fountain() -> list[float]:
    """2.0s seamless soft water-noise murmur with gentle shimmer."""
    rng = random.Random(1001)
    n = SAMPLE_RATE * 2
    raw = [rng.uniform(-1.0, 1.0) for _ in range(n)]
    # Simple 2-pole low-pass + gentle high-pass for soft rushing water.
    lp = 0.0
    hp = 0.0
    prev = 0.0
    filtered = [0.0] * n
    for i in range(n * 2):  # 2 passes for seamless wraparound
        x = raw[i % n]
        lp += 0.14 * (x - lp)
        hp = 0.96 * (hp + lp - prev)
        prev = lp
        if i >= n:
            t = (i - n) / SAMPLE_RATE
            mod = 0.85 + 0.15 * math.sin(2.0 * math.pi * 1.5 * t)
            filtered[i - n] = hp * 0.55 * mod
    return filtered


def gen_radio() -> list[float]:
    """2.0s warm directional chord pulse (220/277.18/329.63 Hz) with 4 Hz rhythm."""
    n = SAMPLE_RATE * 2
    out = [0.0] * n
    freqs = (220.0, 277.18, 329.63, 440.0)
    amps = (0.28, 0.22, 0.20, 0.12)
    for i in range(n):
        t = i / SAMPLE_RATE
        pulse = 0.65 + 0.35 * math.sin(2.0 * math.pi * 2.0 * t)
        s = sum(a * math.sin(2.0 * math.pi * f * t) for f, a in zip(freqs, amps))
        out[i] = s * pulse * 0.7
    return out


def gen_drip() -> list[float]:
    """0.25s crisp upward-chirping water drop plink."""
    n = int(SAMPLE_RATE * 0.25)
    out = [0.0] * n
    phase = 0.0
    for i in range(n):
        t = i / SAMPLE_RATE
        freq = 520.0 + 980.0 * (t / 0.25) ** 1.4
        phase += 2.0 * math.pi * freq / SAMPLE_RATE
        env = math.sin(min(1.0, t / 0.008) * math.pi * 0.5) * math.exp(-t * 22.0)
        out[i] = math.sin(phase) * env * 0.85
    return out


def gen_chime() -> list[float]:
    """0.60s bright harmonic bell one-shot."""
    n = int(SAMPLE_RATE * 0.60)
    out = [0.0] * n
    partials = ((587.33, 0.45, 7.0), (1174.66, 0.28, 10.0), (1760.0, 0.16, 14.0))
    for i in range(n):
        t = i / SAMPLE_RATE
        attack = min(1.0, t / 0.005)
        s = sum(a * math.sin(2.0 * math.pi * f * t) * math.exp(-t * d) for f, a, d in partials)
        out[i] = s * attack * 0.85
    return out


def gen_drone() -> list[float]:
    """2.0s gentle continuous low pad (110/165/220 Hz) for transition checks."""
    n = SAMPLE_RATE * 2
    out = [0.0] * n
    for i in range(n):
        t = i / SAMPLE_RATE
        s = (
            0.35 * math.sin(2.0 * math.pi * 110.0 * t)
            + 0.25 * math.sin(2.0 * math.pi * 165.0 * t)
            + 0.15 * math.sin(2.0 * math.pi * 220.0 * t)
        )
        out[i] = s * 0.65
    return out


def gen_tv_audio() -> list[tuple[float, float]]:
    """4.0s stereo soundtrack paired with 4 x 1.0s visual chapters.

    Distinct left/right pitches make stereo vs. Canvas pan vs. World spatial mono-fold clear,
    and a crisp 25ms attack pulse marks each 1.0s visual chapter boundary for loop/restore checks.
    """
    n = SAMPLE_RATE * 4
    chapters = (
        (330.0, 440.0),  # 0-1s: Teal
        (440.0, 554.37),  # 1-2s: Amber
        (554.37, 659.25),  # 2-3s: Coral
        (659.25, 880.0),  # 3-4s: Violet
    )
    out: list[tuple[float, float]] = [(0.0, 0.0)] * n
    for i in range(n):
        t = i / SAMPLE_RATE
        chap_idx = min(3, int(t))
        local_t = t - chap_idx
        fl, fr = chapters[chap_idx]
        # Crisp timing cue tick at the start of every 1.0s chapter
        tick = 0.35 * math.sin(2.0 * math.pi * 1320.0 * local_t) * math.exp(-local_t * 60.0)
        fade = min(1.0, local_t / 0.015) * min(1.0, (1.0 - local_t) / 0.015)
        l_sig = (0.38 * math.sin(2.0 * math.pi * fl * t) + tick) * fade
        r_sig = (0.38 * math.sin(2.0 * math.pi * fr * t) + tick) * fade
        out[i] = (l_sig, r_sig)
    return out


def build_tv_video(wav_path: Path, mp4_path: Path) -> None:
    """4.0s 320x180 30fps H.264 + 48kHz stereo AAC with 4 clear visual timing beats."""
    # Four 1-second colored segments with a moving white timing bar across quarters 1..4.
    segments = [
        ("0x1a7f8e", 20),
        ("0xd48b28", 95),
        ("0xc94a4a", 170),
        ("0x6b4ca8", 245),
    ]
    filter_parts = []
    inputs = []
    for idx, (color, bar_x) in enumerate(segments):
        inputs.extend(["-f", "lavfi", "-i", f"color=c={color}:s=320x180:r=30:d=1"])
        filter_parts.append(
            f"[{idx}:v]drawbox=x=16:y=16:w=288:h=148:color=white@0.25:t=2,"
            f"drawbox=x={bar_x}:y=124:w=55:h=26:color=white@0.95:t=fill[v{idx}]"
        )
    concat_in = "".join(f"[v{idx}]" for idx in range(len(segments)))
    filter_parts.append(f"{concat_in}concat=n=4:v=1:a=0[vout]")
    cmd = [
        "ffmpeg",
        "-y",
        "-v",
        "error",
        *inputs,
        "-i",
        str(wav_path),
        "-filter_complex",
        ";".join(filter_parts),
        "-map",
        "[vout]",
        "-map",
        f"{len(segments)}:a",
        "-c:v",
        "libx264",
        "-pix_fmt",
        "yuv420p",
        "-crf",
        "24",
        "-g",
        "15",
        "-c:a",
        "aac",
        "-ar",
        str(SAMPLE_RATE),
        "-ac",
        "2",
        "-b:a",
        "128k",
        "-movflags",
        "+faststart",
        str(mp4_path),
    ]
    subprocess.run(cmd, check=True)


def report_file(path: Path) -> None:
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    rel = path.relative_to(PROJECT_ROOT)
    print(f"{rel}: {len(data)} bytes  sha256:{digest}")


def main() -> None:
    AUDIO_DIR.mkdir(parents=True, exist_ok=True)
    VIDEO_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        audio_specs = [
            ("spatial-fountain.mp3", gen_fountain(), 1),
            ("spatial-radio.mp3", gen_radio(), 1),
            ("spatial-drip.mp3", gen_drip(), 1),
            ("spatial-chime.mp3", gen_chime(), 1),
            ("spatial-drone.mp3", gen_drone(), 1),
        ]
        for filename, samples, channels in audio_specs:
            wav_path = tmp_dir / f"{filename}.wav"
            mp3_path = AUDIO_DIR / filename
            write_wav(wav_path, samples, channels)
            encode_mp3(wav_path, mp3_path, channels)
            report_file(mp3_path)

        tv_wav = tmp_dir / "spatial-tv.wav"
        tv_mp4 = VIDEO_DIR / "spatial-tv.mp4"
        write_wav(tv_wav, gen_tv_audio(), 2)
        build_tv_video(tv_wav, tv_mp4)
        report_file(tv_mp4)


if __name__ == "__main__":
    main()
