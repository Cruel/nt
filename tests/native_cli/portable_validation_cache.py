"""Public CLI certification of retained portable/external validation inputs."""

import json
from contextlib import contextmanager
import time
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile
from sparse_fixture import with_distribution_notice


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
    with TemporaryDirectory(prefix="nt-pt-", dir="/tmp" if sys.platform == "darwin" else None) as temporary:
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

    def validate(success=True, direct=False):
        process = subprocess.run(
            [str(cli), "--json", *(["--no-daemon"] if direct else []),
             "--project", str(project), "validate"],
            env=env, capture_output=True, text=True, timeout=180)
        assert not process.stderr, process.stderr
        response = json.loads(process.stdout)
        assert response["success"] is success, (process.returncode, response)
        assert (process.returncode == 0) is success, (process.returncode, response)
        return response

    def assert_public_parity(daemon, direct):
        # Work counters and cache-hit metadata are expected to differ between
        # resident and direct CLI clients; user-visible failures must not.
        for key in ("success", "diagnostics", "error", "code"):
            assert daemon.get(key) == direct.get(key), (key, daemon, direct)

    def work(response, name):
        return response["validationWork"].get(name, 0)

    def assert_changed_notice_success(response):
        # A valid notice can be certified by either the foreground request
        # or the resident quiet-window validator. On slow Windows runners the
        # latter can finish first even without a sleep between edit and read.
        # Invalid/missing/escaping notices below must still fail, and failed
        # notice checks must execute again rather than cache a false success.
        assert response["diagnostics"] == diagnostics
        runs = work(response, "noticeValidationRuns")
        reuses = work(response, "noticeValidationReuses")
        if sys.platform == "win32":
            assert (runs, reuses) in ((1, 0), (0, 1)), response["validationWork"]
            if reuses:
                assert_public_parity(response, validate(direct=True))
        else:
            assert (runs, reuses) == (1, 0), response["validationWork"]

    def export(name, success=True):
        destination = root / name
        process = subprocess.run(
            [str(cli), "--json", "--project", str(project),
             "project", "export", "--output", str(destination)],
            env=env, capture_output=True, text=True, timeout=180)
        assert not process.stderr, process.stderr
        response = json.loads(process.stdout)
        assert response["success"] is success, (process.returncode, response)
        return destination

    initial = validate()
    diagnostics = initial["diagnostics"]
    # A normal warm saved Room-label edit is provably unrelated to portable
    # and notice inputs. Exercise it before ledger restarts/corruption create
    # deliberately conservative fallback states later in this certification.
    room = project / "records/rooms/feature-lab-home.yaml"
    original_room = room.read_text()
    room.write_text(original_room.replace(
        "label: Feature Lab Home", "label: Feature Lab Home - warm input reuse"))
    clean_warm_label = validate()
    assert clean_warm_label["diagnostics"] == diagnostics
    assert work(clean_warm_label, "portableSourceReuses") == 1
    assert work(clean_warm_label, "noticeValidationReuses") == 1
    for counter in ("completeProjectPreparationMicros", "portableInputPreparationMicros",
                    "noticeInputPreparationMicros", "portableSourceValidationMicros",
                    "noticeValidationMicros"):
        assert clean_warm_label["validationWork"]["endToEnd"][counter] == 0, (
            counter, clean_warm_label["validationWork"])
    room.write_text(original_room)
    assert validate()["diagnostics"] == diagnostics
    # The elected daemon writer debounces disk publication for five seconds.
    # A direct client must not expect an immediate cold ledger while that
    # resident still owns the lease. Graceful stop flushes its validated
    # generation and makes cold-stage restoration deterministic.
    stop = subprocess.run([str(cli), "--json", "daemon", "stop"], env=env,
                          capture_output=True, text=True, timeout=30)
    assert stop.returncode == 0, (stop.stdout, stop.stderr)
    restarted = validate(direct=True)
    assert_public_parity(initial, restarted)
    for counter in ("globalStageExecutions", "fontCoverageRuns", "shaderCompileRuns",
                    "materialInterfaceValidations"):
        assert work(restarted, counter) == 0, (counter, restarted["validationWork"])
    # The Feature Lab now includes compiled 3D stages. A cold process cannot
    # reuse an in-memory compiled gameplay wire from the stage ledger; its
    # semantic compilation may assemble the Project once. Independent
    # portable, notice, font, shader and Material stages must still reuse
    # their persisted evidence, as checked above and below.
    if work(restarted, "completeProjectProjected"):
        assert work(restarted, "spatialCompilerReuses") == 0, restarted["validationWork"]
        assert (work(restarted, "completeProjectProjected") ==
                work(restarted, "completeProjectSnapshotReads")), restarted["validationWork"]
        assert (restarted["validationWork"]["endToEnd"]["completeProjectPreparations"] == 1), (
            restarted["validationWork"])
    for counter in ("recordContributions", "dependencyContributions", "localizationChecks",
                    "fontPreparations", "materialShaderPreparations", "portableSourceChecks"):
        assert restarted["validationWork"]["endToEnd"][counter] == 0, (
            counter, restarted["validationWork"])
    assert initial["validationWork"]["endToEnd"]["portableSourceChecks"] == 1
    cache_file = project / ".noveltea/cache/authoring/native-clean-current.json"
    saved_ledger = cache_file.read_text()
    malformed_ledger = json.loads(saved_ledger)
    assert "fontCoverageKeys" in malformed_ledger["stages"]["projection"]
    assert "fontCoverageInputs" not in malformed_ledger["stages"]["projection"]
    malformed_ledger["stages"]["projection"]["fontCoverageKeys"] = "invalid"
    cache_file.write_text(json.dumps(malformed_ledger))
    recovered = validate(direct=True)
    assert_public_parity(initial, recovered)
    assert work(recovered, "globalStageExecutions") == 0
    assert recovered["validationWork"]["endToEnd"]["fontPreparations"] > 0
    cache_file.write_text(saved_ledger)
    retired_ledger = json.loads(saved_ledger)
    retired_ledger["stages"]["projection"]["fontCoverageInputs"] = []
    cache_file.write_text(json.dumps(retired_ledger))
    retired_recovered = validate(direct=True)
    assert_public_parity(initial, retired_recovered)
    assert retired_recovered["validationWork"]["endToEnd"]["fontPreparations"] > 0
    cache_file.write_text(saved_ledger)
    malformed_fonts = json.loads(saved_ledger)
    for entry in malformed_fonts["stages"]["fonts"]:
        if not entry["failure"]:
            entry["response"] = "[1]"
            cache_file.write_text(json.dumps(malformed_fonts))
            assert_public_parity(initial, validate(direct=True))
            cache_file.write_text(saved_ledger)
            break
    malformed_reflections = json.loads(saved_ledger)
    reflections = malformed_reflections["stages"]["shaders"]["reflections"]
    if reflections:
        first = next(iter(reflections.values()))
        first["diagnostics"] = [1]
        cache_file.write_text(json.dumps(malformed_reflections))
        assert_public_parity(initial, validate(direct=True))
        cache_file.write_text(saved_ledger)

    # The daemon must also load the ledger in a new process rather than
    # inheriting process-local fonts, shaders, or source projections.
    stop = subprocess.run([str(cli), "--json", "daemon", "stop"], env=env,
                          capture_output=True, text=True, timeout=30)
    assert stop.returncode == 0, (stop.stdout, stop.stderr)
    daemon_cold = validate()
    assert_public_parity(initial, daemon_cold)
    for counter in ("globalStageExecutions", "fontCoverageRuns", "shaderCompileRuns",
                    "materialInterfaceValidations"):
        assert work(daemon_cold, counter) == 0, (counter, daemon_cold["validationWork"])
    if work(daemon_cold, "completeProjectProjected"):
        assert work(daemon_cold, "spatialCompilerReuses") == 0, daemon_cold["validationWork"]
        assert (work(daemon_cold, "completeProjectProjected") ==
                work(daemon_cold, "completeProjectSnapshotReads")), daemon_cold["validationWork"]
    unchanged = validate()
    # All hosts retain exact source-proven inputs. A missing platform watcher
    # requires a full physical observation, not a repeated portable stage.
    assert work(unchanged, "portableSourceReuses") == 1
    assert work(unchanged, "noticeValidationReuses") == 1
    assert unchanged["validationWork"]["endToEnd"]["portableSourceChecks"] == 0

    # An actual saved Room label changes its YAML source revision but no
    # external-source identity. No portable check or notice scan is allowed.
    room = project / "records/rooms/feature-lab-home.yaml"
    room.write_text(room.read_text().replace(
        "label: Feature Lab Home", "label: Feature Lab Home - external cache"))
    label = validate()
    assert label["diagnostics"] == diagnostics
    assert work(label, "portableSourceReuses") == 1, label["validationWork"]
    assert work(label, "noticeValidationReuses") == 1
    assert label["validationWork"]["endToEnd"]["portableSourceChecks"] == 0
    for counter in ("portableSourceChecks", "noticeValidationRuns"):
        assert work(label, counter) == 0, (counter, label["validationWork"])
    for counter in ("completeProjectPreparationMicros", "portableInputPreparationMicros",
                    "noticeInputPreparationMicros", "portableSourceValidationMicros",
                    "noticeValidationMicros"):
        assert counter in label["validationWork"]["endToEnd"], (
            counter, label["validationWork"])
    for counter in ("portableSourceValidationMicros", "noticeValidationMicros"):
        assert label["validationWork"]["endToEnd"][counter] == 0, (
            counter, label["validationWork"])

    # Changing one watched Layout Lua source does not change the Project's
    # portable path projection. Recheck only that file's containment and
    # readability against the newly observed physical generation, rather
    # than reopening every portable source in Feature Lab.
    lua = project / "records/layouts/feature-lab-hud/layout.lua"
    old_lua = lua.read_text()
    lua.write_text(old_lua + "\n-- incremental portable source certification\n")
    changed_lua = validate()
    assert changed_lua["diagnostics"] == diagnostics
    if sys.platform.startswith("linux"):
        assert work(changed_lua, "portableSourceIncrementalRechecks") == 1, (
            changed_lua["validationWork"])
        assert changed_lua["validationWork"]["endToEnd"]["portableSourceChecks"] == 0
        # A changed text source has the same normalized Project inputs. The
        # portable stage must reprove the changed file, but it must not rebuild
        # and serialize hundreds of unrelated YAML contributors to do so.
        assert changed_lua["validationWork"]["endToEnd"]["completeProjectPreparations"] == 0, (
            changed_lua["validationWork"])
        assert changed_lua["validationWork"]["endToEnd"]["completeProjectSerializationMicros"] == 0
        assert work(changed_lua, "spatialCompilerReuses") == 1, changed_lua["validationWork"]
    lua.write_text(old_lua)
    assert validate()["diagnostics"] == diagnostics

    for relative, comment in (
        ("records/layouts/feature-lab-hud/layout.rml", "<!-- text-only edit -->"),
        ("records/layouts/feature-lab-hud/layout.rcss", "/* text-only edit */"),
    ):
        source = project / relative
        original = source.read_text()
        source.write_text(original + "\n" + comment + "\n")
        changed_text = validate()
        assert changed_text["diagnostics"] == diagnostics
        if sys.platform.startswith("linux"):
            assert work(changed_text, "portableSourceIncrementalRechecks") == 1
            assert changed_text["validationWork"]["endToEnd"]["completeProjectPreparations"] == 0, (
                relative, changed_text["validationWork"])
            assert work(changed_text, "spatialCompilerReuses") == 1, changed_text["validationWork"]
        source.write_text(original)
        assert validate()["diagnostics"] == diagnostics

    # The comment equivalence proof is not permission to ignore a new
    # executable source or managed localization reference.
    lua.write_text(old_lua + "\nlocal portable_cache_witness = true\n")
    changed_code = validate()
    assert_public_parity(changed_code, validate(direct=True))
    if sys.platform.startswith("linux"):
        assert work(changed_code, "spatialCompilerReuses") == 0, changed_code["validationWork"]
    lua.write_text(old_lua + '\nlocal portable_cache_witness = Text.msg("portable-cache-missing-message")\n')
    missing_message = validate(success=False)
    assert_public_parity(missing_message, validate(success=False, direct=True))
    lua.write_text(old_lua)
    assert validate()["diagnostics"] == diagnostics

    # Workflows are portable without appearing in Asset YAML. Create, modify,
    # rename and remove a member, then ensure each membership generation is
    # actually observed rather than borrowing a successful prior stage.
    workflows = project / "workflows"
    workflows.mkdir(exist_ok=True)
    workflow = workflows / "source.json"
    # Archives contain the exact source bytes. Windows text-mode writes would
    # silently translate LF to CRLF and make this byte-level assertion wrong.
    workflow.write_bytes(b'{"value":1}\n')
    added = validate()
    assert added["diagnostics"] == diagnostics
    assert work(added, "portableSourceReuses") == 0
    with ZipFile(export("workflow-present.ntproject")) as archive:
        assert archive.read("workflows/source.json") == b'{"value":1}\n'
    after_export = validate()
    assert after_export["diagnostics"] == diagnostics
    if sys.platform.startswith("linux"):
        assert work(after_export, "portableSourceReuses") == 1, after_export["validationWork"]
    elif work(after_export, "portableSourceReuses") == 0:
        # A Windows watcher can conservatively drop its exact membership
        # fence after the file was added and an export was taken. Revalidating
        # the physical source is safe; pretending a warm reuse would not be.
        counters = after_export["validationWork"]
        assert (work(after_export, "portableSourceIncrementalRechecks") > 0 or
                counters["endToEnd"]["portableSourceChecks"] > 0), counters
        assert_public_parity(after_export, validate(direct=True))
    workflow.write_bytes(b'{"value":2}\n')
    changed = validate()
    assert work(changed, "portableSourceReuses") == 0, changed["validationWork"]
    if sys.platform.startswith("linux"):
        assert work(changed, "portableSourceIncrementalRechecks") == 1
        assert changed["validationWork"]["endToEnd"]["portableSourceChecks"] == 0
    renamed = workflows / "renamed.json"
    workflow.rename(renamed)
    renamed_response = validate()
    assert work(renamed_response, "portableSourceReuses") == 0, renamed_response["validationWork"]
    renamed.unlink()
    assert work(validate(), "portableSourceReuses") == 0
    with ZipFile(export("workflow-removed.ntproject")) as archive:
        assert "workflows/renamed.json" not in archive.namelist()

    # A binary Asset is a watched physical input, but unrelated Room edits
    # above must not cause its portable path to be opened again.
    media = project / "assets/audio/notification.mp3"
    media.write_bytes(media.read_bytes() + b"\x00")
    binary = validate()
    assert work(binary, "portableSourceReuses") == 0, binary["validationWork"]
    assert binary["diagnostics"] == diagnostics
    if sys.platform.startswith("linux"):
        assert work(binary, "portableSourceIncrementalRechecks") == 1
    assert work(validate(), "portableSourceReuses") == 1

    # Restored timestamps and unchanged size cannot hide an external edit:
    # either the synchronous watcher observes it or the full scan hashes it.
    original_binary = media.read_bytes()
    timestamp = media.stat()
    media.write_bytes(original_binary[:-1] + b"\x01")
    os.utime(media, ns=(timestamp.st_atime_ns, timestamp.st_mtime_ns))
    equal_metadata = validate()
    assert equal_metadata["diagnostics"] == diagnostics
    assert work(equal_metadata, "portableSourceReuses") == 0
    assert work(validate(), "portableSourceReuses") == 1

    # The Asset record can switch between two already-proven binary files.
    # A changed reference must revoke the portable key even when neither
    # physical file changes and the semantic global stage is unaffected.
    alternative = project / "assets/audio/notification-copy.mp3"
    alternative.write_bytes(media.read_bytes())
    assert validate()["diagnostics"] == diagnostics
    assert work(validate(), "portableSourceReuses") == 1
    asset_record = project / "records/assets/pilot-cue-audio.yaml"
    asset_yaml = asset_record.read_text()
    assert "path: assets/audio/notification.mp3" in asset_yaml
    asset_record.write_text(asset_yaml.replace(
        "path: assets/audio/notification.mp3",
        "path: assets/audio/notification-copy.mp3"))
    switched = validate()
    assert switched["diagnostics"] == diagnostics
    assert work(switched, "portableSourceReuses") == 0, switched["validationWork"]
    asset_record.write_text(asset_yaml)
    restored_reference = validate()
    assert restored_reference["diagnostics"] == diagnostics
    if sys.platform == "win32" and work(restored_reference, "portableSourceReuses") == 1:
        # The resident quiet-window validator may have already re-certified
        # this valid-to-valid edit before a slow foreground request arrived.
        # Require the actual restored Asset projection, not just a warm hit
        # counter or the identical diagnostics of two valid Projects. Stop
        # flushes the elected writer's certified generation to disk.
        stopped = subprocess.run([str(cli), "--json", "daemon", "stop"], env=env,
                                 capture_output=True, text=True, timeout=30)
        assert stopped.returncode == 0, (stopped.stdout, stopped.stderr)
        ledger = json.loads(cache_file.read_text(encoding="utf-8"))
        portable = ledger["stages"]["portable"]
        assert portable["inputs"]["assets"]["pilot-cue-audio"]["source"]["path"] == (
            "assets/audio/notification.mp3"), portable["inputs"]["assets"]["pilot-cue-audio"]
        assert "assets/audio/notification.mp3" in portable["revisions"], portable
        assert validate()["diagnostics"] == diagnostics
    else:
        assert work(restored_reference, "portableSourceReuses") == 0, restored_reference["validationWork"]

    # Unlike the valid-to-valid edits above, this reference change has an
    # observable correctness result even if the idle owner ran first. Both
    # previously certified files remain unchanged and present. A stale
    # portable projection must not hide the newly referenced missing file.
    missing_reference = "assets/audio/notification-missing.mp3"
    assert not (project / missing_reference).exists()
    asset_record.write_text(asset_yaml.replace("assets/audio/notification.mp3", missing_reference))
    invalid_reference = validate(False)
    assert_public_parity(invalid_reference, validate(False, direct=True))
    assert any(diagnostic["code"] == "asset.source.missing" and
               diagnostic["path"] == "/assets/pilot-cue-audio/data/source/path" and
               diagnostic["severity"] == "error"
               for diagnostic in invalid_reference["diagnostics"]), invalid_reference["diagnostics"]
    export("missing-reference.ntproject", success=False)
    asset_record.write_text(asset_yaml)
    recovered_reference = validate()
    assert recovered_reference["diagnostics"] == diagnostics
    alternative.unlink()
    assert validate()["diagnostics"] == diagnostics

    # Removing or replacing an Asset source cannot preserve a clean cache
    # entry, even when the record's own bytes are unchanged.
    original = media.read_bytes()
    media.unlink()
    missing_asset = validate(False)
    assert_public_parity(missing_asset, validate(False, direct=True))
    media.symlink_to(root / "outside-asset.mp3")
    (root / "outside-asset.mp3").write_bytes(original)
    escaping_asset = validate(False)
    assert_public_parity(escaping_asset, validate(False, direct=True))
    media.unlink()
    media.write_bytes(original)
    assert validate()["diagnostics"] == diagnostics

    manifest = project / "project.yaml"
    notice = project / "assets/notices/legal.txt"
    notice.parent.mkdir(parents=True, exist_ok=True)
    notice.write_text("A valid distribution notice.\n")
    manifest.write_text(with_distribution_notice(
        manifest.read_text(), "assets/notices/legal.txt", "Legal notice"))
    configured = validate()
    assert_changed_notice_success(configured)
    assert work(validate(), "noticeValidationReuses") == 1

    # An invalid UTF-8/control-bearing notice cannot yield a trustworthy
    # clean hit; changing or repairing those bytes must rerun the stage.
    notice.write_bytes(b"Invalid\x01notice\n")
    invalid = validate(False)
    assert invalid["success"] is False
    assert work(invalid, "noticeValidationRuns") == 1
    assert_public_parity(invalid, validate(False, direct=True))
    assert work(validate(False), "noticeValidationRuns") == 1
    notice.write_text("Repaired notice.\n")
    repaired = validate()
    assert_changed_notice_success(repaired)
    assert work(validate(), "noticeValidationReuses") == 1

    # A valid, same-size write with restored mtime must not borrow an
    # obsolete notice proof. The resident idle validator may already have
    # rechecked the new bytes before the public call, in which case the
    # public work counter correctly reports reuse rather than execution.
    # The invalid same-metadata mutation below is the strict correctness
    # gate: stale successful evidence must never mask invalid notice bytes.
    previous = notice.stat()
    notice.write_bytes(notice.read_bytes().replace(b".", b"!"))
    os.utime(notice, ns=(previous.st_atime_ns, previous.st_mtime_ns))
    same_metadata = validate()
    assert_changed_notice_success(same_metadata)
    assert work(validate(), "noticeValidationReuses") == 1

    # Two immediate same-size rewrites without any sleeps must each revoke
    # the prior proof. On hosted Windows the timestamp and basic change-time
    # token can both be insufficient; a synchronous USN or exact hash is needed.
    for old, new in ((b"!", b"?"), (b"?", b"!")):
        previous = notice.stat()
        notice.write_bytes(notice.read_bytes().replace(old, new))
        os.utime(notice, ns=(previous.st_atime_ns, previous.st_mtime_ns))
        rewritten = validate()
        assert_changed_notice_success(rewritten)
        assert work(validate(), "noticeValidationReuses") == 1

    # The same restored-metadata write must revoke a previously valid stage
    # even when resident maintenance observed it before public validation.
    last_valid = notice.read_bytes()
    before_invalid = notice.stat()
    notice.write_bytes(last_valid.replace(b"!", b"\x01"))
    os.utime(notice, ns=(before_invalid.st_atime_ns, before_invalid.st_mtime_ns))
    invalid_same_metadata = validate(False)
    assert work(invalid_same_metadata, "noticeValidationRuns") == 1, invalid_same_metadata["validationWork"]
    assert work(invalid_same_metadata, "noticeValidationReuses") == 0, invalid_same_metadata["validationWork"]
    assert any(item["code"] == "authoring.distribution-notice.invalid"
               and item["severity"] == "error"
               for item in invalid_same_metadata["diagnostics"]), invalid_same_metadata["diagnostics"]
    assert_public_parity(invalid_same_metadata, validate(False, direct=True))
    notice.write_bytes(last_valid)
    os.utime(notice, ns=(before_invalid.st_atime_ns, before_invalid.st_mtime_ns))
    restored_notice = validate()
    assert_changed_notice_success(restored_notice)
    assert work(validate(), "noticeValidationReuses") == 1

    # A missing notice is not a deterministic clean result. No retry may
    # silently borrow the previous successful path/content proof.
    notice_bytes = notice.read_bytes()
    notice.rename(notice.with_suffix(".moved"))
    missing_notice = validate(False)
    assert_public_parity(missing_notice, validate(False, direct=True))
    repeated_missing = validate(False)
    assert_public_parity(missing_notice, repeated_missing)
    # Physical source admission can reject an absent path *before* the
    # downstream notice validator runs. Neither path can return a cache hit.
    if "validationWork" in missing_notice:
        assert work(missing_notice, "noticeValidationRuns") == 1
    notice.with_suffix(".moved").rename(notice)
    assert validate()["diagnostics"] == diagnostics
    assert work(validate(), "noticeValidationReuses") == 1

    # Replacing a proven notice with an escaping symlink must also revoke
    # both the resident result and the public export safety proof.
    notice.unlink()
    outside_notice = root / "outside-notice.txt"
    outside_notice.write_bytes(notice_bytes)
    notice.symlink_to(outside_notice)
    unsafe_notice = validate(False)
    assert_public_parity(unsafe_notice, validate(False, direct=True))
    export("unsafe-notice.ntproject", success=False)
    notice.unlink()
    notice.write_bytes(notice_bytes)
    assert validate()["diagnostics"] == diagnostics

    # An escaping symlink must never inherit the previous success. Both the
    # daemon and direct CLI fail, then a repaired file is admitted again.
    other = root / "outside.json"
    other.write_text("outside\n")
    workflow.symlink_to(other)
    unsafe_daemon = validate(False)
    assert_public_parity(unsafe_daemon, validate(False, direct=True))
    export("unsafe-workflow.ntproject", success=False)
    workflow.unlink()
    assert validate()["diagnostics"] == diagnostics

    # Empty optional record families are ordinary valid Projects. The
    # external-stage projection must not require Asset/Layout/Material maps.
    project = root / "minimal-project"
    for arguments in (
        ("project", "create", str(project), "--name", "Minimal"),
        ("--project", str(project), "entity", "create", "rooms", "entry"),
    ):
        completed = subprocess.run([str(cli), "--json", "--no-daemon", *arguments],
                                   env=env, capture_output=True, text=True, timeout=60)
        assert completed.returncode == 0, (arguments, completed.stdout, completed.stderr)
    with (project / "project.yaml").open("a", encoding="utf-8") as manifest:
        manifest.write("\nentrypoint:\n  kind: room\n  id: entry\n")
    minimal = validate()
    assert minimal["success"] is True
    assert work(validate(), "portableSourceReuses") == 1
    assert validate(direct=True)["diagnostics"] == minimal["diagnostics"]

    print("Portable and external validation cache certification passed")
