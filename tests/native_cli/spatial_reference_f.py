"""Exercise Fixture F's public CLI Test and Neutral render contracts.

Negative Test records are isolated in a temporary copy so the permanent
Project's Test suite remains green and validation never sees test-run warnings.
"""

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


cli, source = (Path(value).resolve() for value in sys.argv[1:3])


def main():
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
        assert any(d["code"] == "test.spatial.inconclusive" and d["severity"] == "warning"
                   for d in report["diagnostics"]), report
        validate()

        report = invoke("test", "run", "activity-mock", "--verify-spatial")
        assert all(e["passed"] for e in expectations(report).values()), report
        assert report["native"]["report"]["steps"][0]["preActionSpatial"]["verdict"] == "verified"

        negative = root / "records/tests/spatial-negative.yaml"

        def spatial(target, allowed=False):
            return {"id": target, "type": "spatial-clickable", "operator": "present",
                    "spatialClickable": {"targetKind": "room-feature", "roomId": "hall",
                                         "targetId": target, "allowInconclusive": allowed}}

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

        # Render Neutral twice at the same logical time. Neither call may
        # execute Lua or sample the live compass's elapsed-time animation.
        for kind, id_ in (("stage", "compass"), ("room", "hall")):
            hashes = []
            for attempt in range(2):
                path = directory / f"{id_}-{attempt}.png"
                invoke("render", kind, id_, "--output", path, "--time-ms", "500")
                hashes.append(hashlib.sha256(path.read_bytes()).hexdigest())
            assert hashes[0] == hashes[1], (kind, hashes)
        print("Fixture F: Activity mock, three-state clickability, warning isolation and Neutral render parity passed.")


if __name__ == "__main__":
    main()
