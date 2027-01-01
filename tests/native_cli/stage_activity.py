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
        hud = {
            "displayName": "HUD", "mount": {"defaultParent": "nt-layout-preview-mount"},
            "rml": {"sourceMode": "file"}, "rcss": {"sourceMode": "file"},
            "lua": {"sourceMode": "none"}, "script": {"enabled": False},
            "contract": {"hud": {"fields": {
                "score": {"type": "integer", "defaultValue": 0}}}}}
        folder = root / "records/layouts/activity-hud"
        folder.mkdir(parents=True)
        (folder / "layout.yaml").write_text(
            json.dumps({"id": "activity-hud", "label": "HUD", "data": hud}), encoding="utf-8")
        (folder / "layout.rml").write_text("<rml><body/></rml>\n", encoding="utf-8")
        (folder / "layout.rcss").write_text("body { color: #ffffff; }\n", encoding="utf-8")
        write("stages", "activity", {
            "space": "canvas-2d", "nodes": [
                {"id": "camera", "camera": {"projection": "canvas-2d",
                                              "referenceSize": [1920, 1080]}},
                {"id": "primary", "controller": {
                    "script": "activity-controller",
                    "hudLayout": "activity-hud",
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
            "stage": {"kind": "staged-room", "room": "hall"},
            "events": [
                event("activity", "run-stage-activity", stage="activity",
                      inputs={"count": {"globalProperty": "activity-count"}},
                      outcomes={"done": {"targetStepId": "finished",
                                         "payloadProperty": "activity-count"}},
                      onCancel="cancelled", onFault="faulted"),
                *[event(name, "show-text", text=name,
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
        scene["events"][0]["showHud"] = False
        write("scenes", "activity-witness", scene)
        without_hud = invoke("test", "run", "activity-mock")["native"]["report"]["steps"]
        assert [(s["handled"], s["expectations"]) for s in without_hud] == \
            [(s["handled"], s["expectations"]) for s in steps], without_hud
        outcome["stageActivityOutcome"]["expectInputs"]["count"] = 8
        write("tests", "activity-mock", data)
        rejected = invoke("test", "run", "activity-mock", expected=6)
        rejected_step = rejected["native"]["report"]["steps"][0]
        assert any(d["code"] == "execution.activity_expected_inputs"
                   for d in rejected_step["diagnostics"]), rejected
        print("Authored Stage Activity mock outcome and input mismatch passed.")

        # Combine the authored Dialogue loop, Profile progression and Activity
        # mock on one public headless timeline. TextLog occurrence-ID jumps and
        # failed candidate hydration are covered by the typed runtime witness;
        # the authored Test input vocabulary does not expose either operation.
        manifest.write_text(
            manifest.read_text(encoding="utf-8") + """
unlocks:
  ending:
    kind: ending
profileProperties:
  visits:
    type: integer
    defaultValue: 0
""", encoding="utf-8")
        outcome["stageActivityOutcome"]["expectInputs"]["count"] = 7
        write("tests", "activity-mock", data)
        write("dialogues", "repeated-visit", {
            "displayName": "Repeated visit",
            "completion": {"kind": "return"},
            "entryBlockId": "start",
            "blocks": [
                {"id": "start", "type": "sequence", "label": "Start",
                 "segments": [{"id": "repeat", "type": "line", "text": "Repeat"}]},
                {"id": "choice", "type": "choice", "label": "Choose"},
                {"id": "finish", "type": "sequence", "label": "Finish",
                 "segments": [{"id": "done", "type": "line", "text": "Done"}]},
            ],
            "edges": [
                {"id": "next", "kind": "next", "fromBlockId": "start", "toBlockId": "choice"},
                *[{"id": name, "kind": "choice", "fromBlockId": "choice", "toBlockId": target,
                   "label": name, "effects": [
                       {"id": "progress", "kind": "run-lua",
                        "source": "assert(Game.profile.set('visits', Game.profile.get('visits') + 1)); "
                                  "assert(Game.profile.unlock('ending'))"}]}
                  for name, target in (("again", "start"), ("finish", "finish"))],
            ],
        })
        scene["events"].insert(0, event("dialogue", "call-dialogue", dialogue="repeated-visit",
                                        startBlockId=None))
        write("scenes", "activity-witness", scene)
        def expectation(id_, kind, key, **fields):
            return {"id": id_, "type": kind, "operator": "eq", key: fields}

        def visits(value):
            return expectation("visits", "expect-profile-property", "profileProperty",
                               id="visits", value=value)

        def unlocked():
            return expectation("ending", "expect-profile-unlocked", "profileUnlocked",
                               id="ending", unlocked=True)

        def count(value):
            return expectation("count", "property", "property", scope="global", ownerId="",
                               propertyId="activity-count", value=value)

        def history(back, forward):
            return expectation("history", "expect-rollback-available", "rollbackAvailable",
                               canRollback=back, canRollforward=forward)

        def step(id_, input_, expectations=(), **fields):
            return {"id": id_, "label": id_, "input": input_,
                    "expectations": list(expectations), **fields}

        steps = [
            step("seed", "set-profile-state", [visits(0)],
                 setProfileState={"properties": {"visits": 0}}),
            step("choice-first", "continue"),
            step("repeat", "dialogue-choice", [visits(1), unlocked()],
                 dialogueChoice={"edgeId": "again"}),
            step("choice-second", "continue"),
            step("finish", "dialogue-choice", [visits(2), unlocked()],
                 dialogueChoice={"edgeId": "finish"}),
            step("advance-done", "continue"),
            outcome,
            step("rewind-activity", "rollback", [count(7), visits(2), unlocked(),
                 history(True, True)], rollback={"steps": 1}),
            step("hold-preentry", "tick", [count(7), visits(2), history(True, True)]),
            step("forward-activity", "rollforward", [count(9), visits(2), unlocked(),
                 history(True, False)], rollforward={"steps": 1}),
            step("rewind-activity-again", "rollback", [count(7), visits(2)],
                 rollback={"steps": 1}),
            step("resume-activity", "continue"),
            step("diverge", "stage-activity-outcome", [count(11), visits(2), unlocked(),
                 history(True, False)],
                 stageActivityOutcome={"outcome": "done", "payload": 11,
                                       "expectInputs": {"count": 7}}),
        ]
        write("tests", "activity-player-loop", {"displayName": "Activity player loop", "steps": steps})
        invoke("validate")
        first = invoke("test", "run", "activity-player-loop")["native"]["report"]
        assert first["passed"], first
        assert invoke("test", "run", "activity-player-loop")["native"]["report"] == first
        print("Combined authored repeated Dialogue, Profile, Activity rewind/forward and divergence passed twice.")


if __name__ == "__main__":
    main()
