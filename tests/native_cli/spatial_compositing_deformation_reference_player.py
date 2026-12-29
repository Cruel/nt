#!/usr/bin/env python3
"""Live Compositing & Deformation Reference smoke witnesses using the actual Debug player."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

from focused_render import decode_png
from model_reference_player import prepare_package
from spatial_compositing_deformation_reference import (
    REGIONS,
    WIDTH,
    HEIGHT,
    Capture,
    call_cli,
    copy_project,
    compare,
    distance,
    semantic_checks,
)


def prepare_playback_witness(project, *, replay):
    # Isolate one durable change from breathing and other time-dependent pixels.
    stage = project / "records/stages/character-rig.yaml"
    source = stage.read_text()
    for motion in ("rig-breath-motion", "rig-face-motion"):
        line = ("          motion:\n            - id: " + motion +
                "\n              track: {kind: record, track: " + motion + "}\n")
        assert source.count(line) == 1
        source = source.replace(line, "")
    assert source.count("frequency: 0.5") == source.count("        - id: hair\n") == 1
    source = source.replace("frequency: 0.5", "frequency: 0")
    if replay:
        stage.write_text(source.replace(
            "        - id: hair\n", "        - id: hair\n          controller: {script: swing}\n"
        ))
        (project / "records/scripts/swing.yaml").write_text("""id: swing
label: Commit a hair pose
data:
  source: {kind: project-file, path: scripts/swing.lua}
""")
        (project / "scripts/swing.lua").write_text("""return {
    on_key_down = function(ctx, key)
        if key ~= "c" then return false end
        assert(ctx:root():commit_parameters({["deformation.sway.phase"] = 90}))
        return true
    end,
}
""")
        return
    stage.write_text(source)
    (project / "records/motion-tracks/swing.yaml").write_text("""id: swing
label: Swing to the opposite pose
data:
  durationMs: 1000
  loop: once
  root:
    type: keyframes
    durationMs: 1000
    target: self
    property: stageParameter
    parameter: deformation.sway.phase
    frames:
      - {timeMs: 0, value: 0}
      - {timeMs: 1000, value: -90}
""")
    scenes = project / "records/scenes"
    scenes.mkdir(exist_ok=True)
    (scenes / "swing.yaml").write_text("""id: swing
label: Skippable swing
data:
  displayName: Skippable swing
  stage: {kind: staged-room, room: character-rig}
  events:
    - id: begin
      label: Before swing
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      type: wait
      waitKind: input
      skippable: true
    - id: move
      label: Swing
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      completionDependencies: [begin]
      type: stage-motion
      owner: invocation
      target:
        slotId: witness
        address: {compositionInstances: [], terminal: [rig-root, hair]}
      mode: once
      track: {kind: record, track: swing}
      persistence: commit
      await: true
      skippable: true
      clock: gameplay
      playbackRate: 1
    - id: end
      label: After swing
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      completionDependencies: [move]
      type: wait
      waitKind: input
      skippable: false
  terminal: {kind: complete-game}
""")


def export_fixture(cli, output, entry_room="character-rig"):
    directory = output / f"pkg-{entry_room}"
    directory.mkdir()
    project = directory / "project"
    copy_project(project)
    if entry_room == "replay":
        prepare_playback_witness(project, replay=True)
    elif entry_room != "character-rig":
        manifest = project / "project.yaml"
        source = manifest.read_text()
        original = "entrypoint: {kind: room, id: character-rig}"
        assert source.count(original) == 1
        kind = "room"
        if entry_room == "swing":
            prepare_playback_witness(project, replay=False)
            kind = "scene"
        manifest.write_text(source.replace(original, f"entrypoint: {{kind: {kind}, id: {entry_room}}}"))
    call_cli(cli, project, "validate")
    package = directory / "fixture.ntpkg"
    call_cli(cli, project, "package", "export", "--output", package, "--allow-localization-warnings")
    return package


def run_player(player, config, directory, name, actions, end, pointers=None):
    schedule = directory / f"{name}.actions.txt"
    schedule.write_text(
        "".join(f"{frame} {json.dumps(action)}\n" for frame, action in sorted(actions, key=lambda x: x[0]))
    )
    screenshot = directory / f"{name}.png"
    env = {k: v for k, v in os.environ.items() if not k.startswith("NOVELTEA_PLAYER_SMOKE_")}
    env.update(
        {
            "XDG_DATA_HOME": str(directory / f"{name}-profile"),
            "SDL_AUDIODRIVER": "dummy",
            "LIBGL_ALWAYS_SOFTWARE": "1",
            "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1",
            "NOVELTEA_PLAYER_SMOKE_FRAMES": str(end),
            "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(screenshot),
            "NOVELTEA_PLAYER_SMOKE_ACTIONS": str(schedule),
            "NOVELTEA_PLAYER_SMOKE_VIEWPORT": f"{WIDTH}x{HEIGHT}",
        }
    )
    if pointers:
        ptr_file = directory / f"{name}.pointers.txt"
        ptr_file.write_text(
            "".join(
                f"{frame} {action} {x} {y}\n"
                for frame, action, x, y in sorted(pointers, key=lambda item: item[0])
            )
        )
        env["NOVELTEA_PLAYER_SMOKE_POINTERS"] = str(ptr_file)
    process = subprocess.run(
        [str(player), "--player-config", str(config), "--smoke-run-runtime"],
        env=env,
        text=True,
        capture_output=True,
        timeout=180,
    )
    log = process.stdout + process.stderr
    (directory / f"{name}.log").write_text(log)
    assert process.returncode == 0, (name, log[-8000:])
    assert f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(actions)}\n" in log, (name, log[-8000:])
    w, h, pixels = decode_png(screenshot)
    return Capture(pixels, w, h), log


def observe_rooms(log):
    rooms = {}
    for line in log.splitlines():
        if line.startswith("NOVELTEA_SMOKE_OBSERVE "):
            parts = dict(token.split("=", 1) for token in line.split()[1:] if "=" in token)
            if "frame" in parts and "room" in parts:
                rooms[int(parts["frame"])] = parts["room"]
    return rooms


def live_window_checks(cap, *, is_room_b=False, room_a=None):
    """Unobstructed live-player checks for Window Environment (the built-in Room HUD overlaps mon1-bl)."""
    r = REGIONS["window-environment"]
    bg = cap.mean(r["backdrop"])

    def reddish(p):
        return p[0] > p[1] + 25 and p[0] > p[2] + 25

    def greenish(p):
        return p[1] > p[0] + 25 and p[1] > p[2] + 25

    def bluish(p):
        return p[2] > p[0] + 25 and p[2] > p[1] + 10

    # Upper unobstructed band of shared monitors (above the Room description HUD box).
    mon1_upper = (710, 512, 798, 544)
    mon2_upper = (1030, 512, 1118, 544)
    # Bottom-right corner of horizontally flipped monitor 2 is the unobstructed blue diamond.
    mon2_br = (1182, 628, 1204, 648)

    checks = {
        "mon1-orientation-tl-red": reddish(cap.mean(r["mon1-tl"])),
        "mon1-orientation-tr-green": greenish(cap.mean(r["mon1-tr"])),
        "mon2-flipped-tl-green": greenish(cap.mean(r["mon2-tl"])),
        "mon2-flipped-tr-red": reddish(cap.mean(r["mon2-tr"])),
        "mon2-flipped-br-blue": bluish(cap.mean(mon2_br)),
    }
    if not is_room_b:
        for edge in ("clip-leak-left", "clip-leak-top", "clip-leak-right"):
            checks[f"{edge}-no-leak"] = distance(cap.mean(r[edge]), bg) <= 4
        checks["blend-modes-distinct"] = (
            len(
                {
                    tuple(round(c / 4) for c in cap.mean(r[k])[:3])
                    for k in ("blend-normal", "blend-add", "blend-screen", "blend-multiply")
                }
            )
            >= 3
        )
        checks["mon1-a-warm-center"] = cap.mean(mon1_upper)[0] > cap.mean(mon1_upper)[2]
    else:
        checks["mon1-b-cool-center"] = cap.mean(mon1_upper)[2] > cap.mean(mon1_upper)[0]
        if room_a is not None:
            checks["two-room-source-changed"] = (
                distance(cap.mean(mon1_upper), room_a.mean(mon1_upper)) > 20
            )
            checks["two-room-mon2-changed"] = (
                distance(cap.mean(mon2_upper), room_a.mean(mon2_upper)) > 20
            )
    return {"passed": all(checks.values()), "checks": checks}


def verify_playback(player, config, replay):
    def capture(name, actions, end):
        return run_player(player, config, config.parent, name, [(1, "rate-60"), *actions], end)

    region = (380, 100, 900, 620)
    if not replay:
        rest, _ = capture("rest", [], 24)
        enter = [(12, "continue")]
        live, _ = capture("completed", enter, 85)
        # A primary press invokes the host's fast_forward_one for an active presentation.
        skipped, log = capture("skipped", enter + [(24, "press-world"), (29, "observe")], 30)
        assert "frame=29 room=- scene=swing next=end" in log, log[-2000:]
        assert live.mad(rest, region) > 0.1
        return compare(live, skipped, region)

    rest, _ = capture("rest", [(6, "continue")], 30)
    record = [(6, "continue"), (10, "record-begin"), (12, "save"), (20, "key:c"), (24, "record-capture")]
    committed, _ = capture("committed", record, 30)
    assert committed.mad(rest, region) > 0.1
    # Dismiss the Room description again so it cannot cover the lower half of the rig.
    restore = record + [(32, "load"), (32, "rate-30"), (36, "continue")]
    loaded, _ = capture("before-replay", restore, 44)
    assert compare(rest, loaded, region)["passed"]
    replayed, log = capture("semantic-replay", restore + [
        (38, "replay-begin"), (39, "replay-batches"),
    ], 44)
    assert "NOVELTEA_SMOKE_RECORDING batches=1 " in log
    return compare(committed, replayed, region)


def run(cli, player, output):
    output.mkdir(parents=True, exist_ok=False)
    report = {"passed": False, "witnesses": {}, "artifacts": {}}

    def save():
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")

    def mark(name, **details):
        report["witnesses"][name] = {"passed": True, **details}
        save()

    save()
    # Export default package (compiles glsl-330, essl-300, and metal variants per project.yaml).
    pkg_rig = export_fixture(cli, output, "character-rig")
    pkg_world = export_fixture(cli, output, "world-fabric-foliage")

    rig_cfg, rig_ev = prepare_package(
        player,
        pkg_rig,
        output / "rig-player",
        project_name="Compositing and Deformation Reference",
        application_id="org.noveltea.compositing-deformation-reference",
    )
    world_cfg, world_ev = prepare_package(
        player,
        pkg_world,
        output / "world-player",
        project_name="Compositing and Deformation Reference",
        application_id="org.noveltea.compositing-deformation-reference",
    )
    report["artifacts"] = {"characterRig": rig_ev, "worldFabricFoliage": world_ev}
    save()

    # 1. Live Character Rig playback, motion, pause clock freeze, and undeformed picking.
    # Sample near rest (~133ms, end=8) vs near peak (~500ms, end=32) at fixed 60Hz (avoiding symmetric 250/750ms phases).
    rig_early, rig_early_log = run_player(
        player, rig_cfg, rig_cfg.parent, "rig-early", [(1, "rate-60"), (4, "observe"), (6, "observe-resources")], 8
    )
    rig_later, _ = run_player(
        player, rig_cfg, rig_cfg.parent, "rig-later", [(1, "rate-60"), (8, "observe"), (30, "observe")], 32
    )
    rig_sem = semantic_checks("character-rig", {0: rig_early, 500: rig_later})
    assert rig_sem["passed"], rig_sem
    mark("character-rig-live-and-motion", semantics=rig_sem)

    # Pause freezes gameplay clock motion (pause at frame 1 so gameplayUs stays frozen regardless of asset load frame).
    rig_paused_a, _ = run_player(
        player, rig_cfg, rig_cfg.parent, "rig-paused-a", [(1, "rate-60"), (1, "pause"), (18, "observe")], 20
    )
    rig_paused_b, _ = run_player(
        player, rig_cfg, rig_cfg.parent, "rig-paused-b", [(1, "rate-60"), (1, "pause"), (48, "observe")], 50
    )
    paused_mad = rig_paused_a.mad(rig_paused_b, REGIONS["character-rig"]["rig-face"])
    paused_hair_mad = rig_paused_a.mad(rig_paused_b, REGIONS["character-rig"]["rig-hair-left"])
    assert paused_mad < 0.05 and paused_hair_mad < 0.05, (
        f"Paused gameplay-clock rig moved: face={paused_mad}, hair={paused_hair_mad}"
    )
    mark(
        "character-rig-pause-clock-freeze",
        pausedFaceMad=paused_mad,
        pausedHairMad=paused_hair_mad,
    )

    # Undeformed picking on rig-root (380..900, 100..620) resolves to region=rig-root; outside misses.
    _, pick_log = run_player(
        player,
        rig_cfg,
        rig_cfg.parent,
        "rig-undeformed-pick",
        [(10, "observe"), (22, "observe")],
        26,
        pointers=[
            (12, "move", 360, 360),
            (14, "move", 640, 360),
            (15, "down", 640, 360),
            (16, "up", 640, 360),
        ],
    )
    assert "event=mouse-motion" in pick_log and "host=360.000,360.000" in pick_log and "region=-" in pick_log, pick_log[-4000:]
    assert (
        "NOVELTEA_SMOKE_INPUT event=mouse-button-down" in pick_log
        and "region=rig-root" in pick_log
        and "consumed=1" in pick_log
    ), pick_log[-4000:]
    mark("character-rig-undeformed-pick")

    # 2. Live Room transition Window Environment A -> B: verify monitors update (no stale Room A feed).
    win_a, win_a_log = run_player(
        player,
        rig_cfg,
        rig_cfg.parent,
        "window-a",
        [(10, "navigate:next"), (24, "observe"), (26, "observe-resources")],
        30,
    )
    win_a_sem = live_window_checks(win_a, is_room_b=False)
    assert win_a_sem["passed"], win_a_sem

    win_b, win_b_log = run_player(
        player,
        rig_cfg,
        rig_cfg.parent,
        "window-b",
        [(10, "navigate:next"), (24, "navigate:source-b"), (38, "observe"), (40, "observe-resources")],
        44,
    )
    win_b_sem = live_window_checks(win_b, is_room_b=True, room_a=win_a)
    assert win_b_sem["passed"], win_b_sem
    mark("window-environment-room-a-and-b-no-stale-feed", roomA=win_a_sem, roomB=win_b_sem)

    # 3. Passive Save, Load and Rollback across Room navigation.
    # One `continue` settles the Room description reveal barrier so each Room records a checkpoint (`ready=1`).
    save_rb_cap, save_rb_log = run_player(
        player,
        rig_cfg,
        rig_cfg.parent,
        "save-load-rollback",
        [
            (6, "continue"),
            (10, "navigate:next"),
            (16, "continue"),
            (22, "save"),
            (26, "navigate:source-b"),
            (32, "continue"),
            (36, "observe"),
            (38, "rollback"),
            (46, "observe"),
            (48, "navigate:source-b"),
            (54, "continue"),
            (58, "observe"),
            (60, "load"),
            (68, "observe"),
        ],
        72,
    )
    obs = observe_rooms(save_rb_log)
    rooms = [obs.get(f) for f in (36, 46, 58, 68)]
    assert rooms == [
        "window-environment-b",
        "window-environment",
        "window-environment-b",
        "window-environment",
    ], (rooms, obs)
    # Loaded screenshot matches Room A (warm center, red TL) rather than Room B!
    loaded_sem = live_window_checks(save_rb_cap, is_room_b=False)
    assert loaded_sem["passed"], loaded_sem
    mark("passive-save-load-and-rollback", observedRooms=rooms, loadedSemantics=loaded_sem)

    for variant, name in (("swing", "semantic-skip"), ("replay", "controller-semantic-replay-rate-change")):
        playback_cfg, playback_ev = prepare_package(
            player, export_fixture(cli, output, variant), output / f"{variant}-player",
            project_name="Compositing and Deformation Reference",
            application_id="org.noveltea.compositing-deformation-reference",
        )
        report["artifacts"][variant] = playback_ev
        result = verify_playback(player, playback_cfg, variant == "replay")
        assert result["passed"], result
        mark(name, comparison=result)

    # 4. World Fabric & Foliage: live playback, motion, and multi-camera pointer ripple authority.
    world_neutral, _ = run_player(
        player,
        world_cfg,
        world_cfg.parent,
        "world-neutral",
        [(1, "rate-60"), (10, "observe"), (20, "observe-resources")],
        24,
    )
    world_later, _ = run_player(
        player,
        world_cfg,
        world_cfg.parent,
        "world-later",
        [(1, "rate-60"), (10, "observe"), (40, "observe")],
        44,
    )
    world_sem = semantic_checks("world-fabric-foliage", {0: world_neutral, 500: world_later})
    assert world_sem["passed"], world_sem

    # Move pointer over ripple-plane center: world_rect(-1.2, -2.0) -> px = 640 - 96 = 544, py = 360 + 160 = 520.
    world_ptr, ptr_log = run_player(
        player,
        world_cfg,
        world_cfg.parent,
        "world-pointer-ripple",
        [(1, "rate-60"), (10, "observe"), (20, "observe")],
        24,
        pointers=[(12, "move", 544, 520), (16, "move", 556, 512)],
    )
    ripple_delta = world_neutral.mad(world_ptr, REGIONS["world-fabric-foliage"]["ripple-plane"])
    pip_delta = world_neutral.mad(world_ptr, REGIONS["world-fabric-foliage"]["pip-monitor"])
    assert ripple_delta > 0.05, f"Ripple plane did not react to pointer: mad={ripple_delta}"
    assert pip_delta > 0.05, f"PiP monitor did not share pointer ripple: mad={pip_delta}"
    mark(
        "world-fabric-foliage-and-multicam-pointer-ripple",
        semantics=world_sem,
        ripplePlanePointerMad=ripple_delta,
        pipMonitorPointerMad=pip_delta,
    )

    # Verify both pause clocks in one live run on world-fabric-foliage via observe-lights:
    # gameplayUs freezes while paused and resumes after resume; unscaledUs keeps advancing while paused.
    _, clock_log = run_player(
        player,
        world_cfg,
        world_cfg.parent,
        "world-pause-clocks",
        [
            (1, "rate-60"),
            (15, "observe-lights"),
            (16, "pause"),
            (18, "observe-lights"),
            (48, "observe-lights"),
            (50, "resume"),
            (60, "observe-lights"),
        ],
        62,
    )
    prefix = "NOVELTEA_SMOKE_LIGHTS "
    clock_recs = {
        rec["frame"]: rec
        for line in clock_log.splitlines()
        if line.startswith(prefix)
        for rec in [json.loads(line[len(prefix) :])]
    }
    assert clock_recs[18]["paused"] and clock_recs[48]["paused"], clock_recs
    assert clock_recs[18]["gameplayUs"] == clock_recs[48]["gameplayUs"], clock_recs
    assert clock_recs[48]["unscaledUs"] > clock_recs[18]["unscaledUs"], clock_recs
    assert not clock_recs[60]["paused"] and clock_recs[60]["gameplayUs"] > clock_recs[48]["gameplayUs"], clock_recs
    mark(
        "world-both-pause-clocks",
        pausedGameplayUs=clock_recs[18]["gameplayUs"],
        pausedUnscaledDeltaUs=clock_recs[48]["unscaledUs"] - clock_recs[18]["unscaledUs"],
        resumedGameplayDeltaUs=clock_recs[60]["gameplayUs"] - clock_recs[48]["gameplayUs"],
    )

    report["passed"] = True
    save()
    print("Compositing & Deformation Reference live Debug player certification passed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "player", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    run(args.cli.resolve(strict=True), args.player.resolve(strict=True), args.output.resolve())


if __name__ == "__main__":
    main()
