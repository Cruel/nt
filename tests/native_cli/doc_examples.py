"""Exercise every documentation Project through public CLI authoring and playback."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def invoke(cli, project, *args):
    result = subprocess.run(
        [cli, "--no-daemon", "--json", "--project", project, *args],
        capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, (project.name, args, result.stdout, result.stderr)
    response = json.loads(result.stdout)
    assert response["success"], response
    return response


def main(cli, root):
    examples = root / "tests/doc-examples"
    with tempfile.TemporaryDirectory() as temp:
        projects = sorted(p for p in examples.iterdir() if p.is_dir())
        assert {p.name for p in projects} >= {
            "audio-voice-speech", "composition-inputs", "custom-dialogue-layout",
            "model-articulation", "stage-activity-puzzle",
        }
        for source in projects:
            project = shutil.copytree(source, Path(temp) / source.name,
                                      ignore=shutil.ignore_patterns(".noveltea"))
            validation = invoke(cli, project, "validate")
            assert not validation["diagnostics"], validation
            tests = sorted((project / "records/tests").glob("*.yaml"))
            assert tests, source
            for test in tests:
                report = invoke(cli, project, "test", "run", test.stem)["native"]["report"]
                assert report["passed"] and report["steps"], report
                assert all(step["handled"] for step in report["steps"]), report
            if source.name == "model-articulation":
                output = project / "stage.png"
                invoke(cli, project, "render", "stage", "studio", "--backend", "software",
                       "--locale", "en", "--width", "640", "--height", "360",
                       "--output", output)
                assert output.read_bytes().startswith(b"\x89PNG")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
