#!/usr/bin/env python3
"""Certify native vs Editor WebGL2/WASM readbacks and #922 viewport inspection on Compositing & Deformation Reference."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

from spatial_compositing_deformation_reference import (
    ROOT,
    SOURCE,
    WIDTH,
    HEIGHT,
    TOLERANCE,
    MATCH_FRACTION,
    TIMES,
    REGIONS,
    Capture,
    call_cli,
    compare,
    copy_project,
    render_room,
    semantic_checks,
)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def file_inventory(root, predicate):
    return {
        str(path.relative_to(root)): digest(path)
        for path in sorted(root.rglob("*"))
        if path.is_file() and predicate(path)
    }


def bgra_capture(raw):
    # Electron nativeImage.toBitmap() returns BGRA bytes on Linux.
    rgba = bytearray(len(raw))
    rgba[0::4] = raw[2::4]
    rgba[1::4] = raw[1::4]
    rgba[2::4] = raw[0::4]
    rgba[3::4] = raw[3::4]
    return Capture(bytes(rgba), WIDTH, HEIGHT)


# Unobstructed static regions for live room-preview (where the built-in Room HUD overlaps mon1-bl/center).
ROOM_PREVIEW_STATIC_REGIONS = {
    "window-environment": {
        "backdrop": REGIONS["window-environment"]["backdrop"],
        "clip-leak-left": REGIONS["window-environment"]["clip-leak-left"],
        "clip-leak-top": REGIONS["window-environment"]["clip-leak-top"],
        "clip-leak-right": REGIONS["window-environment"]["clip-leak-right"],
        "blend-normal": REGIONS["window-environment"]["blend-normal"],
        "blend-add": REGIONS["window-environment"]["blend-add"],
        "blend-screen": REGIONS["window-environment"]["blend-screen"],
        "blend-multiply": REGIONS["window-environment"]["blend-multiply"],
        "mon1-tl": REGIONS["window-environment"]["mon1-tl"],
        "mon1-tr": REGIONS["window-environment"]["mon1-tr"],
        "mon2-tl": REGIONS["window-environment"]["mon2-tl"],
        "mon2-tr": REGIONS["window-environment"]["mon2-tr"],
        "mon1-upper": (710, 512, 798, 544),
        "mon2-br": (1182, 628, 1204, 648),
    },
    "window-environment-b": {
        "mon1-tl": REGIONS["window-environment-b"]["mon1-tl"],
        "mon1-tr": REGIONS["window-environment"]["mon1-tr"],
        "mon2-tl": REGIONS["window-environment"]["mon2-tl"],
        "mon2-tr": REGIONS["window-environment"]["mon2-tr"],
        "mon1-upper": (710, 512, 798, 544),
    },
}


def room_preview_semantics(shot, cap, room_a=None):
    r = ROOM_PREVIEW_STATIC_REGIONS[shot]
    checks = {}

    def reddish(p):
        return p[0] > p[1] + 25 and p[0] > p[2] + 25

    def greenish(p):
        return p[1] > p[0] + 25 and p[1] > p[2] + 25

    def bluish(p):
        return p[2] > p[0] + 25 and p[2] > p[1] + 10

    checks["mon1-orientation-tl-red"] = reddish(cap.mean(r["mon1-tl"]))
    checks["mon1-orientation-tr-green"] = greenish(cap.mean(r["mon1-tr"]))
    checks["mon2-flipped-tl-green"] = greenish(cap.mean(r["mon2-tl"]))
    checks["mon2-flipped-tr-red"] = reddish(cap.mean(r["mon2-tr"]))
    if shot == "window-environment":
        bg = cap.mean(r["backdrop"])
        checks["mon2-flipped-br-blue"] = bluish(cap.mean(r["mon2-br"]))
        for edge in ("clip-leak-left", "clip-leak-top", "clip-leak-right"):
            checks[f"{edge}-no-leak"] = max(abs(a - b) for a, b in zip(cap.mean(r[edge]), bg)) <= 4
        checks["blend-modes-distinct"] = (
            len(
                {
                    tuple(round(c / 4) for c in cap.mean(r[k])[:3])
                    for k in ("blend-normal", "blend-add", "blend-screen", "blend-multiply")
                }
            )
            >= 3
        )
        checks["mon1-a-warm"] = cap.mean(r["mon1-upper"])[0] > cap.mean(r["mon1-upper"])[2]
    else:
        checks["mon1-b-cool"] = cap.mean(r["mon1-upper"])[2] > cap.mean(r["mon1-upper"])[0]
        if room_a is not None:
            checks["two-room-source-changed"] = (
                max(abs(a - b) for a, b in zip(cap.mean(r["mon1-upper"]), room_a.mean(r["mon1-upper"])))
                > 20
            )
    return {"passed": all(checks.values()), "checks": checks}


INSPECTION_PLANS = {
    ("stage", "character-rig"): [
        {
            "label": "face-final",
            "selectionPath": ["rig-root", "face"],
            "mode": "final",
        },
        {
            "label": "face-solo-r",
            "selectionPath": ["rig-root", "face"],
            "mode": "solo-r",
        },
        {
            "label": "face-weights-g",
            "selectionPath": ["rig-root", "face"],
            "mode": "deformation-weights",
            "weightChannel": "g",
        },
        {
            "label": "face-grids-and-bounds",
            "selectionPath": ["rig-root", "face"],
            "mode": "final",
            "showNeutralGrid": True,
            "showDisplacedGrid": True,
            "showConservativeBounds": True,
        },
        {
            "label": "hair-sway-weights",
            "selectionPath": ["rig-root", "hair"],
            "mode": "deformation-weights",
            "weightChannel": "r",
            "showDisplacedGrid": True,
            "showConservativeBounds": True,
        },
    ],
    ("stage", "window-environment"): [
        {
            "label": "outer-group-bypass",
            "selectionPath": ["outer-group"],
            "mode": "compositing-bypass",
            "showRenderSurfacePreview": True,
        },
        {
            "label": "window-rain-unclipped",
            "selectionPath": ["window-clip", "window-rain"],
            "mode": "unclipped",
        },
        {
            "label": "monitor-missing-context",
            "selectionPath": ["monitor-shared-1"],
            "mode": "final",
        },
    ],
    ("stage", "world-fabric-foliage"): [
        {
            "label": "mtoon-mask",
            "selectionPath": ["mtoon-worst-case"],
            "mode": "visual-mask",
            "showConservativeBounds": True,
        },
        {
            "label": "mtoon-weights",
            "selectionPath": ["mtoon-worst-case"],
            "mode": "deformation-weights",
            "weightChannel": "r",
        },
        {
            "label": "ripple-plane-final",
            "selectionPath": ["ripple-plane"],
            "mode": "final",
            "showNeutralGrid": True,
            "showDisplacedGrid": True,
        },
    ],
}


GRID_WITNESSES = {
    "character-rig": ["rig-root", "face"],
    "world-fabric-foliage": ["fabric-displacement"],
}
for stage_id, path in GRID_WITNESSES.items():
    for label, grid in (("neutral", "showNeutralGrid"), ("displaced", "showDisplacedGrid"),
                        ("bounds", "showConservativeBounds")):
        INSPECTION_PLANS[("stage", stage_id)].append(
            {"label": label, "selectionPath": path, "mode": "final", grid: True}
        )


def verify_inspection_results(stage_id, payload):
    checks = {}
    checks["restored-edit-frame-exact"] = payload.get("restoredEditDiffPixelsVsBase", -1) == 0
    by_label = {entry["label"]: entry for entry in payload["results"]}

    if stage_id in GRID_WITNESSES:
        coverage = by_label["displaced"]["gridCoverage"]
        checks["neutral-grid-distinct-geometry"] = coverage["neutralOnly"] > 200
        checks["displaced-grid-distinct-geometry"] = coverage["displacedOnly"] > 200
        checks["bounds-alone-visible"] = by_label["bounds"]["changedPixelsVsBase"] > 200
    if stage_id == "character-rig":
        face = by_label["face-final"]["snapshot"]
        checks["face-resolved"] = face["selectionResolved"]
        checks["face-has-deformation-and-weights"] = (
            face["hasDeformation"] and face["hasDeformationWeights"] and face["hasGrid"]
        )
        checks["face-solo-r-changed-pixels"] = by_label["face-solo-r"]["changedPixelsVsBase"] > 500
        checks["face-weights-g-changed-pixels"] = (
            by_label["face-weights-g"]["changedPixelsVsBase"] > 500
        )
        checks["face-grids-changed-pixels"] = (
            by_label["face-grids-and-bounds"]["changedPixelsVsBase"] > 200
        )
        hair = by_label["hair-sway-weights"]["snapshot"]
        checks["hair-resolved-with-grid"] = hair["selectionResolved"] and hair["hasGrid"]
    elif stage_id == "window-environment":
        outer = by_label["outer-group-bypass"]["snapshot"]
        checks["outer-group-resolved"] = outer["selectionResolved"] and outer["hasCompositing"]
        checks["outer-group-surfaces-within-budget"] = (
            outer["effectWorkingSetBytes"] <= outer["effectWorkingSetCapacityBytes"]
            and outer["effectWorkingSetBytes"] <= 256 * 1024 * 1024
            and outer["effectWorkingSetCapacityBytes"] == 768 * 1024 * 1024
            and outer["viewCapacity"] == 96
            and outer["surfacePoolUsed"] <= outer["surfacePoolCapacity"]
            and outer["viewUsed"] <= outer["viewCapacity"]
            and outer["flattenedGroups"] >= 1
            and outer["maxFlattenDepth"] <= 4
            and outer["blurredGroups"] <= 4
        )
        checks["outer-group-bypass-changed-pixels"] = (
            by_label["outer-group-bypass"]["changedPixelsVsBase"] > 500
        )
        unclipped = by_label["window-rain-unclipped"]["snapshot"]
        checks["window-rain-clipped"] = unclipped["selectionResolved"] and unclipped["isClipped"]
        missing = by_label["monitor-missing-context"]["snapshot"]
        checks["standalone-missing-context-diagnosed"] = (
            missing["selectionResolved"] and missing["missingContext"] and bool(missing["diagnostics"])
        )
    elif stage_id == "world-fabric-foliage":
        mtoon = by_label["mtoon-mask"]["snapshot"]
        checks["mtoon-resolved-full-stack"] = (
            mtoon["selectionResolved"]
            and mtoon["hasCompositing"]
            and mtoon["hasVisualMask"]
            and mtoon["hasDeformation"]
            and mtoon["hasDeformationWeights"]
            and mtoon["hasGrid"]
        )
        checks["mtoon-mask-changed-pixels"] = by_label["mtoon-mask"]["changedPixelsVsBase"] > 200
        checks["mtoon-weights-changed-pixels"] = (
            by_label["mtoon-weights"]["changedPixelsVsBase"] > 200
        )
        ripple = by_label["ripple-plane-final"]["snapshot"]
        checks["ripple-resolved-with-grid"] = ripple["selectionResolved"] and ripple["hasGrid"]

    return {"passed": all(checks.values()), "checks": checks}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "preparation", "web", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    preparation = args.preparation.resolve(strict=True)
    web = args.web.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)

    project = output / "project"
    copy_project(project)
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT))
    report = {
        "checkoutRevision": revision,
        "dirty": dirty,
        "resolution": [WIDTH, HEIGHT],
        "locale": "en",
        "cliSha256": digest(cli),
        "preparationSha256": digest(preparation),
        "webFiles": file_inventory(web, lambda p: p.suffix in (".wasm", ".js", ".html", ".data")),
        "fixtureFiles": file_inventory(
            SOURCE, lambda p: ".noveltea" not in p.parts and "__pycache__" not in p.parts
        ),
        "tolerance": {"maxChannelError": TOLERANCE, "minimumMatchingFraction": MATCH_FRACTION},
        "shots": {},
        "inspection": {},
        "maxGrid": {},
        "passed": False,
    }

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    save()
    if not any(name.endswith(".wasm") for name in report["webFiles"]):
        raise ValueError("Missing built Editor WASM binary")
    call_cli(cli, project, "validate", "--json")

    electron = ROOT / "editor/node_modules/.bin/electron"
    harness = ROOT / "editor/scripts/certify-stage-transform-delta.cjs"

    # Stage previews support interactive deterministic scrubbing (`set-focused-preview-sample-time`);
    # window-environment rooms require Room context for sibling `producer` mounts.
    WITNESS_KIND = {
        "character-rig": "stage",
        "window-environment": "room",
        "window-environment-b": "room",
        "world-fabric-foliage": "stage",
    }
    native_by_shot = {}
    web_by_shot = {}
    for shot, times in TIMES.items():
        directory = output / shot
        directory.mkdir()
        entry = report["shots"][shot] = {"passed": False}
        witness_kind = WITNESS_KIND[shot]
        web_times = (0,) if witness_kind == "room" else times
        native_caps = {}
        for t in times:
            native_caps[t] = render_room(cli, project, shot, directory / f"native-{t}.png", t)
        native_by_shot[shot] = native_caps
        native_extra = (
            {"roomA": native_by_shot["window-environment"][0]}
            if shot == "window-environment-b"
            else None
        )
        entry["nativeSemantics"] = semantic_checks(shot, native_caps, extra=native_extra)
        entry["nativePixelsSha256"] = {
            str(t): hashlib.sha256(c.pixels).hexdigest() for t, c in native_caps.items()
        }
        save()

        transport = directory / "transport"
        transport.mkdir()
        subprocess.run(
            [
                str(preparation),
                "--emit-interactive-witness",
                str(project),
                witness_kind,
                shot,
                "en",
                str(transport),
                "essl-300",
            ],
            check=True,
            timeout=180,
        )
        electron_env = {k: v for k, v in os.environ.items() if k != "ELECTRON_RUN_AS_NODE"}
        electron_env["ELECTRON_DISABLE_SECURITY_WARNINGS"] = "true"
        with (directory / "electron.log").open("w") as log:
            subprocess.run(
                [
                    str(electron),
                    "--no-sandbox",
                    str(harness),
                    str(web),
                    str(transport),
                    "--native-prepared-only",
                    "--compositing-reference-parity",
                ],
                check=True,
                timeout=240,
                stdout=log,
                stderr=subprocess.STDOUT,
                env=electron_env,
            )
        entry["webRenderer"] = json.loads((transport / "wasm-renderer.json").read_text())
        web_caps = {}
        entry["samples"] = {}
        region_map = (
            ROOM_PREVIEW_STATIC_REGIONS[shot]
            if witness_kind == "room"
            else REGIONS[shot]
        )
        for t in web_times:
            raw = (transport / f"wasm-{t}.bgra").read_bytes()
            web_caps[t] = bgra_capture(raw)
            entry["samples"][str(t)] = {
                "webPixelsSha256": hashlib.sha256(raw).hexdigest(),
                "subregions": {
                    name: compare(native_caps[t], web_caps[t], bounds)
                    for name, bounds in region_map.items()
                },
            }
        web_by_shot[shot] = web_caps
        web_extra = (
            {"roomA": web_by_shot["window-environment"][0]}
            if shot == "window-environment-b"
            else None
        )
        entry["webSemantics"] = (
            room_preview_semantics(shot, web_caps[0], room_a=web_extra["roomA"] if web_extra else None)
            if witness_kind == "room"
            else semantic_checks(shot, web_caps, extra=web_extra)
        )
        entry["passed"] = (
            entry["nativeSemantics"]["passed"]
            and entry["webSemantics"]["passed"]
            and all(
                rect["passed"]
                for sample in entry["samples"].values()
                for rect in sample["subregions"].values()
            )
        )
        save()

    # Exercise #922 viewport inspection overlays in the live WebGL2/WASM Editor preview on #923's Stages.
    for (kind, record_id), plan in INSPECTION_PLANS.items():
        directory = output / f"inspect-{record_id}"
        directory.mkdir()
        transport = directory / "transport"
        transport.mkdir()
        subprocess.run(
            [
                str(preparation),
                "--emit-interactive-witness",
                str(project),
                kind,
                record_id,
                "en",
                str(transport),
                "essl-300",
            ],
            check=True,
            timeout=180,
        )
        (transport / "inspection-plan.json").write_text(json.dumps(plan, indent=2) + "\n")
        electron_env = {k: v for k, v in os.environ.items() if k != "ELECTRON_RUN_AS_NODE"}
        electron_env["ELECTRON_DISABLE_SECURITY_WARNINGS"] = "true"
        with (directory / "electron.log").open("w") as log:
            subprocess.run(
                [
                    str(electron),
                    "--no-sandbox",
                    str(harness),
                    str(web),
                    str(transport),
                    "--native-prepared-only",
                    "--compositing-reference-parity",
                ],
                check=True,
                timeout=240,
                stdout=log,
                stderr=subprocess.STDOUT,
                env=electron_env,
            )
        payload = json.loads((transport / "wasm-inspection.json").read_text())
        verification = verify_inspection_results(record_id, payload)
        # Also verify pinned t=0 and t=1000 blur/wave parity on stage:window-environment (non-sibling regions, no Room HUD).
        stage_parity = None
        if record_id == "window-environment":
            stage_regions = {
                k: REGIONS["window-environment"][k]
                for k in ("window-interior", "inverted-hole-center", "outer-group", "inner-group")
            }
            stage_parity = {}
            for t in (0, 1000):
                web_stage_cap = bgra_capture((transport / f"wasm-{t}.bgra").read_bytes())
                stage_parity[str(t)] = {
                    name: compare(native_by_shot["window-environment"][t], web_stage_cap, bounds)
                    for name, bounds in stage_regions.items()
                }
            stage_parity["blurDeltaWeb"] = (
                bgra_capture((transport / "wasm-0.bgra").read_bytes()).mad(
                    bgra_capture((transport / "wasm-1000.bgra").read_bytes()),
                    REGIONS["window-environment"]["outer-group"],
                )
                > 0.5
            )
            stage_parity["passed"] = bool(stage_parity["blurDeltaWeb"]) and all(
                r["passed"]
                for t_key in ("0", "1000")
                for r in stage_parity[t_key].values()
            )
        report["inspection"][record_id] = {
            **verification,
            "restoredEditDiffPixelsVsBase": payload.get("restoredEditDiffPixelsVsBase"),
            "restoredDiffPixelsVsBase": payload["restoredDiffPixelsVsBase"],
            **({"stagePinnedParity": stage_parity} if stage_parity is not None else {}),
            "steps": [
                {
                    "label": r["label"],
                    "changedPixelsVsBase": r["changedPixelsVsBase"],
                    "surfacePoolUsed": r["snapshot"]["surfacePoolUsed"],
                    "surfacePoolCapacity": r["snapshot"]["surfacePoolCapacity"],
                    "producerUsed": r["snapshot"]["producerUsed"],
                    "producerCapacity": r["snapshot"]["producerCapacity"],
                    "viewUsed": r["snapshot"]["viewUsed"],
                    "viewCapacity": r["snapshot"]["viewCapacity"],
                    "effectWorkingSetBytes": r["snapshot"]["effectWorkingSetBytes"],
                    "effectWorkingSetCapacityBytes": r["snapshot"]["effectWorkingSetCapacityBytes"],
                    "flattenedGroups": r["snapshot"]["flattenedGroups"],
                    "maxFlattenDepth": r["snapshot"]["maxFlattenDepth"],
                    "blurredGroups": r["snapshot"]["blurredGroups"],
                    "liveOutputSurfaces": r["snapshot"]["liveOutputSurfaces"],
                    "missingContext": r["snapshot"]["missingContext"],
                    "diagnostics": r["snapshot"]["diagnostics"],
                }
                for r in payload["results"]
            ],
        }
        save()

    # Verify maximum-grid corner coverage (254x254, 255x254) on native + WebGL2 and explicit 255x255 rejection.
    def make_grid_project(dest, cols, rows):
        copy_project(dest)
        stage_file = dest / "records/stages/character-rig.yaml"
        text = stage_file.read_text()
        target = "gridMesh: {columns: 16, rows: 16}"
        assert target in text, "Expected character-rig face gridMesh marker"
        stage_file.write_text(text.replace(target, f"gridMesh: {{columns: {cols}, rows: {rows}}}", 1))

    # 255x255 must be rejected explicitly by validation (65,536 vertices -> index 65,535 primitive restart).
    bad_grid_proj = output / "grid-255x255-project"
    make_grid_project(bad_grid_proj, 255, 255)
    bad_validate = subprocess.run(
        [str(cli), "--no-daemon", "--project", str(bad_grid_proj), "validate", "--json"],
        text=True,
        capture_output=True,
        timeout=120,
    )
    report["maxGrid"]["255x255-rejected"] = {
        "passed": bad_validate.returncode != 0,
        "exitCode": bad_validate.returncode,
    }
    save()

    for cols, rows in ((254, 254), (255, 254)):
        tag = f"{cols}x{rows}"
        grid_dir = output / f"grid-{tag}"
        grid_dir.mkdir()
        grid_proj = grid_dir / "project"
        make_grid_project(grid_proj, cols, rows)
        call_cli(cli, grid_proj, "validate", "--json")
        native_cap = render_room(cli, grid_proj, "character-rig", grid_dir / "native-0.png", 0)
        transport = grid_dir / "transport"
        transport.mkdir()
        subprocess.run(
            [
                str(preparation),
                "--emit-interactive-witness",
                str(grid_proj),
                "stage",
                "character-rig",
                "en",
                str(transport),
                "essl-300",
            ],
            check=True,
            timeout=180,
        )
        grid_env = {k: v for k, v in os.environ.items() if k != "ELECTRON_RUN_AS_NODE"}
        grid_env["ELECTRON_DISABLE_SECURITY_WARNINGS"] = "true"
        with (grid_dir / "electron.log").open("w") as log:
            subprocess.run(
                [
                    str(electron),
                    "--no-sandbox",
                    str(harness),
                    str(web),
                    str(transport),
                    "--native-prepared-only",
                    "--compositing-reference-parity",
                ],
                check=True,
                timeout=240,
                stdout=log,
                stderr=subprocess.STDOUT,
                env=grid_env,
            )
        web_cap = bgra_capture((transport / "wasm-0.bgra").read_bytes())
        # Check face region parity and non-empty coverage near all four corners of the face quad (460..820, 140..500).
        face_cmp = compare(native_cap, web_cap, REGIONS["character-rig"]["rig-face"])
        bg = web_cap.mean(REGIONS["character-rig"]["backdrop"])
        corner_boxes = {
            "tl": (480, 160, 520, 200),
            "tr": (760, 160, 800, 200),
            "bl": (480, 440, 520, 480),
            "br": (760, 440, 800, 480),
        }
        corner_cmp = {k: compare(native_cap, web_cap, b) for k, b in corner_boxes.items()}
        corners_ok = all(c["passed"] for c in corner_cmp.values())
        face_visible_web = web_cap.max_distance(REGIONS["character-rig"]["rig-face"], bg) > 40
        report["maxGrid"][tag] = {
            "passed": face_cmp["passed"] and corners_ok and face_visible_web,
            "faceRegion": face_cmp,
            "corners": corner_cmp,
            "faceVisibleWeb": face_visible_web,
        }
        save()

    report["passed"] = (
        all(e["passed"] for e in report["shots"].values())
        and all(e["passed"] for e in report["inspection"].values())
        and all(e["passed"] for e in report["maxGrid"].values())
    )
    save()
    if not report["passed"]:
        failed_shots = [k for k, v in report["shots"].items() if not v["passed"]]
        failed_insp = [k for k, v in report["inspection"].items() if not v["passed"]]
        failed_grid = [k for k, v in report["maxGrid"].items() if not v["passed"]]
        raise SystemExit(
            f"Compositing & Deformation WebGL2 parity/inspection/grid failed: shots={failed_shots}, inspection={failed_insp}, maxGrid={failed_grid}"
        )
    print(
        "Compositing & Deformation Reference native/Editor WebGL2 parity and #922 inspection passed."
    )


if __name__ == "__main__":
    main()
