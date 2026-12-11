#!/usr/bin/env python3
"""Installed Linux CLI qualification without a graphics loader or host fallback.

Use a fresh user, mount and PID namespace for each chroot invocation. The
chroot contains only the installed distribution, explicitly copied ELF
runtime dependencies, test inputs and private writable directories.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from zipfile import ZipFile

from focused_render import require


GRAPHICS = re.compile(
    r"^(lib(?:EGL|GL|GLX|OpenGL|GLES|X11|Xext|Xrandr|Xrender|xcb|wayland|"
    r"drm|gbm|vulkan|SDL|nvidia)|.*_dri\.so)", re.IGNORECASE)


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def archive_files(installed):
    files = {}
    for path in sorted(installed.rglob("*")):
        require(not path.is_symlink(), f"Unexpected installed archive symlink: {path}")
        if path.is_file():
            files[path.relative_to(installed).as_posix()] = sha(path)
        else:
            require(path.is_dir(), f"Unexpected installed archive entry: {path}")
    return files


def install_runtime(root, executables):
    """Copy exactly the dynamic ELF loader closure, rejecting graphics libs."""
    evidence = {}
    for executable in executables:
        dynamic = subprocess.run(["readelf", "-d", executable], check=True,
                                 capture_output=True, text=True).stdout
        loader = subprocess.run(["ldd", executable], check=True,
                                capture_output=True, text=True).stdout
        require("not found" not in loader, f"Unresolved runtime: {loader}")
        dependencies = []
        for line in loader.splitlines():
            match = re.search(r"(?:=>\s+|^\s*)(/\S+)\s+\(", line)
            if not match:
                continue
            dependency = Path(match.group(1))
            require(not GRAPHICS.match(dependency.name),
                    f"Graphics library in installed runtime closure: {dependency}")
            target = root / dependency.relative_to("/")
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(dependency.resolve(), target)
            dependencies.append(str(dependency))
        require(dependencies, f"No ELF runtime dependency evidence for {executable}")
        evidence[executable.name] = {"readelf": dynamic, "ldd": loader,
                                     "dependencies": dependencies}
    return evidence


def qualify(cli, source_root, report, namespace_prefix):
    installed = cli.parent
    source_sha = subprocess.check_output(
        ["git", "-c", f"safe.directory={source_root}", "-C", source_root,
         "rev-parse", "HEAD"], text=True).strip()
    files = archive_files(installed)
    proof = json.loads((installed / "native-production-build.json").read_text())
    require(proof["contract"] == "noveltea.native-cli-production-build.v3" and
            proof["runtime"] == "direct-cxx" and
            proof["executableSha256"] == "sha256:" + files["noveltea"] and
            proof["engineWorkerSha256"] == "sha256:" + files["noveltea-engine-worker"],
            "Installed binary does not match production build provenance")
    with tempfile.TemporaryDirectory(prefix="nt-render-no-graphics-") as temp:
        root = Path(temp) / "root"
        distribution = root / "installed CLI"
        distribution.mkdir(parents=True)
        for name in ("noveltea", "noveltea-engine-worker",
                     "assets", "tools", "native-production-build.json"):
            source = installed / name
            require(source.exists(), f"Missing installed archive member: {source}")
            if source.is_dir():
                shutil.copytree(source, distribution / name)
            else:
                shutil.copy2(source, distribution / name)
        executables = [installed / "noveltea", installed / "noveltea-engine-worker",
                       installed / "tools/ffmpeg/bin/ffmpeg"]
        elf = install_runtime(root, executables)
        for file in root.rglob("*"):
            require(not GRAPHICS.match(file.name), f"Graphics file in isolation root: {file}")
        for name in ("proc", "dev", "tmp", "home", "fixtures"):
            (root / name).mkdir()
        for name in ("null", "urandom"):
            (root / "dev" / name).touch()
        fixtures = root / "fixtures"
        for name, source in (
            ("minimal", source_root / "editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project"),
            ("feature-lab", source_root / "tests/projects/feature-lab"),
            ("stage", source_root / "tests/projects/spatial-reference-a"),
        ):
            shutil.copytree(source, fixtures / name, ignore=shutil.ignore_patterns(".noveltea"))
        environment = {"PATH": "/installed CLI", "HOME": "/home",
                       "XDG_CONFIG_HOME": "/home/config", "XDG_CACHE_HOME": "/home/cache",
                       "XDG_RUNTIME_DIR": "/tmp", "TMPDIR": "/tmp", "LANG": "C",
                       "NOVELTEA_NO_DAEMON": "1"}
        results = []
        evidence = {"installed": str(installed), "elf": elf,
                    "sha256": {p.name: sha(p) for p in executables},
                    "archiveFiles": files,
                    "archiveBytes": sum((installed / p).stat().st_size for p in files),
                    "sourceSha": source_sha, "results": results, "passed": False}
        report.parent.mkdir(parents=True, exist_ok=True)

        def save_report():
            report.write_text(json.dumps(evidence, indent=2) + "\n")

        save_report()

        def run(*args, expected=0, json_mode=True):
            # Mount only non-graphics device files; never bind host /dev,
            # /usr, /lib, /etc, or the repository into this root.
            command = [*namespace_prefix, "unshare", "--mount", "--pid", "--fork",
                       "--kill-child", "sh", "-ec",
                       'mount --make-rprivate /; mount -t proc proc "$1/proc"; '
                       'mount --bind /dev/null "$1/dev/null"; '
                       'mount --bind /dev/urandom "$1/dev/urandom"; '
                       'root="$1"; shift; exec env -i "$@"',
                       "isolate", str(root), *[f"{k}={v}" for k, v in environment.items()],
                       "/usr/sbin/chroot", str(root), "/installed CLI/noveltea",
                       *(["--json", "--no-daemon"] if json_mode else []), *args]
            proc = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True,
                                  timeout=240)
            attempt = {"args": args, "expectedExitCode": expected, "exitCode": proc.returncode,
                       "stdout": proc.stdout.decode("utf-8", errors="replace"),
                       "stderr": proc.stderr.decode("utf-8", errors="replace")}
            results.append(attempt)
            save_report()
            require(proc.returncode == expected,
                    f"{args}: exit {proc.returncode} != {expected}: {proc.stdout!r} {proc.stderr!r}")
            if json_mode:
                require(not proc.stderr and proc.stdout.endswith(b"\n") and proc.stdout.count(b"\n") == 1,
                        f"Invalid JSON transport: {args}: {proc.stdout!r} {proc.stderr!r}")
                result = json.loads(proc.stdout)
                require(result["protocolVersion"] == 1 and result["exitCode"] == expected and
                        result["success"] == (expected == 0) and isinstance(result["diagnostics"], list),
                        f"Invalid envelope: {result}")
                require(expected == 0 or "render" not in result, "Failure published render metadata")
            else:
                result = None
            attempt["response"] = result
            del attempt["stdout"], attempt["stderr"]
            save_report()
            print(f"isolated: {' '.join(args)} => {expected}", flush=True)
            return result

        run("--version")
        identity = run("daemon", "status")
        require(identity["daemon"]["build"] == "git:" + source_sha,
                "Installed CLI source identity does not match the certification checkout")
        run("--project", "/fixtures/minimal", "validate")
        run("--project", "/fixtures/feature-lab", "validate")
        run("media-tool", "check")
        run("--project", "/fixtures/feature-lab", "test", "run", "properties-and-traits-flow")
        # Create a self-contained shader and texture input: no source-tree
        # include path or external shaderc/texturec can satisfy these calls.
        (root / "tmp/plain.fs.sc").write_text("void main() { gl_FragColor = vec4(1.0); }\n")
        (root / "tmp/varying.def.sc").write_text("vec4 v_color0 : COLOR0;\n")
        run("shaderc", "-f", "/tmp/plain.fs.sc", "-o", "/tmp/plain.fs.bin",
            "--type", "fragment", "--platform", "linux", "-p", "330",
            "--varyingdef", "/tmp/varying.def.sc", json_mode=False)
        require((root / "tmp/plain.fs.bin").stat().st_size > 0, "Raw shaderc emitted no shader")
        run("texturec", "-f", "/fixtures/stage/assets/images/red.png",
            "-o", "/tmp/red.dds", "-t", "RGBA8", json_mode=False)
        require((root / "tmp/red.dds").stat().st_size > 0, "Raw texturec emitted no texture")
        run("--project", "/fixtures/minimal", "package", "export",
            "--output", "/tmp/static.ntpkg", "--allow-localization-warnings")
        with ZipFile(root / "tmp/static.ntpkg") as package:
            require(package.testzip() is None and "game" in package.namelist(),
                    "Invalid isolated Runtime Package")

        output = root / "tmp/previous.png"
        shutil.copy2(fixtures / "stage/assets/images/red.png", output)
        before = sha(output)
        frame = ("--project", "/fixtures/stage", "render", "stage", "layered",
                 "--output", "/tmp/previous.png", "--backend", "software")
        status = run("render", "status", "--backend", "software", expected=6)
        require(status["renderStatus"]["available"] is False, "Absent graphics reported available")
        run(*frame, expected=6)
        require(sha(output) == before, "Unavailable graphics replaced output")
        (distribution / "noveltea-engine-worker").unlink()
        # Do not accidentally prove only cache hits after worker removal.
        for fixture in ("minimal", "feature-lab"):
            shutil.rmtree(fixtures / fixture / ".noveltea", ignore_errors=True)
        run("--version")
        run("--project", "/fixtures/minimal", "validate")
        run("--project", "/fixtures/feature-lab", "validate")
        run("--project", "/fixtures/feature-lab", "test", "run", "properties-and-traits-flow")
        run("--project", "/fixtures/minimal", "package", "export",
            "--output", "/tmp/without-worker.ntpkg", "--allow-localization-warnings")
        with ZipFile(root / "tmp/without-worker.ntpkg") as package:
            require(package.testzip() is None and "game" in package.namelist(),
                    "Missing-worker Runtime Package is invalid")
        ui = run("--project", "/fixtures/feature-lab", "test", "run", "conversation-paths-ui", expected=6)
        require(any("Runtime UI Test runner is unavailable" in diagnostic["message"]
                    for diagnostic in ui["diagnostics"]),
                "Missing worker did not explicitly reject the UI Test")
        run("render", "status", expected=6)
        run(*frame, expected=6)
        require(sha(output) == before, "Missing worker replaced output")
        require(not any(path for pattern in
                        (".noveltea-render-*", "noveltea-render-*")
                        for path in (root / "tmp").glob(pattern)),
                "Isolated render left output staging")

        require(archive_files(installed) == files, "Qualification altered installed archive")
        evidence["passed"] = True
        save_report()


def cpu_witness(cli, source_root, report, namespace_prefix):
    """Run real render witnesses with a fresh PID namespace and masked DRM."""
    command = [*namespace_prefix, "unshare", "--mount", "--pid", "--fork",
               "--kill-child", "--mount-proc", "sh", "-ec",
               'mount --make-rprivate /; '
               'if [ -d /dev/dri ]; then mount -t tmpfs -o mode=000 tmpfs /dev/dri; fi; '
               'unset DISPLAY WAYLAND_DISPLAY LIBGL_ALWAYS_SOFTWARE; exec "$@"',
               "cpu-only", sys.executable, str(Path(__file__).resolve()),
               "--cli", str(cli), "--source-root", str(source_root),
               "--report", str(report), "--cpu-inner"]
    subprocess.run(command, check=True, timeout=1800)


def cpu_inner(cli, source_root, report):
    require(not os.environ.get("DISPLAY") and not os.environ.get("WAYLAND_DISPLAY"),
            "Display variables are not unset")
    for entry in Path("/proc").glob("[0-9]*/comm"):
        try:
            require(entry.read_text().strip() != "Xvfb", "Xvfb is present in render namespace")
        except FileNotFoundError:
            pass
    require(not any(os.access(device, os.R_OK | os.W_OK)
                    for device in Path("/dev/dri").glob("*") if device.is_char_device()),
            "DRM device is accessible")
    command = [sys.executable, str(source_root / "tests/native_cli/focused_render.py"),
               "--cli", str(cli), "--source-root", str(source_root)]
    report.parent.mkdir(parents=True, exist_ok=True)
    with report.open("w") as log:
        environment = {**os.environ, "NT_RENDER_CPU_NAMESPACE": "1"}
        for extra in ([], ["--feature-lab-only"], ["--media-only", "--ffmpeg",
                                                str(cli.parent / "tools/ffmpeg/bin/ffmpeg")]):
            subprocess.run([*command, *extra], check=True, stdout=log,
                           stderr=subprocess.STDOUT, timeout=600, env=environment)
            log.flush()
    print(f"CPU-only installed rendering witnesses passed: {report}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--sudo", action="store_true",
                        help="Use runner root privileges instead of an unprivileged user namespace")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--cpu-only", action="store_true")
    mode.add_argument("--cpu-inner", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    require(not args.sudo or os.geteuid() == 0,
            "--sudo requires invoking the entire harness with sudo (temporary files must be removable)")
    prefix = [] if args.sudo else ["unshare", "--user", "--map-root-user"]
    cli, source_root, report = (args.cli.resolve(), args.source_root.resolve(), args.report.resolve())
    if args.cpu_inner:
        cpu_inner(cli, source_root, report)
    elif args.cpu_only:
        cpu_witness(cli, source_root, report, prefix)
    else:
        qualify(cli, source_root, report, prefix)
