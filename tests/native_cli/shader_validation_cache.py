"""Resident public-validation shader reuse, dependency and integrity certification."""

import json
from contextlib import contextmanager
import time
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


cli = Path(sys.argv[1]).resolve()
fixture = Path(sys.argv[2]).resolve()

@contextmanager
def private_daemon_fixture():
    # The broker's five-second idle cache writer may still publish while
    # Python tears down the temporary Project. Stop and await the exact
    # private daemon before removing its cache and runtime directories.
    # macOS Unix-domain sockets have a 104-byte sun_path limit. The default
    # runner's /var/folders/.../T path plus the private broker socket exceeds it.
    # Keep the private daemon under a short, unique /tmp root on that host.
    with TemporaryDirectory(prefix="nt-sh-", dir="/tmp" if sys.platform == "darwin" else None) as temporary:
        root = Path(temporary)
        try:
            yield root
        finally:
            environment = {
                **os.environ,
                "NOVELTEA_CLI_CERTIFICATION": "1",
                "NOVELTEA_CLI_CERTIFICATION_DAEMON_RUNTIME_ROOT": str(root / "daemon"),
            }
            environment.pop("NOVELTEA_NO_DAEMON", None)
            command = [str(cli), "--json", "daemon"]
            stopped = subprocess.run(command + ["stop"], env=environment,
                                     capture_output=True, text=True, timeout=30)
            assert stopped.returncode == 0, (stopped.stdout, stopped.stderr)
            deadline = time.monotonic() + 15
            while True:
                status = subprocess.run(command + ["status"], env=environment,
                                        capture_output=True, text=True, timeout=15)
                assert status.returncode == 0, (status.stdout, status.stderr)
                if not json.loads(status.stdout)["daemon"]["running"]:
                    break
                if time.monotonic() >= deadline:
                    raise AssertionError("Private certification daemon survived stop")
                time.sleep(.1)
            # A stopped broker can briefly leave an owner completing its
            # final disk-ledger write. Do not tear down the same Project
            # directory until the elected writer has released its OS lock.
            lock_path = root / "project/.noveltea/cache/authoring/native-clean-writer.lock"
            if lock_path.exists():
                with lock_path.open("r+b") as lock:
                    while True:
                        try:
                            if os.name == "nt":
                                import msvcrt
                                lock.seek(0)
                                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
                                msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
                            else:
                                import fcntl
                                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                                fcntl.flock(lock.fileno(), fcntl.LOCK_UN)
                            break
                        except OSError:
                            if time.monotonic() >= deadline:
                                raise AssertionError("Departing shader cache writer retained lock")
                            time.sleep(.1)


with private_daemon_fixture() as root:
    project = root / "project"
    shutil.copytree(fixture, project, ignore=shutil.ignore_patterns(".noveltea"))
    env = {
        **os.environ,
        "NOVELTEA_VALIDATION_WORK_PROFILE": "1",
        "NOVELTEA_CLI_CERTIFICATION": "1",
        "NOVELTEA_CLI_CERTIFICATION_DAEMON_RUNTIME_ROOT": str(root / "daemon"),
    }
    env.pop("NOVELTEA_NO_DAEMON", None)

    def validate(success=True, local=False):
        process = subprocess.run(
            [str(cli), "--json", *(["--no-daemon"] if local else []),
             "--project", str(project), "validate"],
            env=env, capture_output=True, text=True, timeout=180)
        assert not process.stderr, process.stderr
        response = json.loads(process.stdout)
        assert response["success"] == success, (process.returncode, response)
        return response

    def work(response, name):
        return response["validationWork"].get(name, 0)

    def signature(response):
        return response["diagnostics"]

    def assert_idle_stage(response):
        assert work(response, "shaderCompileRuns") == 0, response["validationWork"]
        stage_reuse = work(response, "shaderStageReuses")
        assert stage_reuse in (0, 1), response["validationWork"]
        # Linux has inode + parent-directory inotify coverage. Windows may
        # lack the required NTFS journal privileges/filesystem; macOS's
        # FSEvents cannot prove external hard-link writes. In either case a
        # conservative SHA-256 fallback must remain a supported path.
        if sys.platform.startswith("linux"):
            assert stage_reuse == 1, response["validationWork"]
        if sys.platform == "darwin":
            assert stage_reuse == 0, response["validationWork"]
        proofs = response["validationWork"]["endToEnd"]
        if stage_reuse:
            assert work(response, "shaderValidationCalls") == 0, response["validationWork"]
            assert work(response, "shaderOutputProofs") == 0, response["validationWork"]
            assert proofs["shaderProofReads"] == proofs["shaderProofHashes"] == 0
            assert proofs["shaderBytesRead"] == proofs["shaderBytesHashed"] == 0
        else:
            assert work(response, "shaderValidationCalls") == 1, response["validationWork"]
            assert proofs["shaderProofReads"] > 0, response["validationWork"]
            assert proofs["shaderProofHashes"] > 0, response["validationWork"]

    shader = project / "shaders/lab-invert.fs.sc"
    common = project / "shaders/memo-common.sh"
    nested = project / "shaders/memo-nested.inc"
    nested.write_text("// shared shader leaf\n")
    common.write_text('#include "memo-nested.inc"\n')
    original = shader.read_text()
    shader.write_text(original.replace("#include <bgfx_shader.sh>",
                                       '#include <bgfx_shader.sh>\n#include "memo-common.sh"'))

    first = validate()
    assert work(first, "shaderCompileRuns") > 0, first["validationWork"]
    assert first["validationWork"]["endToEnd"]["shaderProofReads"] > 0
    initial_diagnostics = signature(first)
    warm = validate()
    assert_idle_stage(warm)
    assert work(warm, "materialInputReuses") == 1
    assert work(warm, "materialInterfaceValidations") == 0
    assert signature(warm) == initial_diagnostics
    assert signature(validate(local=True)) == initial_diagnostics

    # Unrelated saved Room metadata must not prepare Materials or stage shaders.
    room = project / "records/rooms/feature-lab-home.yaml"
    room.write_text(room.read_text().replace(
        "label: Feature Lab Home", "label: Feature Lab Home - cache check"))
    label = validate()
    assert_idle_stage(label)
    assert work(label, "materialInputReuses") == 1
    assert work(label, "materialInterfaceValidations") == 0
    assert label["validationWork"]["endToEnd"]["materialShaderPreparations"] == 0
    assert signature(label) == initial_diagnostics

    # The canonical recursive resolver reports a nested dependency. Only its
    # consuming program loses cached evidence, not unrelated preset programs.
    nested.write_text("// edited shared shader leaf\n")
    changed = validate()
    assert work(changed, "shaderCompileRuns") == 1, changed["validationWork"]
    assert work(changed, "shaderProgramsReused") > 0
    assert work(changed, "materialInterfaceValidations") >= 1
    assert work(changed, "materialInterfaceReuses") > 0
    if sys.platform.startswith("linux"):
        physical = changed["validationWork"]["endToEnd"]
        # The stage was invalidated, but its unrelated output and materialized
        # include files remain individually watched and SHA-256-certified.
        # Re-hashing every cached program here is the #599 regression.
        assert physical["shaderProofReads"] <= 20, physical
        assert physical["shaderProofHashes"] <= 20, physical
        assert physical["shaderBytesRead"] <= 1_000_000, physical
        assert physical["shaderBytesHashed"] <= 1_000_000, physical
    assert signature(changed) == initial_diagnostics
    assert work(validate(), "shaderCompileRuns") == 0

    # Missing-include is a deterministic negative result. Creation of the
    # missing leaf must revoke it even after a fresh native Project admission.
    nested.write_text('#include "memo-repaired.sh"\n')
    broken = validate(False)
    assert any("shader" in item["code"] for item in broken["diagnostics"]), broken
    repeat = validate(False)
    assert work(repeat, "shaderCompileRuns") == 0, repeat["validationWork"]
    (project / "shaders/memo-repaired.sh").write_text("// repaired\n")
    repaired = validate()
    assert work(repaired, "shaderCompileRuns") == 1, repaired["validationWork"]
    assert signature(repaired) == initial_diagnostics

    # Resident cache entries cannot hide a corrupted compiled binary.
    binaries = list((project / ".noveltea/build/shaders/derived").rglob("*.bin"))
    assert binaries
    # Nested-source edits leave prior compiled identities on disk. Damage the
    # newest emitted binary, not a stale output no current program references.
    target = max((p for p in binaries if p.stat().st_size),
                 key=lambda p: p.stat().st_mtime_ns)
    original_mtime = target.stat().st_mtime_ns
    target.write_bytes(b"\xA5" * target.stat().st_size)
    os.utime(target, ns=(original_mtime, original_mtime))
    corrupt = validate()
    assert work(corrupt, "shaderCompileRuns") >= 1, corrupt["validationWork"]
    assert work(corrupt, "shaderValidationCalls") == 1, corrupt["validationWork"]
    assert work(corrupt, "shaderStageReuses") == 0, corrupt["validationWork"]
    assert corrupt["validationWork"]["endToEnd"]["shaderProofReads"] > 0, corrupt["validationWork"]
    assert signature(corrupt) == initial_diagnostics
    assert work(validate(), "shaderCompileRuns") == 0

    # The extra SHA-256 reads beyond emitted binaries cover materialized
    # engine includes. Their physical bytes must also revoke stage reuse.
    includes = list((project / ".noveltea/cache/toolchain/noveltea-shaders").rglob(
        "varying.def.sc"))
    assert includes, "Expected the compiler's materialized varying definition"
    include = includes[0]
    include_bytes = include.read_bytes()
    include_mtime = include.stat().st_mtime_ns
    include.write_bytes(bytes([include_bytes[0] ^ 1]) + include_bytes[1:])
    os.utime(include, ns=(include_mtime, include_mtime))
    damaged_include = validate()
    assert work(damaged_include, "shaderValidationCalls") == 1, damaged_include["validationWork"]
    assert work(damaged_include, "shaderStageReuses") == 0, damaged_include["validationWork"]
    assert damaged_include["validationWork"]["endToEnd"]["shaderProofReads"] > 0
    assert signature(damaged_include) == initial_diagnostics

    # A saved Material label is not a codegen or reflected-interface input.
    # This must not turn into shader compilation just because Material YAML
    # changed; the public diagnostic output remains identical.
    grade = project / "records/materials/lab-grade.yaml"
    original_grade = grade.read_text()
    grade.write_text(original_grade.replace(
        "label: Premultiplied green grade",
        "label: Premultiplied green grade (renamed)"))
    material_label = validate()
    assert_idle_stage(material_label)
    assert work(material_label, "materialInputReuses") == 1
    assert work(material_label, "materialInterfaceValidations") == 0
    assert material_label["validationWork"]["endToEnd"]["materialShaderPreparations"] == 0
    assert signature(material_label) == initial_diagnostics

    # Parameter-only edits change effective Material data (including inherited
    # children), but not shader source, variants or compiler program inputs.
    parent = project / "records/materials/engine2d-draw-contract.yaml"
    original_parent = parent.read_text()
    assert "value: 0.25" in original_parent
    parent.write_text(original_parent.replace("value: 0.25", "value: 0.35"))
    material_parameter = validate()
    assert work(material_parameter, "shaderCompileRuns") == 0, material_parameter["validationWork"]
    assert work(material_parameter, "shaderProgramsReused") > 0
    # The parent and both of its inheriting children are recomputed.
    assert material_parameter["validationWork"]["endToEnd"]["materialShaderPreparations"] == 3, material_parameter["validationWork"]
    assert work(material_parameter, "materialInterfaceValidations") == 2, material_parameter["validationWork"]
    assert signature(material_parameter) == initial_diagnostics

    # Changing a Material's fragment path to an already compiled request
    # should alias its outputs without recompiling unrelated programs.
    invert = project / "records/materials/lab-invert.yaml"
    original_invert = invert.read_text()
    original_fragment = "shaders/lab-invert.fs.sc"
    assert original_fragment in original_invert
    invert.write_text(original_invert.replace(original_fragment, "shaders/lab-grade.fs.sc"))
    shared_program = validate()
    assert work(shared_program, "shaderCompileRuns") == 0, shared_program["validationWork"]
    assert shared_program["validationWork"]["endToEnd"]["materialShaderPreparations"] == 1, shared_program["validationWork"]
    assert signature(shared_program) == initial_diagnostics

    # A new, valid Material shader choice invalidates only its program. Other
    # Material programs and cached reflection contributions must survive.
    alternative = project / "shaders/material-alternative.fs.sc"
    alternative.write_text(shader.read_text() + "\n// alternative Material source\n")
    invert.write_text(original_invert.replace(original_fragment,
                                               "shaders/material-alternative.fs.sc"))
    selected = validate()
    assert work(selected, "shaderCompileRuns") == 1, selected["validationWork"]
    assert selected["validationWork"]["endToEnd"]["materialShaderPreparations"] == 1, selected["validationWork"]
    assert work(selected, "shaderProgramsReused") > 0
    assert work(selected, "materialInterfaceReuses") > 0
    assert signature(selected) == initial_diagnostics
    assert work(validate(), "shaderCompileRuns") == 0

    # A Material reference to a missing shader must diagnose on its new YAML
    # path, never reuse the previous successful compiler evidence. Repairing
    # the Material restores diagnostics without restarting the daemon.
    invert.write_text(original_invert.replace(original_fragment,
                                               "shaders/material-does-not-exist.fs.sc"))
    missing_material_shader = validate(False)
    assert any("shader" in d["code"] and "missing" in d["code"]
               for d in signature(missing_material_shader)), missing_material_shader
    invert.write_text(original_invert)
    material_repaired = validate()
    assert signature(material_repaired) == initial_diagnostics
    assert work(material_repaired, "shaderCompileRuns") == 0, material_repaired["validationWork"]

    # Introduce a second inheritance level after the first admission. New
    # record membership forces a clean Project re-admission, but does not
    # invalidate Material input projections for unchanged existing owners.
    deep = project / "records/materials/lab-deep-inherited.yaml"
    deep.write_text(
        "id: lab-deep-inherited\n"
        "label: Deep Material inheritance\n"
        "data:\n"
        "  base:\n"
        "    kind: material\n"
        "    material: lab-inherited\n"
        "  displayName: Deep Material inheritance\n"
        "  parameters: {}\n"
        "  textures: {}\n"
    )
    admitted_child = validate()
    assert admitted_child["validationWork"]["endToEnd"]["materialShaderPreparations"] == 1, admitted_child["validationWork"]
    assert work(admitted_child, "shaderCompileRuns") == 0
    assert signature(admitted_child) == initial_diagnostics
    assert work(validate(), "shaderCompileRuns") == 0

    # A parent edit re-resolves itself, two direct inheritors and the
    # grandchild. The unrelated nine Materials remain projected from cache.
    parent.write_text(original_parent.replace("value: 0.25", "value: 0.55"))
    transitive = validate()
    assert transitive["validationWork"]["endToEnd"]["materialShaderPreparations"] == 4, transitive["validationWork"]
    assert work(transitive, "shaderCompileRuns") == 0
    assert signature(transitive) == initial_diagnostics
    assert work(validate(), "materialInputReuses") == 1

    # Removing the grandchild must not leave stale cache outputs or trigger
    # a full Material rebuild on the next (new-inventory) admission.
    deep.unlink()
    removed = validate()
    assert removed["validationWork"]["endToEnd"]["materialShaderPreparations"] == 0, removed["validationWork"]
    assert work(removed, "shaderCompileRuns") == 0
    assert signature(removed) == initial_diagnostics

    # Removing a shader file is a Project inventory change, not merely a new
    # compiler key. It must not conceal Material source-path diagnostics just
    # because the authored Material YAML itself is unchanged.
    shader_source = shader.read_text()
    shader.unlink()
    source_missing = validate(False)
    assert any("shader" in d["code"] for d in signature(source_missing)), source_missing
    assert signature(validate(False, local=True)) == signature(source_missing)
    shader.write_text(shader_source)
    source_restored = validate()
    assert signature(source_restored) == initial_diagnostics
    assert work(validate(), "shaderCompileRuns") == 0

    # Material-only reflected interface diagnostics must be invalidated and
    # repaired independently from compilation. The shader bytes never change.
    grade.write_text(grade.read_text().replace(
        "  parameters: {}", "  parameters:\n    u_unbound:\n      type: float\n      value: 0.5"))
    orphan = validate()
    assert work(orphan, "shaderCompileRuns") == 0, orphan["validationWork"]
    assert orphan["validationWork"]["endToEnd"]["materialShaderPreparations"] == 1
    assert any("u_unbound" in d["message"] for d in signature(orphan)), orphan
    grade.write_text(original_grade.replace(
        "label: Premultiplied green grade",
        "label: Premultiplied green grade (renamed)"))
    orphan_repaired = validate()
    assert work(orphan_repaired, "shaderCompileRuns") == 0
    assert orphan_repaired["validationWork"]["endToEnd"]["materialShaderPreparations"] == 1
    assert signature(orphan_repaired) == initial_diagnostics

    # Cold parallel shader compilation must leave no shard manifests behind and
    # match the serial compilation path identically.
    assert not list((project / ".noveltea/cache/shader-cache").glob("manifest.shard.*"))
    if sys.platform.startswith("linux"):
        parallel_project = root / "project-parallel"
        serial_project = root / "project-serial"
        shutil.copytree(fixture, parallel_project, ignore=shutil.ignore_patterns(".noveltea"))
        shutil.copytree(fixture, serial_project, ignore=shutil.ignore_patterns(".noveltea"))
        parallel_proc = subprocess.run(
            [str(cli), "--json", "--no-daemon", "--project", str(parallel_project), "validate"],
            env=env, capture_output=True, text=True, timeout=180)
        assert parallel_proc.returncode == 0 and not parallel_proc.stderr, (
            parallel_proc.returncode, parallel_proc.stdout, parallel_proc.stderr)
        assert not list(
            (parallel_project / ".noveltea/cache/shader-cache").glob("manifest.shard.*"))
        serial_env = {**env, "NOVELTEA_DISABLE_PARALLEL_SHADER_COMPILE": "1"}
        serial_proc = subprocess.run(
            [str(cli), "--json", "--no-daemon", "--project", str(serial_project), "validate"],
            env=serial_env, capture_output=True, text=True, timeout=180)
        assert serial_proc.returncode == 0 and not serial_proc.stderr, (
            serial_proc.returncode, serial_proc.stdout, serial_proc.stderr)
        assert signature(json.loads(parallel_proc.stdout)) == signature(
            json.loads(serial_proc.stdout))
        parallel_manifest = json.loads(
            (parallel_project / ".noveltea/cache/shader-cache/manifest.json").read_text())
        serial_manifest = json.loads(
            (serial_project / ".noveltea/cache/shader-cache/manifest.json").read_text())
        assert parallel_manifest == serial_manifest

    print("Resident shader validation cache certification passed")
