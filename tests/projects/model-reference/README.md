# Model Reference

Permanent Model Foundation integration fixture (#786). This Project is separate from Feature Lab
and contains deliberately simple procedural glTF sources, with an orthographic camera and
spatially isolated material witnesses. The checked-in GLBs and PNGs can be reproduced with
`python3 tests/projects/model-reference/generate-assets.py`; `--check` verifies that the
checked-in bytes match their sources without editing the Project.

The static Stage has an explicit no-default-scene selection, shared geometry in a second
occurrence, a transparent primitive between two Model layers and an authored Input Region
behind an opaque Model. Render at 1280×720, locale `fr`, with the fixed authored Camera.
The named regions are defined by the certification comparator, not inferred from either capture.

The articulated Stage starts disjoint gameplay translation and rotation clips and
an ambient Dial clip. Its Door region tracks the durable Model Node pose. The
Controller's `d`, `c`, and `s` keys exercise disposable translation, durable
transform commit and bounded spawning. A Model Node Motion Track targets Marker.
The independent Stage-import Asset is intentionally imported into a temporary
Project by the native test; it has coupled A/B roots, a static C root, an
independent animated D root, a descendant-only clip and two authored cameras.
The negative-diagnostics witness mutates copies, never the checked-in Project.

Native validation, selector repair, Stage import and source/clip rejection:

```sh
python3 tests/native_cli/model_reference.py <native-cli> .
```

Append `--render` under Xvfb with an Ozz-enabled native CLI to check the rigid
scrub at 0, 500, 1200 and 2000 ms, including a repeated 500 ms seek. The oracle
measures independent expected color centroids, projected extents and area for
the rotating/translating Door, Motion Track Marker, Lever override and ambient
Dial. It is a static-scrub witness, not proof of live Save/Load or Replay.
The imported Stage is also rendered at four times with independent solid-color
centroid/extent/area assertions for A, B, C, D and the promoted root's Child.
The negative import case wraps C in a valid but sheared ancestor and verifies
that selected-root promotion rejects it.

Append `--package --preparation <noveltea-focused-preparation-certify>` with an
Ozz-enabled native CLI and runtime package compiler identity to check animated,
static, mixed-source, primitive-only and Canvas-only feature closure, bootstrap
admission and corrupt Prepared Model rejection. Append `--output <new-directory>`
to retain the actual package variants, images and disposable Project after the
run (the Project is intentionally mutated by the negative/closure tests).

With the retained `fixture.ntpkg` and an Ozz-enabled **Debug** native player
built from the same candidate, run the live Model witness:

```sh
xvfb-run -a python3 tests/native_cli/model_reference_player.py \
  --player build/linux-debug/apps/player/noveltea-player \
  --package <retained-output>/fixture.ntpkg \
  --output <new-player-report-directory>
```

The Debug-only `observe-models` action reads the actual admitted World output:
authoritative Model and region matrices, normal Stage picking, visual draw
matrices, resource handles and durable playback phases. The driver checks
static resource sharing/picking, imported draw counts, live 500/1200 ms pose,
cadence and pause behavior, save/load, Controller commits and spawn bounds.
It is under development; a successful static-scrub or package check is not a
successful live-player run or full semantic Replay/Rollback/Skip witness.

Static rendering (Linux with Xvfb):

```sh
xvfb-run -a python3 tests/native_cli/model_reference_wasm.py \
  --native-only --cli <native-cli> --output <new-report-directory>
xvfb-run -a python3 tests/native_cli/model_reference_wasm.py \
  --cli <native-cli> --preparation <noveltea-focused-preparation-certify> \
  --web <built-web-editor-preview> --output <new-report-directory>
```

The first command establishes only native semantic pixels, not cross-target
parity. The second requires independently built WebGL2/WASM output and retains
both captures and their per-region comparison. See the
[Model Foundation ledger](../../../docs/architecture/certifications/model-foundation-certification.md)
for the current certification status and outstanding legs.
