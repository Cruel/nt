#!/usr/bin/env python3
"""Fail-closed Room cutover witnesses against a disposable Feature Lab copy."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def validate(cli, project):
    result = subprocess.run([str(cli), "--no-daemon", "--project", str(project),
                             "validate", "--json"], capture_output=True, text=True)
    return result.returncode, json.loads(result.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="noveltea-room-cutover-") as tmp:
        project = Path(tmp) / "feature-lab"
        shutil.copytree(ROOT / "tests/projects/feature-lab", project,
                        ignore=shutil.ignore_patterns(".noveltea"))
        code, result = validate(cli, project)
        if code != 0 or not result["success"]:
            raise RuntimeError(f"Unmodified Feature Lab must validate: {result}")
        room = project / "records/rooms/dialogue-presentation-stage.yaml"
        original = room.read_text()
        for case, addition in (("legacy-only", "  background: {color: '#101010'}\n"),
                               ("mixed", "  hotspots: []\n")):
            if case == "legacy-only":
                room.write_text("id: dialogue-presentation-stage\nlabel: Legacy\ndata:\n"
                                "  displayName: Legacy\n" + addition)
            else:
                if original.count("\ndata:\n") != 1:
                    raise RuntimeError("Unexpected Feature Lab Room source")
                room.write_text(original.replace("\ndata:\n", "\ndata:\n" + addition))
            code, result = validate(cli, project)
            diagnostics = result["diagnostics"]
            if (code == 0 or result["success"] or not any(
                    d["code"] == "room.retired_spatial_field" and
                    d["path"].startswith("/rooms/dialogue-presentation-stage/")
                    for d in diagnostics)):
                raise RuntimeError(f"{case}: expected retired Room field rejection: {result}")
            print(f"{case}: rejected retired Room presentation")
            room.write_text(original)
        code, result = validate(cli, project)
        if code != 0 or not result["success"]:
            raise RuntimeError(f"Restored Feature Lab must validate: {result}")


if __name__ == "__main__":
    main()
