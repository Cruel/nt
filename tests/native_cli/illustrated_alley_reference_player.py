#!/usr/bin/env python3
"""Save, Load, Rollback and Skip during weather changes, with the Composition Inputs read from the save files."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from model_reference_player import prepare_package
from spatial_compositing_deformation_reference import call_cli

SOURCE = Path(__file__).resolve().parents[1] / "projects/illustrated-alley-reference"
APPLICATION = "org.noveltea.illustrated-alley-reference"
DRIZZLE = {"rain-intensity": 0.35, "wind": 0.35, "neon-flicker": 0.3, "time-of-night": 0.6}
STORM = {"rain-intensity": 1, "wind": 1, "neon-flicker": 1, "time-of-night": 1}
START = 60  # The first pictures wait for their assets.
# Reference pixels, halved for the 640x360 window.
LEFT_LANTERN, RIGHT_LANTERN, WINDOW, EMPTY_SKY = (165, 90), (450, 95), (470, 135), (320, 60)


def export(cli, root):
    """The menu needs a choice, so here the left lantern and the window start their Scenes at once."""
    project = root / "project"
    shutil.copytree(SOURCE, project, ignore=shutil.ignore_patterns(".noveltea"))
    path = project / "records/interactions/alley.yaml"
    text = path.read_text("utf-8")
    assert text.count("scene: weather-menu") == 2
    text = text.replace("scene: weather-menu", "scene: passing-storm", 1)
    path.write_text(text.replace("scene: weather-menu", "scene: weather-drizzle"), "utf-8")
    package = root / "alley.ntpkg"
    call_cli(cli, project, "package", "export", "--output", package, "--allow-localization-warnings")
    return package


def play(player, config, name, end, actions, clicks):
    folder = config.parent
    schedule, pointers = folder / f"{name}.actions", folder / f"{name}.pointers"
    actions = [(0, "continue"), *actions]
    schedule.write_text("1 \"rate-60\"\n" + "".join(f"{START + frame} {json.dumps(action)}\n" for frame, action in actions))
    pointers.write_text("".join(
        f"{START + frame + delay} {event} {x} {y}\n" for frame, (x, y) in clicks
        for delay, event in enumerate(("move", "down", "up"))))
    env = {key: value for key, value in os.environ.items() if not key.startswith("NOVELTEA_PLAYER_SMOKE_")}
    env.update({
        "XDG_DATA_HOME": str(folder / name), "SDL_AUDIODRIVER": "dummy", "LIBGL_ALWAYS_SOFTWARE": "1",
        "NOVELTEA_PLAYER_HEADLESS_ERRORS": "1", "NOVELTEA_PLAYER_SMOKE_FRAMES": str(START + end),
        "NOVELTEA_PLAYER_SMOKE_ACTIONS": str(schedule), "NOVELTEA_PLAYER_SMOKE_POINTERS": str(pointers),
        # Pointers are refused without a screenshot.
        "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(folder / f"{name}.png"), "NOVELTEA_PLAYER_SMOKE_VIEWPORT": "640x360",
    })
    run = subprocess.run([str(player), "--player-config", str(config), "--smoke-run-runtime"],
                         env=env, text=True, capture_output=True, timeout=180)
    log = run.stdout + run.stderr
    (folder / f"{name}.log").write_text(log)
    assert run.returncode == 0, (name, log[-6000:])
    assert f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(actions) + 1}\n" in log, (name, log[-6000:])
    assert "ERROR: [" not in log, (name, [line for line in log.splitlines() if line.startswith("ERROR")])

    def saved(slot):
        """The weather override and the ambience filters in one save file."""
        path, = (folder / name).rglob(f"slot-{slot}.ntsav")
        text = path.read_bytes().decode("utf-8", "replace")
        presentation = json.JSONDecoder().raw_decode(text, text.index("{"))[0]["presentation"]
        rows = presentation["stageNodes"]
        assert all(row["address"]["terminal"] == ["environment"] for row in rows) and len(rows) < 2, rows
        return rows[0]["compositionInputs"] if rows else {}, len(presentation["desiredAudioFilters"])

    def observed(kind, frame):
        return re.findall(rf"NOVELTEA_SMOKE_{kind} frame={START + frame} (.*)", log)

    return saved, observed


def busy(observed, frame):
    return "code=checkpoint.presentation_barrier_active" in observed("CHECKPOINT_ISSUE", frame)


def carried_indoors(player, config):
    """A change from inside goes on across the doorway, and Rollback and Load show its final or earlier state."""
    saved, observed = play(player, config, "rooms", 330, [
        (4, "observe-stages"), (6, "navigate:tea-room"), (62, "continue"), (66, "save-slot:1"), (68, "observe-stages"),
        (90, "save-slot:2"), (94, "navigate:alley"), (150, "continue"), (154, "save-slot:3"), (156, "observe-stages"),
        (160, "rollback"), (200, "continue"), (204, "save-slot:4"), (206, "observe"),
        (210, "load-slot:1"), (250, "continue"), (254, "save-slot:5"),
        (258, "load-slot:3"), (300, "continue"), (304, "save-slot:6"), (306, "observe"),
    ], [(74, WINDOW)])
    assert saved(1) == ({}, 1), "the tea room must muffle the alley and leave its weather alone"
    assert saved(2) == (DRIZZLE, 1), ("a Save during the change holds the final weather", saved(2))
    assert saved(3) == (DRIZZLE, 0), ("the alley kept the weather and lost the filter", saved(3))
    assert saved(4)[1] == 1 and observed("OBSERVE", 206)[0].startswith("room=tea-room "), "Rollback left the wrong Room"
    assert saved(4)[0] == DRIZZLE, ("Rollback lost the weather of that moment", saved(4))
    assert saved(5) == ({}, 1), ("Load did not restore the earlier weather", saved(5))
    assert saved(6) == (DRIZZLE, 0) and observed("OBSERVE", 306)[0].startswith("room=alley "), saved(6)
    # One occurrence before, inside and after: no loop restarts and none plays twice.
    seen = [[line for line in observed("NODE", frame) if "node=environment " in line] for frame in (4, 68, 156)]
    assert len(seen[0]) == 1 and seen[0] == seen[1] == seen[2], seen


def storm_skipped(player, config):
    """An awaited storm blocks checkpoints. Skip finishes it, and the last cue gives the weather back."""
    saved, observed = play(player, config, "storm", 400, [
        (40, "observe"), (42, "save-slot:1"), (180, "observe"), (182, "save-slot:2"),
        (186, "rollback"), (240, "save-slot:3"), (244, "load-slot:2"), (340, "save-slot:4"),
        # A line of text takes one continue to appear in full and one to go on.
        (342, "continue"), (350, "continue"), (358, "continue"), (366, "observe"), (390, "save-slot:5"), (392, "observe"),
    ], [(10, LEFT_LANTERN), (43, EMPTY_SKY), (370, EMPTY_SKY)])
    assert busy(observed, 40) and saved(1) == ({}, 0), ("a checkpoint inside the storm", saved(1))
    assert observed("OBSERVE", 180)[0].endswith("scene=passing-storm next=thunder"), observed("OBSERVE", 180)
    assert saved(2)[0] == STORM, ("Skip must leave the final weather", saved(2))
    assert saved(3)[0] == {}, ("Rollback must restore the weather before the storm", saved(3))
    assert saved(4)[0] == STORM, ("Load must show the final weather", saved(4))
    assert saved(5)[0] == {}, ("the last cue must give the weather back to the Property", saved(5))


def gust(player, config):
    """The Lua gust waits, then releases what it took."""
    saved, observed = play(player, config, "gust", 80, [
        (30, "observe"), (70, "observe"), (72, "save-slot:1"),
    ], [(10, RIGHT_LANTERN)])
    assert busy(observed, 30) and not busy(observed, 70), "the gust did not wait for its easing"
    assert saved(1)[0] == {}, saved(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", required=True, type=Path)
    parser.add_argument("--player", required=True, type=Path, help="A Debug player.")
    parser.add_argument("--output", type=Path, help="Keep logs and saves in this new folder.")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temporary:
        root = args.output or Path(temporary) / "run"
        root.mkdir(parents=True)
        root, player = root.resolve(), args.player.resolve()
        config, _ = prepare_package(player, export(args.cli.resolve(), root), root / "player",
                                    project_name="Illustrated Alley Reference", application_id=APPLICATION)
        with ThreadPoolExecutor() as pool:
            for result in [pool.submit(check, player, config) for check in (carried_indoors, storm_skipped, gust)]:
                result.result()
    print("Illustrated Alley Reference playthrough passed.")


if __name__ == "__main__":
    main()
