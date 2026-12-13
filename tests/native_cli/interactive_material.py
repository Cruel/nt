"""Compare the native interactive Material Stage with the public CLI swatch."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from focused_render import decode_png


def main():
    preparation, harness, source, cli = (Path(arg).resolve() for arg in sys.argv[1:5])
    env = {**os.environ, "LIBGL_ALWAYS_SOFTWARE": "1"}
    with TemporaryDirectory(prefix="nt-interactive-material-") as folder:
        base = Path(folder)
        root = base / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))
        materials = root / "records/materials"
        materials.mkdir(exist_ok=True)
        for record, preset in (("swatch-pbr", "engine-3d-pbr"),
                               ("swatch-toon", "engine-3d-toon")):
            (materials / (record + ".yaml")).write_text(
                f"id: {record}\nlabel: Swatch witness\ndata:\n"
                f"  base: {{kind: preset, preset: {preset}}}\n")
            for shape in ("cube", "plane"):
                case = base / (record + "-" + shape)
                transport, mount = case / "transport", case / "mount"
                transport.mkdir(parents=True)
                mount.mkdir()
                subprocess.run([str(preparation), "--emit-interactive-witness", str(root),
                                "material", record, "en", str(transport), "glsl-330", shape],
                               check=True, timeout=120, env=env)
                document_path = transport / "focused-document.json"
                document = json.loads(document_path.read_text())
                assert document["kind"] == "material-preview"
                assert document["data"]["sampleTimeMs"] == 0
                for index, resource in enumerate(document["resources"]):
                    destination = mount / resource["logicalPath"].removeprefix("project:/")
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(transport / "__focused-prepared" / ("a" * 32) / str(index),
                                 destination)
                shutil.copy2(document_path, mount / document_path.name)
                sample = case / "interactive.rgba"
                subprocess.run([str(harness), "[material-swatch][gpu]", "--reporter", "compact"],
                               env={**env, "NOVELTEA_MATERIAL_FOCUSED": str(mount),
                                    "NOVELTEA_MATERIAL_PARITY": str(sample)},
                               check=True, timeout=120)
                png = case / "cli.png"
                subprocess.run([str(cli), "--no-daemon", "--project", str(root), "render",
                                "material", record, "--shape", shape, "--backend", "software",
                                "--locale", "en", "--width", "1280", "--height", "720",
                                "--time-ms", "0", "--output", str(png)],
                               check=True, timeout=120, env=env)
                width, height, pixels = decode_png(png)
                assert (width, height) == (1280, 720)
                assert pixels == sample.read_bytes(), f"Interactive/CLI pixels differ: {record}/{shape}"
                print(f"Matched native interactive and CLI pixels: {record}/{shape}", flush=True)


if __name__ == "__main__":
    main()
