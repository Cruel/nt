#!/usr/bin/env python3
"""Focused rendering: private worker and installed CLI witnesses.

No display server, GPU, Pillow, or auxiliary renderer is needed. The host
certification executable emits the real typed request for the worker witness.
"""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import zlib


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def process_exists(pid):
    if sys.platform == "linux":
        return Path(f"/proc/{pid}").exists()
    # macOS has no procfs. Allow bounded time for an adopted dead child
    # to be reaped by launchd, but never treat a live process as gone.
    deadline = time.monotonic() + 3
    while True:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        if time.monotonic() >= deadline:
            return True
        time.sleep(0.05)


def digest(data):
    return "sha256:" + hashlib.sha256(data).hexdigest()


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"),
                      ensure_ascii=False).encode()


def authored_files(root):
    """Snapshot authored bytes and non-cache local tracking/save state."""
    return {path.relative_to(root).as_posix(): digest(path.read_bytes())
            for path in root.rglob("*") if path.is_file()
            and not (path.relative_to(root).parts[:2] in
                     ((".noveltea", "cache"), (".noveltea", "build")))}


def decode_png(path):
    """Read the libpng RGBA8 output and check its complete chunk integrity."""
    data = path.read_bytes()
    require(data[:8] == b"\x89PNG\r\n\x1a\n", "Invalid PNG signature")
    offset = 8
    compressed = bytearray()
    width = height = None
    ended = False
    while offset < len(data):
        size, kind = struct.unpack_from(">I4s", data, offset)
        payload = data[offset + 8:offset + 8 + size]
        crc, = struct.unpack_from(">I", data, offset + 8 + size)
        require(zlib.crc32(kind + payload) == crc, "Invalid PNG chunk CRC")
        offset += 12 + size
        if kind == b"IHDR":
            width, height, depth, color, compression, filtering, interlace = struct.unpack(
                ">IIBBBBB", payload)
            require((depth, color, compression, filtering, interlace) == (8, 6, 0, 0, 0),
                    "Expected noninterlaced RGBA8 PNG")
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND":
            ended = True
            break
    require(ended and offset == len(data) and width and height, "Incomplete PNG")
    stride = width * 4
    raw = zlib.decompress(compressed)
    require(len(raw) == height * (stride + 1), "PNG scanline size mismatch")
    previous = bytearray(stride)
    pixels = bytearray()
    for y in range(height):
        start = y * (stride + 1)
        mode = raw[start]
        row = bytearray(raw[start + 1:start + 1 + stride])
        require(0 <= mode <= 4, "Unknown PNG filter")
        if mode:
            for i in range(stride):
                left = row[i - 4] if i >= 4 else 0
                above = previous[i]
                upper_left = previous[i - 4] if i >= 4 else 0
                if mode == 1:
                    predictor = left
                elif mode == 2:
                    predictor = above
                elif mode == 3:
                    predictor = (left + above) // 2
                else:
                    p = left + above - upper_left
                    pa, pb, pc = abs(p - left), abs(p - above), abs(p - upper_left)
                    predictor = left if pa <= pb and pa <= pc else above if pb <= pc else upper_left
                row[i] = (row[i] + predictor) & 255
        pixels.extend(row)
        previous = row
    return width, height, bytes(pixels)


RED = (224, 32, 32)
GREEN = (32, 224, 32)
BLUE = (32, 32, 224)
WHITE = (240, 240, 240)
BACKGROUND = (32, 36, 44)
# Interior regions transcribed from scripts/spatial-reference-fixtures.py
# before running the worker. Stage-only foreground has no other Room mounts.
SAMPLES = {
    "layered": [(210, 190, BLUE), (210, 430, RED), (565, 175, GREEN),
                (880, 175, GREEN), (530, 390, (60, 120, 240)),
                (620, 425, (56, 16, 32))],
    "layered-pan": [(117, 162, BLUE), (73, 426, RED), (472, 156, GREEN),
                    (824, 156, GREEN), (287, 190, BACKGROUND),
                    (287, 430, BACKGROUND)],
    "foreground": [(100, 100, WHITE), (1000, 675, BACKGROUND)],
    # World alone excludes the unrelated foreground mount; depth and
    # integral LayoutSurface regions use the existing Fixture B witness.
    "world": [(490, 360, RED), (840, 360, GREEN),
              (870, 165, (60, 120, 240)), (1000, 675, BACKGROUND)],
    "world-init": [(490, 360, RED), (840, 360, GREEN),
                   (870, 165, (8, 112, 32)), (1000, 675, BACKGROUND)],
}


def verify_pixels(path, stage, extent=(1280, 720)):
    width, height, rgba = decode_png(path)
    require((width, height) == extent, "Incorrect PNG extent")
    for x, y, expected in SAMPLES[stage]:
        # At smoke resolution sample only the four broad, asymmetric solid
        # interior regions; the small Layout/material regions use full size.
        if extent != (1280, 720) and expected not in (RED, GREEN, BLUE, WHITE, BACKGROUND):
            continue
        x, y = x * width // 1280, y * height // 720
        radius = 2 if extent == (1280, 720) else 1
        for row in range(y - radius, y + radius + 1):
            for column in range(x - radius, x + radius + 1):
                index = (row * width + column) * 4
                actual = rgba[index:index + 4]
                require(actual[3] == 255 and
                        all(abs(a - b) <= 3 for a, b in zip(actual[:3], expected)),
                        f"{stage} ({column},{row}): {tuple(actual)} != {expected}")
    return rgba


def worker_witness(preparation, worker, source_root, hotspot_focus_only=False):
    env = dict(os.environ)
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "NOVELTEA_ENGINE_WORKER",
                 "NOVELTEA_ENGINE_WORKER_SYSTEM_ASSET_ROOT"):
        env.pop(name, None)
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    with tempfile.TemporaryDirectory(prefix="nt-focused-worker-") as temp:
        base = Path(temp)
        # Relocate the executable and its required sibling system assets, with
        # no source/build-path asset override.
        relocated = base / "relocated"
        relocated.mkdir()
        shutil.copy2(worker, relocated / worker.name)
        shutil.copytree(worker.parent / "assets/system", relocated / "assets/system")
        worker = relocated / worker.name

        def run(directory, expected_process=0, expected_code=0):
            completed = subprocess.run(
                [worker, "--render", directory / "request.json", directory / "response.json"],
                env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                stderr=subprocess.PIPE, timeout=60)
            log = (completed.stdout + completed.stderr).decode(errors="replace")
            require(completed.returncode == expected_process,
                    f"Unexpected worker process status {completed.returncode}:\n{log}")
            if expected_process == 2:
                require(not (directory / "response.json").exists(), "Malformed transport responded")
                return None
            response = json.loads((directory / "response.json").read_text())
            require(response["schema"] == "noveltea.engine-render-response" and
                    response["version"] == 1 and response["exitCode"] == expected_code and
                    response["ok"] == (expected_code == 0), f"Invalid worker response: {response}")
            return response

        def make_status(name, backend):
            directory = base / name
            directory.mkdir(mode=0o700)
            request = {"schema": "noveltea.engine-render-request", "version": 1,
                       "operation": "render-status", "requestId": name,
                       "backend": backend, "timeoutMs": 30000}
            (directory / "request.json").write_bytes(canonical(request))
            return directory

        status_dir = make_status("status", "software")
        status = run(status_dir)
        require(status["renderer"]["backend"] == "opengl" and
                status["renderer"]["acceleration"] == "software" and
                not (status_dir / "frame.png").exists(), "Software status is not a readback probe")
        hardware = run(make_status("hardware", "hardware"), 1, 6)
        require(hardware["renderer"]["acceleration"] == "software",
                "Hardware mismatch did not report observed renderer")

        projects = {}
        for family in ("a", "b"):
            root = base / ("project-" + family)
            shutil.copytree(source_root / "tests/projects" / ("spatial-reference-" + family), root)
            projects[family] = root

        def prepare(name, stage="layered", camera="-", family="a"):
            directory = base / name
            directory.mkdir(mode=0o700)
            subprocess.run([preparation, "--emit-worker-request", projects[family], directory,
                            stage, camera], check=True, timeout=60)
            return directory

        def successful_frame(directory, stage):
            response = run(directory)
            request = json.loads((directory / "request.json").read_text())
            path = directory / "frame.png"
            require(response["requestId"] == request["requestId"] and
                    response["sourceRevision"] == request["sourceRevision"] and
                    response["timeMs"] == request["timeMs"] and
                    response["pngSha256"] == digest(path.read_bytes()),
                    "Worker success identity or PNG digest mismatch")
            return verify_pixels(path, stage)

        # Render an unwired, unsaved Input Region using the actual detached
        # editor preparation, followed by the private CLI capture worker.
        # The worker's static transport additionally needs the admitted locale
        # catalog, which non-text interactive documents intentionally omit.
        focus_project = base / "project-focus"
        shutil.copytree(projects["a"], focus_project)
        feature_lab = source_root / "tests/projects/feature-lab"
        for relative in ("shaders/board-highlight.fs.sc", "records/materials/board-highlight.yaml"):
            shutil.copy2(feature_lab / relative, focus_project / relative)

        def check_focus(pipeline, highlight):
            (focus_project / "records/stages/focus.yaml").write_text(
                'id: focus\nlabel: Focus witness\ndata:\n  space: canvas-2d\n'
                '  nodes:\n    - id: camera\n'
                '      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}\n'
                '    - id: visual\n      bounds: {x: 0, "y": 0, width: 1920, height: 1080}\n'
                '      visual: {kind: image, image: red}\n'
                '  outputs:\n    - camera: {compositionInstances: [], terminal: [camera]}\n'
                '      target: {kind: viewport}\n'
                f'      colorPipeline: {pipeline}\n')
            before = authored_files(focus_project)
            baseline_dir = base / f"focus-baseline-{pipeline}-{highlight}"
            baseline_dir.mkdir(mode=0o700)
            subprocess.run([preparation, "--emit-worker-request", focus_project, baseline_dir,
                            "focus", "-"], check=True, timeout=60)
            run(baseline_dir)
            baseline_wire = json.loads((baseline_dir / "request.json").read_text())["document"]["data"]
            draft = {"nodePath": ["visual"], "storage": "named", "selectedRegion": "triangle",
                     "regions": [{"id": "triangle", "shape": "polygon",
                                  "polygon": [[0, 0], [1, 0], [0, 1]], "hitTolerance": 64,
                                  "alphaMask": {"$ref": {"collection": "assets", "id": "white"}},
                                  "maskMode": "indexed", "maskIndex": 240,
                                  "highlight": {"kind": "material", "materialApplication": {
                                      "material": {"$ref": {"collection": "materials", "id": "board-highlight"}},
                                      "parameters": {}, "textures": {}}}}]}
            if highlight == "default":
                draft["regions"][0]["highlight"] = {"kind": "default"}
            draft_file = base / "focus-draft.json"
            draft_file.write_bytes(canonical(draft))
            focus_dir = base / f"focus-live-{pipeline}-{highlight}"
            focus_dir.mkdir(mode=0o700)
            subprocess.run([preparation, "--emit-worker-request", focus_project, focus_dir,
                            "focus", "-", draft_file], check=True, timeout=60)
            request_file = focus_dir / "request.json"
            request = json.loads(request_file.read_text())
            document = request["document"]
            require(document["data"]["hotspotFocus"] == {"nodePath": ["visual"], "regionId": "triangle"},
                    "Native preparation lost the draft Focus selector")
            document["data"].setdefault("localization", baseline_wire["localization"])
            document["revision"] = digest(canonical({"sourceRevision": request["sourceRevision"],
                                                     "resourceRevision": document["resourceRevision"],
                                                     "data": document["data"]}))
            request_file.write_bytes(canonical(request))
            run(focus_dir)
            bw, bh, baseline_pixels = decode_png(baseline_dir / "frame.png")
            fw, fh, focus_pixels = decode_png(focus_dir / "frame.png")
            def pixel(pixels, width, height, u, v):
                offset = (int(v * height) * width + int(u * width)) * 4
                return pixels[offset:offset + 4]
            require(pixel(focus_pixels, fw, fh, .2, .2) != pixel(baseline_pixels, bw, bh, .2, .2),
                    f"The {pipeline} {highlight} highlight did not render within the triangle")
            for u, v in ((.8, .8), (.52, .5)):
                require(pixel(focus_pixels, fw, fh, u, v) == pixel(baseline_pixels, bw, bh, u, v),
                        "Highlight escaped the undilated polygon (including the hit-tolerance band)")
            require(authored_files(focus_project) == before, "Focus preview wrote authored sources")

        check_focus("sdr", "material")
        check_focus("hdr", "material")
        check_focus("hdr", "default")
        print("Unsaved indexed polygon HotspotOverlay worker witness passed for SDR and HDR.")
        if hotspot_focus_only:
            return

        pixels = successful_frame(prepare("layered"), "layered")
        require(successful_frame(prepare("camera", camera="/camera"), "layered") == pixels,
                "Explicit default camera or repeat changed pixels")
        successful_frame(prepare("pan", stage="layered-pan"), "layered-pan")
        successful_frame(prepare("foreground", stage="foreground", family="b"), "foreground")
        world = successful_frame(prepare("world", stage="world", family="b"), "world")
        require(successful_frame(prepare("world-repeat", stage="world", family="b"), "world") ==
                world, "Repeated World Stage pixels differ")

        # Use the actual integral monitor Layout, not a separate Layout
        # render subject. Dedicated Lua, RML script and load event share
        # state within the isolated one-shot environment.
        monitor = projects["b"] / "records/layouts/monitor"
        lua = monitor / "layout.lua"
        rml = monitor / "layout.rml"
        initial_rml = rml.read_text()
        lua.write_text("static_monitor_state = { count = 1 }\n")
        rml.write_text(initial_rml.replace(
            "</head>", "<script>static_monitor_state.count = static_monitor_state.count + 1</script></head>"
        ).replace(
            "<body ", '<body onload="static_monitor_state.count = static_monitor_state.count + 1; '
            "document:GetElementById('action'):SetClass('clicked', static_monitor_state.count == 3)\" "
        ))
        initialized = prepare("world-init", stage="world", family="b")
        successful_frame(initialized, "world-init")
        rml.write_text(initial_rml)

        def rejected_layout(name, source, expected_message, *, embedded=False):
            lua.write_text("-- No dedicated initialization.\n" if embedded else source)
            rml.write_text(initial_rml.replace(
                "</head>", "<script>" + source + "</script></head>"
            ) if embedded else initial_rml)
            directory = prepare(name, stage="world", family="b")
            rejected = run(directory, 1, 4)
            require(any(expected_message.lower() in d["message"].lower()
                        for d in rejected["diagnostics"]) and
                    not (directory / "frame.png").exists(),
                    f"Static Layout initialization did not fail closed: {rejected}")

        # Both Lua entry points must fail even if an authored script ignores
        # a command's boolean/error return value.
        rejected_layout("world-denied", 'Game.set_prop("count", 7)\n',
                        "Static Layout initialization")
        rejected_layout("world-denied-embedded", "Game.ui.continue()",
                        "Static Layout initialization", embedded=True)
        rejected_layout("world-denied-caught",
                        'pcall(function() Game.set_prop("count", 7) end)',
                        "Static Layout initialization", embedded=True)
        rejected_layout("world-denied-cursor", 'noveltea.presentation.cursor.hide()',
                        "Static Layout initialization")
        rejected_layout("world-denied-rmlui",
                        'pcall(function() rmlui:CreateContext("forbidden") end)',
                        "RmlUi lifecycle or input authority denied", embedded=True)
        rejected_layout("world-runaway", "while true do end\n", "instruction budget")
        rejected_layout("world-runaway-embedded", "while true do end",
                        "instruction budget", embedded=True)
        rejected_layout("world-runaway-caught", "pcall(function() while true do end end)",
                        "instruction budget", embedded=True)
        # Each chunk individually fits, but their combined instruction count
        # does not. This witnesses one cumulative budget across Lua threads.
        lua.write_text("local sum = 0; for i = 1, 320000 do sum = sum + i end\n")
        rml.write_text(initial_rml.replace(
            "</head>", "<script>local sum = 0; for i = 1, 320000 do sum = sum + i end</script></head>"
        ))
        cumulative = prepare("world-cumulative-budget", stage="world", family="b")
        rejected = run(cumulative, 1, 4)
        require(any("instruction budget" in d["message"].lower() for d in rejected["diagnostics"])
                and not (cumulative / "frame.png").exists(),
                f"Separate Layout chunks reset the shared instruction budget: {rejected}")
        rml.write_text(initial_rml)

        corrupt = prepare("corrupt")
        asset = corrupt / "resources/assets/images/red.png"
        with asset.open("ab") as stream:
            stream.write(b"drift")
        rejected = run(corrupt, 1, 4)
        require(rejected["diagnostics"][0]["code"] == "render.resource_integrity" and
                not (corrupt / "frame.png").exists(), "Corrupt pinned Asset was admitted")

        extra = prepare("extra")
        (extra / "resources/unadmitted.lua").write_text("return 1")
        rejected = run(extra, 1, 4)
        require(rejected["diagnostics"][0]["code"] == "render.resource_unadmitted",
                "Unadmitted file was accepted")

        # A structurally valid private document lacking a required image
        # passes transport checks but must report synchronous presenter failure.
        missing = prepare("missing")
        request_path = missing / "request.json"
        request = json.loads(request_path.read_text())
        document = request["document"]
        dropped = next(entry for entry in document["resources"] if entry.get("assetId") == "red")
        document["resources"].remove(dropped)
        (missing / "resources" / dropped["logicalPath"].removeprefix("project:/")).unlink()
        document["resourceRevision"] = digest(canonical(document["resources"]))
        document["revision"] = digest(canonical(
            {"sourceRevision": request["sourceRevision"],
             "resourceRevision": document["resourceRevision"], "data": document["data"]}))
        request_path.write_bytes(canonical(request))
        rejected = run(missing, 1, 4)
        require(any(d["code"] == "editor_preview.manifest_asset_missing"
                    for d in rejected["diagnostics"]) and not (missing / "frame.png").exists(),
                f"Missing image did not report authoritative apply failure: {rejected}")

        malformed = make_status("malformed", "software")
        request = json.loads((malformed / "request.json").read_text())
        request["output"] = "/tmp/forbidden.png"
        (malformed / "request.json").write_bytes(canonical(request))
        run(malformed, 2)

        duplicate = make_status("duplicate-key", "software")
        path = duplicate / "request.json"
        path.write_bytes(path.read_bytes().replace(b'"backend":"software"',
                                                   b'"backend":"hardware","backend":"software"'))
        run(duplicate, 2)
        oversized = make_status("oversized-request", "software")
        path = oversized / "request.json"
        path.write_bytes(path.read_bytes() + b" " * (16 * 1024 * 1024))
        run(oversized, 2)

        # Missing built-in shader closure must fail before any capture.
        (relocated / "assets/system/shaders/bgfx/glsl-330/quad.fs.bin").unlink()
        rejected = run(make_status("missing-shader", "software"), 1, 6)
        require(rejected["diagnostics"][0]["code"] == "render.system_assets_unavailable",
                "Missing worker shader closure was not rejected")
    print("Relocated private Stage worker witness passed.")


def public_witness(cli, source_root, media_only=False, ffmpeg=None, feature_lab_only=False,
                   room_query_only=False, smoke=False, stage_text_only=False,
                   material_only=False):
    metal = sys.platform == "darwin"
    requested_backend = "hardware" if metal else "software"
    expected_acceleration = requested_backend
    expected_renderer = "metal" if metal else "opengl"
    shader_variant = "metal" if metal else "glsl-330"
    unavailable_backend = "software" if metal else "hardware"
    if media_only and (ffmpeg is None or ffmpeg == Path(".")) and os.environ.get("NOVELTEA_FFMPEG"):
        # CTest passes an empty --ffmpeg when the tool is staged by the
        # consuming CI job after configure; argparse maps that to Path(".").
        ffmpeg = Path(os.environ["NOVELTEA_FFMPEG"])
    with tempfile.TemporaryDirectory(prefix="nt-public-render-") as temp:
        base = Path(temp).resolve()
        relocated = base / "relocated with spaces"
        relocated.mkdir()
        suffix = ".exe" if os.name == "nt" else ""
        worker_name = "noveltea-engine-worker" + suffix
        shutil.copy2(cli, relocated / ("noveltea" + suffix))
        shutil.copy2(cli.parent / worker_name, relocated / worker_name)
        shutil.copytree(cli.parent / "assets/system", relocated / "assets/system")
        if (cli.parent / "tools").is_dir():
            shutil.copytree(cli.parent / "tools", relocated / "tools")
        cli = relocated / ("noveltea" + suffix)
        worker = relocated / worker_name
        scratch = base / "scratch"
        scratch.mkdir()
        env = dict(os.environ)
        for key in ("DISPLAY", "WAYLAND_DISPLAY", "NOVELTEA_ENGINE_WORKER",
                    "NOVELTEA_ENGINE_WORKER_SYSTEM_ASSET_ROOT", "NOVELTEA_NO_DAEMON"):
            env.pop(key, None)
        env.update(TMPDIR=str(scratch), LIBGL_ALWAYS_SOFTWARE="1")
        if os.name == "nt":
            env.update(TEMP=str(scratch), TMP=str(scratch))
            driver_dir = os.environ.get("NOVELTEA_WINDOWS_SOFTWARE_OPENGL_DIR")
            require(driver_dir, "Windows witness requires the explicitly provisioned software driver")
            for name in ("opengl32.dll", "libgallium_wgl.dll"):
                source = Path(driver_dir) / name
                require(source.is_file(), f"Provisioned Windows driver is missing {name}")
                shutil.copy2(source, relocated / name)
            env.update(NOVELTEA_RENDER_WINDOWS_SOFTWARE="1", GALLIUM_DRIVER="llvmpipe")
        for key in ("NOVELTEA_FFMPEG", "NOVELTEA_FFMPEG_ROOT", "LD_PRELOAD", "LD_LIBRARY_PATH"):
            env.pop(key, None)
        projects = {}
        for family in (("a",) if smoke or material_only else ("a", "b", "c")):
            root = base / ("project-" + family)
            shutil.copytree(source_root / "tests/projects" / ("spatial-reference-" + family), root)
            projects[family] = root

        def check_process(code, stdout, stderr, expected):
            require(code == expected and not stderr and stdout.count(b"\n") == 1 and
                    stdout.endswith(b"\n"), f"CLI envelope mismatch: {code} {stdout!r} {stderr!r}")
            response = json.loads(stdout)
            require(response["protocolVersion"] == 1 and response["exitCode"] == expected and
                    response["success"] == (expected == 0) and
                    isinstance(response["diagnostics"], list),
                    f"Invalid CLI envelope: {response}")
            require(expected == 0 or "render" not in response, "Failure published render metadata")
            for diagnostic in response["diagnostics"]:
                require(isinstance(diagnostic, dict) and
                        all(isinstance(diagnostic.get(key), str)
                            for key in ("code", "severity", "path", "message")),
                        f"Malformed public diagnostic: {diagnostic}")
            if "render" in response:
                render = response["render"]
                require(set(render) == {"subject", "id", "sourceRevision", "output",
                                        "width", "height", "timeMs", "locale", "requestedBackend",
                                        "backend", "acceleration", "vendor", "device", "version"} and
                        re.fullmatch(r"sha256:[0-9a-f]{64}", render["sourceRevision"]) and
                        all(type(render[key]) is int for key in ("width", "height", "timeMs")) and
                        all(isinstance(render[key], str) for key in
                            ("subject", "id", "output", "locale", "requestedBackend",
                             "backend", "acceleration", "vendor", "device", "version")),
                        f"Malformed public frame metadata: {render}")
                require(render["backend"] == expected_renderer and
                        render["acceleration"] == expected_acceleration and
                        all(render[key] for key in ("vendor", "device", "version")),
                        f"Unproven frame device identity: {render}")
            if "renderStatus" in response:
                status = response["renderStatus"]
                require(set(status) == {"available", "requestedBackend", "backend",
                                        "acceleration", "vendor", "device", "version"} and
                        type(status["available"]) is bool and
                        status["available"] == (expected == 0),
                        f"Malformed public status metadata: {status}")
            leaked = sorted(str(path.relative_to(scratch)) for path in scratch.iterdir())
            require(not leaked, f"Private render staging leaked: {leaked}")
            require(not list(base.glob(".noveltea-render-*")), "Sibling output temporary leaked")
            return response

        def call(args, expected=0, overrides=None, cwd=base):
            if smoke:
                # Give the CLI supervisor time to tear down its worker before
                # Python's outer failure bound terminates the CLI itself.
                args = [*args, "--timeout-ms", "15000"]
            completed = subprocess.run([cli, "--json", *args], cwd=cwd,
                                       env={key: value for key, value in
                                            {**env, **(overrides or {})}.items() if value is not None},
                                            stdin=subprocess.DEVNULL, capture_output=True,
                                            timeout=20 if smoke else 90)
            return check_process(completed.returncode, completed.stdout, completed.stderr, expected)

        def frame_args(stage, output, family="a", *extra):
            return ["--project", str(projects[family]), "render", "stage", stage,
                    "--output", str(output), "--backend", requested_backend,
                    "--width", "1280", "--height", "720", *extra]

        if smoke:
            started = time.monotonic()
            before = authored_files(projects["a"])
            status = call(["render", "status", "--backend", requested_backend])["renderStatus"]
            require(status["backend"] == expected_renderer and
                    status["acceleration"] == expected_acceleration
                    and status["vendor"] and status["device"] and status["version"],
                    f"Unproven rendering device: {status}")
            if os.name == "nt":
                require("llvmpipe" in status["device"], f"Wrong admitted Windows driver: {status}")
            print("Relocated smoke renderer:", json.dumps(status, sort_keys=True), flush=True)
            call(["render", "status", "--backend", unavailable_backend], 6)
            extent = (320, 180)
            images = []
            for subject, record in (("stage", "layered"), ("room", "hall")):
                output = base / (subject + ".png")
                response = call(["--project", str(projects["a"]), "render", subject, record,
                                 "--output", str(output), "--backend", requested_backend,
                                 "--width", "320", "--height", "180"])["render"]
                require(response["subject"] == subject and response["id"] == record
                        and Path(response["output"]) == output.resolve()
                        and (response["width"], response["height"]) == extent
                        and all(response[key] == status[key] for key in
                                ("backend", "acceleration", "vendor", "device", "version")),
                        f"Incorrect smoke metadata: {response}")
                images.append(verify_pixels(output, "layered", extent))
            require(images[0] == images[1], "Room did not reproduce its single Stage")
            previous = output.read_bytes()
            call(["--project", str(projects["a"]), "render", "stage", "not-a-stage",
                  "--output", str(output), "--backend", requested_backend, "--width", "320"], 4)
            require(output.read_bytes() == previous, "Missing subject destroyed prior output")
            require(authored_files(projects["a"]) == before, "Smoke render modified authored data")
            print(f"Relocated focused render smoke passed in {time.monotonic() - started:.2f}s.")
            return

        if material_only:
            output = base / "material.png"
            # Both shapes use the native Engine3D Stage path, not a browser approximation.
            material_dir = projects["a"] / "records/materials"
            material_dir.mkdir(exist_ok=True)
            for record, preset in (("swatch-pbr", "engine-3d-pbr"),
                                   ("swatch-toon", "engine-3d-toon"),
                                   ("swatch-flat", "engine-2d"),
                                   ("swatch-water", "simulation-shallow-water"),
                                   ("swatch-trail", "simulation-trail-fade"),
                                   ("swatch-custom", "simulation-trail-fade"),
                                   ("swatch-particle-process", "particle-process-standard"),
                                   ("swatch-particle-draw", "particle-draw-standard"),
                                   ("swatch-particle-custom", "particle-process-standard")):
                (material_dir / (record + ".yaml")).write_text(
                    f"id: {record}\nlabel: Swatch witness\ndata:\n"
                    f"  base:\n    kind: preset\n    preset: {preset}\n")
            water = material_dir / "swatch-water.yaml"
            with water.open("a") as source:
                source.write("  parameters:\n    u_rainRate: {value: 30}\n")
            with (material_dir / "swatch-custom.yaml").open("a") as source:
                source.write("  shader:\n    fragment: {kind: project, path: shaders/swatch-custom.fs.sc}\n")
            (projects["a"] / "shaders").mkdir(exist_ok=True)
            (projects["a"] / "shaders/swatch-custom.fs.sc").write_text(
                "$input v_texcoord0\n#include \"bgfx_shader.sh\"\n"
                "uniform vec4 u_simParams;\n"
                "void main() { gl_FragColor = vec4(v_texcoord0.x, v_texcoord0.y, "
                "0.5, 1.0); }\n"
            )
            with (material_dir / "swatch-particle-custom.yaml").open("a") as source:
                source.write(
                    "  shader:\n    fragment: {kind: project, path: shaders/swatch-particle-custom.fs.sc}\n"
                )
            (projects["a"] / "shaders/swatch-particle-custom.fs.sc").write_text(
                "$input v_texcoord0\n#include \"bgfx_shader.sh\"\n"
                "#include \"nt_particle_process.sh\"\n"
                "NtParticle nt_particle_spawn(NtParticle p) {\n"
                "    p.position = nt_emitter_point(vec3(0.0, 0.0, 0.0));\n"
                "    p.velocity = nt_emitter_vector(vec3(40.0, 0.0, 0.0));\n"
                "    p.lifetime = 2.0;\n"
                "    p.scale = 12.0;\n"
                "    return p;\n"
                "}\n"
                "NtParticle nt_particle_step(NtParticle p, float dt) {\n"
                "    p.position += p.velocity * dt;\n"
                "    return p;\n"
                "}\n"
                "void main() {\n"
                "    NtParticle p = nt_particle_process(v_texcoord0);\n"
                "    gl_FragData[0] = nt_particle_state0(p);\n"
                "    gl_FragData[1] = nt_particle_state1(p);\n"
                "    gl_FragData[2] = nt_particle_state2(p);\n"
                "}\n"
            )
            swatch_sources = authored_files(projects["a"])
            swatches = {}
            for record in ("swatch-pbr", "swatch-toon"):
                args = ["--project", str(projects["a"]), "render", "material", record,
                        "--output", str(output), "--backend", requested_backend,
                        "--width", "320", "--height", "180"]
                for shape in ("cube", "plane"):
                    response = call([*args, "--shape", shape])["render"]
                    require(response["subject"] == "material" and response["id"] == record,
                            f"Incorrect Material metadata: {response}")
                    width, height, rgba = decode_png(output)
                    require((width, height) == (320, 180), "Material swatch extent mismatch")
                    center = ((height // 2) * width + width // 2) * 4
                    require(rgba[center:center + 3] != rgba[:3],
                            "Material swatch did not render visible lit geometry")
                    swatches[record, shape] = rgba
                    repeat = call([*args, "--shape", shape])["render"]
                    require(response == repeat and decode_png(output)[2] == rgba,
                            "Material swatch was not deterministic")
                require(swatches[record, "cube"] != swatches[record, "plane"],
                        "Material shape did not affect the render")
                call(args)
                require(decode_png(output)[2] == swatches[record, "cube"],
                        "Default Material shape did not reproduce the cube")
            prior_swatch = output.read_bytes()
            call([*args, "--shape", "sphere"], 2)
            flat_args = [*args]
            flat_args[4] = "swatch-flat"
            call(flat_args, 4)
            require(output.read_bytes() == prior_swatch, "Invalid Material replaced prior output")
            for record in ("swatch-water", "swatch-trail", "swatch-custom",
                           "swatch-particle-process", "swatch-particle-draw",
                           "swatch-particle-custom"):
                sim_args = [*args]
                sim_args[4] = record
                call([*sim_args, "--prewarm", "0"])
                cold = output.read_bytes()
                call([*sim_args, "--prewarm", "32"])
                warmed = output.read_bytes()
                call([*sim_args, "--prewarm", "32"])
                require(output.read_bytes() == warmed, f"{record} capture was not byte-repeatable")
                if record != "swatch-trail":
                    require(warmed != cold, f"Prewarm did not change the {record} image")
            require(authored_files(projects["a"]) == swatch_sources,
                    "Material rendering changed authored sources")
            print("Native Engine3D Material focused-render witness passed.")
            return

        if stage_text_only:
            output = base / "text.png"
            (projects["a"] / "typography.yaml").write_text(
                "styles:\n  sample:\n    fontFamily: sys\n    size: 96\n")
            for family, space, camera, transform in (
                ("a", "canvas-2d", "{projection: canvas-2d, referenceSize: [1920, 1080], parallaxReferenceDistance: 1000}", "{position: [550, 350, 0]}"),
                ("b", "world-3d", "{projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}", "{position: [-2, 0.5, 0], billboard: full}"),
            ):
                camera_transform = "      transform: {position: [0, 0, 6]}\n" if family == "b" else ""
                bounds = '{x: 0, "y": 0, width: 500, height: 150}' if family == "b" else '{x: 0, "y": 0, width: 900, height: 300}'
                fixture = (projects[family] / "records/stages/text-stage.yaml")
                fixture.write_text(f'''id: text-stage
label: Stage Text witness
data:
  space: {space}
  nodes:
    - id: camera
{camera_transform}      camera: {camera}
    - id: title
      transform: {transform}
      text:
        content: {{text: "[size=60]Stage Text [icon=red scale=1.5 align=baseline][/size]", markup: active-text}}
        bounds: {bounds}
        reveal: 1
''')
                args = frame_args("text-stage", output, family)
                call(args)
                width, height, pixels = decode_png(output)
                require((width, height) == (1280, 720), "Stage Text capture extent")
                require(sum(1 for i in range(0, len(pixels), 4) if pixels[i] > 200) > 100,
                        "Stage Text glyphs are missing")
                require(sum(1 for i in range(0, len(pixels), 4)
                            if pixels[i] > 200 and pixels[i + 1] < 35 and pixels[i + 2] < 35) > 100,
                        "Stage Text inline icon is missing")
                first = output.read_bytes()
                call(args)
                require(output.read_bytes() == first, "Stage Text capture is not deterministic")
                if family == "b":
                    original = fixture.read_text()
                    for transform_field in ("billboard: y-axis", "rotationDeg: [0, 20, 0]"):
                        fixture.write_text(original.replace("billboard: full", transform_field)
                                           .replace("        reveal: 1", "        pixelsPerMeter: 120\n        reveal: 1"))
                        call(args)
                        _, _, rgba = decode_png(output)
                        require(sum(1 for i in range(0, len(rgba), 4)
                                    if tuple(rgba[i:i + 3]) == RED) > 100,
                                f"World Text icon missing for {transform_field}")
                    fixture.write_text(original)
                fixture.write_text(fixture.read_text().replace("reveal: 1", "reveal: 0"))
                call(args)
                _, _, pixels = decode_png(output)
                require(not any(pixels[i] > 200 for i in range(0, len(pixels), 4)),
                        "Unrevealed Stage Text emitted visible glyphs")
            canvas = projects["a"] / "records/stages/text-stage.yaml"
            canvas.write_text('''id: text-stage
label: Icon parallax and flatten witness
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d, referenceSize: [1920, 1080], parallaxReferenceDistance: 1000}
    - id: parallax
      transform: {position: [200, 200, 0]}
      zpos: 200
      zzoom: true
      text:
        content: {text: "[size=120][icon=red][/size]", markup: active-text}
        bounds: {x: 0, "y": 0, width: 500, height: 200}
    - id: flat
      transform: {position: [940, 200, 0]}
      flatten: true
      children:
        - id: text
          text:
            content: {text: "[size=120][icon=green][/size]", markup: active-text}
            bounds: {x: 0, "y": 0, width: 500, height: 200}
''')
            call(frame_args("text-stage", output))
            _, _, rgba = decode_png(output)
            for color in (RED, GREEN):
                require(sum(1 for i in range(0, len(rgba), 4)
                            if tuple(rgba[i:i + 3]) == color) > 100,
                        f"Canvas parallax or flattened icon missing: {color}")
            tracks = projects["a"] / "records/motion-tracks"
            tracks.mkdir(exist_ok=True)
            shutil.copy2(source_root / "tests/projects/spatial-reference-d/records/motion-tracks/reveal.yaml",
                         tracks / "reveal.yaml")
            canvas.write_text(canvas.read_text().split("    - id: flat")[0] +
                              "      motion:\n        - id: reveal\n          track: {kind: record, track: reveal}\n")
            strengths = []
            for sample_time in (0, 500, 1000):
                call(frame_args("text-stage", output, "a", "--time-ms", str(sample_time)))
                _, _, rgba = decode_png(output)
                strengths.append(max(rgba[i] - rgba[i + 1] for i in range(0, len(rgba), 4)))
            require(strengths[0] < strengths[1] < strengths[2],
                    f"Motion Track icon reveal did not produce fractional alpha: {strengths}")
            # A World icon must take the same depth test as its neighboring
            # glyphs, rather than being promoted to an overlay draw.
            world = projects["b"] / "records/stages/text-stage.yaml"
            world.write_text('''id: text-stage
label: World icon depth witness
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {position: [0, 0, 6]}
      camera: {projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}
    - id: text
      transform: {position: [-0.5, 0.5, -1.5], billboard: full}
      text:
        content: {text: "[size=100][icon=red][/size]", markup: active-text}
        bounds: {x: 0, "y": 0, width: 120, height: 150}
        pixelsPerMeter: 100
''')
            args = frame_args("text-stage", output, "b")
            call(args)
            _, _, rgba = decode_png(output)
            require(sum(1 for i in range(0, len(rgba), 4)
                        if tuple(rgba[i:i + 3]) == RED) > 100,
                    "World depth witness started without visible icon pixels")
            world.write_text(world.read_text() + '''    - id: occluder
      transform: {position: [0, 0, 0]}
      mesh: {primitive: box, size: [2.5, 2.5, 1], texture: green}
''')
            call(args)
            _, _, rgba = decode_png(output)
            require(not any(tuple(rgba[i:i + 3]) == RED for i in range(0, len(rgba), 4)),
                    "World icon escaped depth occlusion")
            require(any(tuple(rgba[i:i + 3]) == GREEN for i in range(0, len(rgba), 4)),
                    "World icon depth witness did not draw the occluder")
            style = ["--project", str(projects["a"]), "render", "text-style", "sample",
                     "--output", str(output), "--backend", requested_backend, "--width", "640",
                     "--sample", "[b]Sample[/b] [icon=red]", "--time-ms", "250"]
            call(style)
            _, _, pixels = decode_png(output)
            require(sum(1 for i in range(0, len(pixels), 4) if pixels[i] > 200) > 100,
                    "Text Style sample did not render")
            require(sum(1 for i in range(0, len(pixels), 4)
                        if pixels[i] > 200 and pixels[i + 1] < 35 and pixels[i + 2] < 35) > 100,
                    "Text Style sample inline icon did not render")
            first = output.read_bytes()
            call(style)
            require(output.read_bytes() == first, "Text Style sample is not deterministic")
            invalid = list(style)
            invalid[invalid.index("[b]Sample[/b] [icon=red]")] = "[wait]Forbidden"
            call(invalid, 4)
            require(output.read_bytes() == first, "Invalid sample replaced the published frame")
            invalid_icon = list(style)
            invalid_icon[invalid_icon.index("[b]Sample[/b] [icon=red]")] = "[icon=missing-icon]"
            call(invalid_icon, 4)
            require(output.read_bytes() == first, "Missing icon replaced the published frame")
            invalid = list(style)
            invalid[invalid.index("sample")] = "missing-style"
            call(invalid, 4)
            require(output.read_bytes() == first, "Invalid style replaced the published frame")
            # The active-text fragment material changes glyphs, never the
            # straight-RGBA icon quad (including its explicit tint).
            project = projects["a"]
            for path in ("records/materials/lab-text.yaml", "shaders/lab-text.fs.sc"):
                shutil.copy2(source_root / "tests/projects/feature-lab" / path, project / path)
            sample_index = style.index("[b]Sample[/b] [icon=red]")
            tinted = list(style)
            tinted[sample_index] = "[icon=white tint=#ff000080]"
            call(tinted)
            _, _, rgba = decode_png(output)
            require(sum(1 for i in range(0, len(rgba), 4)
                        if 80 < rgba[i] < 180 and rgba[i] - rgba[i + 1] > 60) > 100,
                    "Stage Text icon did not apply straight-RGBA tint and alpha")
            first_tint = output.read_bytes()
            tinted[sample_index] = "[fx=lab-text][icon=white tint=#ff000080][/fx]"
            call(tinted)
            require(output.read_bytes() == first_tint,
                    "Stage Text Material modified the icon's pixels or placement")
            project = projects["a"]
            policy = project / "i18n/project.yaml"
            policy.write_text(policy.read_text() +
                              "  fr: {supported: true, parentLocale: en, fontStack: null}\n")
            variant = project / "records/assets/localized-red.yaml"
            variant.write_text((project / "records/assets/green.yaml").read_text()
                               .replace("id: green", "id: localized-red")
                               .replace("assets/images/green.png", "assets/images/localized-red.png"))
            shutil.copy2(project / "assets/images/green.png",
                         project / "assets/images/localized-red.png")
            maps = project / "i18n/assets"
            maps.mkdir(exist_ok=True)
            (maps / "fr.yaml").write_text(
                "red:\n  asset: localized-red\n"
                "  origin: ai\n  review: needs-review\n"
                "  sourceFingerprint: fnv1a:ecfefeb37b02a0df67014ef9f7e899c3\n")
            call(style + ["--locale", "fr"])
            _, _, pixels = decode_png(output)
            require(sum(1 for i in range(0, len(pixels), 4)
                        if tuple(pixels[i:i + 3]) == GREEN) > 100,
                    "Localized Text Style icon did not use its physical override")
            require(not any(tuple(pixels[i:i + 3]) == RED for i in range(0, len(pixels), 4)),
                    "Localized Text Style retained the source icon pixels")
            print("Stage Text and Text Style focused-render witness passed.")
            return

        if feature_lab_only or room_query_only:
            # Use a fresh detached copy; no dependency on a previously
            # prepared video or any modifications to the pinned fixture.
            lab = base / "feature-lab"
            shutil.copytree(source_root / "tests/projects/feature-lab", lab,
                            ignore=shutil.ignore_patterns(".noveltea"))
            output = base / "feature.png"
            missing = {"NOVELTEA_FFMPEG": str(base / "absent-ffmpeg")}

            def render(subject, record, *extra, expected=0):
                args = ["--project", str(lab), "render", subject, record,
                        "--output", str(output), "--backend", requested_backend, *extra]
                return call(args, expected, missing)

            def pixel(pixels, width, x, y):
                return tuple(pixels[(y * width + x) * 4:(y * width + x) * 4 + 3])

            # The initial-world query catalog includes instances in other
            # Rooms with video visuals, but this implicit Canvas doesn't.
            response = render("room", "properties-and-traits", "--width", "480",
                              "--time-ms", "250")["render"]
            require(response["subject"] == "room", "Legacy Room response mismatch")
            width, height, pixels = decode_png(output)
            require((width, height) == (480, 270), "Incorrect legacy Room extent")
            # Background color is authored #161c2b; its corners must
            # remain visible, including the area normally occupied by HUD.
            for x, y in ((2, 2), (477, 2), (2, 267), (477, 267)):
                require(pixel(pixels, width, x, y) == (22, 28, 43),
                        "Legacy Room has unexpected background or unrelated HUD")
            require(any(pixel(pixels, width, x, y) != (22, 28, 43)
                        for y in range(20, 250, 4) for x in range(20, 460, 4)),
                    "Legacy Room did not realize its authored visual occurrences")
            require(not (lab / ".noveltea/build/prepared-media").exists(),
                    "Unrelated video preparation escaped Room demand")

            if feature_lab_only:
                # Static Room admission validates retained Dialogue references
                # without executing the entry lifecycle. Character profiles
                # used by that Dialogue must not be stripped by query projection.
                response = render("room", "dialogue-presentation-stage",
                                  "--width", "320", "--time-ms", "250")["render"]
                require(response["subject"] == "room", "Dialogue Room response mismatch")
                require(decode_png(output)[:2] == (320, 180),
                        "Dialogue Room did not render its neutral Stage")

            if room_query_only:
                # A query-only Room must retain its real declared properties,
                # but its unrelated broken background must not be admitted.
                other = lab / "records/rooms/feature-lab-home.yaml"
                other.write_text(other.read_text().replace(
                    "localProperties: []", """localProperties:
  - id: static-query-witness
    label: Static query witness
    type: integer
    nullable: false
    value: 23""").replace(
                    '            visualColor: "#071018"', '            visual: {kind: image, image: missing-query-only-image}'))
                room = lab / "records/rooms/properties-and-traits.yaml"
                room_text = room.read_text()
                room_text = room_text.replace("  exits:\n", """  scriptHooks:
    - hook: resolve
      handler:
        module: static-render-compose
        export: compose
    - hook: after-enter
      handler:
        module: static-render-compose
        export: forbidden
  exits:
""", 1)
                room_text = room_text.replace("        cast:\n", """          - id: static-conditional-marker
            transform: {position: [38.4, 885.6, 0]}
            bounds: {x: 0, "y": 0, width: 192, height: 129.6}
            visual: {kind: image, image: pilot-button-sprite}
            painterOrder: 100
            visible: false
        cast:
""", 1)
                room_text = room_text.replace("            condition: always\n", """            condition:
              kind: all
              conditions:
                - kind: variable-comparison
                  variable: world-composition-enabled
                  operator: truthy
                - kind: property-comparison
                  owner:
                    kind: room
                    room: feature-lab-home
                  propertyId: static-query-witness
                  operator: equal
                  value: 23
                - kind: trait-presence
                  owner:
                    kind: interactable
                    interactable: state-specimen-instance
                  trait: lab-layered
                  present: true
                - kind: location-comparison
                  subject:
                    kind: character
                    character: state-witness
                  operator: equal
                  location:
                    kind: room
                    room:
                      kind: room
                      room: properties-and-traits
                - kind: inventory-quantity-comparison
                  inventory:
                    kind: owner-inventory
                    owner:
                      kind: interactable
                      interactable: workbench-aggregate-bin
                    inventoryId: pocket
                  matcher:
                    definition: lab-supply
                    traits: []
                    properties: []
                  operator: equal
                  quantity: 3
                - kind: lua-predicate
                  source: noveltea.project.character('state-witness'):prop('shared-state') == 7
                  additionalDependencies:
                    targets: []
""", 1)
                room.write_text(room_text)
                (lab / "records/scripts/static-render-compose.yaml").write_text(
                    "id: static-render-compose\nlabel: Static render compose\ndata:\n"
                    "  source:\n    kind: project-file\n    path: scripts/static-render-compose.lua\n")
                (lab / "scripts/static-render-compose.lua").write_text("""
local function compose(_, presentation)
  local other = assert(noveltea.project.room('feature-lab-home'))
  local value, present, err = other:prop('static-query-witness')
  assert(value == 23 and present and err == nil)
  local witness = assert(noveltea.project.character('state-witness'))
  local shared, has_shared, shared_err = witness:prop('shared-state')
  assert(shared == 7 and has_shared and shared_err == nil)
  local enabled, found, problem = Game.prop('world-composition-enabled')
  assert(found and problem == nil)
  assert(noveltea.stage_presentation.set_node_visible('default', 'static-conditional-marker', enabled))
end
return { compose = compose, forbidden = function() error('Room lifecycle ran') end }
""")
                # The false cast condition and resolve hook both hide a distinct
                # occurrence. Toggle only the authored initial property:
                # no gameplay entry, state override or simulation.
                render("room", "properties-and-traits", "--width", "480", "--time-ms", "250")
                _, _, hidden = decode_png(output)
                variable = lab / "records/variables/world-composition-enabled.yaml"
                variable.write_text(variable.read_text().replace("value: false", "value: true"))
                render("room", "properties-and-traits", "--width", "480", "--time-ms", "250")
                _, _, shown = decode_png(output)
                for name, bounds in (("resolved Stage marker", (10, 222, 57, 253)),
                                     ("conditional Stage cast", (337, 82, 431, 228))):
                    x0, y0, x1, y1 = bounds
                    require(any(pixel(hidden, width, x, y) != pixel(shown, width, x, y)
                                for y in range(y0, y1) for x in range(x0, x1)),
                            f"Initial-world query did not change {name} pixels")
                previous = output.read_bytes()
                render("room", "feature-lab-home", "--width", "480", expected=4)
                require(output.read_bytes() == previous,
                        "Missing selected Room dependency replaced existing output")
                return

            # Real authored raster motions, with exact canvas and looping.
            alpha = []
            for t in (250, 1750, 3250):
                render("animation", "alpha-occupancy-loop", "--time-ms", str(t))
                width, height, pixels = decode_png(output)
                require((width, height) == (192, 128), "Incorrect raster canvas")
                alpha.append(pixels)
            require(alpha[0] != alpha[1] and alpha[0] == alpha[2],
                    "Authored alpha-occupancy motion did not alternate/loop")
            render("animation", "custom-board-loop")
            default = decode_png(output)
            render("animation", "custom-board-loop", "--motion", "rest", "--time-ms", "1250")
            require(decode_png(output) == default and default[:2] == (192, 128),
                    "Custom board default/explicit motion differs from its identical authored image")

            render("layout", "effects-panel", "--width", "480")
            width, height, pixels = decode_png(output)
            require((width, height) == (480, 270), "Incorrect document viewport")
            outside = pixel(pixels, width, 5, 5)
            require(any(pixel(pixels, width, x, y) != outside
                        for y in range(42, 62) for x in range(175, 305, 4)),
                    "Material decorator absent from authored clip region")
            # The fragment deliberately uses absolute CSS pixels (top:
            # 740px), so test at the Project reference viewport.
            render("layout", "counter-fragment")
            width, height, pixels = decode_png(output)
            require((width, height) == (1920, 1080), "Incorrect fragment viewport")
            background = pixel(pixels, width, 5, 5)
            require(any(pixel(pixels, width, x, y) != background
                        for y in range(740, 900, 2) for x in range(32, 452, 2)),
                    "Fragment host did not realize authored text/image at its authored position")

            # The authored notice board declares its font. Verify the
            # real fixture first, then inject an unavailable face into a
            # detached copy to protect fail-closed initialization.
            render("layout", "notice-board", "--width", "480")
            width, height, pixels = decode_png(output)
            require((width, height) == (480, 270) and
                    any(pixel(pixels, width, x, y) == (52, 96, 128)
                        for y in range(height) for x in range(width)),
                    "Notice board authored button color absent")
            previous = output.read_bytes()
            css = lab / "records/layouts/notice-board/layout.rcss"
            authored_css = css.read_text()
            css.write_text(authored_css.replace("font-family: dejavusans;",
                                                "font-family: unavailable-test-font;"))
            failure = render("layout", "notice-board", "--width", "480", expected=4)
            require(any("unavailable-test-font" in d["message"] for d in failure["diagnostics"]) and
                    output.read_bytes() == previous, "Missing font did not fail atomically")
            css.write_text(authored_css)
            return

        if media_only:
            # A real Stage containing the existing Feature Lab Animation.
            # Its authored range is 500–2500 ms of red/lime/blue one-second
            # source segments; sample in each interior, avoiding boundaries.
            project = projects["a"]
            feature = source_root / "tests/projects/feature-lab"
            (project / "records/animations").mkdir(exist_ok=True)
            shutil.copy2(feature / "records/animations/opaque-color-loop.yaml",
                         project / "records/animations")
            shutil.copy2(feature / "records/assets/opaque-colors.yaml",
                         project / "records/assets")
            shutil.copytree(feature / "assets/video", project / "assets/video")
            (project / "records/stages/video-stage.yaml").write_text(
                "id: video-stage\nlabel: Integral video witness\ndata:\n"
                "  space: canvas-2d\n  nodes:\n"
                "    - id: camera\n      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}\n"
                "    - id: panel\n      bounds: {x: 0, \"y\": 0, width: 1920, height: 1080}\n"
                "      visual: {kind: animation, animation: opaque-color-loop, playback: null}\n")
            output = base / "video.png"
            sentinel = b"preserve output on media failure"
            output.write_bytes(sentinel)
            missing = {"NOVELTEA_FFMPEG": str(base / "absent-ffmpeg")}
            args = frame_args("video-stage", output)
            call(args, 6, missing)
            require(output.read_bytes() == sentinel, "Cold media failure replaced output")
            if not ffmpeg or not Path(ffmpeg).is_file():
                ffmpeg = Path(env.get("NOVELTEA_FFMPEG",
                                      str(cli.parent / "tools/ffmpeg/bin/ffmpeg")))
            if not Path(ffmpeg).is_file():
                require(not env.get("CI"), "CI must stage pinned FFmpeg for Stage video certification")
                print("SKIP: pinned FFmpeg needed for the Stage video witness")
                raise SystemExit(77)
            shutil.copy2(ffmpeg, base / "pinned-ffmpeg")
            tool = {"NOVELTEA_FFMPEG": str(base / "pinned-ffmpeg")}
            # A pinned source with a valid Asset hash but undecodable bytes
            # is an authored media failure, not a missing preparation tool.
            source = project / "assets/video/opaque-colors.mp4"
            asset_record = project / "records/assets/opaque-colors.yaml"
            original_bytes = source.read_bytes()
            original_record = asset_record.read_text()
            corrupt = b"not a decodable video"
            try:
                source.write_bytes(corrupt)
                asset_record.write_text(re.sub(
                    r"contentHash: sha256:[0-9a-f]+", "contentHash: " + digest(corrupt),
                    re.sub(r"byteSize: \d+", "byteSize: " + str(len(corrupt)), original_record)))
                call(args, 4, tool)
                require(output.read_bytes() == sentinel, "Invalid video replaced output")
            finally:
                source.write_bytes(original_bytes)
                asset_record.write_text(original_record)

            def sample(t, overrides):
                response = call([*args, "--time-ms", str(t)], overrides=overrides)
                _, _, rgba = decode_png(output)
                return response, rgba
            first, red = sample(250, tool)
            _, green = sample(1000, missing)
            _, blue = sample(1750, missing)
            _, again = sample(250, missing)
            for pixels, channel in ((red, 0), (green, 1), (blue, 2)):
                for y in range(358, 363):
                    for x in range(638, 643):
                        rgb = pixels[(y * 1280 + x) * 4:(y * 1280 + x) * 4 + 3]
                        require(rgb[channel] > 220 and all(v < 35 for i, v in enumerate(rgb)
                                                           if i != channel),
                                f"Video sample did not match authored color: {tuple(rgb)}")
            require(red == again, "Repeated prepared-video sample differed")
            require(any(d["code"] == "animation.video.audio-ignored" and d["severity"] == "warning"
                        for d in first["diagnostics"]), "Missing media preparation warning")
            metadata = list((project / ".noveltea/build/prepared-media").glob("*/focused-cache.json"))
            require(len(metadata) == 1, "Expected one canonical prepared stream cache")
            previous = output.read_bytes()
            canonical_metadata = metadata[0].read_bytes()
            # A malformed cache manifest is also a miss, not a worker abort.
            metadata[0].write_bytes(b"{corrupt")
            call(args, 6, missing)
            require(output.read_bytes() == previous, "Malformed media metadata replaced output")
            malformed_metadata = json.loads(canonical_metadata)
            malformed_metadata["unexpected"] = malformed_metadata.pop("videoSha256")
            metadata[0].write_text(json.dumps(malformed_metadata))
            call(args, 6, missing)
            require(output.read_bytes() == previous, "Invalid media metadata replaced output")
            metadata[0].write_bytes(canonical_metadata)
            opaque = metadata[0].parent / "opaque.webm"
            opaque.write_bytes(b"corrupted cached stream")
            call(args, 6, missing)
            require(output.read_bytes() == previous, "Corrupt media cache replaced output")
            _, repaired = sample(250, tool)
            require(red == repaired, "Rebuilt prepared stream changed decoded pixels")

            # The detached Animation must use the same prepared media barrier,
            # but its extent is the authored Animation canvas, not the Project.
            detached = ["--project", str(project), "render", "animation", "opaque-color-loop",
                        "--output", str(output), "--backend", requested_backend]
            detached_samples = []
            for t, channel in ((250, 0), (1000, 1), (1750, 2), (250, 0)):
                response = call([*detached, "--time-ms", str(t)], overrides=missing)["render"]
                require(response["subject"] == "animation", "Video Animation identity mismatch")
                width, height, rgba = decode_png(output)
                require((width, height) == (96, 64), "Detached video canvas extent mismatch")
                rgb = rgba[(32 * width + 48) * 4:(32 * width + 48) * 4 + 3]
                require(rgb[channel] > 220 and all(v < 35 for i, v in enumerate(rgb) if i != channel),
                        f"Incorrect detached video sample: {tuple(rgb)}")
                detached_samples.append(rgba)
            require(detached_samples[0] == detached_samples[3],
                    "Repeated detached video sample differed")

            # Transparent VP9 color + lossless WebP alpha sidecar through
            # the same authored Stage and the same static sample clock.
            # Keep one opaque background so the three alpha bands have
            # independently observable coverage in the rendered image.
            source = project / "assets/video/opaque-colors.mp4"
            transparent = source.with_name("transparent.mov")
            generated = subprocess.run([
                tool["NOVELTEA_FFMPEG"], "-hide_banner", "-loglevel", "error", "-nostdin", "-y",
                "-i", str(source), "-an", "-vf",
                "format=yuva444p,geq=lum='lum(X,Y)':cb='cb(X,Y)':cr='cr(X,Y)':"
                "a='if(lt(X,32),0,if(lt(X,64),128,255))'",
                "-c:v", "prores_ks", "-profile:v", "4444", "-pix_fmt", "yuva444p10le",
                "-alpha_bits", "16", "-threads", "2", str(transparent),
            ], capture_output=True, timeout=90)
            require(generated.returncode == 0, f"Transparent fixture generation failed: {generated.stderr!r}")
            asset_record = project / "records/assets/opaque-colors.yaml"
            original_record = asset_record.read_text()
            asset_record.write_text(re.sub(
                r"contentHash: sha256:[0-9a-f]+", "contentHash: " + digest(transparent.read_bytes()),
                re.sub(r"byteSize: \d+", "byteSize: " + str(transparent.stat().st_size),
                       original_record.replace("opaque-colors.mp4", "transparent.mov")
                       .replace("video/mp4", "video/quicktime").replace("extension: .mp4", "extension: .mov"))))
            stage_record = project / "records/stages/video-stage.yaml"
            original_stage = stage_record.read_text()
            stage_record.write_text(original_stage.replace(
                "    - id: panel",
                "    - id: background\n"
                "      bounds: {x: 0, \"y\": 0, width: 1920, height: 1080}\n"
                "      visual: {kind: image, image: white}\n"
                "    - id: panel"))
            _, alpha_pixels = sample(250, tool)
            alpha_cache = list((project / ".noveltea/build/prepared-media").glob("*/alpha.webp"))
            require(len(alpha_cache) == 1, "Missing transparent prepared media sidecar")
            for x, expected in ((200, (255, 255, 255)), (640, (255, 127, 127)),
                                (1080, (255, 0, 0))):
                actual = alpha_pixels[(360 * 1280 + x) * 4:(360 * 1280 + x) * 4 + 3]
                require(all(abs(a - b) < 25 for a, b in zip(actual, expected)),
                        f"Transparent Stage video coverage mismatch at {x}: {tuple(actual)}")
            _, alpha_again = sample(250, missing)
            require(alpha_again == alpha_pixels, "Transparent warm-cache sample differed")
            asset_record.write_text(original_record)
            stage_record.write_text(original_stage)
            transparent.unlink()
            output.write_bytes(previous)

            # Cancel during real media preparation, before a worker exists.
            # The supervised group must include the media tool's descendants
            # and the project-cache staging directory must not survive.
            shutil.rmtree(metadata[0].parent)
            slow = base / "slow-ffmpeg"
            ready = base / "media-ready"
            slow.write_text(r"""#!/usr/bin/env python3
import os, pathlib, subprocess, time
child = subprocess.Popen(["sleep", "60"])
pathlib.Path(os.environ["NT_RENDER_MEDIA_READY"]).write_text(
    str(os.getpid()) + " " + str(child.pid))
while True:
    time.sleep(1)
""")
            slow.chmod(0o700)
            call([*args, "--timeout-ms", "3000"], 6,
                 {"NOVELTEA_FFMPEG": str(slow), "NT_RENDER_MEDIA_READY": str(ready)})
            require(ready.exists(), "Media timeout did not exercise a running FFmpeg process")
            require(all(not process_exists(pid)
                        for pid in map(int, ready.read_text().split())),
                    "Media timeout leaked a subprocess")
            require(not list((project / ".noveltea/build/prepared-media").glob(".focused-*")),
                    "Media timeout leaked Project cache staging")
            require(output.read_bytes() == previous, "Media timeout replaced output")
            print("Relocated Stage video and media cache witness passed.")
            return

        status = call(["render", "status", "--backend", requested_backend])["renderStatus"]
        require(status["available"] and status["backend"] == expected_renderer and
                status["acceleration"] == expected_acceleration and
                status["requestedBackend"] == requested_backend and
                status["vendor"] and status["device"] and status["version"],
                f"Status did not witness native readback: {status}")
        print("Installed renderer:", json.dumps(status, sort_keys=True), flush=True)
        automatic = call(["render", "status", "--backend", "auto"], overrides={
            "LIBGL_ALWAYS_SOFTWARE": None if os.environ.get("NT_RENDER_CPU_NAMESPACE") else "1"
        })["renderStatus"]
        require(automatic["available"] and automatic["backend"] == expected_renderer and
                automatic["acceleration"] == expected_acceleration,
                f"Auto did not select the admitted renderer: {automatic}")
        print("Installed auto renderer:", json.dumps(automatic, sort_keys=True), flush=True)
        status = call(["render", "status", "--backend", unavailable_backend], 6, overrides={
            "LIBGL_ALWAYS_SOFTWARE": None if os.environ.get("NT_RENDER_CPU_NAMESPACE") else "1"
        })["renderStatus"]
        require(not status["available"], "Unsupported acceleration reported available")

        pixels = {}
        stage_times = []
        for stage, family in (("layered", "a"), ("layered-pan", "a"),
                              ("world", "b"), ("foreground", "b")):
            output = base / (stage + ".png")
            started = time.monotonic()
            response = call(frame_args(stage, output, family))["render"]
            if stage == "layered":
                stage_times.append(time.monotonic() - started)
            require(response["subject"] == "stage" and response["id"] == stage and
                    Path(response["output"]) == output.resolve() and response["width"] == 1280 and
                    response["height"] == 720 and response["timeMs"] == 0 and
                    response["sourceRevision"].startswith("sha256:") and
                    response["locale"] == "en" and response["acceleration"] == expected_acceleration,
                    f"Published metadata does not match request: {response}")
            pixels[stage] = verify_pixels(output, stage)
        output = base / "repeated.png"
        started = time.monotonic()
        call(frame_args("layered", output, "a", "--camera", "/camera"))
        stage_times.append(time.monotonic() - started)
        require(verify_pixels(output, "layered") == pixels["layered"], "Camera/repeat pixel mismatch")
        print(f"Stage cold={stage_times[0]:.3f}s warm={stage_times[1]:.3f}s", flush=True)
        # A Room must retain the authored Stage outputs and mount order,
        # without the default gameplay HUD or an entrypoint transition.
        def room_args(room, family, *extra):
            return ["--project", str(projects[family]), "render", "room", room,
                    "--output", str(output), "--backend", requested_backend,
                    "--width", "1280", "--height", "720", *extra]

        for room, stage in (("hall", "layered"), ("hall-pan", "layered-pan")):
            response = call(room_args(room, "a"))["render"]
            require(response["subject"] == "room" and response["id"] == room,
                    "Room response identity mismatch")
            require(verify_pixels(output, stage) == pixels[stage],
                    "Single-mount Room differs from its authored Stage")
        call(room_args("hall", "b"))
        width, height, stacked = decode_png(output)
        for x, y, expected in [(100, 100, WHITE), (490, 360, RED), (840, 360, GREEN)]:
            require(tuple(stacked[(y * width + x) * 4:(y * width + x) * 4 + 3]) == expected,
                    f"Ordered Room stack failed at {x}, {y}")
        room_samples = []
        for t in (1250, 250, 750, 250):
            call(room_args("motion-hall", "c", "--time-ms", str(t)))
            room_sample = decode_png(output)[2]
            call(frame_args("motion-witness", output, "c", "--time-ms", str(t)))
            require(decode_png(output)[2] == room_sample,
                    "Room Motion Track differs from the same fixed-time Stage")
            room_samples.append(room_sample)
        require(room_samples[1] == room_samples[3] and room_samples[1] != room_samples[2],
                "Room sample phase was not deterministic")
        for flag, value in (("--camera", "camera"), ("--space", "canvas-2d"),
                            ("--motion", "rest"), ("--inputs", "inputs.json")):
            call(room_args("hall", "a", flag, value), 2)
        # Locale fallback is resolved from authored Asset identity, not by
        # changing Stage references or passing a second mutable asset root.
        project = projects["a"]
        policy = project / "i18n/project.yaml"
        original_policy = policy.read_text()
        policy.write_text(original_policy +
                          "  fr: {supported: true, parentLocale: en, fontStack: null}\n"
                          "  fr-CA: {supported: true, parentLocale: fr, fontStack: null}\n"
                          "  fr-FR: {supported: true, parentLocale: fr, fontStack: null}\n")
        variant = project / "records/assets/localized-red.yaml"
        variant.write_text((project / "records/assets/green.yaml").read_text()
                           .replace("id: green", "id: localized-red")
                           .replace("assets/images/green.png", "assets/images/localized-red.png"))
        variant_bytes = project / "assets/images/localized-red.png"
        shutil.copy2(project / "assets/images/green.png", variant_bytes)
        maps = project / "i18n/assets"
        maps.mkdir(exist_ok=True)
        (maps / "fr.yaml").write_text(
            "red:\n  asset: localized-red\n"
            "  origin: ai\n  review: needs-review\n"
            "  sourceFingerprint: fnv1a:ecfefeb37b02a0df67014ef9f7e899c3\n")
        (maps / "fr-CA.yaml").write_text("red:\n  useSource: true\n")
        localized_pixels = []
        for locale in ("fr", "fr-FR", "fr-CA", "en"):
            response = call(frame_args("layered", output, "a", "--locale", locale))["render"]
            require(response["locale"] == locale, "Localized Stage reported incorrect locale")
            _, _, rgba = decode_png(output)
            expected = GREEN if locale in ("fr", "fr-FR") else RED
            require(tuple(rgba[(430 * 1280 + 210) * 4:(430 * 1280 + 210) * 4 + 3]) == expected,
                    f"Incorrect localized Asset pixels for {locale}")
            localized_pixels.append(rgba)
        require(localized_pixels[0] == localized_pixels[1] and
                localized_pixels[2] == localized_pixels[3] == pixels["layered"],
                "Locale parent fallback or explicit source override changed pixels")
        # Repeating a localized render must preserve localized_assets across
        # warm focused-admission cache hits.
        warm_fr = call(frame_args("layered", output, "a", "--locale", "fr"))["render"]
        require(warm_fr["locale"] == "fr" and decode_png(output)[2] == localized_pixels[0],
                "Warm repeat of localized Stage lost its physical asset override")
        policy.write_text(original_policy)
        variant.unlink()
        variant_bytes.unlink()
        shutil.rmtree(maps)

        # Integral diegetic Layout: exercise compiled named Message arguments,
        # locale number/text realization, a managed dedicated Lua call, and
        # an authored font loaded exclusively from the pinned manifest.
        world_project = projects["b"]
        monitor = world_project / "records/layouts/monitor"
        saved_monitor = {name: (monitor / name).read_bytes()
                         for name in ("layout.rml", "layout.lua", "layout.yaml", "layout.rcss")}
        localization_policy = world_project / "i18n/project.yaml"
        saved_policy = localization_policy.read_bytes()
        localization_policy.write_text(saved_policy.decode() +
                                       "  fr: {supported: true, parentLocale: en, fontStack: [dejavusans]}\n"
                                       "  fr-FR: {supported: true, parentLocale: fr, fontStack: [dejavusans]}\n")
        typography_path = world_project / "typography.yaml"
        assert not typography_path.exists()
        typography_path.write_text(
            "fontFamilies:\n  dejavusans:\n"
            "    regular: dejavusans\n")
        font = source_root / "tests/projects/feature-lab"
        (world_project / "assets/fonts").mkdir(exist_ok=True)
        shutil.copy2(font / "assets/fonts/DejaVuSans.ttf", world_project / "assets/fonts")
        shutil.copy2(font / "records/assets/dejavusans.yaml", world_project / "records/assets")
        messages_file = world_project / "i18n/messages.yaml"
        saved_messages = messages_file.read_bytes()
        messages_file.write_text(
            "messages:\n"
            "  25700000-0000-4000-8000-000000000001:\n"
            "    key: lab.greeting\n    kind: named\n    source: Hello, {name}!\n"
            "    arguments: {name: string}\n"
            "structuredMessageIds: {}\n")
        locale_dir = world_project / "i18n/locales"
        locale_dir.mkdir(exist_ok=True)
        (locale_dir / "fr.yaml").write_text(
            "25700000-0000-4000-8000-000000000001:\n"
            "  origin: ai\n  review: needs-review\n"
            "  sourceFingerprint: fnv1a:e4575e35161e76493cd60f3f2f481585\n"
            "  text: Bonjour, {name} !\n")
        (monitor / "layout.yaml").write_text(saved_monitor["layout.yaml"].decode()
                                            .replace("fonts: []", "fonts: [dejavusans]"))
        rml_template = (
            '<rml><head><title>Localized monitor</title></head>'
            '<body style="margin: 0; background-color: #f0f0f0; font-family: dejavusans; font-size: 24px;" '
            'onload="if localized_greeting == \'Bonjour, Ada !\' then document:GetElementById(\'label\'):SetClass(\'translated\', true) end">'
            '<div id="label" style="position: absolute; left: 0; top: 0; width: 100%; height: 100%;">'
            '<nt-tr key="lab.greeting" arg-name="Ada"/>'
            '</div></body></rml>')
        (monitor / "layout.rml").write_text(rml_template)
        (monitor / "layout.lua").write_text('localized_greeting = Text.msg("lab.greeting", {name = "Ada"})\n')
        (monitor / "layout.rcss").write_text("#label.translated { background-color: #20e020; }\n")
        world_text = {}
        for locale in ("en", "fr", "fr-FR"):
            call(frame_args("world", output, "b", "--locale", locale))
            world_text[locale] = decode_png(output)[2]
        require(world_text["en"] != world_text["fr"] == world_text["fr-FR"],
                "Integral Layout localization or parent fallback was not realized")
        # Compare the localized result with a literal, nonlocalized reference
        # using the same font, initialization class and authored geometry.
        (monitor / "layout.rml").write_text(rml_template.replace(
            '<nt-tr key="lab.greeting" arg-name="Ada"/>', 'Bonjour, Ada !'))
        (monitor / "layout.lua").write_text('localized_greeting = "Bonjour, Ada !"\n')
        call(frame_args("world", output, "b", "--locale", "fr"))
        require(decode_png(output)[2] == world_text["fr"],
                "Named RML and Lua Message realization differs from literal reference")
        # Standalone uses the same localized source, but not the world camera
        # or integral surface. The class from the restricted onload event
        # fills the reference viewport with its declared green background.
        layout_args = ["--project", str(world_project), "render", "layout", "monitor",
                       "--output", str(output), "--backend", requested_backend, "--width", "320"]
        response = call([*layout_args, "--locale", "fr", "--time-ms", "250"])["render"]
        require(response["subject"] == "layout" and response["id"] == "monitor" and
                response["locale"] == "fr", "Standalone Layout response mismatch")
        width, height, rgba = decode_png(output)
        require((width, height) == (320, 180), "Standalone Layout reference extent mismatch")
        rgb = rgba[(150 * width + 280) * 4:(150 * width + 280) * 4 + 3]
        require(tuple(rgb) == GREEN, f"Standalone localized Layout init failed: {tuple(rgb)}")
        repeated = rgba
        for t in (1250, 250, 750, 250):
            call([*layout_args, "--locale", "fr", "--time-ms", str(t)])
            require(decode_png(output)[2] == repeated,
                    "Static Layout with no time-dependent material changed pixels")
        previous = output.read_bytes()
        for denied in ('Game.set_prop("count", 7)',
                       'pcall(function() Game.set_prop("count", 7) end)',
                       'pcall(function() while true do end end)'):
            (monitor / "layout.lua").write_text(denied)
            call(layout_args, 4)
            require(output.read_bytes() == previous,
                    "Denied standalone Layout initialization replaced output")
        call([*layout_args, "--motion", "rest"], 2)
        call([*layout_args, "--camera", "camera"], 2)
        call([*layout_args, "--inputs", "inputs.json"], 2)
        for name, contents in saved_monitor.items():
            (monitor / name).write_bytes(contents)
        localization_policy.write_bytes(saved_policy)
        typography_path.unlink()
        messages_file.write_bytes(saved_messages)
        (locale_dir / "fr.yaml").unlink()
        (world_project / "records/assets/dejavusans.yaml").unlink()
        (world_project / "assets/fonts/DejaVuSans.ttf").unlink()
        # Saved Project upward discovery and caller-relative output; one
        # requested dimension preserves aspect.
        smaller = projects["a"] / "small.png"
        response = call(["render", "stage", "layered", "--output", "small.png",
                         "--width", "320", "--backend", requested_backend], cwd=projects["a"])["render"]
        require(response["output"] == str(smaller) and
                decode_png(smaller)[:2] == (320, 180), "Relative output or aspect fit failed")

        # Accepted Phase 2 motion fixture: sample the same authored Stage at
        # distinct times, then return to an earlier time without simulation.
        samples = []
        for t in (250, 750, 250):
            call(frame_args("motion-witness", output, "c", "--time-ms", str(t)))
            samples.append(decode_png(output)[2])
        require(samples[0] == samples[2] and samples[0] != samples[1],
                "Fixture C static motion sampling is not deterministic or not time-dependent")

        # A detached tile occupies a centered 600x600 region of the 1280x720
        # output: 180 units fitted with the specified 1.2 margin.
        composition = ["--project", str(projects["a"]), "render", "composition", "tile",
                       "--output", str(output), "--backend", requested_backend,
                       "--width", "1280", "--height", "720"]
        response = call(composition)["render"]
        require(response["subject"] == "composition" and response["id"] == "tile",
                "Composition response identity mismatch")
        width, height, rgba = decode_png(output)
        require((width, height) == (1280, 720), "Composition reference aspect mismatch")
        center = rgba[(360 * width + 640) * 4: (360 * width + 640) * 4 + 4]
        outside = rgba[(20 * width + 640) * 4: (20 * width + 640) * 4 + 4]
        require(center[1] > 220 and center[0] < 35 and center[2] < 35 and center != outside,
                "Composition tile did not fit its detached reference canvas")
        previous = output.read_bytes()
        inputs = base / "composition-inputs.json"
        for invalid in ('{"unknown":true}', '{"unknown":true,"unknown":false}', '[]'):
            inputs.write_text(invalid)
            call([*composition, "--inputs", str(inputs)], 4)
            require(output.read_bytes() == previous, "Invalid Composition input replaced output")
        call([*composition, "--motion", "rest"], 2)
        call([*composition, "--camera", "preview-camera"], 2)
        typed_composition = ["--project", str(projects["c"]), *composition[2:]]
        inputs.write_text('{"offset":[300,200],"image":{"$ref":{"collection":"assets","id":"red"}}}')
        typed_frames = []
        for t in (1250, 250, 750, 250):
            call([*typed_composition, "--inputs", str(inputs), "--time-ms", str(t)])
            typed_frames.append(decode_png(output)[2])
        require(typed_frames[1] == typed_frames[3],
                "Typed Composition repeated sample differed")
        previous = output.read_bytes()
        inputs.write_text('{"offset":"not-a-vector"}')
        call([*typed_composition, "--inputs", str(inputs)], 4)
        require(output.read_bytes() == previous, "Incorrect Composition input type replaced output")

        # Use a detached raster Animation with independently authored colors.
        animations = projects["a"] / "records/animations"
        animations.mkdir(exist_ok=True)
        (animations / "cli-raster.yaml").write_text(
            "id: cli-raster\nlabel: CLI raster witness\ndata:\n"
            "  canvas: {width: 96, height: 64}\n  defaultMotionId: sweep\n"
            "  motions:\n    - id: sweep\n      kind: sprite-sequence\n"
            "      frames:\n        - {image: red, durationMs: 500}\n"
            "        - {image: green, durationMs: 500}\n"
            "      markers: []\n"
            "    - id: rest\n      kind: sprite-sequence\n"
            "      frames:\n        - {image: green, durationMs: 1000}\n"
            "      markers: []\n")
        animation = ["--project", str(projects["a"]), "render", "animation", "cli-raster",
                     "--output", str(output), "--backend", requested_backend]
        frames = []
        for t, channel in ((250, 0), (750, 1), (1250, 0), (250, 0)):
            response = call([*animation, "--time-ms", str(t)])["render"]
            require(response["subject"] == "animation", "Animation response identity mismatch")
            width, height, rgba = decode_png(output)
            require((width, height) == (96, 64), "Animation canvas extent mismatch")
            rgb = rgba[(32 * width + 48) * 4: (32 * width + 48) * 4 + 3]
            require(rgb[channel] > 220 and all(v < 35 for i, v in enumerate(rgb) if i != channel),
                    f"Unexpected raster Animation color at {t} ms: {tuple(rgb)}")
            frames.append(rgba)
        require(frames[0] == frames[2] == frames[3], "Raster Animation loop is not deterministic")
        call([*animation, "--motion", "rest"])
        require(decode_png(output)[2] == frames[1], "Explicit Animation motion was not selected")
        previous = output.read_bytes()
        call([*animation, "--motion", "absent"], 4)
        require(output.read_bytes() == previous, "Invalid Animation motion replaced output")

        sentinel = b"existing output must survive"
        output.write_bytes(sentinel)
        baseline = frame_args("layered", output)
        source_snapshot = authored_files(projects["a"])
        for args in (["render"], ["render", "composition", "tile"],
                     ["render", "status", "--output", "x.png"],
                     ["--project", str(projects["a"]), "render", "status"],
                     ["render", "status", "--backend", "noop"],
                     ["render", "status", "--timeout-ms", "0"],
                     ["render", "status", "--backend", "auto", "--backend", "auto"],
                     [*baseline, "--width", "2"],
                     [*frame_args("layered", output)[:-4], "--width", "8193"],
                     [*baseline, "--time-ms", "-1"], [*baseline, "--camera"],
                     ["render", "stage", "layered", "--output", "bad.jpg"]):
            call(args, 2)
        call(["render", "stage", "layered", "--output", str(output)], 3)
        call(frame_args("not-a-stage", output), 4)
        call([*frame_args("layered", output)[:-4], "--width", "8192", "--height", "8192"], 4)
        manifest = projects["a"] / "project.yaml"
        original_manifest = manifest.read_bytes()
        try:
            manifest.write_bytes(original_manifest.replace(
                b"referenceResolution:\n      width: 1920\n      height: 1080",
                b"referenceResolution:\n      width: 10000\n      height: 5000"))
            require(manifest.read_bytes() != original_manifest, "Large reference fixture unchanged")
            large = call([*baseline[:-4], "--width", "1000"])["render"]
            require((large["width"], large["height"]) == (1000, 500),
                    "Large authored reference was not downscaled")
            require(decode_png(output)[:2] == (1000, 500), "Downscaled PNG extent mismatch")
        finally:
            manifest.write_bytes(original_manifest)
            output.write_bytes(sentinel)
        call([*baseline, "--camera", "missing-camera"], 4)
        rejected_locale = call([*baseline, "--locale", "unknown"], 4)
        require(any(d["code"] == "render.admission" and
                    "Unknown focused locale: unknown" in d["message"]
                    for d in rejected_locale["diagnostics"]),
                f"Missing structured locale admission diagnostic: {rejected_locale}")
        require(output.read_bytes() == sentinel, "Admission failure destroyed previous output")

        # Ordinary authoring must stay independent of the private graphics
        # worker, even if the installed worker has actually been removed.
        held_worker = worker.with_name(worker.name + ".held")
        worker.rename(held_worker)
        try:
            require(call(["--version"])["version"], "Version required a graphics worker")
            call(["--no-daemon", "project", "create", str(base / "headless-project"),
                  "--name", "No graphics"])
            call(["render", "status"], 6)
            call(baseline, 6)
            require(output.read_bytes() == sentinel, "Missing worker replaced prior output")
        finally:
            held_worker.rename(worker)

        sibling = projects["a"] / "records/stages/unrelated-broken.yaml"
        sibling.write_text("id: unrelated-broken\ndata: [")
        call(frame_args("layered", output))
        require(verify_pixels(output, "layered") == pixels["layered"],
                "Unrelated malformed sibling affected Stage render")
        sibling.unlink()
        output.write_bytes(sentinel)
        asset = projects["a"] / "assets/images/red.png"
        original = asset.read_bytes()
        asset.unlink()
        call(baseline, 4)
        asset.write_bytes(original)
        call(frame_args("layered", asset), 5)
        require(asset.read_bytes() == original, "Authored source overwritten")
        hardlink = base / "hardlink.png"
        os.link(asset, hardlink)
        call(frame_args("layered", hardlink), 5)
        hardlink.unlink()
        symlink = base / "symlink.png"
        alias_dir = base / "linked-directory"
        try:
            symlink.symlink_to(output)
            alias_dir.symlink_to(base, target_is_directory=True)
        except OSError:
            # Windows CI may lack the symlink creation privilege. The native
            # transport witness separately requires a real directory junction.
            if os.name != "nt":
                raise
        if symlink.is_symlink():
            call(frame_args("layered", symlink), 5)
            symlink.unlink()
        if alias_dir.is_symlink():
            call(frame_args("layered", alias_dir / "x.png"), 5)
            alias_dir.unlink()
        call(frame_args("layered", base / "missing-parent/x.png"), 5)

        if os.name == "nt":
            call(baseline, 6, {"NOVELTEA_ENGINE_WORKER": str(base / "absent-worker.exe")})
            call(baseline, 6, {"NOVELTEA_RENDER_WINDOWS_SOFTWARE": None})
            require(output.read_bytes() == sentinel, "Unavailable Windows driver/worker replaced output")
            # The existing native cross-platform transport witness exercises
            # malformed/mismatched responses, crashes and process containment.
            # The POSIX executable-script proxy below cannot run on Windows.
            (relocated / f"assets/system/shaders/bgfx/{shader_variant}/quad.fs.bin").unlink()
            call(["render", "status"], 6)
            call(baseline, 6)
            require(output.read_bytes() == sentinel, "Missing shaders destroyed prior output")
            require(authored_files(projects["a"]) == source_snapshot,
                    "Render modified authored sources, localization tracking or saves")
            print("Relocated Windows focused-render subject witness passed.")
            return

        # Fake workers exercise transport and supervision, not renderer
        # correctness. Real success above always uses the installed engine.
        wrapper = base / "worker-proxy"
        wrapper.write_text(r"""#!/usr/bin/env python3
import hashlib, json, os, pathlib, resource, signal, subprocess, sys, time
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
assert sys.argv[1] == "--render"
request_path, response_path = map(pathlib.Path, sys.argv[2:])
request = json.loads(request_path.read_text())
mode = os.environ["NT_RENDER_WITNESS_MODE"]
real = os.environ["NT_RENDER_WITNESS_REAL"]
if mode == "crash":
    os.kill(os.getpid(), signal.SIGKILL)
if mode == "crash-auto":
    with pathlib.Path(os.environ["NT_RENDER_WITNESS_READY"]).open("a") as log:
        log.write(request["backend"] + "\n")
    if request["backend"] == "auto":
        os.kill(os.getpid(), signal.SIGABRT)
if mode == "hang":
    child = subprocess.Popen(["sleep", "60"])
    pathlib.Path(os.environ["NT_RENDER_WITNESS_READY"]).write_text(
        str(os.getpid()) + " " + str(child.pid))
    while True:
        time.sleep(1)
if mode == "fallback" and request["backend"] == "auto":
    response_path.write_text(json.dumps({
        "schema": "noveltea.engine-render-response", "version": 1,
        "requestId": request["requestId"], "ok": False, "exitCode": 6,
        "renderer": None, "diagnostics": [{"severity": "error",
        "code": "render.graphics_init_failed", "path": "/", "message": "Synthetic init failure"}]}))
    sys.exit(1)
if mode == "source-restore":
    source = pathlib.Path(os.environ["NT_RENDER_WITNESS_DRIFT"])
    original = source.read_bytes()
    source.write_bytes(b"deliberately invalid during worker rendering")
    try:
        completed = subprocess.run([real, "--render", str(request_path), str(response_path)])
    finally:
        source.write_bytes(original)
else:
    completed = subprocess.run([real, "--render", str(request_path), str(response_path)])
if completed.returncode:
    sys.exit(completed.returncode)
if mode == "malformed":
    response = json.loads(response_path.read_text())
    response["unexpected"] = True
    response_path.write_text(json.dumps(response))
elif mode == "backend-mismatch":
    response = json.loads(response_path.read_text())
    response["renderer"]["backend"] = ("opengl" if response["renderer"]["backend"] == "metal" else "metal")
    response_path.write_text(json.dumps(response))
elif mode == "png":
    frame = request_path.parent / "frame.png"
    frame.write_bytes(b"not a PNG")
elif mode == "png-structure":
    frame = request_path.parent / "frame.png"
    frame.write_bytes(b"not a PNG")
    response = json.loads(response_path.read_text())
    response["pngSha256"] = "sha256:" + hashlib.sha256(frame.read_bytes()).hexdigest()
    response_path.write_text(json.dumps(response))
elif mode in ("source-drift", "destination-drift"):
    path = pathlib.Path(os.environ["NT_RENDER_WITNESS_DRIFT"])
    path.write_bytes(path.read_bytes() + b"\n")
elif mode == "corrupt-drift":
    path = pathlib.Path(os.environ["NT_RENDER_WITNESS_DRIFT"])
    path.write_bytes(b"corrupt: [\n")
elif mode == "destination-symlink":
    path = pathlib.Path(os.environ["NT_RENDER_WITNESS_DRIFT"])
    path.rename(path.with_suffix(".incumbent"))
    path.symlink_to(os.environ["NT_RENDER_WITNESS_TARGET"])
sys.exit(0)
""")
        wrapper.chmod(0o700)
        ready = base / "ready"

        def proxy(mode, **extra):
            return {"NOVELTEA_ENGINE_WORKER": str(wrapper), "NT_RENDER_WITNESS_MODE": mode,
                    "NT_RENDER_WITNESS_REAL": str(worker), "NT_RENDER_WITNESS_READY": str(ready),
                    **extra}

        call(baseline, 6, proxy("crash"))
        call(baseline, 70, proxy("malformed"))
        call(baseline, 70, proxy("backend-mismatch"))
        call(baseline, 70, proxy("png"))
        call(baseline, 70, proxy("png-structure"))
        call(baseline, 6, {"NOVELTEA_ENGINE_WORKER": str(base / "absent-worker")})
        call([*baseline, "--timeout-ms", "1000"], 6, proxy("hang"))
        ready.unlink(missing_ok=True)
        call(["render", "status", "--timeout-ms", "1000"], 6, proxy("hang"))
        require(ready.exists(), "Worker timeout did not exercise live process supervision")
        require(all(not process_exists(pid)
                    for pid in map(int, ready.read_text().split())),
                "Worker timeout leaked process descendants")
        require(output.read_bytes() == sentinel, "Worker failure destroyed previous output")
        stage_source = projects["a"] / "records/stages/layered.yaml"
        original_source = stage_source.read_bytes()
        call(baseline, 5, proxy("source-drift", NT_RENDER_WITNESS_DRIFT=str(stage_source)))
        stage_source.write_bytes(original_source)
        require(output.read_bytes() == sentinel, "Source drift published stale PNG")
        # A transient change is not a mixed-revision render: the real worker
        # reads the private pinned bytes, and the final proof sees the restored
        # exact source. Its decoded pixels must still match the original.
        warm_response = call(baseline, overrides=proxy("source-restore",
                                                       NT_RENDER_WITNESS_DRIFT=str(asset)))["render"]
        require(verify_pixels(output, "layered") == pixels["layered"],
                "Worker used live source rather than pinned bytes")
        # Corrupting or symlinking the disposable focused-admission cache must
        # fall back cleanly without reading or overwriting the link target.
        focused_cache_dir = projects["a"] / ".noveltea/cache/focused-render"
        if focused_cache_dir.is_dir():
            for existing in focused_cache_dir.glob("*.json"):
                existing.unlink()
            call(baseline)
            cache_entries = list(focused_cache_dir.glob("*.json"))
            require(len(cache_entries) == 1, "Expected one focused-admission cache entry for Stage")
            cache_entry = cache_entries[0]
            cache_entry.write_bytes(b"{corrupt")
            call(baseline)
            require(verify_pixels(output, "layered") == pixels["layered"],
                    "Corrupt focused-admission cache altered rendered pixels")
            require(json.loads(cache_entry.read_text())["schema"] ==
                    "noveltea.focused-render-admission-cache",
                    "Corrupt focused-admission cache was not regenerated")
            cache_victim = base / "cache-victim.json"
            cache_victim.write_bytes(b"must not be followed")
            cache_entry.unlink()
            cache_entry.symlink_to(cache_victim)
            # Escaping cache symlinks must never be followed by the cache loader
            # and must fall back to Project admission's root-escape rejection.
            call(baseline, 3)
            require(cache_entry.is_symlink() and
                    cache_victim.read_bytes() == b"must not be followed",
                    "Escaping symlinked focused-admission cache was followed or overwritten")
            cache_entry.unlink()
            in_root_victim = focused_cache_dir / "cache-victim.txt"
            in_root_victim.write_bytes(b"in-root victim must survive")
            cache_entry.symlink_to(in_root_victim)
            call(baseline)
            require(verify_pixels(output, "layered") == pixels["layered"] and
                    in_root_victim.read_bytes() == b"in-root victim must survive" and
                    cache_entry.is_symlink(),
                    "In-root symlinked focused-admission cache modified target or skipped symlink guard")
            cache_entry.unlink()
            in_root_victim.unlink()
        # Same-size, restored-mtime edits to a closure source must invalidate
        # the focused-admission cache via exact XXH3-128 verification.
        original_stat = stage_source.stat()
        original_text = original_source.decode()
        require("label: Layered" in original_text, "Unexpected Stage fixture label")
        stage_source.write_bytes(original_text.replace("label: Layered", "label: Altered", 1).encode())
        os.utime(stage_source, ns=(original_stat.st_atime_ns, original_stat.st_mtime_ns))
        try:
            mutated_response = call(baseline)["render"]
            require(mutated_response["sourceRevision"] != warm_response["sourceRevision"],
                    "Same-size restored-mtime closure edit hit stale focused-admission cache")
        finally:
            stage_source.write_bytes(original_source)
            os.utime(stage_source, ns=(original_stat.st_atime_ns, original_stat.st_mtime_ns))
        # Corrupting a non-closure required Project file during worker execution
        # must still fail closed at the post-render reproof fence.
        traits_source = projects["a"] / "traits.yaml"
        original_traits = traits_source.read_bytes()
        output.write_bytes(sentinel)
        try:
            call(baseline, 5, proxy("corrupt-drift", NT_RENDER_WITNESS_DRIFT=str(traits_source)))
            require(output.read_bytes() == sentinel, "Non-closure required-file drift published PNG")
        finally:
            traits_source.write_bytes(original_traits)
        output.write_bytes(sentinel)
        call(baseline, 5, proxy("destination-drift", NT_RENDER_WITNESS_DRIFT=str(output)))
        require(output.read_bytes() == sentinel + b"\n", "Destination drift was overwritten")
        output.write_bytes(sentinel)
        victim = base / "untouched.png"
        victim.write_bytes(b"must not be replaced")
        call(baseline, 5, proxy("destination-symlink", NT_RENDER_WITNESS_DRIFT=str(output),
                                NT_RENDER_WITNESS_TARGET=str(victim)))
        require(output.is_symlink() and victim.read_bytes() == b"must not be replaced" and
                output.with_suffix(".incumbent").read_bytes() == sentinel,
                "Destination symlink race modified incumbent or link target")
        output.unlink()
        output.with_suffix(".incumbent").rename(output)

        ready.unlink(missing_ok=True)
        process = subprocess.Popen([cli, "--json", *baseline], cwd=base,
                                   env={**env, **proxy("hang")}, stdin=subprocess.DEVNULL,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            until = time.monotonic() + 20
            while not ready.exists() and process.poll() is None and time.monotonic() < until:
                time.sleep(0.01)
            require(ready.exists(), "Hanging worker did not reach readiness")
            children = [int(x) for x in ready.read_text().split()]
            process.send_signal(signal.SIGINT)
            stdout, stderr = process.communicate(timeout=10)
            check_process(process.returncode, stdout, stderr, 130)
            require(all(not process_exists(pid) for pid in children),
                    "SIGINT leaked worker descendants")
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate()
        require(output.read_bytes() == sentinel, "SIGINT destroyed previous output")

        response = call(["render", "status"], 6 if metal else 0, overrides=proxy("fallback"))
        if metal:
            require(not any(d["code"] == "render.software_fallback" for d in response["diagnostics"]),
                    "Metal incorrectly attempted a software fallback")
        else:
            require(response["renderStatus"]["requestedBackend"] == "auto" and
                    response["renderStatus"]["acceleration"] == "software" and
                    any(d["code"] == "render.software_fallback" and d["severity"] == "warning"
                        for d in response["diagnostics"]), "Auto retry did not preserve failure warning")
        ready.unlink(missing_ok=True)
        response = call(["render", "status"], 6 if metal else 0, overrides=proxy("crash-auto"))
        if metal:
            require(ready.read_text().splitlines() == ["auto"] and
                    not response["renderStatus"]["available"],
                    "Metal retried an unavailable backend")
        else:
            require(ready.read_text().splitlines() == ["auto", "software"] and
                    response["renderStatus"]["available"] and
                    any(d["code"] == "render.worker_failed" and d["severity"] == "warning"
                        for d in response["diagnostics"]),
                    "Pre-response fatal abort did not retry exactly once")
        (relocated / f"assets/system/shaders/bgfx/{shader_variant}/quad.fs.bin").unlink()
        call(["render", "status"], 6)
        call(baseline, 6)
        require(output.read_bytes() == sentinel, "Missing shaders destroyed previous output")
        require(authored_files(projects["a"]) == source_snapshot,
                "Render modified authored sources, localization tracking or saves")
    print("Relocated public focused-render CLI witness passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--worker", type=Path)
    group.add_argument("--cli", type=Path)
    parser.add_argument("--preparation", type=Path)
    parser.add_argument("--media-only", action="store_true")
    parser.add_argument("--feature-lab-only", action="store_true")
    parser.add_argument("--room-query-only", action="store_true")
    parser.add_argument("--smoke", action="store_true")
    parser.add_argument("--stage-text-only", action="store_true")
    parser.add_argument("--material-only", action="store_true")
    parser.add_argument("--hotspot-focus-only", action="store_true")
    parser.add_argument("--ffmpeg", type=Path)
    parser.add_argument("--source-root", type=Path, required=True)
    args = parser.parse_args()
    if args.cli:
        public_witness(args.cli.resolve(), args.source_root.resolve(), args.media_only, args.ffmpeg,
                       args.feature_lab_only, args.room_query_only, args.smoke, args.stage_text_only,
                       args.material_only)
    else:
        if not args.preparation:
            parser.error("--worker requires --preparation")
        worker_witness(args.preparation.resolve(), args.worker.resolve(), args.source_root.resolve(),
                       args.hotspot_focus_only)
