# Humanoid Character Reference

Permanent integration fixture for #818 and #827. No externally sourced Model
assets are required. Before opening this Project, run from the repository root:

```sh
python3 tests/native_cli/procedural_vrm_fixtures.py tests/projects/humanoid-character-reference/assets/models --reference
```

The shared generator checks each asset against a pinned SHA-256 digest. The
native certification test materializes the same assets in a temporary copy of
the Project, leaving the authored checkout unchanged.

The humanoid Stage contains a raw Model with an external retargeted clip, a
semantic Model Character, an avatar with bone gaze and screen-space outlines,
a standalone MToon material and a non-VRM control. The source animation rig
has different leg lengths, hips height and head rest axes from the target
avatar. Both rigs map all 55 humanoid bones. The avatars include a closed, morphed
two-joint skinned hull; the screen-space-outline occurrence is mirrored. The
separate runtime Room isolates scalar tracks, gaze, aim, IK and tracked head
picking for analytical live-player witnesses. Generated assets are ignored by
Git, including the non-VRM control.

Run the native admission and reachability witnesses using an identity-bound
CLI:

```sh
python3 tests/native_cli/humanoid_character_reference.py --cli build/linux-debug/tools/editor_tool/native-cli/noveltea
```

To exercise the actual VRM-disabled template, pass its player executable via
`--disabled-player`, run under a display (e.g. `xvfb-run -a`), and retain
individual package/player evidence using `--gate-output <new-directory>`.

Run the live authoritative-pose and history witnesses with the native CLI
and Debug player built from the same candidate revision:

```sh
xvfb-run -a python3 tests/native_cli/humanoid_character_reference_player.py \
  --cli build/linux-debug/tools/editor_tool/native-cli/noveltea \
  --player /path/to/debug/noveltea-player --output-root build/reports/humanoid-reference
```

The default driver also checks displayed skin-palette spring motion at 30,
60 and 144 Hz, pause/Save/reset behavior, expression material binds and
independent MToon clocks, wind, teleport and remount. Run it again with
`--replay-only` to verify recorded Controller expression commands at a
different cadence. `tests/native_cli/humanoid_character_speech.py` uses the
same pinned fixture to build separate voiced and unvoiced Character scenes
with seven profiles exercising automatic expressions, pause and arbitration.
The aggregate driver `tests/native_cli/humanoid_character_aggregate.py`
checks mutual target ordering, native static scrub neutralization, and four
avatars at the spring budgets with expanded Stage overflow rejection. Its
Debug timing evidence is not an optimized frame-headroom qualification.
All four player/aggregate drivers are registered as separate CTest cases.
The native and WebGL MToon pipeline cases (`humanoid_mtoon_pipeline.py`)
generate SHA-pinned alpha-stack and skinned/morphed outline variants of
the fixture. They compare four explicit blend/alpha-mask regions and
named outline, disabled-control and hull-interior regions. This supplements
the practical models, which lack a transparent-with-depth-write material.
See the certification ledger for outstanding gates.
