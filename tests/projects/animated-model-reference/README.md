# Animated Model Reference

Permanent procedural integration fixture for animated Models and 3D Character
Profiles (ADR 0016, #815). This fixture owns dedicated 3D certification;
Feature Lab remains the 2D regression witness.

Regenerate or verify the deterministic GLB assets from the repository root:

```sh
python3 tests/projects/animated-model-reference/generate-assets.py
python3 tests/projects/animated-model-reference/generate-assets.py --check
```

The animated asset has two independently identifiable meshes, a 256-joint
skin with vertices influenced by joint 255, sparse position/normal/tangent
morph targets, a translating joint, mirrored non-uniform joint scale, and
STEP, LINEAR and CUBICSPLINE morph clips. The lit shadow asset adds an alpha-mask
texture to the second mesh. The zero-guard asset blends two nonsingular joint
transforms to produce a singular weighted basis and exercise shader fallback.

| Record | Authored witness |
| --- | --- |
| deformation | Skinning after morphing, independent TRS and scalar layers, tracked joint input region |
| layered-blend | Eight active layers, including six subtree-masked additive layers |
| skinning-lit | Unlit, PBR, toon and custom Engine3D vertex paths, mirrored normal/tangent basis and singular weighted-basis fallback |
| morph-shadows | Animated opaque and masked shadow casters |
| animated-hero | 3D Character profile, pose, idle, expression, appearance, gesture, blink and speaking definitions |
| character-3d | Semantic Room cast: independent Profile selections and ordered Pose/Idle/Expression/Appearance composition |
| six-axis | Durable animated Model, joint-tracked Input Region and logical Composition morph fan-out |
| rest | Independent zero-weight Composition occurrences for renderer allocation observation |

With Model and Ozz enabled, build the native CLI, preparation helper and
staged engine worker, then run:

```sh
ctest --test-dir build/linux-debug --output-on-failure -R animated_model_reference
```

The native test uses analytical geometry and exact clip curve expectations,
not a golden image from another renderer. The Web test requires the matching
`web-editor-preview` build and installed editor dependencies; an absent
Web artifact results in a skip, not parity evidence. Its current scope includes
deformation, layered-blend, skinning-lit, morph-shadows, character-3d (Room),
and six-axis. It retains native captures, Web readbacks, renderer
information and artifact digests. The optional `--stage` development filter
does not constitute a full certification run.

The Debug-player harness requires an exactly bound native compiler and an
actual Linux player, plus an X server. It is a separate live witness:

```sh
xvfb-run -a python3 tests/native_cli/animated_model_reference_player.py \
  --cli build/linux-debug/tools/editor_tool/native-cli/noveltea \
  --player build/linux-debug/apps/player/noveltea-player \
  --output build/linux-debug/reports/animated-model-reference/player-witness
```

Use a new output directory for each run (or `--output-root` for automatic
unique directories). The Linux Debug CTest registration requires a bound CLI
compiler identity, Model and Ozz support and `xvfb-run`.
The player harness also verifies interrupted TRS/morph crossfades,
authoritative picking during fades, live World3D Scene/Dialogue
Character cues, text-driven mouth morphs, Gesture and Appearance changes,
and interval/random double-blink timing and reconstruction. Voice,
speech-clip and remaining acceptance gates are tracked in the ledger.

See [the certification ledger](../../../docs/architecture/certifications/animated-models-certification.md)
for coverage and outstanding gates. The existence of a record is not proof
that its entire semantic witness has been certified.
