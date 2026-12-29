#!/usr/bin/env python3
"""Package, play, and inspect the authored spatial reference scenes."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import zipfile


ROOT = Path(__file__).resolve().parents[1]
COLORS = {
    "red": (224, 32, 32),
    "green": (32, 224, 32),
    "blue": (32, 32, 224),
    "white": (240, 240, 240),
}

POINTERS = {
    "f-runtime-ui": [(45, "move", 500, 333), (46, "down", 500, 333), (47, "up", 500, 333),
                     (65, "move", 500, 333), (66, "down", 500, 333), (67, "up", 500, 333),
                     (85, "move", 400, 240), (86, "down", 400, 240), (87, "up", 400, 240)],
    "f-replay": [(30, "move", 1132, 90), (31, "down", 1132, 90), (32, "up", 1132, 90),
                 (47, "move", 640, 648), (48, "down", 640, 648), (49, "up", 640, 648),
                 (75, "move", 640, 360), (76, "down", 640, 360), (77, "up", 640, 360)],
    "f-extended": [(30, "down", 1132, 90), (31, "up", 1132, 90),
                   (85, "down", 160, 90), (86, "up", 160, 90),
                   (102, "down", 1132, 90), (103, "up", 1132, 90),
                   (110, "down", 1132, 90), (111, "up", 1132, 90),
                   (145, "down", 160, 90), (146, "up", 160, 90),
                   (212, "down", 160, 90), (213, "up", 160, 90)],
    "f": [(30, "move", 1132, 90), (31, "down", 1132, 90), (32, "up", 1132, 90),
          (40, "move", 970, 15), (41, "down", 970, 15), (42, "up", 970, 15),
          (85, "move", 1132, 90), (86, "down", 1132, 90), (87, "up", 1132, 90),
          (135, "move", 640, 360), (136, "down", 640, 360), (137, "up", 640, 360),
          (215, "move", 640, 360), (216, "down", 640, 360), (217, "up", 640, 360)],
    "e-leases": [(50, "down", 80, 500), (51, "up", 80, 500)],
    "e-click-replay": [(45, "move", 1270, 360), (81, "down", 931, 300),
                       (82, "up", 931, 300), (115, "move", 0, 360)],
    "e-hover": [(80, "move", 480, 200)],
    "e-picking": [(32, "move", 570, 360), (33, "down", 570, 360), (34, "up", 570, 360),
                  (47, "move", 768, 360), (48, "down", 768, 360), (49, "up", 768, 360),
                  (65, "down", 80, 500), (66, "up", 80, 500),
                  (83, "move", 704, 360), (84, "down", 704, 360), (85, "up", 704, 360),
                  (93, "move", 640, 360), (94, "down", 640, 360), (95, "up", 640, 360)],
    "e-navigate": [(80, "move", 700, 200), (81, "down", 700, 200),
                   (82, "up", 700, 200)],
    "e-mask-gap": [(80, "move", 590, 200), (81, "down", 590, 200),
                   (82, "up", 590, 200)],
    # Skip through the ordinary host input router, which completes the
    # presentation operation before delivering its typed runtime completion.
    "e-transitions": [(frame + offset, action, 80, 500)
                      for frame in (25, 65, 110, 130, 155)
                      for offset, action in ((0, "down"), (1, "up"))],
    "e-continuity": [(frame + offset, action, 80, 500)
                     for frame in (35,)
                     for offset, action in ((0, "down"), (1, "up"))],
    "e-track-pause": [(25, "down", 80, 500), (26, "up", 80, 500)],
    "e-drop": [(frame + offset, action, 80, 500)
               for frame in (25, 65)
               for offset, action in ((0, "down"), (1, "up"))],
    "e-rollback": [(frame + offset, action, 80, 500)
                   for frame in (35,)
                   for offset, action in ((0, "down"), (1, "up"))],
    "d-dialogue": [(10, "move", 320, 662), (11, "down", 320, 662),
                   (12, "up", 320, 662), (16, "down", 320, 662), (17, "up", 320, 662)],
    "d-portrait": [(20, "move", 380, 662), (21, "down", 380, 662), (22, "up", 380, 662),
                   (35, "down", 380, 662), (36, "up", 380, 662)],
    "d-portrait-replay": [(20, "move", 380, 662), (21, "down", 380, 662),
                          (22, "up", 380, 662), (33, "move", 20, 20)],
    "a-click": [(80, "move", 565, 175), (81, "down", 565, 175), (82, "up", 565, 175)],
    "b-hover": [(80, "move", 870, 165)],
    "b-click": [(80, "move", 870, 165), (81, "down", 870, 165), (82, "up", 870, 165)],
    "b-leave": [(80, "move", 870, 165), (81, "down", 870, 165), (82, "up", 870, 165),
                (100, "move", 640, 600)],
    "b-front": [(80, "move", 840, 360), (81, "down", 840, 360), (82, "up", 840, 360)],
    "b-occluded": [(80, "move", 490, 360), (81, "down", 490, 360), (82, "up", 490, 360)],
    "c-reactive": [(80, "move", 1270, 360)],
    "c-reactive-click": [(80, "move", 1270, 360), (110, "down", 360, 120),
                         (111, "up", 360, 120)],
    "c-reactive-neutral": [(80, "move", 1270, 360), (110, "down", 360, 120),
                           (111, "up", 360, 120)],
    "c-signals-left": [(105, "move", 365, 120), (106, "down", 365, 120),
                       (107, "up", 365, 120)],
    "c-signals-right": [(105, "move", 795, 120), (106, "down", 795, 120),
                        (107, "up", 795, 120)],
    "c-skip": [(60, "down", 1000, 500), (61, "up", 1000, 500)],
    "c-skip-transient": [(60, "down", 1000, 500), (61, "up", 1000, 500)],
    "c-clocks": [(31, "move", 1270, 360)],
    "c-signals": [(19, "move", 195, 120), (20, "down", 195, 120),
                  (21, "up", 195, 120), (98, "move", 790, 120),
                  (99, "down", 790, 120), (100, "up", 790, 120)],
    "c-signals-skip": [(19, "move", 195, 120), (20, "down", 195, 120),
                       (21, "up", 195, 120), (32, "down", 1000, 500),
                       (33, "up", 1000, 500), (98, "move", 790, 120),
                       (99, "down", 790, 120), (100, "up", 790, 120)],
    "c-signals-restore": [(19, "move", 195, 120), (20, "down", 195, 120),
                          (21, "up", 195, 120),
                          (130, "move", 770, 120), (131, "down", 770, 120),
                          (132, "up", 770, 120)],
    "c-signals-replacement": [(19, "move", 195, 120), (20, "down", 195, 120),
                              (21, "up", 195, 120)],
    "c-reactive-replay": [(80, "move", 1270, 360), (110, "down", 360, 120),
                          (111, "up", 360, 120), (130, "move", 0, 360)],
}
# Debug-player input schedule: each position goes through the normal queued
# Stage transform command, not a renderer-side override.
POSITIONS = {
    "e-scenes": [(18, "mansion-floor", "kitchen-box", -2, 0.5, 0)],
    "e-rollback": [(18, "mansion-floor", "kitchen-box", -2, 0.5, 0)],
    "e-drop": [(15, "mansion-floor", "kitchen-box", -2, 0.5, 0)],
    "e-continuity": [(18, "mansion-floor", "kitchen-box", -2, 0.5, 0),
                     (105, "mansion-floor", "kitchen-box", -2, 0.5, 0)],
    "a-dolly": [(80 + i, "layered", "camera", 6 * i, 0, 0) for i in range(1, 21)],
    "b-cross": [(80 + i, "world", "billboard-behind", -1, 0, -1.5 + 0.15 * i)
                for i in range(1, 21)],
}
POSITIONS["b-cross-staged"] = POSITIONS["b-cross"]
PHASE1_VARIANTS = ("a", "a-pan", "a-click", "a-dolly", "b", "b-staged", "b-hover",
            "b-click", "b-leave", "b-front", "b-occluded", "b-cross", "b-cross-staged")
C_VARIANTS = ("c-base", "c-scene-override", "c-scene-restore", "c-additive-move",
              "c-skip", "c-reactive", "c-reactive-click", "c-reactive-neutral",
              "c-signals-left", "c-signals-right", "c-skip-transient", "c-clocks", "c-signals",
              "c-signals-skip", "c-signals-restore", "c-signals-replacement",
              "c-reactive-replay", "c-additive-rollback")
VARIANTS = PHASE1_VARIANTS + C_VARIANTS
D_VARIANTS = ("d", "d-world", "d-dialogue", "d-perf", "d-portrait", "d-textures",
              "d-portrait-replay")
E_VARIANTS = ("e", "e-navigate", "e-mask-gap", "e-transitions", "e-continuity", "e-drop",
              "e-rollback", "e-scenes", "e-track-pause", "e-picking", "e-cast",
              "e-click-replay", "e-hover", "e-leases", "e-relocation-aspects", "e-wipe-pixels")
F_VARIANTS = ("f", "f-extended", "f-replay", "f-runtime-ui")
ACTIONS = {
    "f-runtime-ui": [(10, "continue"), (20, "navigate:ui-probe"), (30, "continue"),
                     (35, "inspect-feature:ui-probe:cover"), (55, "save"),
                     (75, "save-slot:2"), (95, "save-slot:3")],
    "f-replay": [(1, "rate-30"), (10, "continue"), (20, "save"),
                 (22, "record-begin"), (40, "key:r"), (46, "capture-signal"),
                 (55, "inspect-feature:hall:start-activity"),
                 (70, "observe-stages"), (90, "record-capture"), (95, "save-slot:2"),
                 (100, "load"), (101, "rate-120"), (180, "continue"),
                 (240, "replay-begin"), (245, "replay-batches"), (250, "replay-signal"),
                 (260, "inspect-feature:hall:start-activity"),
                 (320, "observe-stages"), (330, "replay-activity"),
                 (360, "save-slot:3"), (370, "observe-stages")],
    "f-extended": [(10, "continue"), (20, "observe-stages"),
                   (40, "key:m"), (55, "observe-stages"), (60, "save"),
                   (65, "load"), (75, "continue"), (80, "observe-stages"), (82, "save-slot:5"),
                   (95, "key:u"), (100, "observe-stages"), (105, "key:f"),
                   (114, "key:r"), (118, "observe"), (120, "save-slot:2"),
                   (125, "inspect-feature:hall:start-activity"),
                   (140, "observe-stages"), (150, "skip-blocked"), (155, "observe-stages"),
                   (160, "key:Escape"), (175, "save-slot:3"),
                   (185, "load-slot:2"), (195, "continue"),
                   (200, "inspect-feature:hall:start-activity"), (210, "observe-stages"), (220, "key:b"),
                   (235, "observe-stages"), (245, "save-slot:4")],
    "f": [(10, "continue"), (20, "observe-stages"), (36, "save-slot:3"),
          (50, "save"), (55, "navigate:gallery"), (65, "continue"),
          (75, "observe-stages"), (90, "navigate:hall"), (96, "continue"),
          (110, "inspect-feature:hall:start-activity"), (130, "observe-stages"),
          (132, "save-slot:4"), (133, "autosave"), (155, "observe-stages"),
          (170, "save-slot:2"), (180, "load-slot:4"), (210, "observe-stages"),
          (235, "observe-stages"), (245, "save-slot:5")],
    "e-wipe-pixels": [(5, "navigate:kitchen"), (15, "continue"), (25, "navigate:wipe"),
                      (29, "observe-resources"), (47, "observe-resources"),
                      (64, "observe-resources"), (95, "continue"), (99, "observe")],
    "e-relocation-aspects": [(5, "navigate:kitchen"), (15, "continue"), (20, "save"),
                             (25, "inspect-feature:kitchen:relocate"),
                             (35, "inspect-feature:kitchen:verify-relocation"),
                             (40, "save-slot:2"), (45, "load"), (55, "continue"),
                             (60, "inspect-feature:kitchen:relocate"),
                             (70, "inspect-feature:kitchen:verify-relocation"),
                             (80, "save-slot:3")],
    "e-leases": [(5, "navigate:kitchen"), (15, "continue"), (20, "save"),
                 (22, "observe-resources"), (25, "navigate:wipe"),
                 (35, "observe-resources"), (45, "observe-resources"),
                 (60, "continue"), (65, "observe-resources"), (68, "save-slot:2"),
                 (70, "navigate:kitchen"), (75, "observe-resources"),
                 (80, "load"), (90, "continue"), (95, "observe-resources"),
                 (100, "save-slot:3"), (105, "navigate:wipe"),
                 (115, "observe-resources"), (150, "observe-resources"),
                 (175, "continue"), (180, "observe-resources"), (185, "save-slot:4")],
    "e-click-replay": [(70, "save"), (95, "continue"), (100, "save-slot:2"),
                       (105, "load"), (110, "continue"), (120, "navigate:kitchen"),
                       (135, "continue"), (145, "save-slot:3")],
    "e-hover": [(119, "observe")],
    "e-picking": [(5, "navigate:kitchen"), (15, "continue"), (40, "save"),
                  (55, "save-slot:2"), (60, "navigate:dining"), (75, "continue"),
                  (80, "save-slot:3"), (90, "save-slot:4"), (103, "save-slot:5"),
                  (110, "load-slot:3"), (120, "continue"),
                  (130, "inspect-feature:dining:table"), (140, "save-slot:6")],
    "e-cast": [(60, "inspect-feature:vn:hide-guide"), (100, "inspect-feature:vn:show-guide")],
    "e": [(119, "observe")],
    "e-navigate": [(119, "observe")],
    "e-mask-gap": [(119, "observe")],
    "e-track-pause": [(5, "navigate:kitchen"), (15, "continue"), (20, "navigate:dining"),
                      (35, "continue"), (40, "observe"), (45, "navigate:kitchen"),
                      (60, "pause"), (62, "observe"), (75, "observe"), (90, "resume"),
                      (100, "observe"), (140, "observe"), (145, "continue"), (150, "observe")],
    "e-scenes": [(5, "navigate:kitchen"), (15, "continue"), (22, "observe-stages"),
                 (25, "inspect-feature:kitchen:inherited"), (45, "observe-stages"),
                 (50, "skip"), (60, "observe-stages"),
                 (65, "inspect-feature:kitchen:staged"), (70, "observe-stages"),
                 (75, "skip"), (85, "observe-stages"),
                 (90, "inspect-feature:kitchen:blank"), (95, "observe-stages"),
                 (100, "skip"), (110, "observe-stages")],
    "e-rollback": [(5, "navigate:kitchen"), (15, "continue"), (23, "observe-stages"),
                   (25, "save"), (30, "navigate:dining"), (45, "continue"),
                   (50, "observe-stages"), (52, "save-slot:2"),
                   (55, "inspect-feature:dining:table"), (60, "observe-stages"),
                   (62, "save-slot:3"), (65, "load-slot:2"), (75, "continue"),
                   (80, "observe-stages"), (82, "save-slot:4"),
                   (85, "inspect-feature:dining:table"), (90, "observe-stages"),
                   (92, "save-slot:5"), (95, "load"), (105, "continue"),
                   (110, "observe-stages"), (112, "save-slot:6")],
    "e-drop": [(5, "navigate:kitchen"), (20, "navigate:dining"),
               (35, "continue"), (38, "observe-stages"),
               (40, "inspect-feature:dining:table"), (45, "observe-stages"),
               (50, "save"), (60, "navigate:kitchen"), (75, "continue"),
               (80, "observe-stages"), (85, "load"), (95, "continue"),
               (100, "observe-stages"), (105, "save-slot:2")],
    "e-continuity": [
        (5, "navigate:kitchen"), (15, "observe-stages"), (22, "observe-stages"),
        (30, "navigate:dining"), (45, "continue"), (50, "observe-stages"),
        (52, "save"), (55, "navigate:reenter"), (65, "observe-stages"),
        (70, "navigate:inherit"), (80, "observe-stages"),
        (85, "navigate:kitchen"), (95, "observe-stages"),
        (98, "navigate:reset"), (103, "observe-stages"), (109, "observe-stages"),
        (115, "navigate:garden"), (125, "observe-stages"),
        (130, "navigate:kitchen"), (140, "observe-stages"),
        (145, "load"), (155, "continue"), (160, "observe-stages"),
    ],
    "e-transitions": [(5, "navigate:kitchen"), (20, "navigate:dining"),
                      (24, "observe"), (35, "continue"), (40, "observe"), (45, "save"),
                      (60, "navigate:kitchen"), (64, "observe"), (75, "continue"), (80, "observe"),
                      (85, "load"), (95, "continue"), (100, "observe"), (105, "navigate:kitchen"),
                      (109, "observe"), (125, "navigate:wipe"), (129, "observe"),
                      (140, "continue"), (145, "observe"), (150, "navigate:garden"), (154, "observe"),
                      (165, "continue"), (170, "observe")],
    "d-dialogue": [(9, "observe"), (13, "observe"), (18, "observe"),
                   (20, "pause"), (21, "observe"), (59, "observe"), (60, "resume"),
                   (61, "observe"), (65, "save"), (70, "load"), (71, "observe"),
                   (75, "skip"), (76, "observe")],
    "d-portrait": [(19, "observe"), (25, "observe"), (30, "save"), (38, "observe"),
                   (98, "observe"), (100, "load"), (101, "observe"), (145, "observe"),
                   (175, "observe"), (220, "observe")],
    # Save the page-0 side of the boundary. Record the actual resolved
    # page-1 advance from the only click, then load and replay without input
    # coordinates or the original elapsed lock time.
    "d-portrait-replay": [(19, "save"), (20, "capture-dialogue-advance"),
                          (25, "observe"), (30, "load"), (31, "observe"),
                          (35, "replay-dialogue-advance"), (36, "observe"),
                          (80, "observe"), (110, "observe"), (175, "observe")],
    "c-scene-restore": [(65, "save"), (80, "load"), (81, "observe")],
    "c-additive-move": [(10, "observe"), (35, "observe"), (50, "observe")],
    "c-skip": [(50, "observe"), (65, "observe")],
    "c-skip-transient": [(50, "observe"), (65, "observe")],
    "c-clocks": [(30, "pause"), (90, "resume")],
    "c-signals": [(18, "observe"), (25, "observe"), (35, "save"),
                  (36, "autosave"), (45, "observe"), (75, "observe"), (101, "observe")],
    "c-signals-skip": [(18, "observe"), (25, "observe"), (35, "observe"), (101, "observe")],
    "c-signals-restore": [(18, "capture-signal"), (35, "save"), (45, "observe"), (50, "load"),
                          (51, "observe"), (57, "replay-signal"), (65, "observe"), (85, "observe"), (112, "observe"),
                          (133, "observe")],
    "c-signals-replacement": [(18, "observe"), (25, "observe"), (45, "observe"),
                              (75, "observe"), (110, "observe")],
    "c-reactive-replay": [(100, "save"), (100, "capture-signal"), (112, "observe"),
                          (125, "load"), (126, "observe"), (150, "replay-signal")],
    "c-additive-rollback": [(20, "save"), (60, "load"), (61, "observe"),
                            (90, "observe")],
    "c-reactive-click": [(112, "observe")],
    "c-reactive-neutral": [(112, "observe")],
    "c-signals-left": [(108, "observe")],
    "c-signals-right": [(108, "observe")],
}
CAPTURE_FRAMES = {
    "f-runtime-ui": (110,),
    "f-replay": (385,),
    "f-extended": (260,),
    "f": (260,),
    "e-wipe-pixels": (22, 30, 48, 65, 100),
    "e-leases": (190,),
    "e-click-replay": (79, 160),
    "e-picking": (150,),
    "e-cast": (55, 95, 125),
    "e-track-pause": (65, 80, 105, 155),
    "e-scenes": (120,),
    "e-transitions": (180,),
    "e-continuity": (170,),
    "e-drop": (120,),
    "e-rollback": (120,),
    "d-dialogue": (95,),
    "d-portrait": (240,),
    "d-portrait-replay": (240,),
    "c-additive-move": (20, 60, 120),
    "c-skip": (80,),
    "c-skip-transient": (80,),
    "c-clocks": (29, 89, 91, 120),
    "c-signals-restore": (150,),
    "c-reactive-replay": (109, 127, 149, 160),
    "c-additive-rollback": (62, 120),
}


def author_stagger_workload(source):
    """Derive a pure Canvas workload from Fixture C's Project scaffold."""
    records = source / "records"
    # No World3D, Scene, or Material overhead in this bounded motion workload.
    for folder in ("stages", "compositions", "motion-tracks", "scenes", "materials", "rooms"):
        shutil.rmtree(records / folder)
    (records / "stages").mkdir()
    (records / "motion-tracks").mkdir()
    (records / "rooms").mkdir()
    (records / "rooms/hall.yaml").write_text(
        'id: hall\nlabel: Stagger workload\ndata:\n  displayName: Stagger workload\n'
        '  stages: [{slotId: foreground, stage: foreground}]\n')
    node_ids = [f"marker-{index}" for index in range(64)]
    nodes = "".join(
        f'        - id: {node_id}\n'
        f'          transform: {{position: [{(index % 8) * 230 + 40}, '
        f'{(index // 8) * 125 + 60}, 0]}}\n'
        '          bounds: {x: -15, "y": -15, width: 30, height: 30}\n'
        '          visual: {kind: image, image: white}\n'
        for index, node_id in enumerate(node_ids)
    )
    (records / "stages/foreground.yaml").write_text(
        'id: foreground\nlabel: Stagger workload\ndata:\n  space: canvas-2d\n'
        '  nodes:\n'
        '    - id: camera\n      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}\n'
        '    - id: grid\n      motion:\n        - id: grid-stagger\n          track: {kind: record, track: grid-stagger}\n      children:\n' + nodes)
    targets = ", ".join(f"[{node_id}]" for node_id in node_ids)
    (records / "motion-tracks/grid-stagger.yaml").write_text(
        'id: grid-stagger\nlabel: Grid stagger\ndata:\n  durationMs: 1630\n'
        '  loop: ping-pong\n  blend: additive\n'
        '  markers:\n    - {timeMs: 500, name: quarter}\n'
        '    - {timeMs: 1000, name: midpoint}\n'
        '  root:\n    type: stagger\n    durationMs: 1630\n    stepMs: 10\n'
        f'    targets: [{targets}]\n'
        '    children:\n      - type: keyframes\n        durationMs: 1000\n'
        '        target: self\n        property: position\n        frames:\n'
        '          - {timeMs: 0, value: [0, 0, 0]}\n'
        '          - {timeMs: 1000, value: [120, 0, 0]}\n')


def package(output, cli, variant):
    directory = output / variant
    directory.mkdir(parents=True, exist_ok=False)
    source = directory / "source"
    family = variant.split("-")[0]
    shutil.copytree(ROOT / "tests/projects" / f"spatial-reference-{family}", source,
                    ignore=shutil.ignore_patterns(".noveltea"))
    if variant == "c-motion-perf":
        author_stagger_workload(source)
    if variant in ("d-world", "d-dialogue", "d-perf", "d-portrait", "d-textures", "d-portrait-replay"):
        manifest_path = source / "project.yaml"
        manifest = manifest_path.read_text()
        entrypoint = "entrypoint:\n  kind: room\n  id: hall\n"
        if manifest.count(entrypoint) != 1:
            raise RuntimeError("Fixture D entrypoint changed")
        room = {"d-world": "world", "d-dialogue": "dialogue", "d-perf": "performance",
                "d-portrait": "portrait", "d-textures": "textures",
                "d-portrait-replay": "portrait"}[variant]
        if variant in ("d-portrait", "d-portrait-replay"):
            hud = 'dialogue: {$ref: {collection: layouts, id: nvl}}'
            if manifest.count(hud) != 1:
                raise RuntimeError("Fixture D Dialogue Layout selection changed")
            manifest = manifest.replace(hud, hud.replace("id: nvl", "id: portrait"))
        manifest_path.write_text(manifest.replace(entrypoint, f"entrypoint:\n  kind: room\n  id: {room}\n"))
    if variant == "c-reactive-neutral":
        tile = source / "records/compositions/tile.yaml"
        original = tile.read_text()
        start = original.index("      reactiveDrivers:")
        end = original.index("      children:", start)
        tile.write_text(original[:start] + original[end:])
    if variant == "c-skip-transient":
        scene = source / "records/scenes/additive.yaml"
        scene.write_text(scene.read_text().replace("persistence: commit", "persistence: transient"))
    if variant == "c-signals-replacement":
        scene = source / "records/scenes/signals.yaml"
        original = scene.read_text()
        cue = original[original.index("    - id: cue\n"):original.index("    - id: marker-one\n")]
        replacement = cue.replace("id: cue\n", "id: replacement\n", 1).replace(
            "Start finite markers", "Replace after first marker").replace(
            "        click-left\n", "        marker-one\n").replace("id: signal-cue", "id: signal-replacement")
        track = source / "records/motion-tracks/scene-move.yaml"
        (track.parent / "signal-replacement.yaml").write_text(
            track.read_text().replace("id: scene-move", "id: signal-replacement")
            .replace("Scene-only move", "Distinct replacement endpoint").replace("            360,", "            540,"))
        # The next wait must arm after replacement, so an uncrossed marker
        # from the original operation would incorrectly advance this wait.
        tail = original.index("    - id: marker-two\n")
        scene.write_text(original[:tail] + replacement +
                         original[tail:].replace("        marker-one\n", "        replacement\n", 1))
    if variant in ("b-motion", "b-motion-perf"):
        # A certification-only derived Project: the exact same authored track
        # is used by a Stage node and a mounted Composition node. No synthetic
        # renderer override or second, handcrafted compiled representation.
        (source / "records/stages/foreground.yaml").write_text(
            'id: foreground\nlabel: Foreground\ndata:\n  space: canvas-2d\n'
            '  nodes:\n'
            '    - id: camera\n      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}\n'
            '    - id: marker\n      bounds: {x: -40, "y": -40, width: 80, height: 80}\n'
            '      visual: {kind: image, image: white}\n      motion:\n        - id: drift\n          track: {kind: record, track: drift}\n'
            '    - id: mount\n      transform: {position: [0, 400, 0]}\n      composition: panel\n'
            '  outputs:\n    - camera: {compositionInstances: [], terminal: [camera]}\n'
            '      target: {kind: viewport, admitsInput: false}\n')
        compositions = source / "records/compositions"
        compositions.mkdir(exist_ok=True)
        (compositions / "panel.yaml").write_text(
            'id: panel\nlabel: Panel\ndata:\n  nodes:\n'
            '    - id: marker\n      bounds: {x: -40, "y": -40, width: 80, height: 80}\n'
            '      visual: {kind: image, image: white}\n      motion:\n        - id: drift\n          track: {kind: record, track: drift}\n')
        tracks = source / "records/motion-tracks"
        tracks.mkdir(exist_ok=True)
        (tracks / "drift.yaml").write_text(
            'id: drift\nlabel: Drift\ndata:\n  durationMs: 1000\n  loop: once\n'
            '  root:\n    type: keyframes\n    durationMs: 1000\n'
            '    target: self\n    property: position\n    frames:\n'
            '      - {timeMs: 0, value: [300, 200, 0]}\n'
            '      - {timeMs: 1000, value: [1500, 200, 0]}\n')
        if variant == "b-motion-perf":
            # Keep 64 shared-track instances active for every sampled frame,
            # with nonoverlapping screen cells rather than a held endpoint.
            stage = source / "records/stages/foreground.yaml"
            text = stage.read_text()
            start = text.index('    - id: marker\n')
            end = text.index('  outputs:\n', start)
            mounts = ''.join(
                f'    - id: mount-{index}\n'
                f'      transform: {{position: [{(index % 8) * 230}, {(index // 8) * 125}, 0]}}\n'
                '      composition: panel\n'
                for index in range(64)
            )
            stage.write_text(text[:start] + mounts + text[end:])
            panel = compositions / "panel.yaml"
            panel.write_text(panel.read_text().replace(
                'x: -40, "y": -40, width: 80, height: 80',
                'x: -15, "y": -15, width: 30, height: 30'))
            drift = tracks / "drift.yaml"
            drift.write_text(drift.read_text().replace('loop: once', 'loop: ping-pong')
                             .replace('[300, 200, 0]', '[40, 60, 0]')
                             .replace('[1500, 200, 0]', '[160, 60, 0]'))
    if variant in ("a-pan", "b-staged", "b-cross-staged", "c-scene-override",
                   "c-scene-restore", "c-additive-move", "c-skip", "c-skip-transient", "c-clocks",
                   "c-signals", "c-signals-skip", "c-signals-restore", "c-signals-replacement",
                   "c-additive-rollback"):
        manifest_path = source / "project.yaml"
        manifest = manifest_path.read_text()
        entrypoint = "entrypoint:\n  kind: room\n  id: hall\n"
        if manifest.count(entrypoint) != 1:
            raise RuntimeError("Unexpected authored default entrypoint")
        alternate = ("entrypoint:\n  kind: room\n  id: hall-pan\n"
                     if variant == "a-pan" else
                     "entrypoint:\n  kind: scene\n  id: override\n"
                     if variant in ("c-scene-override", "c-scene-restore") else
                     "entrypoint:\n  kind: scene\n  id: additive\n"
                     if variant in ("c-additive-move", "c-skip", "c-skip-transient", "c-additive-rollback") else
                     "entrypoint:\n  kind: room\n  id: clock-hall\n"
                     if variant == "c-clocks" else
                     "entrypoint:\n  kind: room\n  id: signal-hall\n"
                     if variant.startswith("c-signals") else
                     "entrypoint:\n  kind: scene\n  id: staged\n")
        manifest_path.write_text(manifest.replace(entrypoint, alternate))
    package_path = directory / "fixture.ntpkg"
    subprocess.run([cli, "--no-daemon", "--project", source, "validate"], check=True)
    subprocess.run([cli, "--no-daemon", "--project", source, "package", "export",
                    "--output", package_path], check=True)
    config = {
        "format": "noveltea.player-config", "formatVersion": 1,
        "displayName": f"Spatial Reference {variant.upper()}",
        "applicationId": f"org.noveltea.spatial-reference-{variant}",
        "saveNamespace": f"org.noveltea.spatial-reference-{variant}",
        "versionName": "1.0.0", "capabilities": [],
        "package": {"path": package_path.name,
                    "sha256": hashlib.sha256(package_path.read_bytes()).hexdigest()},
        "display": {"referenceResolution": {"width": 1920, "height": 1080},
                    "worldRasterPolicy": "capped", "barColor": "#000000"},
        "accessibility": {"uiScale": {"enabled": True, "minimum": 1, "maximum": 2},
                          "textScale": {"enabled": True, "minimum": 1, "maximum": 2}},
    }
    (directory / "player.json").write_text(json.dumps(config, indent=2) + "\n")


def readback(output, variant):
    directory = output / variant
    config = json.loads((directory / "player.json").read_text())
    package_path = directory / "fixture.ntpkg"
    if hashlib.sha256(package_path.read_bytes()).hexdigest() != config["package"]["sha256"]:
        raise RuntimeError(f"{variant}: package/config hash mismatch")
    with zipfile.ZipFile(package_path) as archive:
        manifest = json.loads(archive.read("manifest.json"))
        game = json.loads(archive.read("game"))
        family = variant.split("-")[0]
        expected = [] if family == "a" or variant == "c-motion-perf" else ["spatial-3d"]
        if manifest.get("required_features", []) != expected:
            raise RuntimeError(f"{variant}: unexpected feature requirements: {manifest}")
        if not game["saveContract"].startswith("sc2:"):
            raise RuntimeError(f"{variant}: unexpected Save Contract")
        if family == "f":
            mounts = game["sessionStages"]
            if len(mounts) != 1 or mounts[0]["slotId"] != "compass" or mounts[0]["stage"]["id"] != "compass":
                raise RuntimeError("f: Session compass lost during compilation")
            if not {"canvas", "compass", "activity"} <= {stage["id"] for stage in game["stages"]}:
                raise RuntimeError("f: missing authored stages")
            probe = next(stage for stage in game["stages"] if stage["id"] == "ui-probe")
            if any(node.get("inputRegion") or node.get("inputRegions") for node in probe["nodes"]):
                raise RuntimeError("f: live-only UI probe must have no authored Input Region")
            if "assets/audio/activity-cue.wav" not in archive.namelist():
                raise RuntimeError("f: missing reachable Controller SFX")
            if "assets/images/mask.png" not in archive.namelist():
                raise RuntimeError("f: missing coverage mask")
            materials = json.loads(archive.read("shader-materials.json"))
            program = materials["materials"]["strength"]["shader"]
            for stage in materials["shaders"][program]["stages"].values():
                for variant_info in stage["compiled"].values():
                    payload = archive.read(variant_info["runtimePath"].removeprefix("project:/"))
                    if ("sha256:" + hashlib.sha256(payload).hexdigest() != variant_info["byteHash"]):
                        raise RuntimeError("f: custom coverage shader hash mismatch")
            print("f: archive hash, features, Save Contract and Session mount: pass")
            return
        if family == "e":
            for room, expected_stages in (("kitchen", ["mansion-floor", "mansion-overlay"]),
                                          ("dining", ["mansion-overlay", "mansion-floor"])):
                mounts = game["roomStageMounts"][room]
                if [mount["stage"]["id"] for mount in mounts] != expected_stages:
                    raise RuntimeError(f"{variant}: {room} lost its authored stack order")
            for name in ("panel", "guide", "crate", "mask", "coverage", "depth", "rule"):
                if f"assets/images/{name}.png" not in archive.namelist():
                    raise RuntimeError(f"{variant}: missing reachable asset {name}")
            print(f"{variant}: archive hash, features, Save Contract, reordered mounts and assets: pass")
            return
        if family == "d":
            typography = game["typography"]
            if not {"body", "heading", "effects", "alternate"} <= typography["styles"].keys():
                raise RuntimeError(f"{variant}: incomplete exported Text Styles")
            if not {"dejavusans", "synthetic", "ipag"} <= typography["fontFamilies"].keys():
                raise RuntimeError(f"{variant}: incomplete exported Font Families")
            for font in ("DejaVuSans.ttf", "DejaVuSans-Bold.ttf", "DejaVuSans-Oblique.ttf", "ipag.ttf"):
                if f"assets/fonts/{font}" not in archive.namelist():
                    raise RuntimeError(f"{variant}: missing font face {font}")
            materials = json.loads(archive.read("shader-materials.json"))["materials"]
            presets = {"typewriter-fade", "fade-across", "wave", "shake", "tremble", "nod", "pop",
                       "glow-pulse", "glitch", "dissolve", "lab-text"}
            if not presets <= materials.keys():
                raise RuntimeError(f"{variant}: missing text Materials {presets - materials.keys()}")
            caption = next(c for c in game["compositions"] if c["id"] == "caption")
            if set(caption["inputs"]["appearance"]["allowedStyles"]) != {"heading", "alternate"}:
                raise RuntimeError(f"{variant}: lost closed Composition style domain")
            print(f"{variant}: archive hash, features, Save Contract, Typography and Materials: pass")
            return
        room = "hall-pan" if variant == "a-pan" else "hall"
        mounts = game["roomStageMounts"][room]
        expected_stages = (["foreground"] if variant == "c-motion-perf" else
                           ["layered-pan"] if variant == "a-pan" else ["layered"]
                           if family == "a" else ["world", "foreground"])
        if [mount["stage"]["id"] for mount in mounts] != expected_stages:
            raise RuntimeError(f"{variant}: unexpected Stage mounts: {mounts}")
        for name in ("white",) if variant == "c-motion-perf" else COLORS:
            if f"assets/images/{name}.png" not in archive.namelist():
                raise RuntimeError(f"{variant}: missing asset {name}")
        if variant == "c-motion-perf":
            stage = next(s for s in game["stages"] if s["id"] == "foreground")
            grid = next(n for n in stage["nodes"] if n["id"] == "grid")
            track = next(t for t in game["motionTracks"] if t["id"] == "grid-stagger")
            targets = [[f"marker-{index}"] for index in range(64)]
            if (grid["motion"][0]["track"] != {"kind": "record", "id": "grid-stagger"} or
                    [n["id"] for n in grid["children"]] != [t[0] for t in targets] or
                    track["root"]["type"] != "stagger" or track["root"]["stepMs"] != 10 or
                    track["root"]["targets"] != targets or track["loop"] != "ping-pong" or
                    track["blend"] != "additive" or track["durationMs"] != 1630 or
                    [(m["timeMs"], m["name"]) for m in track["markers"]] !=
                    [(500, "quarter"), (1000, "midpoint")]):
                raise RuntimeError(f"{variant}: incomplete 64-target stagger workload")
        elif family == "c":
            tracks = {track["id"]: track for track in game["motionTracks"]}
            if not {"tile-motion", "scene-move"} <= tracks.keys():
                raise RuntimeError(f"{variant}: missing ambient or Scene-only track")
            composition = next(c for c in game["compositions"] if c["id"] == "tile")
            if set(composition["inputs"]) != {"offset", "color", "speed", "image"}:
                raise RuntimeError(f"{variant}: compiled Composition inputs incomplete")
            scene = next(s for s in game["definitions"]["scenes"] if s["id"] == "override")
            cues = [event["instruction"] for event in scene["program"]["events"]]
            if (cues[0]["set"]["image"] != {"kind": "asset", "id": "blue"} or
                    cues[1]["track"] != {"kind": "record", "id": "scene-move"}):
                raise RuntimeError(f"{variant}: Scene-only operands lost in compilation")
        if variant == "b-motion":
            track = next(track for track in game["motionTracks"] if track["id"] == "drift")
            if track["durationMs"] != 1000 or track["root"]["frames"] != [
                {"timeMs": 0, "value": [300, 200, 0]},
                {"timeMs": 1000, "value": [1500, 200, 0]},
            ]:
                raise RuntimeError(f"{variant}: unexpected compiled Motion Track: {track}")
            for collection, owner in [("stages", "foreground"), ("compositions", "panel")]:
                record = next(record for record in game[collection] if record["id"] == owner)
                marker = next(node for node in record["nodes"] if node["id"] == "marker")
                if marker["motion"][0]["track"] != {"kind": "record", "id": "drift"}:
                    raise RuntimeError(f"{variant}: {owner} lost the authored motion binding")
            # The Electron witness reads the actual exported package, including
            # the compiled Motion Track and its resource bytes.
            for name in ("game", "assets/images/white.png"):
                archive.extract(name, directory / "compiled")
        if variant == "b-motion-perf":
            track = next(track for track in game["motionTracks"] if track["id"] == "drift")
            stage = next(stage for stage in game["stages"] if stage["id"] == "foreground")
            panel = next(panel for panel in game["compositions"] if panel["id"] == "panel")
            mounts = [node for node in stage["nodes"] if node["id"].startswith("mount-")]
            if (track["loop"] != "ping-pong" or len(mounts) != 64 or
                    any(node["composition"] != {"kind": "composition", "id": "panel"} for node in mounts) or
                    panel["nodes"][0]["motion"][0]["track"] != {"kind": "record", "id": "drift"}):
                raise RuntimeError(f"{variant}: unexpected compiled performance fixture")
    print(f"{variant}: archive hash, features, Save Contract, Stage mounts and assets: pass")


def capture(output, player, variant):
    directory = output / variant
    frames = CAPTURE_FRAMES.get(variant, (120,))
    if variant == "f":
        # Fresh runs at the active overlay and active modal boundaries.
        capture_at(directory, player, variant, 25, True)
        capture_at(directory, player, variant, 130, True)
    if variant == "f-extended":
        capture_at(directory, player, variant, 140, True)
    if variant == "f-runtime-ui":
        capture_at(directory, player, variant, 44, True)
        capture_at(directory, player, variant, 60, True)
    for frame_limit in frames:
        capture_at(directory, player, variant, frame_limit,
                   len(frames) > 1)
    if variant == "e-relocation-aspects":
        capture_at(directory, player, variant, frames[0], False, viewport=(960, 960))
    if variant in ("d-dialogue", "d-portrait", "d-portrait-replay"):
        # Fresh data directory and identical scheduled input, not a second
        # read of the same capture. Keep the first run for comparison.
        for name in ("frame.ppm", "player-stderr.log"):
            shutil.copy2(directory / name, directory / ("first-" + name))
        capture_at(directory, player, variant, frames[0], False)


def capture_at(directory, player, variant, frame_limit, multiple, viewport=None):
    suffix = f"-{frame_limit}" if multiple else ""
    if viewport:
        suffix += f"-{viewport[0]}x{viewport[1]}"
    screenshot = directory / f"frame{suffix}.ppm"
    screenshot.unlink(missing_ok=True)
    data_root = directory / f"data{suffix}"
    # Save/replay witnesses must never accidentally load an earlier run.
    if (variant.startswith(("c-", "f")) or variant in D_VARIANTS + E_VARIANTS) and data_root.exists():
        shutil.rmtree(data_root)
    env = {**os.environ, "XDG_DATA_HOME": str(data_root),
           "NOVELTEA_PLAYER_SMOKE_FRAMES": str(frame_limit),
           "NOVELTEA_PLAYER_SMOKE_SCREENSHOT": str(screenshot)}
    env.pop("NOVELTEA_PLAYER_SMOKE_VIEWPORT", None)
    if viewport:
        env["NOVELTEA_PLAYER_SMOKE_VIEWPORT"] = f"{viewport[0]}x{viewport[1]}"
    env.pop("NOVELTEA_PLAYER_SMOKE_POINTERS", None)
    if variant in POINTERS:
        schedule = directory / "pointer-events.txt"
        schedule.write_text("".join(" ".join(map(str, event)) + "\n"
                                    for event in POINTERS[variant] if event[0] < frame_limit))
        env["NOVELTEA_PLAYER_SMOKE_POINTERS"] = str(schedule)
    env.pop("NOVELTEA_PLAYER_SMOKE_STAGE_POSITIONS", None)
    if variant in POSITIONS:
        schedule = directory / "stage-positions.txt"
        schedule.write_text("".join(" ".join(map(str, event)) + "\n"
                                    for event in POSITIONS[variant]))
        env["NOVELTEA_PLAYER_SMOKE_STAGE_POSITIONS"] = str(schedule)
    env.pop("NOVELTEA_PLAYER_SMOKE_ACTIONS", None)
    if variant in ACTIONS:
        schedule = directory / f"runtime-actions{suffix}.txt"
        schedule.write_text("".join(" ".join(map(str, action)) + "\n"
                                    for action in ACTIONS[variant] if action[0] < frame_limit))
        env["NOVELTEA_PLAYER_SMOKE_ACTIONS"] = str(schedule)
    with (directory / f"player-stderr{suffix}.log").open("w") as log:
        subprocess.run(
            [player, "--player-config", directory / "player.json", "--smoke-run-runtime"],
            env=env, stderr=log, check=True, timeout=90,
        )
    if not screenshot.is_file():
        raise RuntimeError(f"{variant}: no player readback")
    if variant in D_VARIANTS + E_VARIANTS or variant.startswith("f"):
        # Capture identity is not a claim that an arbitrary binary was built
        # from HEAD. The clean-revision qualification driver supplies that proof.
        def digest(path):
            with path.open("rb") as stream:
                return hashlib.file_digest(stream, "sha256").hexdigest()
        identity = {
            "checkoutRevision": subprocess.check_output(
                ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
            "checkoutDirty": bool(subprocess.check_output(
                ["git", "status", "--porcelain"], cwd=ROOT)),
            "playerSha256": digest(player),
            "packageSha256": digest(directory / "fixture.ntpkg"),
            "frameSha256": digest(screenshot),
            "frameLimit": frame_limit,
            "rendererLog": [line for line in (directory / f"player-stderr{suffix}.log").read_text().splitlines()
                            if "[renderer] bgfx initialized:" in line or "[engine] initialized (renderer:" in line],
        }
        (directory / f"capture{suffix}.json").write_text(json.dumps(identity, indent=2) + "\n")


def read_ppm(path):
    with path.open("rb") as file:
        if file.readline() != b"P6\n":
            raise RuntimeError(f"{path}: expected binary RGB PPM")
        width, height = map(int, file.readline().split())
        if file.readline().strip() != b"255":
            raise RuntimeError(f"{path}: expected 8-bit channels")
        pixels = file.read()
    if (width, height) != (1280, 720) or len(pixels) != width * height * 3:
        raise RuntimeError(f"{path}: unexpected frame size or payload")
    return width, pixels


def verify_motion_performance_frame(path):
    width, pixels = read_ppm(path)
    # Each 30-reference-pixel marker occupies a 20x20 framebuffer rectangle.
    # Check its entire allowed travel strip, not a hardcoded held pose.
    for row in range(8):
        for col in range(8):
            x0, x1 = (round((col * 230 + x) * 2 / 3) for x in (20, 180))
            y0, y1 = (round((row * 125 + y) * 2 / 3) for y in (40, 80))
            bright = sum(
                all(c > 225 for c in pixels[(y * width + x) * 3:(y * width + x) * 3 + 3])
                for y in range(y0, y1) for x in range(x0, x1)
            )
            if not 360 <= bright <= 440:
                raise RuntimeError(f'{path}: missing or unexpected marker in cell ({row}, {col}): {bright} pixels')


def verify_regions(path, samples):
    width, pixels = read_ppm(path)
    for label, x, y, expected in samples:
        for row in range(y - 2, y + 3):
            for column in range(x - 2, x + 3):
                offset = (row * width + column) * 3
                actual = tuple(pixels[offset:offset + 3])
                if any(abs(a - e) > 12 for a, e in zip(actual, expected)):
                    raise RuntimeError(f"{path}: {label}: ({column}, {row}): {actual} != {expected} ±12")
        print(f"{path.parent.name}/{path.name}: {label}: pass")


def sprite_center(path, y, color):
    width, pixels = read_ppm(path)
    xs = [x for x in range(width) if all(abs(a - e) <= 12 for a, e in zip(
        pixels[(y * width + x) * 3:(y * width + x) * 3 + 3], color))]
    if len(xs) != 40 or xs != list(range(xs[0], xs[0] + 40)):
        raise RuntimeError(f"{path}: missing contiguous 40-pixel sprite at y={y}")
    return (xs[0] + xs[-1]) / 2


def verify_actions(directory, variant, frame):
    multiple = len(CAPTURE_FRAMES.get(variant, (120,))) > 1
    suffix = f"-{frame}" if multiple else ""
    log = (directory / f"player-stderr{suffix}.log").read_text()
    count = sum(when < frame for when, _ in ACTIONS[variant])
    if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={count}\n" not in log:
        raise RuntimeError(f"{variant}: incomplete action schedule")
    return log


def verify_fixture_c_motion(directory, variant):
    samples = {
        "c-additive-move": [(20, (225, 200, 225)), (60, (278, 290, 369)), (120, (201, 400, 401))],
        "c-skip": [(80, (255, 400, 455))],
        "c-skip-transient": [(80, (255, 200, 255))],
    }[variant]
    rows = [(160, COLORS["white"]), (320, COLORS["red"]), (480, COLORS["green"])]
    for frame, centers in samples:
        path = directory / (f"frame-{frame}.ppm" if len(samples) > 1 else "frame.ppm")
        verify_regions(path, [(label, x, y, color) for label, x, (y, color) in
                              zip(("ambient", "finite", "combined"), centers, rows)])
        ambient, finite, combined = [sprite_center(path, y, color) for y, color in rows]
        if abs((combined - finite) - (ambient - 199.5)) > 1:
            raise RuntimeError(f"{variant}: additive displacement diverged at frame {frame}")
        log = verify_actions(directory, variant, frame)
        step = "delay" if frame == 20 else "combined" if frame == 60 else "hold"
        if f"NOVELTEA_SMOKE_OBSERVE frame={frame} room=- scene=additive next={step}\n" not in log:
            raise RuntimeError(f"{variant}: wrong finite-operation phase at frame {frame}")


def verify_fixture_c_clocks(directory):
    rows = [(120, COLORS["red"]), (260, COLORS["red"]),
            (400, COLORS["green"]), (540, COLORS["green"])]
    samples = [(29, (262, 262, 200, 200)), (89, (262, 396, 200, 277)),
               (91, (267, 400, 210, 277)), (120, (331, 464, 269, 279))]
    centers = []
    for frame, expected in samples:
        path = directory / f"frame-{frame}.ppm"
        verify_regions(path, [(label, x, y, color) for label, x, (y, color) in
                              zip(("gameplay track", "unscaled track", "gameplay driver", "unscaled driver"),
                                  expected, rows)])
        centers.append([sprite_center(path, y, color) for y, color in rows])
        verify_actions(directory, "c-clocks", frame)
    before, paused, resumed, later = centers
    if (abs(paused[0] - before[0]) > 1 or abs(paused[2] - before[2]) > 1 or
            paused[1] - before[1] < 120 or paused[3] - before[3] < 70 or
            not 2 <= resumed[0] - paused[0] <= 7 or
            not 1 <= resumed[2] - paused[2] <= 16 or
            later[0] <= resumed[0] or later[2] <= resumed[2]):
        raise RuntimeError("c-clocks: freeze, unscaled continuation or resume-delta failure")


def read_fixture_c_save(directory, filename, data_dir="data"):
    saves = list((directory / data_dir).rglob(filename))
    if len(saves) != 1:
        raise RuntimeError(f"{directory}: expected one newly written {filename}")
    bundle = saves[0].read_bytes()
    version, length = struct.unpack_from("<IQ", bundle, 6)
    if bundle[:6] != b"NTSAVE" or version != 1 or 18 + length > len(bundle):
        raise RuntimeError(f"{directory}: invalid V1 save envelope")
    save = json.loads(bundle[18:18 + length])
    with zipfile.ZipFile(directory / "fixture.ntpkg") as archive:
        contract = json.loads(archive.read("game"))["saveContract"]
    if save["metadata"]["saveContract"] != contract or not contract.startswith("sc2:"):
        raise RuntimeError(f"{directory}: Save Contract mismatch")
    return save


def verify_fixture_c_save(directory):
    log = verify_actions(directory, "c-scene-restore", 120)
    for event in ("frame=65 status=0 autosave=0", "frame=80 status=1 autosave=0"):
        if f"NOVELTEA_SMOKE_SAVE {event}\n" not in log:
            raise RuntimeError("c-scene-restore: missing explicit save/load success")
    save = read_fixture_c_save(directory, "slot-1.ntsav")
    nodes = save["presentation"]["stageNodes"]
    if (len(nodes) != 1 or set(nodes[0]) != {"address", "compositionInputs", "feature", "motion",
                                               "owner", "slot", "transform"} or
            nodes[0]["address"] != {"compositionInstances": [], "terminal": ["left"]} or
            nodes[0]["owner"]["scene"] != "override" or nodes[0]["slot"] != "foreground" or
            nodes[0]["compositionInputs"]["image"] != {"id": "blue", "kind": "resource", "type": "asset"} or
            nodes[0]["transform"]["position"] != [0, 360, 0]):
        raise RuntimeError("c-scene-restore: incorrect canonical Stage Node persistence")
    verify_regions(directory / "frame.ppm", [
        ("restored resource and reset ambient phase", 240, 360, (29, 32, 169)),
        ("right instance reset phase", 733, 120, (151, 86, 90)),
        ("vacated pre-load phase", 390, 360, (32, 36, 44)),
        ("World backdrop", 640, 480, COLORS["red"]),
    ])


def verify_fixture_c_signals(directory, variant):
    frame = 150 if variant == "c-signals-restore" else 120
    log = verify_actions(directory, variant, frame)
    observations = {
        "c-signals": [(18, "click-left"), (25, "marker-one"), (35, "marker-one"),
                      (45, "marker-two"), (75, "click-right"), (101, "hold"), (120, "hold")],
        "c-signals-skip": [(18, "click-left"), (25, "marker-one"), (35, "click-right"),
                           (101, "hold"), (120, "hold")],
        "c-signals-restore": [(18, "click-left"), (35, "marker-one"), (45, "marker-two"),
                              (50, "click-left"), (51, "click-left"), (65, "marker-one"),
                              (85, "marker-two"), (112, "click-right"), (133, "hold"), (150, "hold")],
        "c-signals-replacement": [(18, "click-left"), (25, "marker-one"), (45, "marker-two"),
                                  (75, "marker-two"), (110, "marker-two"), (120, "marker-two")],
    }[variant]
    for when, step in observations:
        if f"NOVELTEA_SMOKE_OBSERVE frame={when} room=signal-hall scene=signals next={step}\n" not in log:
            raise RuntimeError(f"{variant}: unexpected signal routing at frame {when}")
    if variant in ("c-signals", "c-signals-restore"):
        retained = read_fixture_c_save(directory, "slot-1.ntsav")
        if (retained["flowStack"][-1]["position"]["nextStep"] != "click-left" or
                retained["presentation"]["stageNodes"]):
            raise RuntimeError(f"{variant}: retained save crossed the causal barrier")
    if variant == "c-signals":
        deferred = read_fixture_c_save(directory, "autosave.ntsav")
        nodes = deferred["presentation"]["stageNodes"]
        if (deferred["flowStack"][-1]["position"]["nextStep"] != "click-right" or
                len(nodes) != 1 or nodes[0]["address"]["terminal"] != ["left"] or
                nodes[0]["transform"]["position"] != [0, 360, 0]):
            raise RuntimeError(f"{variant}: deferred autosave did not settle after the barrier")
    if variant == "c-signals-restore" and "NOVELTEA_SMOKE_SAVE frame=50 status=1 autosave=0\n" not in log:
        raise RuntimeError(f"{variant}: no committed restore")
    if variant == "c-signals-restore" and "NOVELTEA_SMOKE_ACTION frame=57 action=replay-signal accepted=1\n" not in log:
        raise RuntimeError(f"{variant}: no accepted semantic replay")
    replacement = variant == "c-signals-replacement"
    verify_regions(directory / "frame.ppm", [
        ("committed left tile", 390, 480 if replacement else 360,
         (16, 193, 32) if frame == 150 else (11, 191, 32)),
        ("vacated pre-cue position", 390, 120, (32, 36, 44)),
        ("unmodified right tile", 800, 120, (147, 93, 101) if frame == 150 else (143, 96, 103)),
        ("World backdrop", 640, 480, COLORS["red"]),
    ])
    if replacement:
        verify_regions(directory / "frame.ppm", [
            ("superseded endpoint vacated", 390, 360, (32, 36, 44)),
        ])


def verify_fixture_c_rollback(directory):
    rows = [(160, COLORS["white"]), (320, COLORS["red"]), (480, COLORS["green"])]
    for frame, centers, step in [(62, (203, 200, 203), "delay"),
                                 (120, (280, 297, 377), "combined")]:
        path = directory / f"frame-{frame}.ppm"
        verify_regions(path, [(label, x, y, color) for label, x, (y, color) in
                              zip(("ambient", "finite", "combined"), centers, rows)])
        ambient, finite, combined = [sprite_center(path, y, color) for y, color in rows]
        if abs((combined - finite) - (ambient - 199.5)) > 1:
            raise RuntimeError("rollback: additive phase did not reconstruct")
        log = verify_actions(directory, "c-additive-rollback", frame)
        if ("NOVELTEA_SMOKE_SAVE frame=60 status=1 autosave=0\n" not in log or
                f"NOVELTEA_SMOKE_OBSERVE frame={frame} room=- scene=additive next={step}\n" not in log):
            raise RuntimeError("rollback: incorrect restored checkpoint")


def verify_fixture_c_replay(directory):
    samples = {
        109: [("displaced tile", 445, 120, (14,194,32)), ("old position vacated", 160, 120, (32,36,44))],
        127: [("reset tile", 160, 120, (32,132,38)), ("old displacement vacated", 445, 120, (32,36,44))],
        149: [("opposite pointer tile", 160, 120, (31,150,37)), ("old displacement vacated", 445, 120, (32,36,44))],
        160: [("replayed left Room", 640, 300, COLORS["green"])],
    }
    for frame, regions in samples.items():
        verify_regions(directory / f"frame-{frame}.ppm", regions)
        log = verify_actions(directory, "c-reactive-replay", frame)
        if "NOVELTEA_SMOKE_SAVE frame=100 status=0 autosave=0\n" not in log:
            raise RuntimeError("reactive replay: missing save with active driver")
        save = read_fixture_c_save(directory, "slot-1.ntsav", f"data-{frame}")
        if save["presentation"]["stageNodes"]:
            raise RuntimeError("reactive replay: disposable motion entered Desired State")
        room = "left-hit" if frame == 160 else "hall"
        if f"NOVELTEA_SMOKE_OBSERVE frame={frame} room={room} scene=- next=-\n" not in log:
            raise RuntimeError("reactive replay: wrong semantic destination")
        if frame >= 127 and ("NOVELTEA_SMOKE_OBSERVE frame=112 room=left-hit scene=- next=-\n" not in log or
                             "NOVELTEA_SMOKE_SAVE frame=125 status=1 autosave=0\n" not in log):
            raise RuntimeError("reactive replay: missing original click or restore")
        if frame == 160 and "NOVELTEA_SMOKE_ACTION frame=150 action=replay-signal accepted=1\n" not in log:
            raise RuntimeError("reactive replay: missing accepted resolved input")


def verify_dialogue_pacing(directory):
    pattern = re.compile(r"NOVELTEA_SMOKE_TEXT frame=(\d+) dialogue=pacing segment=(\S+) "
                         r"reveal=([\d.]+) history=(\d+) paused=(\d+)")
    traces = []
    for name in ("first-player-stderr.log", "player-stderr.log"):
        log = (directory / name).read_text()
        states = {int(frame): (segment, float(reveal), int(history), int(paused))
                  for frame, segment, reveal, history, paused in pattern.findall(log)}
        if len(states) != 14 or "NOVELTEA_SMOKE_ACTIONS_EXECUTED=13\n" not in log:
            raise RuntimeError("Fixture D: incomplete dialogue schedule")
        locked = states[13][1]
        if not 0 < states[9][1] < locked < 1:
            raise RuntimeError("Fixture D: click did not reveal to a locked beat")
        for frame in (18, 20, 21, 59, 60, 61, 65, 70, 71):
            if states[frame][:3] != ("beats", locked, 1):
                raise RuntimeError(f"Fixture D: locked cursor changed at frame {frame}: {states[frame]}")
        if states[21][3] != 1 or states[59][3] != 1 or states[61][3] != 0:
            raise RuntimeError("Fixture D: owning clock pause/resume failed")
        if states[75][:3] != ("multilingual", 0.0, 2) or states[76][:3] != states[75][:3]:
            raise RuntimeError("Fixture D: semantic skip failed or duplicated history")
        for marker in ("NOVELTEA_SMOKE_SAVE frame=65 status=0 autosave=0",
                       "NOVELTEA_SMOKE_SAVE frame=70 status=1 autosave=0",
                       "NOVELTEA_SMOKE_CHECKPOINT frame=65 ready=1 distance=0"):
            if marker + "\n" not in log:
                raise RuntimeError(f"Fixture D: missing {marker}")
        traces.append(states)
    if traces[0] != traces[1]:
        raise RuntimeError("Fixture D: repeated input schedule changed semantic state")
    _, first = read_ppm(directory / "first-frame.ppm")
    _, second = read_ppm(directory / "frame.ppm")
    if first != second:
        raise RuntimeError("Fixture D: repeated input schedule changed framebuffer pixels")
    save = read_fixture_c_save(directory, "slot-1.ntsav")
    position = next(frame["position"] for frame in save["flowStack"] if frame["kind"] == "dialogue")
    if abs(position["revealProgress"] - traces[1][65][1]) > 1e-8:
        raise RuntimeError("Fixture D: saved Dialogue cursor differs from committed cursor")
    return {"lockedReveal": traces[1][65][1], "savedReveal": position["revealProgress"],
            "repeatSemanticAndPixelsEqual": True, "observations": traces[1]}


def verify_portrait_pages(directory):
    pattern = re.compile(r"NOVELTEA_SMOKE_TEXT frame=(\d+) dialogue=page-boundary segment=(\S+) "
                         r"reveal=([\d.]+) history=(\d+) paused=(\d+) page=(\d+)")
    traces = []
    for name in ("first-player-stderr.log", "player-stderr.log"):
        log = (directory / name).read_text()
        states = {int(frame): (segment, float(reveal), int(history), int(paused), int(page))
                  for frame, segment, reveal, history, paused, page in pattern.findall(log)}
        if len(states) != len(ACTIONS["d-portrait"]) + 1:
            raise RuntimeError(f"Fixture D: incomplete portrait schedule: {states}")
        if states[19] != ("pages", 0.333333333, 1, 0, 0):
            raise RuntimeError(f"Fixture D: first page boundary not reached: {states[19]}")
        lock = ("pages", states[19][1], 1, 0, 1)
        for frame in (25, 30, 38, 100, 101, 145):
            if states[frame] != lock:
                raise RuntimeError(f"Fixture D: wrong page or reveal during page-start lock at {frame}: {states[frame]}")
        for frame in (98, 175):
            if states[frame][:3] != ("pages", 0.666666667, 1) or states[frame][4] != 1:
                raise RuntimeError(f"Fixture D: timed page boundary missing at {frame}: {states[frame]}")
        for frame in (220, 240):
            if states[frame][0] != "history" or states[frame][2] != 2 or states[frame][4] != 0:
                raise RuntimeError(f"Fixture D: timed page/no-wait did not advance exactly once: {states[frame]}")
        for marker in ("NOVELTEA_SMOKE_SAVE frame=30 status=0 autosave=0",
                       "NOVELTEA_SMOKE_SAVE frame=100 status=1 autosave=0",
                       "NOVELTEA_SMOKE_CHECKPOINT frame=30 ready=1 distance=0"):
            if marker + "\n" not in log:
                raise RuntimeError(f"Fixture D: missing {marker}")
        traces.append(states)
    if traces[0] != traces[1] or read_ppm(directory / "first-frame.ppm") != read_ppm(directory / "frame.ppm"):
        raise RuntimeError("Fixture D: portrait repeat changed semantic state or pixels")
    save = read_fixture_c_save(directory, "slot-1.ntsav")
    position = next(frame["position"] for frame in save["flowStack"] if frame["kind"] == "dialogue")
    if position["revealPage"] != 1 or abs(position["revealProgress"] - 1 / 3) > 1e-8:
        raise RuntimeError(f"Fixture D: save omitted exact page-boundary cursor: {position}")
    return {"savedPage": position["revealPage"], "savedReveal": position["revealProgress"],
            "repeatSemanticAndPixelsEqual": True, "observations": traces[1]}


def verify_portrait_semantic_replay(directory):
    variant = "d-portrait-replay"
    pattern = re.compile(r"NOVELTEA_SMOKE_TEXT frame=(\d+) dialogue=page-boundary segment=(\S+) "
                         r"reveal=([\d.]+) history=(\d+) paused=(\d+) page=(\d+)")
    traces = []
    for name in ("first-player-stderr.log", "player-stderr.log"):
        log = (directory / name).read_text()
        states = {int(frame): (segment, float(reveal), int(history), int(paused), int(page))
                  for frame, segment, reveal, history, paused, page in pattern.findall(log)}
        expected_frames = {frame for frame, _ in ACTIONS[variant]} | {CAPTURE_FRAMES[variant][0]}
        if set(states) != expected_frames:
            raise RuntimeError(f"{variant}: incomplete semantic replay schedule: {states}")
        before = ("pages", 0.333333333, 1, 0, 0)
        after = ("pages", 0.333333333, 1, 0, 1)
        for frame in (19, 20, 30, 31):
            if states[frame] != before:
                raise RuntimeError(f"{variant}: incorrect predecessor at {frame}: {states[frame]}")
        for frame in (25, 35, 36, 80):
            if states[frame] != after:
                raise RuntimeError(f"{variant}: replayed page or reconstructed lock differs at {frame}: {states[frame]}")
        if states[110] != ("pages", 0.666666667, 1, 0, 1):
            raise RuntimeError(f"{variant}: replay did not resume the timed page: {states[110]}")
        for frame in (175, 240):
            if states[frame][0] != "history" or states[frame][2:] != (2, 0, 0):
                raise RuntimeError(f"{variant}: [nw] or history duplicated: {states[frame]}")
        for marker in ("NOVELTEA_SMOKE_SAVE frame=19 status=0 autosave=0",
                       "NOVELTEA_SMOKE_SAVE frame=30 status=1 autosave=0",
                       "NOVELTEA_SMOKE_ACTION frame=35 action=replay-dialogue-advance accepted=1"):
            if marker + "\n" not in log:
                raise RuntimeError(f"{variant}: missing {marker}")
        traces.append(states)
    if traces[0] != traces[1] or read_ppm(directory / "first-frame.ppm") != read_ppm(directory / "frame.ppm"):
        raise RuntimeError(f"{variant}: repeated semantic replay changed state or pixels")
    save = read_fixture_c_save(directory, "slot-1.ntsav")
    position = next(frame["position"] for frame in save["flowStack"] if frame["kind"] == "dialogue")
    if position["revealPage"] != 0 or abs(position["revealProgress"] - 1 / 3) > 1e-8:
        raise RuntimeError(f"{variant}: incorrect checkpoint predecessor: {position}")
    return {"savedPage": 0, "replayedPage": 1, "savedReveal": position["revealProgress"],
            "repeatSemanticAndPixelsEqual": True, "observations": traces[1]}


def verify_e_wipe_pixels(directory):
    """Inspect a fixed landmark from both live endpoint Cameras during the wipe."""
    masks = {}
    progress = {}
    for frame in CAPTURE_FRAMES["e-wipe-pixels"]:
        log = verify_actions(directory, "e-wipe-pixels", frame)
        if "ERROR: [runtime:update-presentation]" in log:
            raise RuntimeError(f"e-wipe-pixels: presentation failed at {frame}")
        if frame in (30, 48, 65):
            sample = re.search(rf"NOVELTEA_SMOKE_TRANSITION frame={frame-1} kind=2 "
                               r"source=\d+ target=\d+ progress=(\S+)", log)
            if not sample:
                raise RuntimeError(f"e-wipe-pixels: no in-flight material sample at {frame}")
            progress[frame] = float(sample[1])
        width, pixels = read_ppm(directory / f"frame-{frame}.ppm")
        masks[frame] = {i for i in range(260 * width, 455 * width)
                        if pixels[3*i:3*i+3] == bytes((230, 138, 40))}
    source, target = masks[22], masks[100]
    source_only, target_only = source - target, target - source
    if min(len(source_only), len(target_only)) < 1000:
        raise RuntimeError("e-wipe-pixels: endpoint Camera landmarks not distinct")
    # The authored rule is a left-to-right ramp. Well inside each region of
    # the mask, the selected endpoint must be exact, not a cross-faded color.
    source_right = {i for i in source_only if i % width > 0.45 * width}
    target_left = {i for i in target_only if i % width < 0.30 * width}
    if min(len(source_right), len(target_left)) < 100:
        raise RuntimeError("e-wipe-pixels: insufficient endpoint-only probe pixels")
    def coverage(mask, probes):
        return len(mask & probes) / len(probes)
    early, mid, late = (masks[f] for f in (30, 48, 65))
    if not (0 < progress[30] < progress[48] < progress[65] < 1 and
            coverage(early, source_right) > .9 and coverage(early, target_left) < .1 and
            coverage(mid, source_right) > .9 and coverage(mid, target_left) > .9 and
            coverage(late, source_right) < .1 and coverage(late, target_left) > .9):
        raise RuntimeError(f"e-wipe-pixels: material did not sample both live Cameras: {progress}, "
                           f"{[(f, coverage(masks[f], source_right), coverage(masks[f], target_left)) for f in (30,48,65)]}")
    evidence = {"progress": progress,
                "endpointPixels": {"source": len(source_right), "target": len(target_left)},
                "samples": {f: {"source": coverage(masks[f], source_right),
                                "target": coverage(masks[f], target_left)}
                            for f in CAPTURE_FRAMES["e-wipe-pixels"]}}
    (directory / "wipe-pixel-samples.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print("e-wipe-pixels: early, mixed and late rule-mask samples select exact live Camera pixels: pass")


def verify_e_relocation_aspects(directory):
    results = []
    for suffix, extent in (("", (1280, 720)), ("-960x960", (960, 960))):
        log = (directory / f"player-stderr{suffix}.log").read_text()
        if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS['e-relocation-aspects'])}\n" not in log:
            raise RuntimeError("e-relocation-aspects: incomplete action schedule")
        for frame, action in ACTIONS["e-relocation-aspects"]:
            if f"NOVELTEA_SMOKE_ACTION frame={frame} action={action} accepted=1\n" not in log:
                raise RuntimeError(f"e-relocation-aspects: rejected action {frame}/{action}")
        if "ERROR: [runtime:update-presentation]" in log:
            raise RuntimeError("e-relocation-aspects: runtime presentation failed")
        physical = f"host.framebuffer={extent[0]}x{extent[1]} "
        if not any(physical in line for line in log.splitlines()
                   if "[renderer] bgfx initialized:" in line):
            raise RuntimeError("e-relocation-aspects: incorrect physical framebuffer")
        # The screenshot contains the game viewport, not the letterbox bars.
        game_extent = (extent[0], extent[0] * 9 // 16)
        with (directory / f"frame{suffix}.ppm").open("rb") as image:
            if image.readline() != b"P6\n" or tuple(map(int, image.readline().split())) != game_extent:
                raise RuntimeError("e-relocation-aspects: incorrect game viewport")
        states = [read_fixture_c_save(directory, f"slot-{i}.ntsav", f"data{suffix}")
                  for i in range(1, 4)]
        for index, state in enumerate(states):
            crate = next(item for item in state["interactables"] if item["id"] == "hidden-crate")
            expected = "dining" if index == 0 else "kitchen"
            if crate["location"] != {"kind": "room", "room": expected}:
                raise RuntimeError("e-relocation-aspects: incorrect relocation")
            if index:
                values = {row["property"]: row["value"] for row in state["propertyOverrides"]}
                if values.get("interaction-result") != "verified":
                    raise RuntimeError("e-relocation-aspects: canonical visibility assertion failed")
        normalized = [{key: value for key, value in state.items() if key != "playTimeMs"}
                      for state in states]
        if normalized[1] != normalized[2]:
            raise RuntimeError("e-relocation-aspects: checkpoint replay diverged")
        results.append(normalized)
    if results[0] != results[1]:
        raise RuntimeError("e-relocation-aspects: physical aspect ratio changed canonical state")
    print("e-relocation-aspects: same canonical visibility, relocation and replay at 16:9 and 1:1: pass")


def verify_e_leases(directory, log):
    verify_actions(directory, "e-leases", 190)
    frames = {}
    for tick, rev, current, active, retained in re.findall(
            r"NOVELTEA_SMOKE_RESOURCE_FRAME frame=(\d+) revision=(\d+) current=([01]) active=([01]) retained=([01])", log):
        frames.setdefault(int(tick), {})[int(rev)] = tuple(map(int, (current, active, retained)))
    transitions = {int(tick): (int(kind), int(source), int(target), float(progress))
                   for tick, kind, source, target, progress in re.findall(
                       r"NOVELTEA_SMOKE_TRANSITION frame=(\d+) kind=(\d+) source=(\d+) target=(\d+) progress=(\S+)", log)}
    leases = {(int(tick), int(rev), node): (occ, attachment, handle, source, obj)
              for tick, rev, node, occ, attachment, handle, source, obj in re.findall(
                  r"NOVELTEA_SMOKE_LEASE frame=(\d+) revision=(\d+) stage=mansion-floor node=(\S+) occurrence=(\d+) attachment=(\d+) handle=(\d+) source=(\d+) object=(\S+)", log)}
    ambient = {(int(tick), int(rev)): (occ, epoch, tuple(map(float, position.split(","))))
               for tick, rev, occ, epoch, position in re.findall(
                   r"NOVELTEA_SMOKE_AMBIENT frame=(\d+) revision=(\d+) stage=mansion-floor node=moving-marker occurrence=(\d+) epoch=(\d+) position=(\S+)", log)}

    def settled(tick):
        current, = [rev for rev, flags in frames[tick].items() if flags[0]]
        if frames[tick][current] != (1, 0, 1) or any(
                flags[1:] != (0, 0) for rev, flags in frames[tick].items() if rev != current):
            raise RuntimeError(f"e-leases: stale frame or transition at {tick}")
        if f"NOVELTEA_SMOKE_CHECKPOINT frame={tick} ready=1 distance=0\n" not in log:
            raise RuntimeError(f"e-leases: checkpoint not settled at {tick}")
        return current

    def wipe(before, early, late, after):
        source = settled(before)
        kind, src, target, progress = transitions[early]
        end = transitions[late]
        if kind != 2 or src != source or source == target or end[:3] != (kind, source, target) or not 0 < progress < end[3] < 1:
            raise RuntimeError("e-leases: missing advancing material transition")
        for tick in (early, late):
            if frames[tick][source] != (0, 1, 1) or frames[tick][target] != (1, 1, 1):
                raise RuntimeError(f"e-leases: missing live endpoint frames at {tick}")
            for node in ("kitchen-box", "dining-plane"):
                if not leases[before, source, node] == leases[tick, source, node] == leases[tick, target, node]:
                    raise RuntimeError(f"e-leases: texture lease or occurrence churn at {tick}")
            if (tick, source, "resolve-marker") in leases or (tick, target, "resolve-marker") not in leases:
                raise RuntimeError(f"e-leases: endpoint-specific resolve override lost at {tick}")
            if ambient[tick, source] != ambient[tick, target]:
                raise RuntimeError(f"e-leases: ambient endpoint phase diverged at {tick}")
        if ambient[early, source][2] == ambient[late, source][2]:
            raise RuntimeError("e-leases: ambient motion frozen during transition")
        current = settled(after)
        for node in ("kitchen-box", "dining-plane"):
            if leases[after, current, node] != leases[before, source, node]:
                raise RuntimeError("e-leases: settled lease changed")
        if ambient[after, current][:2] != ambient[before, source][:2]:
            raise RuntimeError("e-leases: ambient epoch reset")
        return current

    first = wipe(22, 35, 45, 65)
    track, = [rev for rev, flags in frames[75].items() if flags == (1, 1, 1)]
    if leases[75, track, "kitchen-box"] != leases[65, first, "kitchen-box"]:
        raise RuntimeError("e-leases: camera track changed retained texture lease")
    restored = settled(95)
    if leases[95, restored, "kitchen-box"][0] == leases[75, track, "kitchen-box"][0]:
        raise RuntimeError("e-leases: load did not replace runtime occurrence")
    if "NOVELTEA_SMOKE_SAVE frame=80 status=1 autosave=0\n" not in log:
        raise RuntimeError("e-leases: load did not cancel active camera track")
    wipe(95, 115, 150, 180)
    states = [read_fixture_c_save(directory, f"slot-{i}.ntsav") for i in range(1, 5)]
    expected = [{"kitchen-entries": 1}, {"kitchen-entries": 1, "dining-entries": 1, "mansion-leaves": 1}]
    for i, state in enumerate(states):
        counters = {row["property"]: row["value"] for row in state["propertyOverrides"]}
        if counters != expected[i % 2]:
            raise RuntimeError(f"e-leases: repeated or missing lifecycle callback in save {i+1}")
    if states[0] != states[2] or any(states[1][key] != states[3][key] for key in states[1] if key != "playTimeMs"):
        raise RuntimeError("e-leases: cancellation restore or skip/natural completion state differs")
    print("e-leases: live dual endpoints, stable leases and ambient phase, cancellation, lifecycle, skip/natural state: pass")


def verify_e_continuity(directory, log):
    # Read committed runtime publications, not an independently re-lowered
    # Stage or the ephemeral renderer representation.
    nodes = {}
    stages = {}
    for frame, index, stage in re.findall(
            r"NOVELTEA_SMOKE_STAGE frame=(\d+) index=(\d+) stage=(\S+)\n", log):
        stages.setdefault(int(frame), []).append((int(index), stage))
    for frame, stage, node, occurrence, visible, camera, override, position in re.findall(
            r"NOVELTEA_SMOKE_NODE frame=(\d+) stage=(\S+) node=(\S+) occurrence=(\d+) "
            r"visible=([01]) camera=([01]) override=([01]) position=(\S+)\n", log):
        key = (int(frame), stage, node)
        if key in nodes:
            raise RuntimeError(f"e-continuity: duplicate runtime node {key}")
        nodes[key] = (int(occurrence), int(visible), int(camera), int(override),
                      tuple(map(float, position.split(","))))
    rooms = {15: "kitchen", 22: "kitchen", 50: "dining", 65: "dining",
             80: "landing", 95: "kitchen", 103: "kitchen", 109: "kitchen",
             125: "garden", 140: "kitchen", 160: "dining"}
    previous = None
    for frame, room in rooms.items():
        if f"NOVELTEA_SMOKE_OBSERVE frame={frame} room={room} scene=- next=-\n" not in log:
            raise RuntimeError(f"e-continuity: expected {room} at {frame}")
        if frame == 125:
            if frame in stages:
                raise RuntimeError("e-continuity: mansion did not unmount")
            continue
        order = ["mansion-floor", "mansion-overlay"]
        if room == "dining":
            order.reverse()
        if stages.get(frame) != list(enumerate(order)):
            raise RuntimeError(f"e-continuity: incorrect mount order at {frame}")
        def node(name):
            return nodes[(frame, "mansion-floor", name)]
        box = node("kitchen-box")
        active_camera = "cam-dining" if room in ("dining", "landing") else "cam-kitchen"
        for name in ("cam-kitchen", "cam-dining"):
            if node(name)[2] != int(name == active_camera):
                raise RuntimeError(f"e-continuity: incorrect camera at {frame}")
        if node("resolve-marker")[1] != int(room == "dining"):
            raise RuntimeError(f"e-continuity: Stage/Room resolve precedence at {frame}")
        moved = frame in (22, 50, 65, 80, 95, 109, 160)
        if box[3:] != (int(moved), (-2.0, 0.5, 0.0) if moved else (0., 0., 0.)):
            raise RuntimeError(f"e-continuity: incorrect desired transform at {frame}")
        # All root nodes of both continuous Stages must retain identity until
        # explicit reset/unmount. Compare complete (stage,node)->occurrence maps.
        current = {(stage, name): value[0] for (when, stage, name), value in nodes.items()
                   if when == frame}
        if frame in (15, 103, 140, 160):
            if previous is not None and set(previous.values()) & set(current.values()):
                raise RuntimeError(f"e-continuity: occurrence reused across reset/remount at {frame}")
        elif current != previous:
            raise RuntimeError(f"e-continuity: continuous occurrence churn at {frame}")
        previous = current
    for event in ("frame=52 status=0 autosave=0", "frame=145 status=1 autosave=0"):
        if f"NOVELTEA_SMOKE_SAVE {event}\n" not in log:
            raise RuntimeError("e-continuity: missing save/load success")
    for frame in (50, 160):
        if f"NOVELTEA_SMOKE_CHECKPOINT frame={frame} ready=1 distance=0\n" not in log:
            raise RuntimeError(f"e-continuity: checkpoint not settled at {frame}")
    save = read_fixture_c_save(directory, "slot-1.ntsav")
    rows = save["presentation"]["stageNodes"]
    if (len(rows) != 1 or rows[0]["owner"] != {"kind": "continuous-stage", "stage": "mansion-floor"}
            or rows[0]["slot"] != "continuous"
            or rows[0]["address"] != {"compositionInstances": [], "terminal": ["kitchen-box"]}
            or rows[0]["transform"]["position"] != [-2, 0.5, 0]):
        raise RuntimeError("e-continuity: incorrect durable continuous owner/transform")
    if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS['e-continuity'])}" not in log:
        raise RuntimeError("e-continuity: incomplete runtime action schedule")
    if f"NOVELTEA_SMOKE_STAGE_POSITIONS_QUEUED={len(POSITIONS['e-continuity'])}" not in log:
        raise RuntimeError("e-continuity: incomplete transform schedule")
    print("e-continuity: retained Stage identity, order, cameras, resolve, reset, unmount, save/load: pass")


def verify_e_drop(directory, log):
    samples = {}
    for frame, occurrence, visible, position, scale in re.findall(
            r"NOVELTEA_SMOKE_INTERACTABLE frame=(\d+) stage=mansion-floor instance=parcel "
            r"occurrence=(\d+) visible=([01]) position=(\S+) scale=(\S+)\n", log):
        frame = int(frame)
        if frame in samples:
            raise RuntimeError(f"e-drop: duplicate parcel at frame {frame}")
        samples[frame] = (int(occurrence), int(visible),
                          tuple(map(float, position.split(","))),
                          tuple(map(float, scale.split(","))))
    if set(samples) != {45, 80, 100}:
        raise RuntimeError(f"e-drop: unexpected parcel visibility samples: {samples}")
    before, sibling, restored = (samples[frame] for frame in (45, 80, 100))
    if (before != sibling or before[0] == restored[0] or before[1:] != restored[1:]
            or before[1:] != (1, (1.5, 0., 0.), (1., 1., 1.))):
        raise RuntimeError("e-drop: committed placement or occurrence changed unexpectedly")
    for frame, room in ((45, "dining"), (80, "kitchen"), (100, "dining")):
        if f"NOVELTEA_SMOKE_OBSERVE frame={frame} room={room} scene=- next=-\n" not in log:
            raise RuntimeError(f"e-drop: incorrect Room at {frame}")
    for event in ("frame=50 status=0 autosave=0", "frame=85 status=1 autosave=0",
                  "frame=105 status=0 autosave=0"):
        if f"NOVELTEA_SMOKE_SAVE {event}\n" not in log:
            raise RuntimeError(f"e-drop: missing save/load outcome {event}")
    saved = read_fixture_c_save(directory, "slot-1.ntsav")
    loaded = read_fixture_c_save(directory, "slot-2.ntsav")
    for field in ("interactables", "randomState", "activeRoomVisit", "roomVisits", "mode"):
        if saved[field] != loaded[field]:
            raise RuntimeError(f"e-drop: restored {field} differs from committed state")
    parcel = next(item for item in saved["interactables"] if item["id"] == "parcel")
    placement = parcel["dynamicRoomOccurrence"]
    if (parcel["location"] != {"kind": "room", "room": "dining"}
            or placement["kind"] != "stage-root" or placement["room"] != "dining"
            or placement["mountKey"] != {"owner": {"kind": "continuous-stage",
                                                   "stage": "mansion-floor"},
                                         "slot": "continuous"}
            or placement["stagePosition"] != [1.5, 0, 0]):
        raise RuntimeError("e-drop: incorrect durable drop placement")
    rows = saved["presentation"]["stageNodes"]
    if (rows != loaded["presentation"]["stageNodes"] or len(rows) != 1
            or rows[0]["owner"] != {"kind": "continuous-stage", "stage": "mansion-floor"}
            or rows[0]["transform"]["position"] != [-2, 0.5, 0]):
        raise RuntimeError("e-drop: durable override did not survive save/load with drop")
    if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS['e-drop'])}" not in log:
        raise RuntimeError("e-drop: incomplete runtime action schedule")
    print("e-drop: inventory-to-room placement, sibling visibility, exact SaveState restore: pass")


def verify_e_rollback(directory, log):
    states = [read_fixture_c_save(directory, f"slot-{slot}.ntsav") for slot in range(1, 7)]
    # Use actual checkpoint replacement to roll back state; the debug recording
    # step counter is not a world-state undo API.
    for source, restored in ((0, 5), (1, 3), (2, 4)):
        for field in ("mode", "activeRoomVisit", "roomVisits", "interactables",
                      "randomState", "propertyOverrides", "flowStack", "presentation"):
            if states[source][field] != states[restored][field]:
                raise RuntimeError(f"e-rollback: {field} differs in slots {source+1}/{restored+1}")
    for index, state in enumerate(states):
        expected_room = "kitchen" if index in (0, 5) else "dining"
        if state["mode"] != {"kind": "room", "room": expected_room}:
            raise RuntimeError("e-rollback: incorrect Room predecessor")
        parcel = next(item for item in state["interactables"] if item["id"] == "parcel")
        if index in (2, 4):
            if (parcel["location"] != {"kind": "room", "room": "dining"} or
                    parcel["dynamicRoomOccurrence"]["stagePosition"] != [1.5, 0, 0]):
                raise RuntimeError("e-rollback: deterministic Drop not committed")
        elif parcel["location"]["kind"] != "inventory" or parcel["dynamicRoomOccurrence"] is not None:
            raise RuntimeError("e-rollback: Inventory/Location not restored atomically")
        if state["presentation"]["stageNodes"][0]["transform"]["position"] != [-2, 0.5, 0]:
            raise RuntimeError("e-rollback: continuous override lost")
    samples = re.findall(
        r"NOVELTEA_SMOKE_INTERACTABLE frame=(\d+) stage=mansion-floor instance=parcel "
        r"occurrence=(\d+) visible=1 position=1\.5,0,0 scale=1,1,1\n", log)
    if len(samples) != 2 or [frame for frame, _ in samples] != ["60", "90"] or samples[0][1] == samples[1][1]:
        raise RuntimeError("e-rollback: stale or missing live Drop occurrence")
    for frame, status in ((25, 0), (52, 0), (62, 0), (65, 1), (82, 0),
                          (92, 0), (95, 1), (112, 0)):
        if f"NOVELTEA_SMOKE_SAVE frame={frame} status={status} autosave=0\n" not in log:
            raise RuntimeError(f"e-rollback: missing checkpoint outcome at {frame}")
    if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS['e-rollback'])}" not in log:
        raise RuntimeError("e-rollback: incomplete runtime action schedule")
    print("e-rollback: Drop rollback, semantic Drop replay and Room rollback: pass")


def verify_e_scenes(directory, log):
    scopes = {}
    mounts = {}
    for frame, stage, owner, visible in re.findall(
            r"NOVELTEA_SMOKE_MOUNT frame=(\d+) stage=(\S+) owner=(\S+) viewport=([01])\n", log):
        mounts.setdefault(int(frame), []).append((stage, owner, int(visible)))
    for frame, stage, owner, node, occurrence, visible, camera, position in re.findall(
            r"NOVELTEA_SMOKE_SCOPE frame=(\d+) stage=(\S+) owner=(\S+) node=(\S+) "
            r"occurrence=(\d+) visible=([01]) camera=([01]) position=(\S+)\n", log):
        key = (int(frame), stage, owner, node)
        if key in scopes:
            raise RuntimeError(f"e-scenes: duplicate node {key}")
        scopes[key] = (int(occurrence), int(visible), int(camera),
                       tuple(map(float, position.split(","))))
    def node(frame, name, owner="continuous"):
        return scopes[(frame, "mansion-floor", owner, name)]
    original = node(22, "kitchen-box")
    if original[3] != (-2., .5, 0.):
        raise RuntimeError("e-scenes: initial durable override missing")
    for frame, scene in ((22, "-"), (45, "inherited"), (60, "-"), (70, "staged-room"),
                         (85, "-"), (95, "blank"), (110, "-")):
        if not re.search(rf"NOVELTEA_SMOKE_OBSERVE frame={frame} room=kitchen scene={scene} next=\S+\n", log):
            raise RuntimeError(f"e-scenes: gameplay Room or scene changed unexpectedly at {frame}")
        expected = [("mansion-floor", "continuous", int(scene not in ("staged-room", "blank"))),
                    ("mansion-overlay", "continuous", int(scene not in ("staged-room", "blank")))]
        actual = mounts[frame]
        if scene == "staged-room":
            expected += [("mansion-overlay", "scene:staged-room", 1),
                         ("mansion-floor", "scene:staged-room", 1)]
        if scene == "blank":
            if len(actual) != 3 or actual[-1][1:] != ("scene:blank", 1):
                raise RuntimeError("e-scenes: blank invocation did not isolate its own viewport")
            expected.append(actual[-1])
        if actual != expected:
            raise RuntimeError(f"e-scenes: unexpected mounted stack at {frame}: {actual}")
        box = node(frame, "kitchen-box")
        if box[:3] != original[:3] or box[3] != ((2., .5, 0.) if frame == 45 else original[3]):
            raise RuntimeError(f"e-scenes: inherited override leaked or remounted at {frame}")
        if node(frame, "cam-kitchen")[2] != int(scene not in ("staged-room", "blank")):
            raise RuntimeError(f"e-scenes: current Room camera visibility wrong at {frame}")
        if node(frame, "resolve-marker")[1] != 0:
            raise RuntimeError(f"e-scenes: staged Room resolve leaked at {frame}")
    staged = node(70, "kitchen-box", "scene:staged-room")
    if staged[0] == original[0] or staged[3] != (-1.5, 0., 0.):
        raise RuntimeError("e-scenes: staged Room borrowed continuous override/occurrence")
    if (node(70, "cam-dining", "scene:staged-room")[2] != 1
            or node(70, "resolve-marker", "scene:staged-room")[1] != 1):
        raise RuntimeError("e-scenes: staged Camera or Room resolve incorrect")
    if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS['e-scenes'])}" not in log:
        raise RuntimeError("e-scenes: incomplete scene schedule")
    verify_regions(directory / "frame.ppm", [("restored Kitchen overlay", 160, 20, (67, 108, 157))])
    print("e-scenes: inherited overlay, isolated staged Room and blank Stage, exact restoration: pass")


def verify_e_track_pause(directory):
    centers = {}
    for frame in CAPTURE_FRAMES["e-track-pause"]:
        log = verify_actions(directory, "e-track-pause", frame)
        if f"NOVELTEA_SMOKE_OBSERVE frame={frame} room=kitchen scene=- next=-\n" not in log:
            raise RuntimeError(f"e-track-pause: wrong destination at {frame}")
        if frame != 155:
            if f"NOVELTEA_SMOKE_CHECKPOINT_ISSUE frame={frame} code=checkpoint.flow_not_serializable\n" not in log:
                raise RuntimeError(f"e-track-pause: transition settled prematurely at {frame}")
        elif f"NOVELTEA_SMOKE_CHECKPOINT frame={frame} ready=1 distance=0\n" not in log:
            raise RuntimeError("e-track-pause: transition did not settle after resume")
        width, pixels = read_ppm(directory / f"frame-{frame}.ppm")
        def center(y0, y1, color):
            xs = [i % width for i in range(y0 * width, y1 * width)
                  if tuple(pixels[3*i:3*i+3]) == color]
            if len(xs) < 100:
                raise RuntimeError(f"e-track-pause: missing landmark at {frame}")
            return sum(xs) / len(xs)
        # Fixed textured box and unscaled ambient white marker occupy disjoint
        # vertical bands. The first measures the actual rendered Camera;
        # the second measures ambient progression while that Camera is held.
        centers[frame] = (center(260, 455, (230, 138, 40)),
                          center(155, 250, (255, 255, 255)))
    held, later, resumed, settled = (centers[n] for n in (65, 80, 105, 155))
    if abs(held[0] - later[0]) > 1 or abs(held[1] - later[1]) < 10:
        raise RuntimeError(f"e-track-pause: clock domains not independent: {centers}")
    # 15 gameplay frames after resume at 60 Hz advance the linear Camera
    # track by roughly half a world unit. A catch-up dt spike would jump to
    # the endpoint instead of taking the next quarter-second sample.
    if not 55 <= resumed[0] - held[0] <= 85 or abs(settled[0] - 569.5) > 3:
        raise RuntimeError(f"e-track-pause: resumed Camera pose or endpoint wrong: {centers}")
    (directory / "pause-clock-samples.json").write_text(json.dumps(centers, indent=2) + "\n")
    print("e-track-pause: CameraTrack held, unscaled ambient advanced, no resume spike, endpoint settled: pass")


def verify_e_picking(directory, log):
    states = [read_fixture_c_save(directory, f"slot-{i}.ntsav") for i in range(1, 7)]
    def result(state):
        return next(row["value"] for row in state["propertyOverrides"]
                    if row["target"] == {"kind": "global"} and row["property"] == "interaction-result")
    if [result(state) for state in states] != ["stove"] + ["input-box"] * 5:
        raise RuntimeError("e-picking: visible Box or invisible InputBox dispatched the wrong feature")
    parcels = [next(row for row in state["interactables"] if row["id"] == "parcel")
               for state in states]
    if any(parcel["location"]["kind"] != "inventory" for parcel in parcels[:4]):
        raise RuntimeError("e-picking: indexed UV mask gap incorrectly dispatched the plane")
    if (parcels[4]["location"] != {"kind": "room", "room": "dining"}
            or parcels[4]["dynamicRoomOccurrence"]["stagePosition"] != [1.5, 0, 0]
            or parcels[4] != parcels[5]):
        raise RuntimeError("e-picking: UV hit failed or semantic replay changed the committed Drop")
    for field in ("propertyOverrides", "interactables", "randomState", "activeRoomVisit",
                  "roomVisits", "mode", "presentation"):
        if states[4][field] != states[5][field]:
            raise RuntimeError(f"e-picking: semantic replay diverged in {field}")
    for frame in (40, 55, 80, 90, 103, 140):
        if f"NOVELTEA_SMOKE_SAVE frame={frame} status=0 autosave=0\n" not in log:
            raise RuntimeError(f"e-picking: missing committed save at {frame}")
    if "NOVELTEA_SMOKE_SAVE frame=110 status=1 autosave=0\n" not in log:
        raise RuntimeError("e-picking: missing restore outcome")
    print("e-picking: Box, InputBox, indexed UV gap and hit, exact semantic replay: pass")


def verify_e_cast(directory):
    counts = []
    for frame in CAPTURE_FRAMES["e-cast"]:
        verify_actions(directory, "e-cast", frame)
        width, pixels = read_ppm(directory / f"frame-{frame}.ppm")
        counts.append(sum(tuple(pixels[3*(y*width+x):3*(y*width+x)+3]) == (71, 173, 220)
                          for y in range(380, 420) for x in range(180, 220)))
    if counts[0] < 20 or counts[1] != 0 or counts[0] != counts[2]:
        raise RuntimeError(f"e-cast: conditional cast visibility incorrect: {counts}")
    print(f"e-cast: Character located in Garden appears, hides, reappears in VN: {counts}")


def verify_e_click_replay(directory):
    verify_actions(directory, "e-click-replay", 79)
    log = verify_actions(directory, "e-click-replay", 160)
    width, pixels = read_ppm(directory / "frame-79.ppm")
    xs = [i % width for i in range(width * 720)
          if tuple(pixels[3*i:3*i+3]) == (88, 168, 90)]
    # The logical left edge is 1400 * 2/3 = 933.33. The scheduled click
    # x=931 is outside it but within the six logical-pixel tolerance. The
    # pointer driver displaces the visible door farther to the right.
    if len(xs) < 1000 or min(xs) <= 945:
        raise RuntimeError("e-click-replay: reactive displacement not demonstrated")
    for frame, room in ((95, "kitchen"), (105, "vn"), (135, "kitchen")):
        if f"NOVELTEA_SMOKE_OBSERVE frame={frame} room={room} scene=- next=-\n" not in log:
            raise RuntimeError(f"e-click-replay: wrong Room at {frame}")
    clicked, replayed = [read_fixture_c_save(directory, f"slot-{i}.ntsav", "data-160")
                         for i in (2, 3)]
    if clicked["mode"] != {"kind": "room", "room": "kitchen"}:
        raise RuntimeError("e-click-replay: tolerant click did not navigate")
    # The two input schedules intentionally take different wall/play time.
    # All durable semantic state, including exact entry Exit, must match.
    for key in clicked:
        if key != "playTimeMs" and clicked[key] != replayed[key]:
            raise RuntimeError(f"e-click-replay: semantic replay diverged in {key}")
    if clicked["activeRoomVisit"]["entryExit"] != {"room": "vn", "exit": "kitchen"}:
        raise RuntimeError("e-click-replay: wrong semantic Exit")
    print("e-click-replay: tolerant hit against logical geometry and identical semantic replay: pass")


def verify(output, variant):
    directory = output / variant
    if variant == "f-runtime-ui":
        log = (directory / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS[variant])}" not in log:
            raise RuntimeError("f-runtime-ui: incomplete schedule")
        if re.search(r"^ERROR: \[runtime:", log, re.MULTILINE):
            raise RuntimeError("f-runtime-ui: unexpected runtime errors")
        for slot, expected in ((1, 0), (2, 1), (3, 1)):
            state = read_fixture_c_save(directory, f"slot-{slot}.ntsav")
            props = {row["property"]: row["value"] for row in state["propertyOverrides"]}
            if props.get("ui-clicks") != 1 or props.get("spawned-clicks", 0) != expected:
                raise RuntimeError(f"f-runtime-ui: wrong click owner at slot {slot}: {props}")
        for frame, covered in ((44, True), (60, False)):
            width, pixels = read_ppm(directory / f"frame-{frame}.ppm")
            color = tuple(pixels[(333 * width + 500) * 3:(333 * width + 500) * 3 + 3])
            is_cover = color[0] > 120 and color[1] < 60 and color[2] > 70
            if is_cover != covered:
                raise RuntimeError(f"f-runtime-ui: cover pixel mismatch at frame {frame}: {color}")
            if not covered:
                # The sprite uses the fixture's two-tone mask image. Observe
                # actual rendered sprite pixels, not only absence of the cover.
                sprite = tuple(pixels[(350 * width + 550) * 3:(350 * width + 550) * 3 + 3])
                if sprite[0] < 180 or sprite[1] > 20 or sprite[2] > 20:
                    raise RuntimeError(f"f-runtime-ui: transient sprite not rendered: {sprite}")
        if "NOVELTEA_SMOKE_INPUT " in log:
            for frame, fields in (
                (45, "ui=1 wants_pointer=1 gameplay=0 block=runtime-ui evaluated=0"),
                (65, "region=live-only consumed=1"),
                (85, "node=0 region=- consumed=0"),
            ):
                line = re.search(rf"NOVELTEA_SMOKE_INPUT event=mouse-button-down frame={frame} .+", log)
                if not line or fields not in line.group():
                    raise RuntimeError(f"f-runtime-ui: incorrect input routing trace at {frame}")
        print("f-runtime-ui: rendered RuntimeUI cover consumes click, dismissed cover exposes transient Controller region, outside miss: pass")
        return
    if variant == "f-replay":
        log = (directory / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS[variant])}" not in log:
            raise RuntimeError("f-replay: incomplete schedule")
        if "NOVELTEA_SMOKE_RECORDING batches=1 activities=1" not in log:
            raise RuntimeError("f-replay: accepted recording count differs (rejected batch must not record)")
        errors = re.findall(r"^ERROR: \[runtime:[^\]]+\] (\S+)", log, re.MULTILINE)
        if errors != ["runtime.controller_navigation_rejected"]:
            raise RuntimeError(f"f-replay: unexpected runtime errors: {errors}")
        live, replay = [read_fixture_c_save(directory, f"slot-{i}.ntsav") for i in (2, 3)]
        values = {row["property"]: row["value"] for row in live["propertyOverrides"]}
        if (values.get("compass-clicks") != 1 or values.get("signal-clicks") != 1 or
                values.get("activity-entries") != 1 or
                values.get("score") != 9 or values.get("branch") != "won" or values.get("modal-active")):
            raise RuntimeError(f"f-replay: unexpected live settlement: {values}")
        needle = next((node for node in live["presentation"]["stageNodes"]
                       if node["slot"] == "compass" and
                       node["address"]["terminal"] == ["compass", "needle"]), None)
        if not needle or abs(needle["transform"]["position"][0] - 0.1) > 1e-6:
            raise RuntimeError("f-replay: committed needle transform missing")
        for key in live:
            if key != "playTimeMs" and live[key] != replay[key]:
                raise RuntimeError(f"f-replay: durable replay state diverged in {key}")
        print("f-replay: 30 Hz live / 120 Hz semantic batch/signal/Activity replay, rejected batch exclusion, durable checkpoint parity: pass")
        return
    if variant == "f-extended":
        log = (directory / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS[variant])}" not in log:
            raise RuntimeError("f-extended: incomplete action schedule")
        states = [read_fixture_c_save(directory, f"slot-{i}.ntsav") for i in range(1, 5)]
        def props(state):
            return {row["property"]: row["value"] for row in state["propertyOverrides"]}
        def slots(state):
            return [row["slot"] for row in state["presentation"]["desiredMountedStages"]]
        if slots(states[0]) != ["compass", "z-overlay", "a-overlay"]:
            raise RuntimeError("f-extended: equal-order insertion order lost")
        if slots(states[1]) != ["compass", "z-overlay"]:
            raise RuntimeError("f-extended: unmount after restore failed")
        if slots(read_fixture_c_save(directory, "slot-5.ntsav")) != slots(states[0]):
            raise RuntimeError("f-extended: restored mount order changed")
        def observed_slots(frame):
            return re.findall(rf"NOVELTEA_SMOKE_SLOT frame={frame} index=\d+ slot=(\S+) visible=(\d) input=(\d)", log)
        for frame in (55, 80):
            overlay_slots = [slot for slot, _, _ in observed_slots(frame)
                             if slot in ("compass", "z-overlay", "a-overlay")]
            if overlay_slots != slots(states[0]):
                raise RuntimeError("f-extended: realized stack order diverged from durable order")
        for frame in (140, 210):
            observed = observed_slots(frame)
            if ("z-overlay", "1", "0") not in observed or ("compass", "0", "0") not in observed:
                raise RuntimeError("f-extended: modal visible overlay must not admit input")
        if props(states[1]).get("compass-clicks") != 4:
            raise RuntimeError("f-extended: ambient fault leaked a write or sibling failed")
        if ("runtime.controller_navigation_rejected" not in log or
                "NOVELTEA_SMOKE_OBSERVE frame=118 room=hall scene=- next=-" not in log or
                "fixture ambient fault after write" not in log or
                "fixture primary fault after finish" not in log):
            raise RuntimeError("f-extended: missing fault or dispatch-time rejection")
        errors = re.findall(r"^ERROR: \[runtime:[^\]]+\] (\S+)", log, re.MULTILINE)
        if sorted(errors) != ["runtime.controller_navigation_rejected",
                              "stage.controller_fault", "stage.controller_fault"]:
            raise RuntimeError(f"f-extended: unexpected runtime error sequence: {errors}")
        for state, branch in zip(states[2:], ("cancelled", "faulted")):
            values = props(state)
            if (values.get("branch") != branch or values.get("score", 7) != 7 or
                    values.get("activity-entries") != 1 or
                    values.get("compass-clicks") != 4 or values.get("modal-active") or
                    values.get("background-writes", 0) != 0):
                raise RuntimeError(f"f-extended: {branch} settlement mismatch: {values}")
        if "NOVELTEA_SMOKE_OBSERVE frame=155 room=hall scene=activity next=activity" not in log:
            raise RuntimeError("f-extended: semantic Skip bypassed the Activity")
        if "NOVELTEA_SMOKE_INPUT " in log and "message=fixture compass modal write rejected" not in log:
            raise RuntimeError("f-extended: missing visible modal overlay write rejection")
        if "NOVELTEA_SMOKE_INPUT " in log and log.count("message=fixture Activity disposable SFX admitted") != 2:
            raise RuntimeError("f-extended: missing disposable SFX admission on modal entry")
        width, pixels = read_ppm(directory / "frame-140.ppm")
        def white(x0, x1):
            return sum(min(pixels[(y * width + x) * 3:(y * width + x) * 3 + 3]) > 240
                       for y in range(180) for x in range(x0, x1))
        if white(0, 320) < 100 or white(960, 1280) != 0:
            raise RuntimeError("f-extended: visible or hidden modal overlay pixel mismatch")
        print("f-extended: dynamic mounts, equal-order save/load, batch rollback, sibling fault isolation, modal display-only/SFX/Skip/cancel/fault: pass")
        return
    if variant == "f":
        log = (directory / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS[variant])}" not in log:
            raise RuntimeError("f: incomplete runtime action schedule")
        if "ERROR: [runtime:update-presentation]" in log or "stage.controller_fault" in log:
            raise RuntimeError("f: runtime presentation or Controller failed")
        before = read_fixture_c_save(directory, "slot-1.ntsav")
        after = read_fixture_c_save(directory, "slot-2.ntsav")
        hit = read_fixture_c_save(directory, "slot-3.ntsav")
        retained = read_fixture_c_save(directory, "slot-4.ntsav")
        restored = read_fixture_c_save(directory, "slot-5.ntsav")
        deferred = read_fixture_c_save(directory, "autosave.ntsav")
        def properties(save):
            return {row["property"]: row["value"] for row in save["propertyOverrides"]
                    if row["target"] == {"kind": "global"}}
        if properties(hit).get("compass-clicks") != 1 or properties(hit).get("room-clicked", False):
            raise RuntimeError("f: dial hit leaked to the underlying Room")
        if properties(before).get("compass-clicks") != 1 or not properties(before).get("room-clicked"):
            raise RuntimeError("f: compass hit or viewport miss did not reach the expected owner")
        for state in (after, deferred, restored):
            values = properties(state)
            if (values.get("score") != 9 or values.get("branch") != "won" or
                    values.get("activity-entries") != 1 or
                    values.get("background-writes", 0) != 0 or values.get("modal-active") or
                    values.get("compass-clicks") != 2):
                raise RuntimeError("f: activity settlement or background authority mismatch")
        if (properties(retained).get("score", 7) != 7 or
                properties(retained).get("activity-entries") != 1 or
                properties(retained).get("branch", "") == "won" or
                not properties(retained).get("modal-active") or
                retained["flowStack"][-1]["position"]["nextStep"] != "activity"):
            raise RuntimeError("f: active Activity was not saved at its pre-entry cursor")
        for key in ("propertyOverrides", "presentation", "flowStack", "mode", "activeRoomVisit"):
            if after[key] != restored[key] or after[key] != deferred[key]:
                raise RuntimeError(f"f: post-entry restore or deferred checkpoint diverged in {key}")
        compass = re.findall(r"NOVELTEA_SMOKE_SCOPE frame=(20|75|130|155) stage=compass "
                             r"owner=other node=compass occurrence=(\d+)", log)
        if len(compass) != 4 or len({occurrence for _, occurrence in compass}) != 1:
            raise RuntimeError("f: Session compass occurrence replaced during Room or Activity transition")
        for frame, visible in ((20, 1), (75, 1), (130, 0), (155, 1)):
            if f"NOVELTEA_SMOKE_MOUNT frame={frame} stage=compass owner=other viewport={visible}\n" not in log:
                raise RuntimeError("f: incorrect modal compass visibility")
        if ("NOVELTEA_SMOKE_MOUNT frame=130 stage=activity owner=scene:activity viewport=1" not in log or
                "NOVELTEA_SMOKE_MOUNT frame=210 stage=activity owner=scene:activity viewport=1" not in log):
            raise RuntimeError("f: live or restored Activity failed to mount")
        if "NOVELTEA_SMOKE_SAVE frame=180 status=1 autosave=0" not in log:
            raise RuntimeError("f: pre-entry checkpoint load failed")
        if "NOVELTEA_SMOKE_INPUT " in log:
            # DevTools-enabled player: additionally witness Lua-local state
            # and the actual rejected modal background write, not just zero
            # durable writes.
            presses = re.findall(r"NOVELTEA_SMOKE_LUA frame=\d+ message=fixture compass local presses (\d+)", log)
            if presses != ["1", "2"]:
                raise RuntimeError("f: compass Lua state did not survive Room transition")
            speeds = re.findall(r"NOVELTEA_SMOKE_LUA frame=\d+ message=fixture compass Room speed (\d+)", log)
            if speeds != ["60", "90", "90"]:
                raise RuntimeError(f"f: compass did not read the updated Room-owned Property: {speeds}")
            if len(re.findall(r"NOVELTEA_SMOKE_LUA frame=\d+ message=fixture background write rejected", log)) != 2:
                raise RuntimeError("f: missing live or restored modal write rejection")
            if log.count("message=fixture Activity disposable SFX admitted") != 2:
                raise RuntimeError("f: missing disposable SFX admission on live or restored Activity entry")
        # The neutral white primitive mesh appears only in the small compass
        # viewport before entry, and in the central modal viewport while active.
        def white_pixels(frame, rect):
            width, pixels = read_ppm(directory / f"frame-{frame}.ppm")
            x0, y0, x1, y1 = rect
            return sum(min(pixels[(y * width + x) * 3:(y * width + x) * 3 + 3]) > 240
                       for y in range(y0, y1) for x in range(x0, x1))
        corner = (960, 0, 1280, 180)
        center = (256, 180, 960, 576)
        if (white_pixels(25, corner) < 100 or white_pixels(130, corner) != 0 or
                white_pixels(130, center) < 1000):
            raise RuntimeError("f: compass or Activity pixel witness failed")
        print("f: compass hit/miss, retained occurrence, modal pixels, live win, pre-entry load and deferred save: pass")
        return
    if variant == "e-wipe-pixels":
        verify_e_wipe_pixels(directory)
        return
    if variant == "e-relocation-aspects":
        verify_e_relocation_aspects(directory)
        return
    if variant == "e-click-replay":
        verify_e_click_replay(directory)
        return
    if variant == "e-cast":
        verify_e_cast(directory)
        return
    if variant == "e-track-pause":
        verify_e_track_pause(directory)
        return
    if variant in E_VARIANTS:
        log = (directory / "player-stderr.log").read_text()
        if "ERROR: [runtime:update-presentation]" in log:
            raise RuntimeError(f"{variant}: runtime presentation failed; see player-stderr.log")
        if variant == "e-leases":
            verify_e_leases(directory, log)
            return
        if variant == "e-continuity":
            verify_e_continuity(directory, log)
            return
        if variant == "e-drop":
            verify_e_drop(directory, log)
            return
        if variant == "e-rollback":
            verify_e_rollback(directory, log)
            return
        if variant == "e-scenes":
            verify_e_scenes(directory, log)
            return
        if variant == "e-picking":
            verify_actions(directory, variant, 150)
            verify_e_picking(directory, log)
            return
        if variant == "e-hover":
            verify_actions(directory, variant, 120)
            verify_regions(directory / "frame.ppm", [
                ("custom shader selected region", 480, 200, (237, 62, 152)),
                ("unselected mask gap", 590, 200, (202, 83, 104)),
                ("unselected right region", 700, 200, (202, 83, 104)),
            ])
            return
        if variant == "e-transitions":
            expected = {40: "dining", 80: "kitchen", 100: "dining",
                        145: "dining", 170: "garden", 180: "garden"}
            for frame, room in expected.items():
                if f"NOVELTEA_SMOKE_OBSERVE frame={frame} room={room} scene=- next=-\n" not in log:
                    raise RuntimeError(f"{variant}: expected {room} at frame {frame}")
                if not re.search(rf"NOVELTEA_SMOKE_CHECKPOINT frame={frame} ready=1 distance=\d+\n", log):
                    raise RuntimeError(f"{variant}: checkpoint not settled at frame {frame}")
            for frame in (24, 64, 109, 129, 154):
                if f"NOVELTEA_SMOKE_CHECKPOINT_ISSUE frame={frame} code=checkpoint.presentation_barrier_active\n" not in log:
                    raise RuntimeError(f"{variant}: missing live transition barrier at frame {frame}")
            if f"NOVELTEA_SMOKE_ACTIONS_EXECUTED={len(ACTIONS[variant])}" not in log:
                raise RuntimeError(f"{variant}: incomplete runtime action schedule")
            for event in ("frame=45 status=0 autosave=0", "frame=85 status=1 autosave=0"):
                if f"NOVELTEA_SMOKE_SAVE {event}\n" not in log:
                    raise RuntimeError(f"{variant}: missing explicit save/load success")
            verify_regions(directory / "frame.ppm", [("unmounted mansion", 160, 200, (49, 131, 84))])
            return
        room = "kitchen" if variant == "e-navigate" else "vn"
        if f"NOVELTEA_SMOKE_OBSERVE frame=120 room={room} scene=- next=-\n" not in log:
            raise RuntimeError(f"{variant}: expected settled Room {room}")
        if variant == "e-navigate":
            verify_regions(directory / "frame.ppm", [("retained mansion overlay", 160, 20, (67, 108, 157))])
        else:
            verify_regions(directory / "frame.ppm", [
                ("inline background", 150, 200, (38, 53, 72)),
                ("indexed panel", 550, 200, (202, 83, 104)),
                ("door", 1000, 300, (88, 168, 90)),
            ])
        return
    if variant in D_VARIANTS:
        log = (directory / "player-stderr.log").read_text()
        if any(error in log for error in ("ERROR: [runtime:update-presentation]",
                                          "mandatory material lease is not resident",
                                          "Stage Text candidate cannot prepare")):
            raise RuntimeError(f"{variant}: runtime presentation failed; see player-stderr.log")
        width, pixels = read_ppm(directory / "frame.ppm")
        def count(box, predicate):
            x0, y0, x1, y1 = box
            return sum(predicate(*pixels[i:i + 3])
                       for y in range(y0, y1)
                       for i in range(3 * (y * width + x0), 3 * (y * width + x1), 3))
        white = lambda r, g, b: min(r, g, b) > 180
        red = lambda r, g, b: r > 120 and r > 1.5 * max(g, b)
        if variant == "d-textures":
            green = lambda r, g, b: g > 120 and g > 1.5 * max(r, b)
            counts = [count((150, 180, 1100, 360), predicate) for predicate in (red, green)]
            if min(counts) <= 100:
                raise RuntimeError(f"Fixture D: real-player style texture overrides missing: {counts}")
            metrics = {"texturePixels": counts, "pixelSha256": hashlib.sha256(pixels).hexdigest()}
            (directory / "pixel-metrics.json").write_text(json.dumps(metrics, indent=2) + "\n")
            print(f"{variant}: player pixel smoke: {metrics}")
            return
        regions = {
            "d": ((50, 20, 1100, 90), (50, 105, 565, 240), (50, 360, 1230, 620)),
            "d-world": ((0, 0, 1280, 720),),
            "d-dialogue": ((240, 30, 1040, 680),),
            "d-perf": ((40, 40, 600, 440), (670, 40, 1230, 440)),
            "d-portrait": ((240, 30, 1040, 320), (220, 430, 1150, 680)),
            "d-portrait-replay": ((240, 30, 1040, 320), (220, 430, 1150, 680)),
        }
        counts = [count(box, white) for box in regions[variant]]
        if min(counts) <= 100:
            raise RuntimeError(f"{variant}: missing expected text pixels: {counts}")
        metrics = {"whitePixels": counts,
                   "pixelSha256": hashlib.sha256(pixels).hexdigest()}
        if variant == "d-world":
            metrics["redPixels"] = count((0, 0, 1280, 720), red)
            if metrics["redPixels"] <= 500:
                raise RuntimeError("Fixture D: missing World occluder")
        if variant == "d-dialogue":
            metrics.update(verify_dialogue_pacing(directory))
        if variant == "d-portrait":
            metrics.update(verify_portrait_pages(directory))
        if variant == "d-portrait-replay":
            metrics.update(verify_portrait_semantic_replay(directory))
        (directory / "pixel-metrics.json").write_text(json.dumps(metrics, indent=2) + "\n")
        print(f"{variant}: player pixel smoke: {metrics}")
        return
    if variant in ("c-additive-move", "c-skip", "c-skip-transient"):
        verify_fixture_c_motion(directory, variant)
        return
    if variant == "c-clocks":
        verify_fixture_c_clocks(directory)
        return
    if variant == "c-scene-restore":
        verify_fixture_c_save(directory)
        return
    if variant in ("c-signals", "c-signals-skip", "c-signals-restore", "c-signals-replacement"):
        verify_fixture_c_signals(directory, variant)
        return
    if variant == "c-additive-rollback":
        verify_fixture_c_rollback(directory)
        return
    if variant == "c-reactive-replay":
        verify_fixture_c_replay(directory)
        return
    if variant in ("c-reactive-click", "c-reactive-neutral", "c-signals-left", "c-signals-right"):
        right = variant == "c-signals-right"
        room = "right-hit" if right else "left-hit"
        log = verify_actions(directory, variant, 120)
        if f"NOVELTEA_SMOKE_OBSERVE frame=120 room={room} scene=- next=-\n" not in log:
            raise RuntimeError(f"{variant}: incorrect semantic destination")
        verify_regions(directory / "frame.ppm", [(room, 640, 300, COLORS["blue" if right else "green"])])
        return
    if variant == "c-reactive":
        verify_regions(directory / "frame.ppm", [
            ("displaced tile", 445, 120, (11, 191, 32)),
            ("neutral center vacated", 390, 120, (32, 36, 44)),
        ])
        return
    if variant in ("b-motion-perf", "c-motion-perf"):
        path = output / variant / "frame.ppm"
        verify_motion_performance_frame(path)
        if variant == "c-motion-perf":
            width, pixels = read_ppm(path)
            # At frame 120, the early targets have reached the held end
            # of the ping-pong leg while late targets are staggered behind.
            # Sample interiors and vacated cells, not merely sprite counts.
            for x, y, expected in [(106, 40, COLORS["white"]),
                                   (1152, 623, COLORS["white"]),
                                   (26, 40, (32, 36, 44)),
                                   (1179, 623, (32, 36, 44))]:
                for row in range(y - 2, y + 3):
                    for col in range(x - 2, x + 3):
                        offset = (row * width + col) * 3
                        actual = pixels[offset:offset + 3]
                        if any(abs(a - e) > 12 for a, e in zip(actual, expected)):
                            raise RuntimeError(
                                f"{variant}: stagger witness at ({col}, {row}): "
                                f"expected {expected}, got {tuple(actual)}")
        print(f"{variant}: all 64 animated marker cells visible: pass")
        return
    width, pixels = read_ppm(output / variant / "frame.ppm")
    if variant == "b-motion":
        # The 120-frame smoke uses a fixed 1/60 second delta. The once track
        # must have reached its held endpoint regardless of admission frame.
        samples = [("Stage Motion Track endpoint", 1000, 133, COLORS["white"]),
                   ("Composition Motion Track endpoint", 1000, 400, COLORS["white"])]
        for x, y in [(200, 133), (200, 400)]:
            offset = (y * width + x) * 3
            if all(channel > 220 for channel in pixels[offset:offset + 3]):
                raise RuntimeError(f"{variant}: stale initial pose at ({x}, {y})")
    elif variant == "c-base":
        # At frame 120, the left instance is near the end of its 2000 ms
        # sequence, while the right has advanced at half the rate. The
        # material multiplies the source by mix(white, [.35, .85, 1], strength).
        samples = [
            ("left green source with animated strength", 390, 120, (11, 191, 32)),
            ("right white resource override with tint, half-rate opacity and strength",
             800, 120, (143, 96, 103)),
            ("left initial position vacated", 160, 120, (32, 36, 44)),
            ("right initial position vacated", 693, 120, (32, 36, 44)),
            ("World backdrop through Canvas", 640, 480, COLORS["red"]),
        ]
    elif variant == "c-scene-override":
        # The Scene commits a +360 reference-unit Y offset on the left
        # instance and replaces its image with the Scene-only blue asset.
        samples = [
            ("Scene-only blue source at committed position", 390, 360, (11, 27, 224)),
            ("left pre-cue position vacated", 390, 120, (32, 36, 44)),
            ("right instance unaffected by Scene override", 800, 120, (143, 96, 103)),
            ("World backdrop through Canvas", 640, 480, COLORS["red"]),
        ]
    elif variant == "a":
        samples = [
            ("far layer", 210, 190, COLORS["blue"]),
            ("near layer", 210, 430, COLORS["red"]),
            ("first composition instance", 565, 175, COLORS["green"]),
            ("second composition instance", 880, 175, COLORS["green"]),
            ("flattened shader output", 530, 390, (60, 120, 240)),
            ("flattened inset", 620, 425, (56, 16, 32)),
        ]
    elif variant == "a-dolly":
        samples = [
            ("same-stage far layer retains right interior", 235, 190, COLORS["blue"]),
            ("same-stage near layer vacates right interior", 235, 430, (32, 36, 44)),
            ("same-stage near layer shifts left", 70, 430, COLORS["red"]),
            ("same-stage far layer vacates right edge", 280, 190, (32, 36, 44)),
            ("first composition instance", 485, 175, COLORS["green"]),
            ("second composition instance", 800, 175, COLORS["green"]),
        ]
    elif variant in ("a-pan", "a-click"):
        # Authored alternate camera: pan 120 reference units, zoom 1.1.
        # The far layer translates by half the camera pan, the near layer
        # by the full pan. Both retain the same authored zoom factor.
        samples = [
            ("far layer, panned and zoomed", 117, 162, COLORS["blue"]),
            ("near layer, panned and zoomed", 73, 426, COLORS["red"]),
            ("first composition instance", 472, 156, COLORS["green"]),
            ("second composition instance", 824, 156, COLORS["green"]),
            ("far layer vacated right edge", 287, 190, (32, 36, 44)),
            ("near layer vacated right edge", 287, 430, (32, 36, 44)),
        ]
    else:
        panel_color = {"b-hover": (56, 16, 32), "b-click": (8, 112, 32),
                       "b-leave": (8, 16, 224)}.get(variant, (60, 120, 240))
        samples = [
            ("foreground canvas", 100, 100, COLORS["white"]),
            ("billboard depth crossing" if variant in ("b-cross", "b-cross-staged")
             else "opaque box occludes rear billboard", 490, 360,
             COLORS["green"] if variant in ("b-cross", "b-cross-staged") else COLORS["red"]),
            ("front billboard occludes plane", 840, 360, COLORS["green"]),
            ("angled LayoutSurface Material output", 870, 165, panel_color),
        ]
        if variant in ("b-staged", "b-cross-staged"):
            samples.append(("screen dialogue background", 1000, 675, (17, 20, 24)))
        else:
            samples.append(("exploration without dialogue", 1000, 675, (32, 36, 44)))
        if variant in ("b-front", "b-occluded"):
            samples.append(("authored interaction marker", 1150, 85,
                            (224, 32, 224) if variant == "b-front" else (32, 36, 44)))
    for label, x, y, expected in samples:
        # Interior 5x5 pixel regions avoid edge coverage and allow small
        # cross-driver color differences without accepting the wrong layer.
        for row in range(y - 2, y + 3):
            for column in range(x - 2, x + 3):
                offset = (row * width + column) * 3
                actual = tuple(pixels[offset:offset + 3])
                if any(abs(a - e) > 12 for a, e in zip(actual, expected)):
                    raise RuntimeError(
                        f"{variant}: {label} at ({column}, {row}): "
                        f"expected {expected} ±12, got {actual}"
                    )
        print(f"{variant}: {label}: pass")
    if variant in POSITIONS:
        log = (output / variant / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_STAGE_POSITIONS_QUEUED={len(POSITIONS[variant])}" not in log:
            raise RuntimeError(f"{variant}: incomplete Stage transform command schedule")
        print(f"{variant}: complete Stage transform command schedule: pass")
    if variant in ("b-hover", "b-click", "b-leave"):
        visible = int(variant == "b-leave")
        log = (output / variant / "player-stderr.log").read_text()
        if f"NOVELTEA_SMOKE_CURSOR_VISIBLE={visible}" not in log:
            raise RuntimeError(f"{variant}: expected cursor visibility {visible}")
        print(f"{variant}: SDL cursor visibility: pass")


def scrub(output, runner):
    directory = output / "c-base"
    readback(output, "c-base")
    compiled = directory / "scrub-compiled"
    compiled.mkdir(exist_ok=True)
    with zipfile.ZipFile(directory / "fixture.ntpkg") as archive:
        archive.extractall(compiled)
        game = json.loads(archive.read("game"))
        materials = json.loads(archive.read("shader-materials.json"))
        resources = []
        for asset in game["resources"]["assets"]:
            if asset["kind"] != "image":
                continue
            data = archive.read(asset["path"])
            resources.append({
                "resourceId": "asset:" + asset["id"],
                "sourceKind": "authoring-asset",
                "logicalPath": "project:/" + asset["path"],
                "contentHash": "sha256:" + hashlib.sha256(data).hexdigest(),
                "byteSize": len(data), "kind": "image",
                "assetId": asset["id"], "sampling": asset["sampling"],
                "width": asset["width"], "height": asset["height"],
            })
        for shader_id, shader in materials["shaders"].items():
            for shader_stage, stage in shader["stages"].items():
                entry = stage["compiled"]["glsl-330"]
                data = archive.read(entry["runtimePath"].removeprefix("project:/"))
                if (len(data) != entry["byteSize"] or
                        "sha256:" + hashlib.sha256(data).hexdigest() != entry["byteHash"]):
                    raise RuntimeError("Fixture C shader output failed manifest verification")
                resources.append({
                    "resourceId": f"shader:{shader_id}:{shader_stage}:glsl-330",
                    "sourceKind": "shader-compiled-output",
                    "logicalPath": entry["runtimePath"],
                    "contentHash": entry["byteHash"], "byteSize": len(data),
                    "kind": "shader-binary", "shaderId": shader_id,
                    "shaderStage": shader_stage,
                })
    (compiled / "focused-resources.json").write_text(json.dumps(resources, indent=2) + "\n")
    subprocess.run([runner], env={**os.environ,
                                   "NOVELTEA_FIXTURE_C_COMPILED": str(compiled)},
                   check=True, timeout=90)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=["package", "readback", "capture", "verify", "scrub"])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--fixture", choices=[*VARIANTS, *D_VARIANTS, *E_VARIANTS, *F_VARIANTS, "phase4", "both", "all", "c", "typography", "room-stage", "b-motion", "b-motion-perf",
                                               "c-motion-perf"],
                        default="both")
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--player", type=Path)
    parser.add_argument("--scrub-runner", type=Path)
    args = parser.parse_args()
    if args.phase == "package" and args.cli is None:
        parser.error("--cli is required for package")
    if args.phase == "capture" and args.player is None:
        parser.error("--player is required for capture")
    if args.phase == "scrub":
        if args.scrub_runner is None or args.fixture != "c-base":
            parser.error("scrub requires --fixture c-base and --scrub-runner")
        scrub(args.output.resolve(), args.scrub_runner.resolve(strict=True))
        return
    variants = (PHASE1_VARIANTS if args.fixture == "both" else
                VARIANTS if args.fixture == "all" else
                C_VARIANTS if args.fixture == "c" else
                D_VARIANTS if args.fixture == "typography" else
                E_VARIANTS if args.fixture == "room-stage" else
                F_VARIANTS if args.fixture == "phase4" else (args.fixture,))
    for variant in variants:
        if args.phase == "package":
            package(args.output.resolve(), args.cli.resolve(strict=True), variant)
        elif args.phase == "readback":
            readback(args.output.resolve(), variant)
        elif args.phase == "capture":
            capture(args.output.resolve(), args.player.resolve(strict=True), variant)
        else:
            verify(args.output.resolve(), variant)


if __name__ == "__main__":
    main()
