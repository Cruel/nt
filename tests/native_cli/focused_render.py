#!/usr/bin/env python3
"""#708 Stage tracer bullet: private worker and (later) installed CLI witnesses.

No display server, GPU, Pillow, or auxiliary renderer is needed. The host
certification executable emits the real typed request for the worker witness.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def digest(data):
    return "sha256:" + hashlib.sha256(data).hexdigest()


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"),
                      ensure_ascii=False).encode()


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


def verify_pixels(path, stage):
    width, height, rgba = decode_png(path)
    require((width, height) == (1280, 720), "Incorrect PNG extent")
    for x, y, expected in SAMPLES[stage]:
        for row in range(y - 2, y + 3):
            for column in range(x - 2, x + 3):
                index = (row * width + column) * 4
                actual = rgba[index:index + 4]
                require(actual[3] == 255 and
                        all(abs(a - b) <= 3 for a, b in zip(actual[:3], expected)),
                        f"{stage} ({column},{row}): {tuple(actual)} != {expected}")
    return rgba


def worker_witness(preparation, worker, source_root):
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
                [worker, directory / "request.json", directory / "response.json"],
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

        # Missing built-in shader closure must fail before any capture.
        (relocated / "assets/system/shaders/bgfx/glsl-330/quad.fs.bin").unlink()
        rejected = run(make_status("missing-shader", "software"), 1, 6)
        require(rejected["diagnostics"][0]["code"] == "render.system_assets_unavailable",
                "Missing worker shader closure was not rejected")
    print("Relocated private Stage worker witness passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--worker", type=Path, required=True)
    parser.add_argument("--preparation", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, required=True)
    args = parser.parse_args()
    worker_witness(args.preparation.resolve(), args.worker.resolve(), args.source_root.resolve())
