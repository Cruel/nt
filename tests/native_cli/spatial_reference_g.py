"""Fixture G: canonical authored VN player-loop and independent icon pixels.

Run against the installed CLI with its sibling worker/system assets. All
formatting, playback and render operations run in a disposable project copy.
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
import zipfile

from focused_render import authored_files, decode_png, GREEN, RED


def player_witness(player, directory, invoke, shell_only=False, profile_shell=False,
                   invariance=False, speech_pixels=False):
    """Run the exported authored Project through the real native player.

    A fixed 60 Hz Debug player schedule drives normal input routing, not
    synthetic RmlUi model values. Seed a disposable settings file only after
    the first launch has created the actual Profile registry and defaults.
    """
    package = directory / "fixture.ntpkg"
    invoke("package", "export", "--output", package)
    config = directory / "player.json"
    config.write_text(json.dumps({
        "format": "noveltea.player-config", "formatVersion": 1,
        "displayName": "Spatial Reference G",
        "applicationId": "org.noveltea.spatial-reference-g",
        "saveNamespace": "org.noveltea.spatial-reference-g",
        "versionName": "0.1.0", "capabilities": [],
        "package": {"path": package.name,
                    "sha256": hashlib.sha256(package.read_bytes()).hexdigest()},
        "display": {"referenceResolution": {"width": 1920, "height": 1080},
                    "worldRasterPolicy": "capped", "barColor": "#000000"},
        "accessibility": {
            "uiScale": {"enabled": True, "minimum": 1, "maximum": 2},
            "textScale": {"enabled": True, "minimum": 1, "maximum": 2}},
    }), encoding="utf-8")
    data = directory / "player-data"
    # Start dialogue in a settled Room, not from an in-flight Room transition
    # (which deliberately is not a rollback capture boundary).
    enter = [(10, "navigate:landing"), (15, "navigate:story"),
             (20, "inspect-feature:story:begin")]
    observe = re.compile(
        r"NOVELTEA_SMOKE_TEXT frame=(\d+) dialogue=(\S+) segment=(\S+) "
        r"reveal=([\d.]+) history=(\d+) paused=(\d+) page=(\d+)")

    def capture(name, frames, actions, data_root=data, pointers=(), dialogue="story",
                with_page=False):
        output = directory / f"{name}.png"
        schedule = directory / f"{name}.txt"
        schedule.write_text("".join(f"{frame} {json.dumps(action)}\n" for frame, action in actions),
                            encoding="utf-8")
        env = {key: value for key, value in os.environ.items()
               if not key.startswith("NOVELTEA_PLAYER_SMOKE_")}
        env.update({"XDG_DATA_HOME": str(data_root), "SDL_AUDIODRIVER": "dummy",
                    "LIBGL_ALWAYS_SOFTWARE": "1",
                    "NOVELTEA_PLAYER_SMOKE_FRAMES": str(frames),
                    "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(output),
                    "NOVELTEA_PLAYER_SMOKE_ACTIONS": str(schedule),
                    "NOVELTEA_PLAYER_SMOKE_VIEWPORT": "1280x720"})
        if pointers:
            pointer_schedule = directory / f"{name}-pointer.txt"
            pointer_schedule.write_text(
                "".join(f"{frame} {event} {x} {y}\n" for frame, event, x, y in pointers),
                encoding="utf-8")
            env["NOVELTEA_PLAYER_SMOKE_POINTERS"] = str(pointer_schedule)
        process = subprocess.run([str(player), "--player-config", str(config),
                                  "--smoke-run-runtime"], env=env, capture_output=True,
                                 text=True, timeout=90)
        log = process.stdout + process.stderr
        (directory / f"{name}.log").write_text(log, encoding="utf-8")
        assert process.returncode == 0, (name, log[-16000:])
        assert f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(actions)}\n" in log, (name, log)
        states = {
            int(frame): (segment, float(reveal), int(history), int(paused)) +
            ((int(page),) if with_page else ())
            for frame, record, segment, reveal, history, paused, page in observe.findall(log)
            if record == dialogue
        }
        width, height, pixels = decode_png(output)
        assert (width, height) == (1280, 720)
        return states, pixels

    def color_pixels(pixels, color, region):
        x0, y0, x1, y1 = region
        return sum(all(abs(a - b) <= 3 for a, b in zip(
                       pixels[(y * 1280 + x) * 4:(y * 1280 + x) * 4 + 3], color))
                   for y in range(y0, y1) for x in range(x0, x1))

    # ADV and NVL occupy different stock layout regions. The World icon
    # remains around the middle of the screen, outside the two text regions.
    adv = (180, 530, 1100, 640)
    nvl = (140, 20, 400, 180)
    # Both retained lines must be inside the stock TextLog panel. The
    # second line's icon sits below y=320 after the ActiveText paragraph
    # layout change; keep the oracle confined to the history body.
    history = (380, 200, 520, 350)
    if speech_pixels:
        # Use the authored Voice cue, normal miniaudio playback and the actual
        # renderer. The device clock is not the fixed Debug gameplay clock:
        # sample a bounded early interval rather than asserting one exact
        # voice-envelope value at a wall-clock-dependent frame.
        speech = [(10, "navigate:landing"), (15, "navigate:speech")]
        voiced = speech + [(20, "inspect-feature:speech:begin")]
        reactive = (0, 40, 650, 380)
        cast = (650, 130, 1100, 500)

        def red_extent(pixels):
            x0, y0, x1, y1 = reactive
            xs = [x for y in range(y0, y1) for x in range(x0, x1)
                  if pixels[(y * 1280 + x) * 4:(y * 1280 + x) * 4 + 3] == bytes(RED)]
            assert len(xs) >= 100, "Missing authored reactive sprite"
            return min(xs), max(xs), len(xs)

        _, neutral = capture("speech-neutral", 19, speech, dialogue="speech")
        before = red_extent(neutral)
        neutral_green = color_pixels(neutral, GREEN, cast)
        assert neutral_green >= 100 and color_pixels(neutral, RED, cast) == 0
        samples = []
        for frame in (24, 28, 32):
            states, pixels = capture(f"speech-voiced-{frame}", frame, voiced,
                                     dialogue="speech")
            assert states[frame][0] == "voiced", states
            extent = red_extent(pixels)
            red = color_pixels(pixels, RED, cast)
            green = color_pixels(pixels, GREEN, cast)
            samples.append((extent, red, green))
            if extent[0] > before[0] + 2 and red > 100 and green == 0:
                break
        else:
            raise AssertionError(("No jointly rendered speech response", before, samples))
        _, settled = capture("speech-settled", 160, voiced, dialogue="speech")
        assert red_extent(settled) == before, "Reactive sprite failed to settle"
        assert color_pixels(settled, GREEN, cast) == neutral_green
        assert color_pixels(settled, RED, cast) == 0
        print("Fixture G physical Voice: displaced reactive sprite, speaking Character "
              f"and neutral restoration passed: {before}, {samples}.", flush=True)
        return

    if invariance:
        pause = enter + [(42, "pause"), (43, "observe"), (80, "observe")]
        short, short_pixels = capture("pause-short", 90, pause, data_root=directory / "pause-a")
        long, long_pixels = capture("pause-long", 140, pause + [(120, "observe")],
                                    data_root=directory / "pause-b")
        assert short[43] == short[80] == short[90] == long[140], (short, long)
        assert short[43][1] < 1, short
        assert short_pixels == long_pixels, "Gameplay-clock pause changed rendered icon pixels"
        resumed, _ = capture("resume", 230, pause + [(145, "resume"), (225, "observe")],
                             data_root=directory / "pause-c")
        assert resumed[225] == ("first", 1.0, 1, 0), resumed

        # Record an actual page-advance message, restore the predecessor, and
        # replay that resolved input without repeating its physical key event.
        schedule = enter[:-1] + [(20, "inspect-feature:story:replay"), (100, "save"),
                                (105, "capture-dialogue-advance"), (110, "key:Space"),
                                (115, "observe"), (120, "load"), (121, "observe"),
                                (125, "replay-dialogue-advance"), (130, "observe")]
        traces = []
        for suffix in ("a", "b"):
            states, pixels = capture(f"page-replay-{suffix}", 145, schedule,
                                     data_root=directory / f"replay-{suffix}",
                                     dialogue="replay", with_page=True)
            assert states[100] == states[121], states
            assert states[100][-1] == 0, states
            assert states[115] == states[130] and states[130][-1] == 1, states
            assert states[145][2] == 1, states
            traces.append((states, pixels))
        assert traces[0] == traces[1], "Repeated semantic page replay diverged"
        print("Fixture G invariance: paused icon pixels, resume, recorded semantic page "
              "replay after load and repeated state/pixel identity passed.", flush=True)
        return

    if profile_shell:
        # The fixture's authored system layouts use documented shell callbacks.
        # All preference edits and profile operations go through real SDL pointer
        # and keyboard events. Never seed the registry or settings directly.
        def click(frame, y, x=630):
            return [(frame, "move", x, y), (frame + 1, "down", x, y),
                    (frame + 2, "up", x, y)]

        actions = enter + [(150, "key:Space"), (235, "key:Escape"),
                           (310, "key:G"), (360, "observe"),
                           (365, "key:G"), (435, "observe")]
        pointers = []
        for frame, y in [(245, 211), (260, 141), (270, 201), (280, 261),
                         (290, 321), (300, 381), (320, 441), (330, 277),
                         (340, 344), (350, 477)]:
            pointers.extend(click(frame, y))
        states, _ = capture("shell-profile-create", 445, actions, pointers=pointers)
        assert states[360] == ("second", 1.0, 2, 0), states
        assert states[435][0] == "barrier", states
        profile_root = data / "NovelTea/org.noveltea.spatial-reference-g"
        default = profile_root / "profiles/default"
        other = profile_root / "profiles/other"
        registry_path = profile_root / "profiles.json"
        registry = json.loads(registry_path.read_text())
        assert registry["activeProfileId"] == "default", registry
        assert registry["profiles"]["other"] == "Alternate", registry
        settings = json.loads((default / "settings.json").read_text())
        assert settings["voiceLocale"] == "en", settings
        assert settings["volumes"]["music"] == .5 and settings["volumes"]["voice"] == .7, settings
        assert settings["autoAdvanceDelayMs"] == 250, settings
        assert settings["inputBindings"]["continue"]["keyboard"][0] == "g", settings
        assert json.loads((other / "profile.json").read_text())["seen"] == []
        assert json.loads((other / "settings.json").read_text()) != settings

        # Confirm a real in-game switch using the stock confirmation Layout.
        switch_actions = enter + [(150, "key:Escape"), (170, "observe")]
        _, pixels = capture("shell-profile-confirm", 180, switch_actions,
                            pointers=click(160, 411) + [(165, "move", 20, 20)])
        spans = []
        for y in range(160, 560):
            if color_pixels(pixels, (38, 50, 61), (450, y, 830, y + 1)) > 100:
                if not spans or y > spans[-1][-1] + 1:
                    spans.append([y])
                else:
                    spans[-1].append(y)
        assert len(spans) >= 2, ("No stock Profile switch confirmation controls", spans)
        confirm_y = (spans[0][0] + spans[0][-1]) // 2
        original = ((default / "profile.json").read_bytes(),
                    (default / "settings.json").read_bytes())
        capture("shell-profile-switch", 230, switch_actions + [(220, "observe")],
                pointers=click(160, 411) + click(195, confirm_y))
        assert json.loads(registry_path.read_text())["activeProfileId"] == "other"
        assert ((default / "profile.json").read_bytes(),
                (default / "settings.json").read_bytes()) == original
        isolated, _ = capture("shell-profile-isolated", 160, enter + [
            (25, "key:S"), (45, "observe"), (80, "observe"), (150, "observe")])
        assert isolated[45] == isolated[80] == ("first", 0.5, 1, 0), isolated
        assert json.loads((other / "profile.json").read_text())["seen"] == []
        print("Fixture G Profile shell: create, rename, confirmed switch, settings and "
              "physical input capture with independent progression passed.", flush=True)
        return

    if shell_only:
        # Keep the independent shell witness separate from the existing
        # five-launch profile witness and its registered time budget.
        hold = enter + [(25, "key-down:Left Ctrl"), (45, "observe"), (80, "observe"),
                        (100, "key-up:Left Ctrl"), (145, "key:H"), (150, "observe")]
        hidden, pixels = capture("hold-unseen-hidden", 160, hold)
        assert hidden[45][0] == hidden[80][0] == "first", hidden
        assert hidden[45][1] == hidden[80][1] < 1, hidden
        assert hidden[160] == ("first", 1.0, 1, 0), hidden
        assert color_pixels(pixels, RED, adv) == 0, "Hide UI left active icon pixels"
        assert color_pixels(pixels, GREEN, (400, 150, 800, 450)) >= 100, (
            "Hide UI incorrectly suppressed the World Stage")

        quick, _ = capture("quick-restore", 270, enter + [
            (150, "key:F5"), (155, "key:Space"), (230, "observe"),
            (235, "key:F9"), (245, "observe")])
        assert quick[230] == ("second", 1.0, 2, 0), quick
        assert quick[245][0] == "first" and quick[245][2] == 1, quick
        profile = data / "NovelTea/org.noveltea.spatial-reference-g/profiles/default"
        assert (profile / "saves/quicksave.ntsav").is_file()
        first_seen = {"kind": "dialogue-line", "recordId": "story", "segmentId": "first"}
        assert first_seen in json.loads((profile / "profile.json").read_text())["seen"]
        seen, _ = capture("hold-seen", 160, enter + [
            (25, "key-down:Left Ctrl"), (45, "observe"), (80, "key-up:Left Ctrl"),
            (150, "observe")])
        assert seen[45][0] == "second" and seen[160] == ("second", 1.0, 2, 0), seen

        # The first two lines have actual per-line rollback checkpoints in
        # this settled-Room Dialogue. Use the real shell Jump button, finding
        # its painted interior instead of dispatching a synthetic log input.
        # The Room description must finish revealing first. Its reveal is a checkpoint barrier,
        # and a Line that starts behind a barrier gets no checkpoint.
        settled = 100
        actions = enter[:2] + [(settled + frame, action) for frame, action in (
            (20, "inspect-feature:story:begin"), (150, "key:Space"), (235, "key:Space"),
            (310, "key:L"), (320, "observe"))]
        before_jump, pixels = capture("third-log", settled + 330, actions)
        assert before_jump[settled + 330] == ("barrier", 1.0, 3, 0), before_jump
        button = (38, 50, 61)
        spans = []
        for y in range(200, 450):
            if color_pixels(pixels, button, (350, y, 930, y + 1)) > 100:
                if not spans or y > spans[-1][-1] + 1:
                    spans.append([y])
                else:
                    spans[-1].append(y)
        assert spans, "No painted Text Log jump target in history panel"
        y = (spans[0][0] + spans[0][-1]) // 2
        jumped, _ = capture("jump", settled + 365, actions + [(settled + 350, "observe")],
                            pointers=[(settled + 335, "move", 640, y),
                                      (settled + 336, "down", 640, y),
                                      (settled + 337, "up", 640, y)])
        landed = jumped[settled + 350]
        assert landed[0] == "first" and landed[2] == 1, jumped

        # Auto-Advance uses the actual stock keyboard action. Its configured
        # delay is short here, so both the locked pause and next line are
        # observable in the same deterministic frame schedule.
        settings_path = profile / "settings.json"
        settings = json.loads(settings_path.read_text())
        settings["autoAdvanceDelayMs"] = 250
        settings_path.write_text(json.dumps(settings), encoding="utf-8")
        auto, _ = capture("auto", 240, enter + [(25, "key:A"), (45, "observe"),
                                                (80, "observe"), (150, "observe"),
                                                (230, "observe")])
        assert auto[45][0] == auto[80][0] == "first", auto
        assert auto[45][1] == auto[80][1] < 1, auto
        assert auto[150][0] == "second" and auto[230][0] == "barrier", auto
        print("Fixture G shell: physical Hold Skip, Hide UI, Quicksave/Load, "
              "TextLog jump and Auto-Advance passed.", flush=True)
        return

    skip_actions = enter + [(25, "key:S"), (45, "observe"), (80, "observe"),
                            (150, "observe")]
    unseen, pixels = capture("unseen", 160, skip_actions)
    assert unseen[45] == unseen[80] == ("first", 0.5, 1, 0), unseen
    assert unseen[160] == ("first", 1.0, 1, 0), unseen
    assert color_pixels(pixels, RED, adv) >= 100, "ActiveText icon not painted"
    profile_root = data / "NovelTea/org.noveltea.spatial-reference-g"
    profile = profile_root / "profiles/default"
    profile_path = profile / "profile.json"
    settings_path = profile / "settings.json"
    registry_path = profile_root / "profiles.json"
    initial = json.loads(profile_path.read_text())
    assert initial["seen"] == [], initial
    defaults = json.loads(settings_path.read_text())
    settings = {**defaults, "voiceLocale": "en", "autoAdvanceDelayMs": 250,
                "inputBindings": {"continue": {"keyboard": ["g"], "gamepad": None}},
                "volumes": {"ambience": 0.4, "master": 0.8, "music": 0.5,
                            "sfx": 0.6, "voice": 0.7}}
    settings_path.write_text(json.dumps(settings), encoding="utf-8")
    remap, pixels = capture("remap", 260, enter + [
        (150, "key:Return"), (151, "observe"), (155, "key:G"),
        (156, "observe"), (235, "observe")])
    assert remap[151] == ("first", 1.0, 1, 0), remap
    assert remap[156][0] == "second" and remap[235] == ("second", 1.0, 2, 0), remap
    assert color_pixels(pixels, RED, nvl) >= 64, "Retained Window icon not painted"
    assert color_pixels(pixels, GREEN, nvl) >= 100, "Current NVL icon not painted"
    state = json.loads(profile_path.read_text())
    first_seen = {"kind": "dialogue-line", "recordId": "story", "segmentId": "first"}
    assert state["seen"] == [first_seen], state
    assert json.loads(settings_path.read_text()) == settings
    seen, _ = capture("seen", 160, skip_actions)
    assert seen[45][0] == "second" and seen[160] == ("second", 1.0, 2, 0), seen
    log, pixels = capture("text-log", 260, enter + [
        (150, "key:G"), (240, "key:L"), (250, "observe")])
    assert log[260] == ("second", 1.0, 2, 0), log
    assert min(color_pixels(pixels, RED, history), color_pixels(pixels, GREEN, history)) >= 32, (
        "TextLog did not paint both sanitized history icons")

    # Activate an independently seeded Profile on the next actual launch.
    # No mutation of the original progression/settings is permitted.
    first_bytes = profile_path.read_bytes(), settings_path.read_bytes()
    registry = json.loads(registry_path.read_text())
    registry["profiles"]["other"] = "Other"
    registry["activeProfileId"] = "other"
    registry_path.write_text(json.dumps(registry), encoding="utf-8")
    other = profile_root / "profiles/other"
    other.mkdir()
    (other / "profile.json").write_text(json.dumps(initial), encoding="utf-8")
    (other / "settings.json").write_text(json.dumps(defaults), encoding="utf-8")
    isolated, _ = capture("other-profile", 160, skip_actions)
    assert isolated[45] == isolated[80] == ("first", 0.5, 1, 0), isolated
    assert json.loads((other / "profile.json").read_text())["seen"] == []
    assert (profile_path.read_bytes(), settings_path.read_bytes()) == first_bytes
    assert json.loads((other / "settings.json").read_text()) == defaults
    print("Fixture G player: actual ADV/NVL/TextLog icon pixels, physical remap, "
          "seen-only locked-pause Skip and persisted Profile isolation passed.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("--player", type=Path, help="Run the packaged Debug player witness instead")
    parser.add_argument("--player-shell", action="store_true", help="Run extended shell inputs")
    parser.add_argument("--player-profile-shell", action="store_true",
                        help="Run authored profile and preferences shell inputs")
    parser.add_argument("--player-invariance", action="store_true",
                        help="Run pause clock and recorded semantic replay witnesses")
    parser.add_argument("--player-speech-pixels", action="store_true",
                        help="Run actual Voice-driven Stage and Character pixel witnesses")
    parser.add_argument("--audio-host", type=Path, help="Run the authored package PCM witness")
    parser.add_argument("--web-icon-package", type=Path,
                        help="Export a startup projection of the same Fixture G icon surfaces")
    parser.add_argument("--compiler-identity", help="Configured CTest compiler identity")
    args = parser.parse_args()
    if args.compiler_identity == "":
        print("SKIP: native compiler identity is not sealed for this build.")
        sys.exit(77)
    cli, source = args.cli.resolve(), args.source.resolve()
    fixture = source / "tests/projects/spatial-reference-g"
    with tempfile.TemporaryDirectory(prefix="nt-reference-g-") as temp:
        root = Path(temp) / "project"
        shutil.copytree(fixture, root, ignore=shutil.ignore_patterns(".noveltea"))
        before = authored_files(root)
        env = {**os.environ, "NOVELTEA_NO_DAEMON": "1", "LIBGL_ALWAYS_SOFTWARE": "1"}

        def invoke(*command, **kwargs):
            process = subprocess.run(
                [str(cli), "--no-daemon", "--json", "--project", str(root),
                 *map(str, command)], env=env, capture_output=True, text=True,
                timeout=120, **kwargs)
            assert process.returncode == 0 and not process.stderr, (
                command, process.returncode, process.stdout[-10000:], process.stderr)
            response = json.loads(process.stdout)
            assert response["success"] and response["exitCode"] == 0, response
            return response

        assert not invoke("validate")["diagnostics"]
        assert invoke("fmt", "--check", "--strip-defaults")["changed"] == 0
        assert invoke("fmt", "--strip-defaults")["changed"] == 0
        assert authored_files(root) == before, "Canonical fixture changed under fmt"

        if args.web_icon_package:
            # Only alter the disposable startup route. Use the same authored
            # Canvas/World Stages and Dialogue text as the native witness.
            # The browser does not need tooling-only navigation injection.
            manifest = root / "project.yaml"
            startup = manifest.read_text(encoding="utf-8")
            assert startup.endswith("entrypoint:\n  kind: room\n  id: hall\n")
            manifest.write_text(startup.removesuffix("  id: hall\n") +
                                "  id: web-icons\n", encoding="utf-8")
            (root / "records/rooms/web-icons.yaml").write_text(
                "id: web-icons\nlabel: Web icon witness\ndata:\n"
                "  displayName: Web icon witness\n"
                "  description: Canvas, World and Dialogue icons.\n"
                "  stages:\n    - {slotId: world, stage: world}\n"
                "    - {slotId: canvas, stage: canvas}\n"
                "  lifecycle:\n    afterEnter:\n      - id: begin\n"
                "        kind: call-dialogue\n        dialogue: story\n",
                encoding="utf-8")
            invoke("fmt", "--strip-defaults")
            diagnostics = invoke("validate")["diagnostics"]
            assert not diagnostics, diagnostics
            invoke("package", "export", "--output", args.web_icon_package.resolve())
            return

        if args.player:
            player_witness(args.player.resolve(), Path(temp), invoke, args.player_shell,
                           args.player_profile_shell, args.player_invariance,
                           args.player_speech_pixels)
            assert authored_files(root) == before, "Player witness mutated authored source"
            return
        if args.audio_host:
            package = Path(temp) / "fixture.ntpkg"
            invoke("package", "export", "--output", package)
            extracted = Path(temp) / "package"
            with zipfile.ZipFile(package) as archive:
                archive.extractall(extracted)
            process = subprocess.run(
                [str(args.audio_host.resolve()), "[.fixture-g]"],
                env={**env, "NOVELTEA_FIXTURE_G_PACKAGE_ROOT": str(extracted)},
                timeout=90, check=True)
            assert authored_files(root) == before, "PCM witness mutated authored source"
            return

        first = invoke("test", "run", "player-loop")["native"]["report"]
        assert first["passed"], first
        second = invoke("test", "run", "player-loop")["native"]["report"]
        assert first == second, "Identical authored player-loop replay diverged"
        assert all(step["handled"] and not step["diagnostics"] for step in first["steps"])
        assert sum(step.get("stepsApplied", 0) for step in first["steps"]) == 2
        ui = invoke("test", "run", "dialogue-window-ui")["native"]["report"]
        assert ui["passed"], ui
        print("Fixture G: canonical fmt, deterministic semantic replay, Profile progress, "
              "Quicksave, Rollback/Rollforward and owner-scoped audio passed.", flush=True)

        output = Path(temp) / "frame.png"

        def frame(kind, id_, time, *extra):
            invoke("render", kind, id_, "--output", output, "--backend", "software",
                   "--width", "640", "--time-ms", time, *extra)
            width, height, rgba = decode_png(output)
            assert width == 640 and height > 0
            return rgba

        for stage, color in (("canvas", RED), ("world", GREEN)):
            hidden, partial, full, repeated = (
                frame("stage", stage, time) for time in (0, 500, 1000, 500))
            assert partial == repeated, (stage, "scrub replay diverged")
            positions = [i for i in range(0, len(full), 4)
                         if full[i:i + 3] == bytes(color) and full[i + 3] == 255]
            assert len(positions) >= 100, (stage, "full icon not drawn", len(positions))
            assert all(hidden[i:i + 3] != full[i:i + 3] for i in positions), (
                stage, "unrevealed icon visible")
            fractional = sum(hidden[i:i + 3] != partial[i:i + 3] != full[i:i + 3]
                             for i in positions)
            assert fractional >= len(positions) // 2, (
                stage, "missing fractional reveal", fractional, len(positions))

        sample = frame("text-style", "icon", 1000, "--sample", "[icon=red]")
        assert sum(sample[i:i + 3] == bytes(RED) for i in range(0, len(sample), 4)) >= 100
        assert authored_files(root) == before, "Test/render mutated authored source"
        print("Fixture G: Canvas, World and Text Style icon pixels and random-access scrub passed.",
              flush=True)

        # Only mutate the disposable copy after the read-only witnesses. A
        # structured Text identity must survive both owner renames, and the
        # generated mapping must already be canonical without a repair pass.
        messages = root / "i18n/messages.yaml"
        invoke("entity", "rename", "stages", "canvas", "canvas-renamed")
        assert invoke("fmt", "--check", "--strip-defaults")["changed"] == 0
        identity = re.search(
            r'"/stages/canvas-renamed/data/nodes/@caption/text/content": "([^"]+)"',
            messages.read_text(encoding="utf-8"))
        assert identity, "Stage rename did not preserve its derived Text identity"
        invoke("entity", "rename", "stages", "canvas-renamed", "canvas")
        assert invoke("fmt", "--check", "--strip-defaults")["changed"] == 0
        assert f'"/stages/canvas/data/nodes/@caption/text/content": "{identity[1]}"' in (
            messages.read_text(encoding="utf-8"))
        assert (root / "records/rooms/hall.yaml").read_bytes() == (
            fixture / "records/rooms/hall.yaml").read_bytes()
        assert not invoke("validate")["diagnostics"]
        print("Fixture G: canonical structured Text identity and bare reference rename passed.",
              flush=True)


if __name__ == "__main__":
    main()
