#!/usr/bin/env python3
"""Exercise a native-prepared Stage Controller in the actual Web preview widget."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("preparation", "web", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--electron", type=Path)
    args = parser.parse_args()
    source = Path(__file__).resolve().parents[2]
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    project = output / "project"
    shutil.copytree(source / "tests/projects/spatial-reference-a", project,
                    ignore=shutil.ignore_patterns(".noveltea"))
    (project / "records/stages/controller-witness.yaml").write_text("""id: controller-witness
label: Controller Witness
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
    - id: controller
      controller:
        script: bootstrap
        activityContract:
          inputs: {count: {type: integer}}
          outcomes: {done: {payload: {type: integer}}}
          allowCancel: true
""")
    (project / "records/variables").mkdir()
    (project / "records/variables/count.yaml").write_text(
        "id: count\nlabel: Count\ndata:\n  type: integer\n  value: 7\n")
    (project / "scripts/bootstrap.lua").write_text("""return {
    on_mount = function(ctx, inputs)
        assert(Game.prop('count') == 7)
        assert(not Game.set_prop('count', 99))
        assert(Game.prop('count') == 7)
        assert(ctx:spawn_node())
        if inputs.count == 9 then assert(ctx:finish('done', 9)) end
    end
}
""")
    transport = output / "transport"
    transport.mkdir()
    subprocess.run([str(args.preparation.resolve(strict=True)), "--emit-interactive-witness",
                    str(project), "stage", "controller-witness", "en", str(transport),
                    "essl-300"], check=True, timeout=120)
    electron = args.electron or source / "editor/node_modules/.bin/electron"
    with (output / "electron.log").open("w") as log:
        subprocess.run([str(electron.resolve(strict=True)), "--no-sandbox",
                        str(source / "editor/scripts/certify-stage-transform-delta.cjs"),
                        str(args.web.resolve(strict=True)), str(transport),
                        "--native-prepared-only", "--controller-playback"],
                       cwd=source, check=True, timeout=180, stdout=log, stderr=subprocess.STDOUT,
                       env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})


if __name__ == "__main__":
    main()
