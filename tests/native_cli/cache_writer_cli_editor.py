"""#593/#745: real saved CLI owners publish; the Electron addon imports read-only.

Usage: python3 cache_writer_cli_editor.py <noveltea-cli> <node-addon> <repo-root>
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


cli = Path(sys.argv[1]).resolve()
addon = Path(sys.argv[2]).resolve()
repository = Path(sys.argv[3]).resolve()
fixture = repository / "editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project"
host = repository / "tests/native_cli/cache_writer_editor_host.mjs"


class Editor:
    def __init__(self, project):
        env = {**os.environ, "NOVELTEA_CLI_CERTIFICATION_IDLE_QUIET_MS": "300"}
        self.child = subprocess.Popen(
            ["node", str(host), str(addon), str(project), str(cli)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            env=env,
            text=True, bufsize=1,
        )
        assert self.read().get("ready")

    def read(self):
        line = self.child.stdout.readline()
        assert line, (self.child.poll(), self.child.stderr.read())
        return json.loads(line)

    def command(self, action):
        self.child.stdin.write(action + "\n")
        self.child.stdin.flush()
        response = self.read()
        assert response.get("ok"), response
        return response

    def close(self):
        if self.child.poll() is None:
            self.command("close")
            self.child.communicate(timeout=15)
            assert self.child.returncode == 0

    def kill(self):
        if self.child.poll() is None:
            self.child.kill()
            self.child.communicate(timeout=15)


def until(callback, predicate, timeout=24):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = callback()
        if predicate(result):
            return result
        time.sleep(0.14)
    raise AssertionError("Native host writer election timed out")


def change_label(project, label):
    path = project / "records/rooms/unrelated.yaml"
    source = path.read_text(encoding="utf-8")
    import re
    assert re.search(r"^label: .*", source, re.M)
    path.write_text(re.sub(r"^label: .*", f"label: {label}", source, count=1, flags=re.M),
                    encoding="utf-8")


# Darwin limits the entire AF_UNIX sun_path to 104 bytes. The regular
# /var/folders/... temporary root plus the private daemon identity exceeds
# that limit even before the editor creates a Project. Keep the test's
# private root short, just like the other macOS native CLI certifications.
macos = sys.platform == "darwin"
with tempfile.TemporaryDirectory(prefix="nt-ch-" if macos else "noveltea-cache-real-hosts-",
                                 dir="/tmp" if macos else None) as directory:
    temp = Path(directory)
    env = os.environ.copy()
    env.pop("NOVELTEA_NO_DAEMON", None)
    env.update(NOVELTEA_CLI_CERTIFICATION="1",
               NOVELTEA_CLI_CERTIFICATION_IDLE_QUIET_MS="300",
               NOVELTEA_CLI_CERTIFICATION_DAEMON_RUNTIME_ROOT=str(temp / ("d" if macos else "daemon")))
    editors = []

    def run(*argv, expected=0):
        finished = subprocess.run([str(cli), "--json", *map(str, argv)],
                                  env=env, text=True, capture_output=True, timeout=90)
        assert finished.returncode == expected and not finished.stderr, (argv, finished)
        return json.loads(finished.stdout)

    def validate(project, local=False):
        response = run(*(["--no-daemon"] if local else []), "--project", project, "validate")
        assert response["success"], response
        return response

    def editor(project):
        result = Editor(project)
        editors.append(result)
        return result

    try:
        # Editor first: it never acquires the saved writer lock. The CLI can
        # validate and publish even while the editor owns a working Project.
        project = temp / "editor-first"
        shutil.copytree(fixture, project, ignore=shutil.ignore_patterns(".noveltea"))
        ledger = project / ".noveltea/cache/authoring/native-clean-current.json"
        e = editor(project)
        assert e.command("validate")["valid"]
        assert not ledger.exists(), "Editor must not publish a saved ledger"
        assert not ledger.with_name("native-clean-writer.lock").exists()
        first = validate(project)
        until(lambda: e.command("tick"), lambda _: ledger.exists())
        assert validate(project, local=True)["diagnostics"] == first["diagnostics"]
        run("daemon", "stop")
        baseline = ledger.read_bytes()
        change_label(project, "Edited while only the editor is active")
        assert e.command("validate")["valid"]
        e.command("tick")
        e.close()
        assert ledger.read_bytes() == baseline, "Editor shutdown must not publish"
        assert validate(project, local=True)["success"]
        assert ledger.read_bytes() != baseline, "Saved CLI must publish the changed generation"

        # Daemon first: its resident owns the writer lock, while an editor
        # validates and observes without changing the persisted ledger.
        project = temp / "daemon-first"
        shutil.copytree(fixture, project, ignore=shutil.ignore_patterns(".noveltea"))
        ledger = project / ".noveltea/cache/authoring/native-clean-current.json"
        validate(project)
        e = editor(project)
        assert e.command("validate")["valid"]
        until(lambda: e.command("tick"), lambda _: ledger.exists())
        before_working = ledger.read_bytes()
        saved_sources = (project / "records/rooms/start.yaml").read_bytes()
        working = e.command("working-validate")
        assert working["valid"] and not working["diagnostics"], working
        assert ledger.read_bytes() == before_working, "Working worker changed saved ledger"
        assert (project / "records/rooms/start.yaml").read_bytes() == saved_sources
        # Daemon may have published during idle, but the editor cannot mutate
        # a ledger whose ownership belongs to the daemon.
        old = ledger.read_bytes() if ledger.exists() else None
        change_label(project, "Change observed by nonowner editor")
        assert e.command("validate")["valid"]
        assert (ledger.read_bytes() if ledger.exists() else None) == old
        assert validate(project)["success"]
        run("daemon", "stop")
        # Once the daemon has exited, the editor remains a reader, not a
        # replacement writer. The direct saved CLI can still publish.
        settled = ledger.read_bytes()
        change_label(project, "Changed after the saved owner exited")
        assert e.command("validate")["valid"]
        e.command("tick")
        assert ledger.read_bytes() == settled
        assert validate(project, local=True)["success"]
        assert ledger.read_bytes() != settled
        e.close()
        assert not run("daemon", "status")["daemon"]["running"]
    finally:
        for e in editors:
            e.kill()
        run("daemon", "stop")

print("Real saved CLI/editor read-only cache interoperation passed.")
