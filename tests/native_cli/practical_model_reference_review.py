#!/usr/bin/env python3
"""Retain independent renderer geometry diagnostics, not RGB parity verdicts."""
import argparse
import hashlib
import json
from pathlib import Path

from focused_render import decode_png
from practical_model_reference import WIDTH, HEIGHT, changes


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def capture(path, expected_hash):
    assert sha(path) == expected_hash, path
    w, h, pixels = decode_png(path)
    assert (w, h) == (WIDTH, HEIGHT), path
    r, g, b = pixels[:3]
    mask = bytearray(abs(pr-r) > 8 or abs(pg-g) > 8 or abs(pb-b) > 8
                     for pr, pg, pb in zip(pixels[0::4], pixels[1::4], pixels[2::4]))
    return pixels, mask


def review(native_path, reference_path):
    native = json.loads(native_path.read_text())
    report = json.loads(reference_path.read_text())
    assert report['complete'] and report['nativeReportSha256'] == sha(native_path)
    assert set(report['models']) == set(native['models'])
    for name, entry in report['models'].items():
        source = native['models'][name]
        assert source['nativePassed'] and entry['sourceSha256'] == source['source']['sha256']
        assert entry.get('animationSha256') == source.get('animationSource', {}).get('sha256')
        assert set(entry['samples']) == set(source['samples'])
        reference_pixels = []
        for time, sample in sorted(entry['samples'].items(), key=lambda item: int(item[0])):
            nt = source['samples'][time]['native']
            _, a = capture(native_path.parent / name / nt['file'], nt['sha256'])
            pixels, b = capture(reference_path.parent / name / sample['file'], sample['sha256'])
            assert 5000 < sum(b) < WIDTH*HEIGHT*.8, (name, time)
            intersection = sum(x and y for x, y in zip(a, b))
            union = sum(x or y for x, y in zip(a, b))
            sample.update(silhouetteIoU=intersection/union, nativeForeground=sum(a), referenceForeground=sum(b))
            reference_pixels.append(pixels)
            print(name, time, f"silhouette IoU {intersection/union:.4f}", flush=True)
        repeat = entry['repeat']
        pixels, _ = capture(reference_path.parent / name / repeat['file'], repeat['sha256'])
        assert pixels == reference_pixels[0], name
        changed = changes(reference_pixels[0], reference_pixels[1])
        assert changed > 100, name
        entry.update(repeatPixelsExact=True, animatedPixelsChanged=changed)
    # A foreground threshold is affected by shading and antialiasing. Do not
    # substitute it for manual visual review or a NovelTea cross-target gate.
    report['geometryDiagnosticsComplete'] = True
    report['silhouetteMethod'] = 'max RGB difference from top-left background > 8; intersection over union, no alignment'
    reference_path.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('native_report', type=Path)
    parser.add_argument('reference_report', type=Path)
    args = parser.parse_args()
    review(args.native_report, args.reference_report)
