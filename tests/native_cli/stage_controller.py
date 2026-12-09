"""Certify Controller resource inference through the native Project and package paths."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile


cli, source = (Path(value).resolve() for value in sys.argv[1:3])


def main():
    with TemporaryDirectory(prefix="nt-stage-controller-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(source / "tests/projects/spatial-reference-a", root,
                        ignore=shutil.ignore_patterns(".noveltea"))

        def invoke(*args, expected=0):
            result = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root), *map(str, args)],
                text=True, capture_output=True, timeout=120)
            assert result.returncode == expected, (result.returncode, result.stdout, result.stderr)
            return json.loads(result.stdout)

        def script(module, text):
            (root / "records/scripts" / (module + ".yaml")).write_text(
                f"id: {module}\nlabel: {module}\ndata:\n"
                f"  source: {{kind: project-file, path: scripts/{module}.lua}}\n",
                encoding="utf-8")
            (root / "scripts" / (module + ".lua")).write_text(text, encoding="utf-8")

        def image(name):
            record = root / "records/assets" / (name + ".yaml")
            record.write_text(
                (root / "records/assets/white.yaml").read_text(encoding="utf-8").replace("white", name),
                encoding="utf-8")
            shutil.copyfile(root / "assets/images/white.png",
                            root / "assets/images" / (name + ".png"))

        script("controller", 'local helper = import("helper")\nreturn {}\n')
        script("helper", 'return function(ctx) ctx:spawn_sprite({asset = "controller-image"}); '
                         'ctx:spawn_mesh({primitive = "plane"}) end\n')
        for name in ("controller-image", "dynamic-image", "unrelated-image"):
            image(name)
        stage = root / "records/stages/layered.yaml"
        stage.write_text(stage.read_text(encoding="utf-8") +
                         "    - id: controller-root\n"
                         "      controller:\n"
                         "        script: controller\n"
                         "        fixedStepMs: 16\n"
                         "        dependencies:\n"
                         "          assets: [dynamic-image]\n", encoding="utf-8")

        invoke("validate")
        output = Path(temp) / "controller.ntpkg"

        def export():
            invoke("package", "export", "--output", output)
            with ZipFile(output) as package:
                game = json.loads(package.read("game"))
                manifest = json.loads(package.read("manifest.json"))
                paths = set(package.namelist())
            controller = next(node["controller"] for stage in game["stages"]
                              for node in stage["nodes"] if "controller" in node)
            return game, controller, manifest, paths

        if "--package" in sys.argv[3:]:
            game, controller, manifest, paths = export()
            assert controller["inferredDependencies"] == {
                "assets": [{"kind": "asset", "id": "controller-image"}]}
            assert controller["dependencies"] == {
                "assets": [{"kind": "asset", "id": "dynamic-image"}]}
            assert controller["requiresSpatial3D"] is True
            assert manifest["required_features"] == ["spatial-3d"]
            assert game["saveContract"].startswith("sc2:")
            baseline_hash = game["saveContract"]
            assert {"controller", "helper"} <= {s["id"] for s in game["resources"]["scripts"]}
            assert {"assets/images/controller-image.png", "assets/images/dynamic-image.png"} <= paths
            assert "assets/images/unrelated-image.png" not in paths

        helper = root / "scripts/helper.lua"
        helper.write_text('return function(ctx) ctx:spawn_sprite({asset = "absent-image"}) end\n',
                          encoding="utf-8")
        rejected = invoke("validate", expected=4)
        assert any("absent-image" in d["message"] for d in rejected["diagnostics"]), rejected

        # Primitive-only spawning derives a feature without manufacturing an Asset ID.
        helper.write_text('return function(ctx) ctx:spawn_mesh({primitive = "box"}) end\n',
                          encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            game, controller, manifest, paths = export()
            assert "inferredDependencies" not in controller
            assert controller["requiresSpatial3D"] is True
            assert manifest["required_features"] == ["spatial-3d"]
            assert "assets/images/controller-image.png" not in paths
            assert "assets/images/dynamic-image.png" in paths
            assert game["saveContract"] != baseline_hash

        helper.write_text("return {}\n", encoding="utf-8")
        invoke("validate")
        if "--package" in sys.argv[3:]:
            _, controller, manifest, paths = export()
            assert "inferredDependencies" not in controller
            assert "requiresSpatial3D" not in controller
            assert "spatial-3d" not in manifest.get("required_features", [])
            assert "assets/images/controller-image.png" not in paths
            assert "assets/images/dynamic-image.png" in paths


if __name__ == "__main__":
    main()
