"""Exercise authored Stage Activity lowering and headless outcome parity through the public CLI."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


cli, source = (Path(value).resolve() for value in sys.argv[1:3])
if len(sys.argv) > 3 and not sys.argv[3]:
    print("SKIP: native compiler identity is not sealed for this build.")
    sys.exit(77)


def main():
    with TemporaryDirectory(prefix="nt-stage-activity-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def write(collection, id_, data):
            folder = root / "records" / collection
            folder.mkdir(exist_ok=True)
            path = folder / f"{id_}.yaml"
            path.write_text(json.dumps({"id": id_, "label": id_, "data": data}),
                            encoding="utf-8")
            return path

        def ref(collection, id_):
            return {"$ref": {"collection": collection, "id": id_}}

        def invoke(*args, expected=0):
            result = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root), *args],
                text=True, capture_output=True, timeout=120)
            assert result.returncode == expected, (args, result.stdout, result.stderr)
            return json.loads(result.stdout)

        write("variables", "activity-count", {"type": "integer", "value": 7})
        # Any attempt to run the Stage's controller in headless tests must fail.
        write("scripts", "activity-controller", {
            "source": {"kind": "project-file", "path": "scripts/activity-controller.lua"}})
        (root / "scripts/activity-controller.lua").write_text(
            "return { on_mount = function() error('headless controller must not execute') end }\n",
            encoding="utf-8")
        write("stages", "activity", {
            "space": "canvas-2d", "nodes": [
                {"id": "camera", "camera": {"projection": "canvas-2d",
                                              "referenceSize": [1920, 1080]}},
                {"id": "primary", "controller": {
                    "script": ref("scripts", "activity-controller"),
                    "activityContract": {
                        "inputs": {"count": {"type": "integer"}},
                        "outcomes": {"done": {"payload": {"type": "integer"}}},
                        "allowCancel": True
                    }
                }}
            ]})

        def event(id_, type_, **fields):
            return {"id": id_, "label": id_, "type": type_,
                    "timeline": {"trackId": "main", "startMs": 0, "durationMs": 0},
                    **fields}

        scene = {
            "displayName": "Activity witness",
            "stage": {"kind": "staged-room", "room": ref("rooms", "hall")},
            "events": [
                event("activity", "run-stage-activity", stage=ref("stages", "activity"),
                      inputs={"count": {"globalProperty": ref("variables", "activity-count")}},
                      outcomes={"done": {"targetStepId": "finished",
                                         "payloadProperty": ref("variables", "activity-count")}},
                      onCancel="cancelled", onFault="faulted"),
                *[event(name, "show-text", text={"markup": "plain",
                       "source": {"kind": "inline", "text": name}},
                       speaker=None, wait="input")
                  for name in ("finished", "cancelled", "faulted")],
            ],
            "terminal": {"kind": "complete-game"},
        }
        write("scenes", "activity-witness", scene)
        manifest = root / "project.yaml"
        original = manifest.read_text(encoding="utf-8")
        assert "entrypoint:\n  kind: room\n  id: hall" in original
        manifest.write_text(original.replace("entrypoint:\n  kind: room\n  id: hall",
                                             "entrypoint:\n  kind: scene\n  id: activity-witness"),
                            encoding="utf-8")
        outcome = {"id": "settle", "label": "Settle activity", "input": "stage-activity-outcome",
                   "stageActivityOutcome": {"outcome": "done", "payload": 9,
                                            "expectInputs": {"count": 7}},
                   "expectations": [{"id": "payload", "type": "property", "operator": "eq",
                                     "property": {"scope": "global", "ownerId": "",
                                                  "propertyId": "activity-count", "value": 9}}]}
        data = {"displayName": "Activity mock", "steps": [outcome]}
        write("tests", "activity-mock", data)
        invoke("validate")
        report = invoke("test", "run", "activity-mock")
        steps = report["native"]["report"]["steps"]
        assert steps[0]["handled"] and steps[0]["expectations"][0]["passed"], report
        outcome["stageActivityOutcome"]["expectInputs"]["count"] = 8
        write("tests", "activity-mock", data)
        rejected = invoke("test", "run", "activity-mock", expected=6)
        rejected_step = rejected["native"]["report"]["steps"][0]
        assert any(d["code"] == "execution.activity_expected_inputs"
                   for d in rejected_step["diagnostics"]), rejected
        print("Authored Stage Activity mock outcome and input mismatch passed.")


if __name__ == "__main__":
    main()
