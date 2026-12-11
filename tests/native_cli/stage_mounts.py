"""Certify authored and Lua Stage mount targets through native Project admission and packaging."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from stage_preparation import write_image


cli, source = (Path(value).resolve() for value in sys.argv[1:3])


def main():
    with TemporaryDirectory(prefix="nt-stage-mounts-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def invoke(*args, expected=0):
            result = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root), *map(str, args)],
                text=True, capture_output=True, timeout=120)
            assert result.returncode == expected, (args, result.returncode, result.stdout, result.stderr)
            return json.loads(result.stdout)

        paths = set()
        for index, name in enumerate(("session-overlay", "scene-overlay", "literal-overlay",
                                      "computed-overlay", "controller-overlay")):
            _, path = write_image(root, name, (16 + index, 32, 64))
            paths.add(path)
            (root / "records/stages" / f"{name}.yaml").write_text(
                f"""id: {name}
label: {name}
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {{projection: canvas-2d, referenceSize: [1920, 1080]}}
    - id: icon
      bounds: {{x: 0, "y": 0, width: 100, height: 100}}
      visual: {{kind: image, image: {name}}}
""", encoding="utf-8")
        manifest = root / "project.yaml"
        manifest.write_text(manifest.read_text(encoding="utf-8") + """
sessionStages:
  - slotId: hud-overlay
    stage: {$ref: {collection: stages, id: session-overlay}}
    order: 4
    bounds: {x: 0.75, "y": 0, width: 0.25, height: 0.25}
    duringModalActivity: visible
""", encoding="utf-8")
        (root / "records/scripts/bootstrap.yaml").write_text(
            (root / "records/scripts/bootstrap.yaml").read_text(encoding="utf-8") + """
  additionalDependencies:
    targets:
      - {kind: record, collection: stages, id: computed-overlay}
""", encoding="utf-8")
        (root / "scripts/bootstrap.lua").write_text("""
return {
  mount = function()
    local stage = 'computed-' .. 'overlay'
    assert(noveltea.stages.mount('computed', stage, {owner='session'}))
    assert(noveltea.stages.mount('literal', 'literal-overlay', {owner='session'}))
  end,
}
""", encoding="utf-8")
        stage = root / "records/stages/layered.yaml"
        stage.write_text(stage.read_text(encoding="utf-8") + """
    - id: controller-root
      controller:
        script: bootstrap
        fixedStepMs: 16
        dependencies:
          stages: [{$ref: {collection: stages, id: controller-overlay}}]
""", encoding="utf-8")
        (root / "records/scenes").mkdir(exist_ok=True)
        scene = root / "records/scenes/mount-witness.yaml"
        scene.write_text("""
id: mount-witness
label: Mount witness
data:
  displayName: Mount witness
  stage: {kind: inherited}
  events:
    - id: mount
      label: Mount overlay
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      type: mount-stage
      owner: invocation
      slotId: overlay
      stage: {$ref: {collection: stages, id: scene-overlay}}
      admitsInput: false
    - id: unmount
      label: Unmount overlay
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      completionDependencies: [mount]
      type: unmount-stage
      owner: invocation
      slotId: overlay
  terminal: {kind: return, outcome: null}
""", encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            output = Path(temp) / "mounted.ntpkg"
            invoke("package", "export", "--output", output)
            with ZipFile(output) as package:
                game = json.loads(package.read("game"))
                assert paths <= set(package.namelist()), paths - set(package.namelist())
            assert game["sessionStages"][0]["stage"] == {"kind": "stage", "id": "session-overlay"}
            assert game["sessionStages"][0]["duringModalActivity"] == "visible"
            events = next(s["program"]["events"] for s in game["definitions"]["scenes"]
                          if s["id"] == "mount-witness")
            assert events[0]["instruction"]["stage"] == {"kind": "stage", "id": "scene-overlay"}
            assert events[0]["instruction"]["admitsInput"] is False
            assert events[1]["instruction"]["kind"] == "unmount-stage"
            controller = next(node["controller"] for s in game["stages"] for node in s["nodes"]
                              if "controller" in node)
            assert controller["dependencies"]["stages"] == [
                {"kind": "stage", "id": "controller-overlay"}]
        # An authored reference must fail closed when its target is absent.
        scene.write_text(scene.read_text(encoding="utf-8").replace("id: scene-overlay", "id: missing-stage"),
                         encoding="utf-8")
        rejected = invoke("validate", expected=4)
        assert any("missing-stage" in d["message"] or "missing-stage" in d["path"]
                   for d in rejected["diagnostics"]), rejected


if __name__ == "__main__":
    main()
