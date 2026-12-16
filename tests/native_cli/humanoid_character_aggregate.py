#!/usr/bin/env python3
"""Integrated mutual-target, static scrub and spring budget witnesses."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile

from animated_model_reference import ROOT, render
from animated_model_reference_player import capture, observe
from humanoid_character_reference import SOURCE, command
from model_reference_player import equal, prepare_package
from practical_model_reference import write_record
from procedural_vrm_fixtures import generate, glb, reference_avatar

STRESS_SHA256 = "4edf2bf63eb0d0a6cc9dea63ae61ff7cb60e1b6fde82006e07ada580fdf27964"


def project_fixture(directory):
    project = directory / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(
        ".noveltea", "*.vrm", "*.vrma", "*.glb"))
    for collection in ("characters", "rooms", "stages", "materials"):
        shutil.rmtree(project / "records" / collection)
    generate(project / "assets/models", reference=True)
    write_record(project, "rooms", "humanoid", "Aggregate test", {
        "displayName": "Aggregate test", "stages": [{"slotId": "world", "stage": "humanoid"}]})
    return project


def stage(project, nodes, vertical_size=5):
    write_record(project, "stages", "humanoid", "Aggregate test", {
        "space": "world-3d", "nodes": [
            {"id": "camera", "transform": {"position": [0, 1.5, 8]},
             "camera": {"projection": "orthographic-3d", "verticalSize": vertical_size,
                        "near": .1, "far": 100}}, *nodes],
        "outputs": [{"camera": {"compositionInstances": [], "terminal": ["camera"]},
                     "target": {"kind": "viewport"}}]})


def package_player(cli, player, project, directory):
    command(cli, project, "validate")
    package = directory / "fixture.ntpkg"
    command(cli, project, "package", "export", "--output", package)
    return prepare_package(player, package, directory / "player",
                           project_name="Humanoid Aggregate Reference",
                           application_id="org.noveltea.humanoid-aggregate-reference")


def models(record):
    assert not record["diagnostics"], record["diagnostics"]
    result = next(item for item in record["outputs"] if item["stage"] == "humanoid")
    return {item["node"]: item for item in result["models"]}


def mutual_targets(cli, player, directory):
    def target(other, offset):
        return {"kind": "stageNode", "address": {"compositionInstances": [], "terminal": [other]},
                "offset": offset}
    actors = []
    for name, x, other, limb, offset in (
        ("a", -.5, "b", "leftArm", [-.5, 1.5, .3]),
        ("b", .5, "a", "rightArm", [.5, 1.5, -.2]),
    ):
        actors.append({"id": name, "transform": {"position": [x, 0, 0]},
                       "model": {"asset": "bone-gaze", "ik": [{"binding": {"limb": limb},
                                         "target": target(other, offset), "poleVector": [0, 0, 1]}]}})
    # ADR 0017 deliberately solves limb IK before chest/head aim. Separate
    # the two mutually targeting pairs so the subsequent chest rotation
    # cannot move the already solved hand endpoints.
    for name, x, other in (("c", -.5, "d"), ("d", .5, "c")):
        actors.append({"id": name, "transform": {"position": [x, -2.5, 0]},
                       "model": {"asset": "bone-gaze", "gaze": target(other, [0, 1.7, 2])}})
    poses = []
    errors = []
    for name, ordered in (("ab", actors), ("ba", actors[::-1])):
        case = directory / name
        project = project_fixture(case)
        stage(project, ordered)
        config, _ = package_player(cli, player, project, case)
        records = capture(player, config, "mutual", observe([30, 42]), 44)
        for record in records.values():
            by_node = models(record)
            assert set(by_node) == {"a", "b", "c", "d"}
            for node, hand, target_point in (("a", "leftHand", [0, 1.5, .3]),
                                             ("b", "rightHand", [0, 1.5, -.2])):
                error = math.dist(by_node[node]["pose"][hand][12:15], target_point)
                errors.append(error)
                assert error <= .001, (node, error, by_node[node]["pose"][hand])
            for node, point in (("c", [.5, -.8, 2]), ("d", [-.5, -.8, 2])):
                head = by_node[node]["pose"]["head"]
                direction = [a - b for a, b in zip(point, head[12:15])]
                length = math.sqrt(sum(v*v for v in direction))
                equal(head[8:11], [v / length for v in direction], .001)
        poses.append({node: item["pose"] for node, item in models(records[42]).items()})
    equal(poses[0], poses[1], 1e-6)
    return {"maxIkErrorMetres": max(errors), "poseOrderInvariant": True}


def static_scrub(cli, directory):
    project = project_fixture(directory)
    stage(project, [{"id": "avatar", "model": {"asset": "avatar", "clips": [
        {"clip": "Retarget", "clipAsset": "motion", "layer": 0}]}}])
    command(cli, project, "validate")
    with_spring = {}
    for time in (0, 500, 1200, 500):
        _, pixels = render(cli, project, "humanoid", time, directory / f"spring-{time}.png")
        if time in with_spring:
            assert pixels == with_spring[time]
        with_spring[time] = pixels
    assert with_spring[0] != with_spring[500], "The upstream animation must actually move"
    doc, data = reference_avatar()
    doc["extensions"].pop("VRMC_springBone")
    doc["extensionsUsed"] = [x for x in doc["extensionsUsed"] if not x.startswith("VRMC_springBone")]
    (project / "assets/models/reference.vrm").write_bytes(glb(doc, data))
    command(cli, project, "validate")
    for time, expected in with_spring.items():
        _, pixels = render(cli, project, "humanoid", time, directory / f"no-spring-{time}.png")
        assert pixels == expected, (time, "Static scrub must neutralize springs at the evaluated pose")
    return {"samplesMs": list(with_spring), "springDisabledPixelIdentical": True,
            "repeatPixelIdentical": True}


def stress_avatar():
    """64 independent four-joint chains, 128 colliders and exactly 4096 pairs."""
    doc, data = reference_avatar()
    spring = doc["extensions"]["VRMC_springBone"]
    spring["colliders"] = [{"node": 2, "shape": {"sphere": {
        "radius": .025, "offset": [(i % 16 - 7.5) * .035, -.25, (i // 16) * .02]}}}
        for i in range(128)]
    spring["colliderGroups"] = [{"name": f"group-{i}", "colliders": list(range(i*16, (i+1)*16))}
                               for i in range(8)]
    spring["springs"] = []
    # Keep the visible skinned hair chain as one of the 64 spring chains.
    for i in range(64):
        parent = 2
        joints = []
        for j in range(4):
            if i == 0 and j < 2:
                node = 16 + j
            else:
                node = len(doc["nodes"])
                doc["nodes"].append({"name": f"stress-{i}-{j}", "translation":
                                     [(i % 8 - 3.5) * .03, 0, (i // 8) * .02] if j == 0 else
                                     [0, -.05, 0]})
                doc["nodes"][parent].setdefault("children", []).append(node)
            joints.append({"node": node, "hitRadius": .005, "stiffness": .4,
                           "gravityPower": .3, "gravityDir": [0, 0, 1], "dragForce": .5})
            parent = node
        spring["springs"].append({"name": f"chain-{i}", "center": 0,
                                  "joints": joints, "colliderGroups": [i % 8]})
    return glb(doc, data)


def aggregate_stress(cli, player, directory):
    project = project_fixture(directory)
    payload = stress_avatar()
    assert hashlib.sha256(payload).hexdigest() == STRESS_SHA256
    (project / "assets/models/reference.vrm").write_bytes(payload)
    model = command(cli, project, "asset", "inspect", "avatar")["model"]
    assert model["springBones"] == {"springCount": 64, "jointCount": 256,
                                    "colliderCount": 128, "colliderGroupCount": 8,
                                    "interactionCount": 4096}, model["springBones"]
    actors = [{"id": f"avatar-{i}", "transform": {"position": [(i-1.5)*1.8, 0, 0]},
               "model": {"asset": "avatar", "clips": [{"clip": "Retarget", "clipAsset": "motion",
                                                        "loopMode": "loop"}]}}
              for i in range(4)]
    stage(project, actors)
    config, _ = package_player(cli, player, project, directory)
    records = capture(player, config, "stress", observe([30, 60, 90, 120]), 122, render_perf=True)
    for record in records.values():
        by_node = models(record)
        assert set(by_node) == {actor["id"] for actor in actors}
        for item in by_node.values():
            assert len(item["pose"]) >= 310
            assert all(math.isfinite(x) for matrix in item["pose"].values() for x in matrix)
            assert all(math.isfinite(x) for matrix in item["visualPose"].values() for x in matrix)
            assert math.dist(item["visualPose"]["hair"][:3], item["pose"]["hair"][:3]) > .001
    performance = []
    for line in (config.parent / "stress.log").read_text().splitlines():
        if "[frame-perf] " in line:
            performance.append({key: float(value) for key, value in
                                (field.split("=") for field in line.split("[frame-perf] ", 1)[1].split())})
    assert performance, "No actual player timing samples"
    # Existing expanded Stage limit counts Composition mount nodes as well
    # as their contents. Keep the stress avatars reachable and add a compact
    # declaration that would expand beyond 65,536 nodes. Reject before render.
    write_record(project, "compositions", "overflow", "Stage budget negative", {
        "nodes": [{"id": f"leaf-{i}"} for i in range(255)]})
    stage(project, actors + [{"id": f"mount-{i}", "composition": "overflow"}
                             for i in range(256)])
    rejected = command(cli, project, "validate", success=False)
    assert any(d["severity"] == "error" and
               (d["code"] == "spatial.node_limit" or
                (d["code"] == "compiler.spatial.invalid" and "(spatial.node_limit)" in d["message"]))
               for d in rejected["diagnostics"]), rejected
    (directory / "stage-limit-diagnostics.json").write_text(json.dumps(rejected, indent=2) + "\n")
    # Debug/software-renderer measurements are development evidence, not
    # release headroom certification. Preserve timings rather than silently
    # weakening a platform-dependent frame-budget gate.
    return {"actors": len(actors), "assetSha256": hashlib.sha256(payload).hexdigest(),
            "assetSpringBudget": model["springBones"], "aggregatePairs": 4*4096,
            "timings": performance, "medianWindowTickMs": statistics.median(
                sample["tick_ms"] for sample in performance),
            "maxTickMs": max(sample["max_tick_ms"] for sample in performance),
            "stageExpandedNodeLimitRejected": True, "headroomCertified": False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "player", "output-root"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--case", choices=("mutual", "scrub", "stress"), action="append")
    args = parser.parse_args()
    root = args.output_root.resolve()
    root.mkdir(parents=True, exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix="aggregate-", dir=root))
    print(f"Evidence: {directory}", flush=True)
    cli, player = args.cli.resolve(strict=True), args.player.resolve(strict=True)
    report = {"checkoutRevision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT,
                                                            text=True).strip(),
              "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], cwd=ROOT)),
              "cliSha256": hashlib.sha256(cli.read_bytes()).hexdigest(),
              "playerSha256": hashlib.sha256(player.read_bytes()).hexdigest(), "cases": {}}
    for name in args.case or ("mutual", "scrub", "stress"):
        try:
            result = (static_scrub(cli, directory / name) if name == "scrub" else
                      (mutual_targets if name == "mutual" else aggregate_stress)(cli, player, directory / name))
            report["cases"][name] = {"passed": True, **result}
            print(f"{name}: passed", flush=True)
        except (AssertionError, RuntimeError, OSError, ValueError, KeyError, StopIteration,
                subprocess.SubprocessError) as error:
            report["cases"][name] = {"passed": False, "error": str(error)}
            print(f"{name}: FAIL: {error}", flush=True)
        report["passed"] = all(case["passed"] for case in report["cases"].values())
        (directory / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
