# Humanoid Character Reference

Permanent integration fixture for #818 and #827. No externally sourced Model
assets are required. Before opening this Project, run from the repository root:

```sh
python3 tests/native_cli/procedural_vrm_fixtures.py tests/projects/humanoid-character-reference/assets/models --reference
```

The shared generator checks each asset against a pinned SHA-256 digest. The
native certification test materializes the same assets in a temporary copy of
the Project, leaving the authored checkout unchanged.

The initial Stage contains a raw Model with an external retargeted clip, a
semantic Model Character, an avatar with bone gaze and screen-space outlines,
a standalone MToon material and a non-VRM control. The source animation rig
has different leg lengths, hips height and head rest axes from the target
avatar. Both rigs map all 55 humanoid bones. Generated assets are ignored by
Git, including the non-VRM control.

Run the native admission and reachability witnesses using an identity-bound
CLI:

```sh
python3 tests/native_cli/humanoid_character_reference.py --cli build/linux-debug/tools/editor_tool/native-cli/noveltea
```

To exercise the actual VRM-disabled template, pass its player executable via
`--disabled-player`, run under a display (e.g. `xvfb-run -a`), and retain
individual package/player evidence using `--gate-output <new-directory>`.

This is the initial admission/authoring fixture, not a completed V2
certification. See the certification ledger for outstanding witnesses.
