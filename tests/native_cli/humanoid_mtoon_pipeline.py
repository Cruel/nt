#!/usr/bin/env python3
"""Real imported MToon alpha-tier and skinned outline readback witnesses.

The four overlapping alpha stacks are intentionally minimal, with a known
depth and queue ordering. The skinned/morphed hulls use the permanent
reference avatar, not a separate renderer-specific mesh implementation.
"""
import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from animated_model_reference import ROOT, render
from humanoid_character_reference import SOURCE, command
from humanoid_character_reference_wasm import compare, rect
from practical_model_reference import write_record
from procedural_vrm_fixtures import (accessor, generate, glb, integer_accessor,
                                     reference_avatar, reference_bone_avatar)
from spatial_lighting_reference import Capture, bgra_capture
from spatial_lighting_reference_wasm import digest, file_inventory

EXPECTED_ASSETS = {
    "alpha-pipeline.glb": "964f39095026a369ea0e073e6d17cf1e9a2dea1070bd6f72bbcec7126a68ea0e",
    "outline-world.vrm": "88de9e87e77a129c437835f4b28b032a2e66405eaf219094c67ec07a31e669ed",
    "no-outline-world.vrm": "f432f9d6d4cf3d35e472889670dc607aa8b88c2d3db336b4af405de6dbb15ece",
    "outline-screen.vrm": "2ba3cce96175b84b49edaa095f90a19b1d3987a6552c9e77dc5ce25b4da06835",
    "no-outline-screen.vrm": "c369b09652c3d0fb849f4d7467b16372dc9ec0f918bff1a583982d89e8cdfbd8",
}


def pipeline_asset():
    doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": []}],
           "nodes": [], "meshes": [], "materials": [],
           "extensionsUsed": ["VRMC_materials_mtoon", "KHR_materials_unlit"]}
    data = bytearray()
    attributes = {"POSITION": accessor(doc, data, [-.5, -.5, 0, .5, -.5, 0,
                                                   .5, .5, 0, -.5, .5, 0],
                                       "VEC3", 4, min=[-.5, -.5, 0], max=[.5, .5, 0]),
                  "NORMAL": accessor(doc, data, [0, 0, 1]*4, "VEC3", 4),
                  "TEXCOORD_0": accessor(doc, data, [0, 0, 1, 0, 1, 1, 0, 1], "VEC2", 4)}
    indices = integer_accessor(doc, data, [0, 1, 2, 0, 2, 3], "SCALAR", 6, component_type=5123)

    def layer(name, x, z, color, mode, zwrite=False, queue=0):
        m = len(doc["materials"])
        doc["materials"].append({"name": name, "alphaMode": mode, "alphaCutoff": .5,
                                 "doubleSided": True,
                                 "pbrMetallicRoughness": {"baseColorFactor": color},
                                 "extensions": {"KHR_materials_unlit": {},
                                     "VRMC_materials_mtoon": {"specVersion": "1.0",
                                         "shadeColorFactor": color[:3],
                                         "transparentWithZWrite": zwrite,
                                         "renderQueueOffsetNumber": queue}}})
        mesh = len(doc["meshes"])
        doc["meshes"].append({"primitives": [{"attributes": attributes, "indices": indices,
                                               "material": m}]})
        doc["scenes"][0]["nodes"].append(len(doc["nodes"]))
        doc["nodes"].append({"name": name, "mesh": mesh, "translation": [x, 0, z]})

    # A near red plane and a farther green plane both use alpha=.5. In A,
    # red writes depth first, so the later green plane must be rejected.
    # B changes only zwrite queue offsets; green now draws before red.
    # C uses ordinary blending, deliberately draws near red first, and
    # green remains visible because neither writes depth. D adds a front
    # alpha-mask plane, which must occlude the blend tiers entirely.
    for name, x, zwrite, red_queue, green_queue, mask_alpha in (
        ("zwrite-near-first", -2.7, True, 0, 9, .25),
        ("zwrite-far-first", -.9, True, 9, 0, .25),
        ("blend-near-first", .9, False, -9, 0, .25),
        ("mask-occludes", 2.7, True, 0, 9, .75),
    ):
        # Reverse the authored order relative to the required draw tiers.
        layer(name+"-red", x, 1, [1, 0, 0, .5], "BLEND", zwrite, red_queue)
        layer(name+"-green", x, 0, [0, 1, 0, .5], "BLEND", zwrite, green_queue)
        layer(name+"-mask", x, 2, [1, 1, 0, mask_alpha], "MASK")
        layer(name+"-blue", x, -1, [0, 0, 1, 1], "OPAQUE")
    doc["buffers"] = [{"byteLength": len(data)}]
    return glb(doc, data)


def fixture(output):
    project = output / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
        ".noveltea", "*.vrm", "*.vrma", "*.glb"))
    generate(project / "assets/models", reference=True)
    files = {}

    def asset(name, payload, extension):
        filename = f"{name}{extension}"
        (project / "assets/models" / filename).write_bytes(payload)
        files[filename] = hashlib.sha256(payload).hexdigest()
        write_record(project, "assets", name, name, {"kind": "model", "source": {
            "type": "project-file", "path": f"assets/models/{filename}"},
            "mimeType": "model/gltf-binary", "extension": extension, "imageMetadata": None})

    asset("alpha-pipeline", pipeline_asset(), ".glb")
    for name, factory, width in (("world", reference_avatar, .14),
                                 ("screen", reference_bone_avatar, .045)):
        doc, data = factory()
        toon = doc["materials"][0]["extensions"]["VRMC_materials_mtoon"]
        toon.pop("outlineWidthMultiplyTexture", None)
        toon.update({"outlineWidthFactor": width, "outlineColorFactor": [0, 0, 1],
                     "outlineLightingMixFactor": 0})
        asset(f"outline-{name}", glb(deepcopy(doc), bytearray(data)), ".vrm")
        toon["outlineWidthMode"] = "none"
        asset(f"no-outline-{name}", glb(doc, data), ".vrm")
    nodes = [{"id": "camera", "transform": {"position": [0, 0, 8]},
              "camera": {"projection": "orthographic-3d", "verticalSize": 5,
                         "near": .1, "far": 100}},
             {"id": "fill", "light": {"kind": "hemisphere", "intensity": 1,
                                      "skyColor": "#ffffff", "groundColor": "#ffffff"}},
             {"id": "alpha", "transform": {"position": [0, 1.2, 0]},
              "model": {"asset": "alpha-pipeline"}}]
    for x, mode, enabled, mirror in ((-2.4, "world", True, False), (-.8, "world", False, False),
                                     (.8, "screen", True, True), (2.4, "screen", False, True)):
        name = ("outline-" if enabled else "no-outline-") + mode
        nodes.append({"id": name, "transform": {"position": [x, -3, 0],
                                                "scale": [-1, 1, 1] if mirror else [1, 1, 1]},
                      "model": {"asset": name, "expressionWeights": {"happy": 1}}})
    for stage, pipeline in (("mtoon-pipeline", "sdr"), ("mtoon-pipeline-hdr", "hdr")):
        write_record(project, "stages", stage, "MToon Pipeline", {
            "space": "world-3d", "toneMapping": "none", "nodes": nodes,
            "outputs": [{"camera": {"compositionInstances": [], "terminal": ["camera"]},
                         "target": {"kind": "viewport"},
                         **({"colorPipeline": "hdr"} if pipeline == "hdr" else {})}]})
    write_record(project, "rooms", "mtoon-pipeline", "MToon Pipeline", {
        "displayName": "MToon Pipeline", "stages": [{"slotId": "world", "stage": "mtoon-pipeline"}]})
    assert files == EXPECTED_ASSETS, files
    return project, files


REGIONS = {name: rect(round(640+x*144), round(360-1.2*144), 16) for name, x in
           (("zwrite-near-first", -2.7), ("zwrite-far-first", -.9),
            ("blend-near-first", .9), ("mask-occludes", 2.7))}
# The authored hull centers are x=240/470/810/1040 px, half-width
# 29 px. Use interior strips of the expanded hull beyond its normal
# silhouette; the disabled controls use the same relative positions.
REGIONS.update({
    "world-outline": rect(205, 555, 5),
    "world-disabled": rect(435, 555, 5),
    "screen-outline": rect(770, 570, 5),
    "screen-disabled": rect(1000, 570, 5),
    "world-fill": rect(240, 555, 16),
    "world-disabled-fill": rect(470, 555, 16),
    "screen-fill": rect(810, 555, 16),
    "screen-disabled-fill": rect(1040, 555, 16),
    "background": rect(640, 650, 5),
})


def srgb(value):
    return 12.92 * value if value <= .0031308 else 1.055 * value ** (1 / 2.4) - .055


def semantics(capture, hdr=False):
    colors = {name: capture.mean(bounds)[:3] for name, bounds in REGIONS.items()}
    # Independent source-over calculation in 8-bit framebuffer space:
    # red over blue, red over green over blue, and green over red over blue.
    # The mask's alpha is binary coverage, so its yellow replaces the stack.
    expected = {"zwrite-near-first": (127.5, 0, 127.5),
                "zwrite-far-first": (127.5, 63.75, 63.75),
                "blend-near-first": (63.75, 127.5, 63.75),
                "mask-occludes": (255, 255, 0),
                "world-outline": (0, 0, 255), "screen-outline": (0, 0, 255)}
    if hdr:
        # The same source-over fractions, blended in linear light and encoded once.
        expected = {name: tuple(255 * srgb(channel / 255) for channel in rgb)
                    for name, rgb in expected.items()}
    for name, rgb in expected.items():
        assert all(max(abs(a-b) for a, b in zip(pixel[:3], rgb)) <= 2
                   for pixel in capture.region(REGIONS[name])), (name, colors[name])
    for mode in ("world", "screen"):
        assert colors[mode+"-disabled"] == colors["background"], colors
        fill = colors[mode+"-fill"]
        assert fill[0] > 100 and fill[1] < 2 and fill[2] < 2, colors
        assert max(abs(a-b) for a, b in zip(fill, colors[mode+"-disabled-fill"])) <= 2, colors
    return colors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output-root"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--native-only", action="store_true")
    parser.add_argument("--skip-unbuilt-web", action="store_true")
    args = parser.parse_args()
    if not args.native_only and args.skip_unbuilt_web and not (args.web/"index.wasm").is_file():
        print("Editor WebGL2 artifact not built; pipeline parity not verified.")
        return 77
    cli = args.cli.resolve(strict=True)
    args.output_root.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="mtoon-pipeline-", dir=args.output_root.resolve()))
    print(f"Evidence: {output}", flush=True)
    project, files = fixture(output)
    report = {"checkoutRevision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT,
                                                           text=True).strip(),
              "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
              "cliSha256": digest(cli), "generatedAssets": files, "nativePassed": False, "passed": False}

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2)+"\n")

    save()
    command(cli, project, "validate")
    metadata, pixels = render(cli, project, "mtoon-pipeline", 500, output / "native-500.png")
    native = Capture(pixels)
    report["nativeRenderer"] = metadata
    report["nativeSemantics"] = semantics(native)
    report["regions"] = REGIONS
    _, repeat = render(cli, project, "mtoon-pipeline", 1200, output / "native-1200.png")
    assert repeat == pixels, "Static material fixture must not depend on sample time"
    _, pixels = render(cli, project, "mtoon-pipeline-hdr", 500, output / "native-hdr-500.png")
    hdr = Capture(pixels)
    report["nativeHdrSemantics"] = semantics(hdr, hdr=True)
    # Opaque avatars and their outlines keep the SDR appearance.
    report["hdrComparisons"] = {name: compare(native, hdr, name, bounds)
                                for name, bounds in REGIONS.items()
                                if name.startswith(("world", "screen", "background"))}
    assert all(region["passed"] for region in report["hdrComparisons"].values()), report["hdrComparisons"]
    report["nativePassed"] = True
    save()
    if args.native_only:
        return 0
    preparation, web = args.preparation.resolve(strict=True), args.web.resolve(strict=True)
    report["preparationSha256"] = digest(preparation)
    report["webFiles"] = file_inventory(web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data"))
    transport = output / "transport"
    transport.mkdir()
    subprocess.run([str(preparation), "--emit-interactive-witness", str(project), "stage",
                    "mtoon-pipeline", "en", str(transport), "essl-300"], check=True, timeout=180)
    with (output / "electron.log").open("w") as log:
        subprocess.run([str(ROOT / "editor/node_modules/.bin/electron"), "--no-sandbox",
                        str(ROOT / "editor/scripts/certify-stage-transform-delta.cjs"), str(web),
                        str(transport), "--native-prepared-only", "--animated-model-reference-parity"],
                       check=True, timeout=240, stdout=log, stderr=subprocess.STDOUT,
                       env={**os.environ, "ELECTRON_DISABLE_SECURITY_WARNINGS": "true"})
    first, second = (bgra_capture((transport / f"wasm-{time}.bgra").read_bytes()) for time in (500, 1200))
    assert first.pixels == second.pixels
    report["webSemantics"] = semantics(first)
    report["comparisons"] = {name: compare(native, first, name, bounds) for name, bounds in REGIONS.items()}
    report["passed"] = all(region["passed"] for region in report["comparisons"].values())
    save()
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
