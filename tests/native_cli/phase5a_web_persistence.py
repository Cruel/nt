"""Build and validate the authored W6 Web Profile/Quicksave reload fixture."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve()
    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="nt-phase5a-web-persistence-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(args.source_root / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def write(collection, id_, data):
            folder = root / "records" / collection
            folder.mkdir(exist_ok=True)
            (folder / f"{id_}.yaml").write_text(json.dumps({
                "id": id_, "label": id_, "data": data,
            }), encoding="utf-8")

        def invoke(*command):
            result = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root), *map(str, command)],
                text=True, capture_output=True, timeout=120)
            assert result.returncode == 0, (command, result.stdout, result.stderr)
            return json.loads(result.stdout)

        def increment(name):
            return f"assert(Game.profile.set('{name}', Game.profile.get('{name}') + 1))"

        def content(value):
            return {"markup": "plain", "source": {"kind": "inline", "text": value}}

        def line(id_, label, lua=None):
            result = {"id": id_, "type": "line", "text": content(label)}
            if lua:
                result["effects"] = [{"id": "progress", "kind": "run-lua", "source": lua}]
            return result

        write("dialogues", "persistence", {
            "displayName": "Persistence witness", "entryBlockId": "start",
            "blocks": [{"id": "start", "type": "sequence", "label": "Start",
                        "segments": [
                            line("before", "Before save", increment("visits") +
                                 "; assert(Game.profile.unlock('ending'))"),
                            line("saved", "Saved line", increment("resumes")),
                            line("after", "After load"),
                        ]}],
        })

        def event(id_, type_, **fields):
            return {"id": id_, "label": id_, "type": type_,
                    "timeline": {"trackId": "main", "startMs": 0, "durationMs": 0},
                    **fields}

        write("scenes", "persistence", {
            "displayName": "Persistence witness",
            "stage": {"kind": "staged-room", "room": {"$ref": {"collection": "rooms", "id": "hall"}}},
            "events": [
                event("started", "run-lua", source=increment("starts")),
                event("dialogue", "call-dialogue", dialogue="persistence", startBlockId=None),
            ],
            "terminal": {"kind": "complete-game"},
        })
        manifest = root / "project.yaml"
        text = manifest.read_text(encoding="utf-8")
        assert "entrypoint:\n  kind: room\n  id: hall" in text
        manifest.write_text(text.replace("entrypoint:\n  kind: room\n  id: hall",
                                         "entrypoint:\n  kind: scene\n  id: persistence") + """
unlocks:
  ending:
    kind: ending
profileProperties:
  starts:
    type: integer
    defaultValue: 0
  visits:
    type: integer
    defaultValue: 0
  resumes:
    type: integer
    defaultValue: 0
""", encoding="utf-8")

        def property_is(name, value):
            return {"id": name, "type": "expect-profile-property", "operator": "eq",
                    "profileProperty": {"id": name, "value": value}}

        def unlocked():
            return {"id": "ending", "type": "expect-profile-unlocked", "operator": "eq",
                    "profileUnlocked": {"id": "ending", "unlocked": True}}

        def step(id_, input_, *expectations):
            return {"id": id_, "label": id_, "input": input_,
                    "expectations": list(expectations)}

        write("tests", "persistence", {
            "displayName": "Persistence witness", "preview": {"selectedStepId": "start"},
            "steps": [
                step("start", "tick", property_is("starts", 1), property_is("visits", 0)),
                step("advance", "continue", property_is("visits", 1), unlocked()),
                step("save", "quick-save", property_is("resumes", 0)),
                step("advance-saved", "continue", property_is("resumes", 1)),
                step("load", "quick-load", property_is("resumes", 1), unlocked()),
                step("resume-saved", "continue", property_is("visits", 1), property_is("resumes", 2)),
            ],
        })
        invoke("validate")
        report = invoke("test", "run", "persistence")["native"]["report"]
        assert report["passed"], report
        print("Authored Web persistence fixture passed headless semantic admission.", flush=True)
        invoke("package", "export", "--output", output, "--allow-localization-warnings")
        print(f"Exported {output}", flush=True)


if __name__ == "__main__":
    main()
