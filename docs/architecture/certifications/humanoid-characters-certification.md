# Humanoid Characters V2 certification (#827)

**Status: in progress; not certified.** ADR 0017 remains proposed. #818 and
#827 remain open. This ledger distinguishes development evidence from the
required clean-revision V2 certification. Physical driver matrices and
packaged distribution are V3 release qualification, not this gate.

## Development evidence

Implementation base: `1a0d88f802691246bd1178c02af598e10741e1f9` (all four
blocking tickets integrated). On 2026-12-15, development CLI witnesses used
the retained #826 Linux Debug CLI from worktree
`nt-c41a3d35` (checkout `6c0eead3ddfa945e6d5260881a94334e256f0872`,
Model VRM and Ozz enabled; CLI SHA-256
`066f3c24224a54a5fa4fae7605bb6f3ab6caad5183de9dcb925387c8b4c297e7`).
These tests exercise the new fixture against that artifact; they do not
certify an exact #827 candidate build.

| Gate | Development disposition |
| --- | --- |
| Permanent fixture and generator | Initial Project and SHA-256 pinned procedural assets generated successfully. All existing #820 fixture hashes preserved. Both avatars and the source animation map 55 bones; animation hips height 1.4 m versus avatar 1.0 m, with distinct head rest orientations. Two outline modes and gaze types, expression morph/color/UV binds, extended plane and inside sphere/capsule colliders, center space, and a non-VRM control are authored. No generated or external Model binaries are tracked. |
| Native CLI admission and export | Passed on the retained CLI: project validation, read-only metadata and thumbnail inspection, VRMA scalar interpolation and look-at channel inspection, MToon precedence over unlit, extended spring pair count, package attribution and feature requirements, prepared asset inclusion. |
| Negative source admission | Passed: legacy version, non-positive scale, cyclic constraint, 4,160 expanded collider pairs, required/optional limit extension diagnostics, and animation-only mounting rejection. Prepared prior-layout binary and blocked tracking remain open. |
| Feature derivation | Passed on five separately exported packages: avatar-only, avatar with external VRMA, standalone MToon on a primitive, explicit IK on a non-VRM Model, and plain Model control retaining unused VRM/VRMA sources. Avatar-only leg removes the animation-library record because compatible declared VRMA assets are automatically dynamic dependencies of VRM targets. Actual VRM-disabled player rejection/admission is still unverified. |
| Native regional readback | Initial Stage witness passed at 500 and 1,200 ms, then repeated 500 ms with byte-identical pixels; 1280x720 software OpenGL/llvmpipe. Report: `build/linux-debug/reports/humanoid-character-reference/readback-o78kdsmr/report.json` (dirty development checkout). Named 5×5 and 16×16 interior regions for raw retargeted Model, semantic Character, bone-gaze avatar, standalone MToon, plain glTF and background passed independent color/contrast checks. This does not yet establish the exact rotation/displacement oracle, actual outlined skinned geometry, spring motion or Web parity. |
| WebGL2 readback | Initial harness and CTest registration in place. Uses explicit mean RGB delta ≤ 4 / max channel ≤ 12, and max channel ≤ 2 for the plain glTF control; repeat-scrub transport. No current Web artifact tested. Additional feature-specific regions required. |
| Runtime player | Not run. Need live analytical retarget, exact expression tracks, gaze/IK/constraint and spring witnesses, independent input picking, pause/reset/replay matrix, Character speech/blink and render counters, aggregate stress, and schedule tolerance. |
| Android | Not run; Java and ANDROID_HOME unavailable on this host. No waiver for #827 is assumed. |
| Feature Lab, matched #653 baseline, release isolation, native/Web builds, policy checks, native regression and Editor suites | Not run on a clean #827 candidate. Remain required by this V2 ticket. |

## Reproduction

Generate the authored Project's assets with the shared entry point:

```sh
python3 tests/native_cli/procedural_vrm_fixtures.py tests/projects/humanoid-character-reference/assets/models --reference
```

The CTest prefix `native_cli_humanoid_character_reference` registers native
admission, native readback and Web readback witnesses as their target
prerequisites allow. Run under Xvfb with an identity-bound CLI; a skipped Web
test (unbuilt artifact) is not evidence. The admission driver accepts
`--disabled-player` and `--gate-output` for retaining actual bootstrap
evidence from the required separately configured feature-disabled player.

Before acceptance, expand the fixture beyond the initial single-triangle
avatar geometry and region checks, finish all ticket witnesses, build and
run the required clean candidate matrix, retain artifact hashes and reports,
compare the baseline revision and Feature Lab contracts, and only then
promote ADR 0017 and record the certified revision in the roadmap.
