#!/usr/bin/env python3
"""Certify actual native and Editor WebGL2 readbacks from one pinned Lighting Reference."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

from spatial_lighting_reference import (
    ROOT, SOURCE, WIDTH, HEIGHT, TOLERANCE, MATCH_FRACTION, TIMES, REGIONS,
    auxiliary_checks, bgra_capture, compare, copy_project, native_samples, semantic_checks,
    validate_fixture,
)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def file_inventory(root, predicate):
    return {str(path.relative_to(root)): digest(path) for path in sorted(root.rglob("*"))
            if path.is_file() and predicate(path)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    preparation = args.preparation.resolve(strict=True)
    web = args.web.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    project = output / "project"
    copy_project(project)
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT))
    report = {
        "checkoutRevision": revision, "dirty": dirty,
        "resolution": [WIDTH, HEIGHT], "locale": "en",
        "cliSha256": digest(cli), "preparationSha256": digest(preparation),
        "webFiles": file_inventory(web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data")),
        "fixtureFiles": file_inventory(SOURCE, lambda p: ".noveltea" not in p.parts
                                        and "__pycache__" not in p.parts),
        "tolerance": {"maxChannelError": TOLERANCE, "minimumMatchingFraction": MATCH_FRACTION},
        "regions": {}, "passed": False,
    }

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    if not any(name.endswith(".wasm") for name in report["webFiles"]):
        raise ValueError("Missing built Editor WASM binary")
    validate_fixture(cli, project)
    electron = ROOT / "editor/node_modules/.bin/electron"
    harness = ROOT / "editor/scripts/certify-stage-transform-delta.cjs"
    originals = {}
    for stage, times in TIMES.items():
        directory = output / stage
        directory.mkdir()
        entry = report["regions"][stage] = {"passed": False}
        native, metadata = native_samples(cli, project, stage, directory)
        originals[stage] = native
        entry.update(native=metadata, nativeSemantics=semantic_checks(stage, native),
                     nativePixelsSha256={t: hashlib.sha256(c.pixels).hexdigest()
                                         for t, c in native.items()})
        save()
        transport = directory / "transport"
        transport.mkdir()
        subprocess.run([str(preparation), "--emit-interactive-witness", str(project),
                        "stage", stage, "en", str(transport), "essl-300"],
                       check=True, timeout=180)
        with (directory / "electron.log").open("w") as log:
            subprocess.run([str(electron), "--no-sandbox", str(harness), str(web),
                            str(transport), "--native-prepared-only",
                            "--lighting-reference-parity"],
                           check=True, timeout=240, stdout=log, stderr=subprocess.STDOUT,
                           env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
        entry["webRenderer"] = json.loads((transport / "wasm-renderer.json").read_text())
        web_captures = {}
        entry["samples"] = {}
        for time in times:
            raw = (transport / f"wasm-{time}.bgra").read_bytes()
            web_captures[time] = bgra_capture(raw)
            entry["samples"][time] = {
                "webPixelsSha256": hashlib.sha256(raw).hexdigest(),
                "subregions": {name: compare(native[time], web_captures[time], bounds)
                               for name, bounds in REGIONS[stage].items()},
            }
        entry["webSemantics"] = semantic_checks(stage, web_captures)
        entry["passed"] = (
            entry["nativeSemantics"]["passed"] and entry["webSemantics"]["passed"]
            and all(rect["passed"] for sample in entry["samples"].values()
                    for rect in sample["subregions"].values())
        )
        save()
    auxiliary = output / "auxiliary"
    auxiliary.mkdir()
    report["auxiliary"] = auxiliary_checks(cli, project, auxiliary, originals)
    report["passed"] = (all(entry["passed"] for entry in report["regions"].values())
                        and all(entry["passed"] for entry in report["auxiliary"].values()))
    save()
    if not report["passed"]:
        failed = [name for group in (report["regions"], report["auxiliary"])
                  for name, entry in group.items() if not entry["passed"]]
        raise SystemExit("Lighting Reference parity failed: " + ", ".join(failed))
    print("Lighting Reference native/Editor WebGL2 readbacks passed all five named regions.")


if __name__ == "__main__":
    main()
