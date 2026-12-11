"""Exercise Fixture F's public CLI Test and Neutral render contracts.

Negative Test records are isolated in a temporary copy so the permanent
Project's Test suite remains green and validation never sees test-run warnings.
"""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("--semantic-only", action="store_true",
                        help="Run the graphics-free checks only; not a full certification run.")
    parser.add_argument("--compiler-identity",
                        help="Configured native CLI identity for CTest discovery.")
    args = parser.parse_args()
    if args.compiler_identity == "":
        print("SKIP: native compiler identity is not sealed for this build.")
        sys.exit(77)
    cli, source = args.cli.resolve(), args.source.resolve()
    with TemporaryDirectory(prefix="nt-reference-f-") as temp:
        directory = Path(temp)
        root = directory / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-f", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def invoke(*args, expected=0):
            run = subprocess.run([str(cli), "--no-daemon", "--json", "--project",
                                  str(root), *map(str, args)], capture_output=True,
                                 text=True, timeout=180)
            assert run.returncode == expected, (args, run.stdout, run.stderr)
            return json.loads(run.stdout)

        def validate():
            report = invoke("validate")
            assert report["diagnostics"] == [], report

        def expectations(report):
            return {entry["id"]: entry for step in report["native"]["report"]["steps"]
                    for entry in step["expectations"]}

        validate()
        report = invoke("test", "run", "spatial-verified", "--verify-spatial")
        results = expectations(report)
        for id_, verdict in (("normal", "verified"), ("edge", "verified"),
                             ("controller-dependent", "inconclusive")):
            assert results[id_]["passed"], results[id_]
            assert results[id_]["spatial"]["verdict"] == verdict, results[id_]
        edge = results["edge"]["spatial"]["witness"]
        assert 0 < 1922 - edge["x"] < 5 and edge["x"] <= 1920, edge
        assert any(d["code"] == "test.spatial.inconclusive" and d["severity"] == "warning"
                   for d in report["diagnostics"]), report
        validate()

        report = invoke("test", "run", "activity-mock", "--verify-spatial")
        assert all(e["passed"] for e in expectations(report).values()), report
        assert report["native"]["report"]["steps"][0]["preActionSpatial"]["verdict"] == "verified"
        report = invoke("test", "run", "activity-restore-mock", "--verify-spatial")
        assert all(e["passed"] for e in expectations(report).values()), report

        report = invoke("test", "run", "coverage", "--verify-spatial")
        results = expectations(report)
        for id_ in ("gap", "controlled", "uncertain-depth"):
            assert results[id_]["passed"] and results[id_]["spatial"]["verdict"] == "inconclusive", results[id_]
        for id_ in ("sliver", "masked", "material"):
            assert results[id_]["passed"] and results[id_]["spatial"]["verdict"] == "verified", results[id_]
        assert 1099.98 <= results["sliver"]["spatial"]["witness"]["x"] <= 1100, results["sliver"]
        for id_ in ("masked", "material"):
            assert results[id_]["spatial"]["warning"]["code"] == "test.spatial.provisional", results[id_]
        gap_action = report["native"]["report"]["steps"][1]
        assert gap_action["handled"] and gap_action["preActionSpatial"]["verdict"] == "inconclusive", gap_action
        assert results["gap-action-effect"]["passed"], results["gap-action-effect"]
        validate()

        negative = root / "records/tests/spatial-negative.yaml"

        def spatial(target, room="hall", kind="room-feature"):
            return {"id": target, "type": "spatial-clickable", "operator": "present",
                    "spatialClickable": {"targetKind": kind, "targetId": target,
                                         **({"roomId": room} if kind == "room-feature" else {})}}

        def write_test(steps):
            negative.write_text(json.dumps({"id": "spatial-negative", "label": "Negative witnesses",
                                            "data": {"displayName": "Negative witnesses",
                                                     "steps": steps}}), encoding="utf-8")

        write_test([{"id": "start", "label": "Check unreachable", "input": "tick",
                     "expectations": [spatial("outside"), spatial("unknown")]}])
        validate()
        report = invoke("test", "run", "spatial-negative", "--verify-spatial", expected=6)
        results = expectations(report)
        for id_, verdict in (("outside", "proven-unreachable"), ("unknown", "inconclusive")):
            assert not results[id_]["passed"], results[id_]
            assert results[id_]["spatial"]["verdict"] == verdict, results[id_]
        validate()
        negative.unlink()

        write_test([
            {"id": "start", "label": "Enter Canvas", "input": "navigate",
             "navigate": {"exitId": "coverage-canvas"},
             "expectations": [spatial("gap", "coverage-canvas"),
                              spatial("controlled", kind="interactable"),
                              spatial("overlay-covered", "coverage-canvas")]},
            {"id": "blocked", "label": "Do not dispatch covered target", "input": "primary-activate",
             "verifyClickable": True,
             "subjectAction": {"subject": {"kind": "feature", "feature": {
                 "ownerKind": "room", "room": "coverage-canvas", "featureId": "overlay-covered"}}},
             "expectations": [{"id": "no-effect", "type": "property", "operator": "eq",
                               "property": {"scope": "global", "propertyId": "room-clicked", "value": False}}]},
            {"id": "world", "label": "Enter World", "input": "navigate",
             "navigate": {"exitId": "coverage-world"},
             "expectations": [spatial("occluded", "coverage-world"),
                              spatial("uncertain-depth", "coverage-world")]}
        ])
        validate()
        report = invoke("test", "run", "spatial-negative", "--verify-spatial", expected=6)
        results = expectations(report)
        for id_, verdict in (("gap", "inconclusive"), ("controlled", "inconclusive"),
                             ("overlay-covered", "proven-unreachable"), ("occluded", "proven-unreachable"),
                             ("uncertain-depth", "inconclusive")):
            assert not results[id_]["passed"] and results[id_]["spatial"]["verdict"] == verdict, results[id_]
        blocked = report["native"]["report"]["steps"][1]
        assert not blocked["handled"] and blocked["preActionSpatial"]["verdict"] == "proven-unreachable", blocked
        assert results["no-effect"]["passed"], results["no-effect"]
        validate()
        negative.unlink()

        report = invoke("test", "run", "ui-probe")
        assert all(e["passed"] for e in expectations(report).values()), report
        validate()
        print("Fixture F: Activity mock, three-state coverage, provisional witnesses, RuntimeUI selector and warning isolation passed.")
        if args.semantic_only:
            return

        # Render Neutral twice at the same logical time. Neither call may
        # execute Lua or sample the live compass's elapsed-time animation.
        for kind, id_ in (("stage", "compass"), ("room", "hall")):
            hashes = []
            for attempt in range(2):
                path = directory / f"{id_}-{attempt}.png"
                invoke("render", kind, id_, "--output", path, "--time-ms", "500")
                hashes.append(hashlib.sha256(path.read_bytes()).hexdigest())
            assert hashes[0] == hashes[1], (kind, hashes)
            if kind == "stage":
                path = directory / "compass-camera.png"
                invoke("render", kind, id_, "--output", path, "--time-ms", "500",
                       "--camera", "/camera")
                assert hashlib.sha256(path.read_bytes()).hexdigest() == hashes[0]
        print("Fixture F: Neutral render parity passed.")


if __name__ == "__main__":
    main()
