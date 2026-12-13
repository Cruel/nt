#!/usr/bin/env python3
"""Fixture G native/real Electron WebGL Stage Text icon scrub comparison.

The native prepared transport, authored assets and both independent renderers
are used without rebuilding a synthetic description of either Stage.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

from focused_render import decode_png, require
from spatial_reference_d_wasm import compare, digest, FULL, WIDTH, HEIGHT


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    cli, preparation, web = (getattr(args, name).resolve(strict=True)
                              for name in ("cli", "preparation", "web"))
    source = Path(__file__).resolve().parents[2]
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    project = output / "project"
    shutil.copytree(source / "tests/projects/spatial-reference-g", project,
                    ignore=shutil.ignore_patterns(".noveltea"))
    report = {
        "checkoutRevision": subprocess.check_output(["git", "rev-parse", "HEAD"],
                                                     cwd=source, text=True).strip(),
        "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=source)),
        "cliSha256": digest(cli),
        "preparationSha256": digest(preparation),
        "webFiles": {str(p.relative_to(web)): digest(p) for p in sorted(web.rglob("*"))
                     if p.is_file() and p.suffix in (".wasm", ".js", ".html", ".data")},
        "tolerance": {"pixelDisplacement": 2, "unmatchedFraction": 0.05,
                      "coverageRatio": [0.85, 1.15]},
        "stages": {},
    }
    require(any(name.endswith(".wasm") for name in report["webFiles"]), "Missing Web binary")

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    for stage, component in (("canvas", 0), ("world", 1)):
        transport = output / stage
        transport.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(project),
                        "stage", stage, "en", str(transport), "essl-300"],
                       check=True, timeout=120)
        with (transport / "electron.log").open("w") as log:
            subprocess.run([str(source / "editor/node_modules/.bin/electron"), "--no-sandbox",
                            str(source / "editor/scripts/certify-stage-transform-delta.cjs"),
                            str(web), str(transport), "--native-prepared-only", "--fixture-g-parity"],
                           check=True, timeout=180, stdout=log, stderr=subprocess.STDOUT,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
        entry = {"renderer": json.loads((transport / "wasm-renderer.json").read_text()),
                 "samples": {}}
        report["stages"][stage] = entry
        for time in (0, 500, 1000):
            png = transport / f"native-{time}.png"
            response = subprocess.run([str(cli), "--no-daemon", "--json", "--project", str(project),
                                       "render", "stage", stage, "--backend", "software",
                                       "--locale", "en", "--width", str(WIDTH), "--height", str(HEIGHT),
                                       "--time-ms", str(time), "--output", str(png)],
                                      check=True, capture_output=True, text=True, timeout=120)
            width, height, native = decode_png(png)
            require((width, height) == (WIDTH, HEIGHT), "Wrong native capture dimensions")
            wasm = (transport / f"wasm-{time}.bgra").read_bytes()

            def icon(r, g, b):
                channels = (r, g, b)
                return (channels[component] > (200 if time == 1000 else 20) and
                        channels[component] > 1.5 * max(c for i, c in enumerate(channels)
                                                        if i != component))

            metrics = compare(native, wasm, FULL, icon, empty_expected=time == 0)
            entry["samples"][str(time)] = {
                "nativeRenderer": json.loads(response.stdout)["render"],
                "nativePixelSha256": hashlib.sha256(native).hexdigest(),
                "wasmPixelSha256": hashlib.sha256(wasm).hexdigest(),
                "metrics": metrics,
            }
            save()
            require(metrics["passed"], f"{stage} at {time}: {metrics}")
    report["passed"] = True
    save()
    print("Fixture G Web editor preview: Canvas and World icon pixel parity and repeated scrub passed.")


if __name__ == "__main__":
    main()
