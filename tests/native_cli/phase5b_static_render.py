"""Phase 5B focused CLI render: speech-driven offsets stay neutral at fixed time."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from focused_render import decode_png


cli, source = (Path(value).resolve() for value in sys.argv[1:3])

with TemporaryDirectory(prefix="nt-phase5b-static-") as temporary:
    root = Path(temporary)
    project = root / "project"
    shutil.copytree(source / "tests/projects/spatial-reference-a", project,
                    ignore=shutil.ignore_patterns(".noveltea"))
    stage = {"id": "speech-witness", "label": "Speech witness", "data": {
        "space": "canvas-2d", "nodes": [
            {"id": "camera", "camera": {"projection": "canvas-2d",
                                        "referenceSize": [1920, 1080]}},
            {"id": "sprite", "bounds": {"x": 240, "y": 180, "width": 480, "height": 360},
             "visual": {"kind": "image", "image": "red"}},
        ]}}
    record = project / "records/stages/speech-witness.yaml"
    output = root / "render.png"

    def render(time_ms):
        result = subprocess.run(
            [str(cli), "--no-daemon", "--json", "--project", str(project),
             "render", "stage", "speech-witness", "--backend", "software",
             "--output", str(output), "--width", "320", "--height", "180",
             "--time-ms", str(time_ms)],
            capture_output=True, text=True, timeout=60,
            env={**os.environ, "NOVELTEA_NO_DAEMON": "1"})
        assert result.returncode == 0, (result.stdout, result.stderr)
        response = json.loads(result.stdout)
        assert response["success"], response
        assert response["render"]["id"] == "speech-witness", response
        return decode_png(output)

    record.write_text(json.dumps(stage), encoding="utf-8")
    baseline = render(0)
    assert baseline[:2] == (320, 180), baseline[:2]
    assert bytes((224, 32, 32, 255)) in baseline[2], "Missing visible reference sprite"
    stage["data"]["nodes"][1]["reactiveDrivers"] = [
        {"type": "speech-reactive", "property": "position", "clock": "gameplay",
         "source": "auto", "attackMs": 40, "releaseMs": 200, "amplitude": [500, 0, 0]},
        {"type": "speech-reactive", "property": "position", "clock": "unscaled",
         "source": "voice", "attackMs": 20, "releaseMs": 150, "amplitude": [0, 500, 0]},
    ]
    record.write_text(json.dumps(stage), encoding="utf-8")
    for time_ms in (125, 750, 0, 125):
        assert render(time_ms) == baseline, f"Speech-reactive static render differed at {time_ms}ms"
    print("Phase 5B static focused CLI: both speech-reactive clocks render neutral pixels")
