#!/usr/bin/env python3
"""Compare real Debug players on the same continuously animated exported package.

Run on an otherwise idle Linux host with Xvfb. Build the two players with
equivalent Debug configuration and the exact intended source/dependency pins.
This reports CPU frame timing under software/headless rendering, not GPU time.
"""

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import statistics
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--legacy', type=Path, required=True)
    parser.add_argument('--candidate', type=Path, required=True)
    parser.add_argument('--fixture', type=Path, required=True,
                        help='player.json from the exported b-motion-perf fixture')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--frames', type=int, default=360)
    parser.add_argument('--repetitions', type=int, default=3)
    args = parser.parse_args()
    if args.frames < 120 or args.repetitions < 1:
        parser.error('at least 120 frames and one repetition are required')
    config = args.fixture.resolve(strict=True)
    package = json.loads(config.read_text())['package']
    digest = hashlib.sha256((config.parent / package['path']).read_bytes()).hexdigest()
    if digest != package['sha256']:
        raise RuntimeError('fixture package hash mismatch')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    players = [(name, path.resolve(strict=True)) for name, path in
               [('legacy', args.legacy), ('candidate', args.candidate)]]
    identity = {'packageSha256': digest, 'frames': args.frames,
                'players': {name: {'path': str(player),
                                    'sha256': hashlib.sha256(player.read_bytes()).hexdigest()}
                            for name, player in players}}
    (output / 'identity.json').write_text(json.dumps(identity, indent=2) + '\n')
    fields = ['fps', 'tick_ms', 'runtime_ms', 'render_ms', 'bgfx_frame_ms']
    rows = []
    verify_frame = runpy.run_path(str(Path(__file__).with_name('spatial-reference-fixtures.py')))[
        'verify_motion_performance_frame']
    for repetition in range(1, args.repetitions + 1):
        order = players if repetition % 2 else list(reversed(players))
        for name, player in order:
            trial = output / f'{name}-{repetition}'
            trial.mkdir()
            screenshot = trial / 'frame.ppm'
            env = {key: value for key, value in os.environ.items()
                   if not key.startswith('NOVELTEA_PLAYER_SMOKE_')}
            env.update(XDG_DATA_HOME=str(trial / 'data'),
                       NOVELTEA_PLAYER_SMOKE_FRAMES=str(args.frames),
                       NOVELTEA_PLAYER_SMOKE_SCREENSHOT=str(screenshot))
            log = trial / 'player.log'
            with log.open('w') as stream:
                subprocess.run(['xvfb-run', '-a', str(player), '--player-config',
                                str(config), '--smoke-run-runtime', '--render-perf'],
                               env=env, stdout=stream, stderr=subprocess.STDOUT,
                               timeout=180, check=True)
            samples = [dict(re.findall(r'(\w+)=([\d.]+)', line)) for line in
                       log.read_text(errors='replace').splitlines() if line.startswith('[frame-perf] ')]
            if not screenshot.is_file() or len(samples) < 3:
                raise RuntimeError(f'{trial}: missing screenshot or steady-state timing windows')
            verify_frame(screenshot)
            # Drop the first reporting window (startup). All remaining windows
            # belong to actual player frames; never time a mocked evaluator.
            samples = samples[1:]
            if any(sample['vsync'] != '1' for sample in samples):
                raise RuntimeError(f'{trial}: unexpected vsync configuration')
            row = {'revision': name, 'repetition': repetition, 'windows': len(samples),
                   **{key: statistics.median(float(sample[key]) for sample in samples)
                      for key in fields},
                   'frameSha256': hashlib.sha256(screenshot.read_bytes()).hexdigest()}
            rows.append(row)
            print(json.dumps(row), flush=True)
    if len({row['frameSha256'] for row in rows}) != 1:
        raise RuntimeError('Matched fixed-delta player screenshots differ')
    with (output / 'timings.csv').open('w', newline='') as file:
        writer = csv.DictWriter(file, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    for name, _ in players:
        print(name, {key: statistics.median(row[key] for row in rows if row['revision'] == name)
                     for key in fields}, flush=True)


if __name__ == '__main__':
    main()
